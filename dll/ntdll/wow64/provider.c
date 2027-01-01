/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Controlled AMD64 compatibility-mode execution and exception return
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <ntdll.h>
#include <reactos/rc95wow64.h>
#include <reactos/rc95wow64env.h>
#include "imports.h"
#include "heap.h"
#include "params.h"
#include "syscall.h"
#include "tls.h"

#define WOW_WORKER_LIMIT 32
#define WOW_ASYNC_LIMIT 16
#define WOW_APC_LIMIT 16
typedef struct { ULONG Routine, Argument, Argument2, Argument3, Count; } WOW_APC;
typedef struct _WOW_ASYNC WOW_ASYNC;

#define WOW_STACK_SIZE (128 * 1024)
#define WOW_GATE_STATE_OFFSET WOW_GATE_CODE_SIZE
#define WOW_PEB_OFFSET (WOW_GATE_STATE_OFFSET + PAGE_SIZE)
#define WOW_TEB_OFFSET (WOW_PEB_OFFSET + PAGE_SIZE)
#define WOW_TLS_EXPANSION_OFFSET (WOW_TEB_OFFSET + ROUND_TO_PAGES(sizeof(TEB32)))
#define WOW_TLS_VECTOR_OFFSET (WOW_TLS_EXPANSION_OFFSET + PAGE_SIZE)
#define WOW_TLS_DATA_OFFSET (WOW_TLS_VECTOR_OFFSET + PAGE_SIZE)
#define WOW_TLS_TEMPLATE_OFFSET (WOW_TLS_DATA_OFFSET + WOW_TLS_BYTES)
#define WOW_FLS_OFFSET (WOW_TLS_TEMPLATE_OFFSET + WOW_TLS_BYTES)
#define WOW_PARAMS_OFFSET (WOW_FLS_OFFSET + PAGE_SIZE)
#define WOW_PARAMS_SIZE (512 * 1024u)
#define WOW_HEAP_OFFSET (WOW_PARAMS_OFFSET + WOW_PARAMS_SIZE)
#define WOW_HEAP_SIZE (1024 * 1024u)
#define WOW_SEH_OFFSET (WOW_HEAP_OFFSET + WOW_HEAP_SIZE)
#define WOW_SEH_SIZE (64 * 1024u)
#define WOW_GUARD_OFFSET (WOW_SEH_OFFSET + WOW_SEH_SIZE)
#define WOW_STACK_OFFSET (WOW_GUARD_OFFSET + PAGE_SIZE)
#define WOW_ARENA_SIZE (WOW_STACK_SIZE + WOW_STACK_OFFSET)
#define WOW_CS32 0x23
#define WOW_CS64 0x33
#define WOW_SS 0x2b

typedef struct _WOW_RUN
{
    struct _WOW_RUN *Next;
    PTEB Teb;
    HANDLE Thread;
    PBYTE Arena;
    RC95_WOW64_RUN_RESULT Result;
    RC95_WOW64_ENV32 Environment;
    BOOLEAN FsDisabled;
    struct _WOW_RUN *Root;
    RTL_SRWLOCK SharedLock;
    ULONG WorkerCount;
    HANDLE Workers[WOW_WORKER_LIMIT];
    BOOLEAN Closing;
    BOOLEAN Initializing;
    BOOLEAN HasStaticTls;
    BOOLEAN FlsClosing;
    ULONG ImageBase;
    WOW_TLS_IMAGE StaticTls;
    WOW_ASYNC *Requests[WOW_ASYNC_LIMIT];
    HANDLE ApcEvent;
    RTL_SRWLOCK ApcLock;
    ULONG ApcCount, ApcReserved;
    WOW_APC Apcs[WOW_APC_LIMIT];
    PCONTEXT SehNative;
    ULONG SehNext, SehCount;
    BOOLEAN SehActive;
    RC95_WOW64_IOSB32 WinIo;
    ULONG WinRegion[2];
} WOW_RUN;
C_ASSERT(sizeof(WOW_RUN) <= PAGE_SIZE - 2048);
C_ASSERT(sizeof(PEB32) < PAGE_SIZE);
C_ASSERT(WOW_FLS_FREE_LIMIT == WOW_WORKER_LIMIT + 1);
C_ASSERT(2 * WOW_FLS_COUNT * sizeof(ULONG) <= PAGE_SIZE);

static RTL_SRWLOCK WowRunLock = RTL_SRWLOCK_INIT;
static WOW_RUN *WowRuns;

NTSTATUS WowBindImports(ULONG, PBYTE);
NTSTATUS NTAPI Rc95Wow64DispatchInternal(ULONG, const ULONG *, ULONG, BOOLEAN);
NTSTATUS Wow64CancelFileEx(const ULONG *, PIO_STATUS_BLOCK);

static NTSTATUS WowRunImage(ULONG, ULONG, ULONG, const UNICODE_STRING *,
                            const UNICODE_STRING *, RC95_WOW64_RUN_RESULT *, WOW_RUN *);
static ULONG WowCreateWorker(WOW_RUN *, const ULONG *);

static NTSTATUS
WowPublish(ULONG Address, const VOID *Data, SIZE_T Size)
{
    if (!Rc95Wow64GuestRange(Address, Size)) return STATUS_ACCESS_VIOLATION;
    RtlCopyMemory(UlongToPtr(Address), Data, Size);
    return STATUS_SUCCESS;
}

/* The primary and workers share a serialized guest process heap.
 * Public native dispatch deliberately has no heap or environment context. */
static NTSTATUS
WowDispatchRun(WOW_RUN *Run, ULONG Operation, const ULONG *Slots)
{
    PVOID Heap = UlongToPtr(Run->Environment.Heap);
    ULONG Offset, Result, Output, Block;

    if (Operation == Rc95Wow64FsRedirection)
    {
        ULONG Old = Run->FsDisabled;
        NTSTATUS Status;
        if (Slots[0] > TRUE) return STATUS_INVALID_PARAMETER;
        Status = WowPublish(Slots[1], &Old, sizeof(Old));
        if (NT_SUCCESS(Status)) Run->FsDisabled = (BOOLEAN)Slots[0];
        return Status;
    }
    if (Operation == Rc95Wow64QueryEnvironment)
        return WowPublish(Slots[0], &Run->Environment, sizeof(Run->Environment));
    if (Operation == Rc95Wow64QueryProcess)
        return WowPublish(Slots[1], &Run->Environment.Peb, sizeof(ULONG));
    if (Slots[0] != Run->Environment.Heap) return STATUS_INVALID_HANDLE;
    if (!WowHeapValidate(Heap, WOW_HEAP_SIZE)) return STATUS_INVALID_PARAMETER;

    if (Operation == Rc95Wow64HeapAllocate)
    {
        Output = Slots[3];
        if (Slots[1] & ~RC95_WOW64_HEAP_ZERO_MEMORY) return STATUS_INVALID_PARAMETER;
        if (!Rc95Wow64GuestRange(Output, sizeof(ULONG)) ||
            !Rc95Wow64Disjoint(Output, sizeof(ULONG), Run->Environment.Heap, WOW_HEAP_SIZE))
            return STATUS_INVALID_PARAMETER;
        /* Preflight output before changing the heap. */
        *(volatile ULONG *)UlongToPtr(Output) = *(volatile ULONG *)UlongToPtr(Output);
        Offset = WowHeapAlloc(Heap, WOW_HEAP_SIZE, Slots[2], Slots[1]);
        if (!Offset) return STATUS_NO_MEMORY;
        Result = Run->Environment.Heap + Offset;
        return WowPublish(Output, &Result, sizeof(Result));
    }
    if (Slots[1] < Run->Environment.Heap) return STATUS_INVALID_PARAMETER;
    Offset = Slots[1] - Run->Environment.Heap;
    Block = WowHeapFind(Heap, WOW_HEAP_SIZE, Offset);
    if (!Block) return STATUS_INVALID_PARAMETER;
    if (Operation == Rc95Wow64HeapFree)
        return WowHeapFree(Heap, WOW_HEAP_SIZE, Offset) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    if (Operation == Rc95Wow64HeapSize)
    {
        if (!Rc95Wow64Disjoint(Slots[2], sizeof(ULONG), Run->Environment.Heap, WOW_HEAP_SIZE))
            return STATUS_INVALID_PARAMETER;
        Result = WowHeapBlock(Heap, Block)->Requested;
        return WowPublish(Slots[2], &Result, sizeof(Result));
    }
    if (Operation != Rc95Wow64HeapReallocate) return STATUS_NOT_IMPLEMENTED;
    if (Slots[2] & ~(RC95_WOW64_HEAP_ZERO_MEMORY | RC95_WOW64_HEAP_IN_PLACE_ONLY))
        return STATUS_INVALID_PARAMETER;
    Output = Slots[4];
    if (!Rc95Wow64GuestRange(Output, sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(Output, sizeof(ULONG), Run->Environment.Heap, WOW_HEAP_SIZE))
        return STATUS_INVALID_PARAMETER;
    *(volatile ULONG *)UlongToPtr(Output) = *(volatile ULONG *)UlongToPtr(Output);
    Offset = WowHeapRealloc(Heap, WOW_HEAP_SIZE, Offset, Slots[3], Slots[2]);
    if (!Offset) return STATUS_NO_MEMORY;
    Result = Run->Environment.Heap + Offset;
    return WowPublish(Output, &Result, sizeof(Result));
}

/* A force-terminated guest may die while owning its local queue lock.
 * Completion workers and remote queue callers must not wait forever on
 * an abandoned user-mode SRW lock. The thread handle pins identity. */
static BOOLEAN
WowLockLiveApcQueue(WOW_RUN *Run)
{
    LARGE_INTEGER Poll, Delay;
    Poll.QuadPart = 0;
    Delay.QuadPart = -10000;
    do
    {
        if (NtWaitForSingleObject(Run->Thread, FALSE, &Poll) != STATUS_TIMEOUT)
            return FALSE;
        if (RtlTryAcquireSRWLockExclusive(&Run->ApcLock)) return TRUE;
        NtDelayExecution(FALSE, &Delay);
    } while (TRUE);
}

#include "async.h"
#include "win32.h"
#include "flsruntime.h"
#include "apc.h"
#include "seh.h"

static NTSTATUS NTAPI
WowDispatchGuest(ULONG Operation, const ULONG *Slots, ULONG Count)
{
    NTSTATUS Status;
    ULONG Capture[RC95_WOW64_MAX_ARGS];
    WOW_RUN *Run = NULL;
    if (!Operation || Operation > Rc95Wow64LastOperation) return STATUS_NOT_IMPLEMENTED;
    if (Count != Rc95Wow64ArgumentCount(Operation) ||
        (Count && ((ULONG_PTR)Slots > RC95_WOW64_USER_LIMIT ||
         !Rc95Wow64GuestRange(PtrToUlong(Slots), Count * sizeof(ULONG)))))
        return STATUS_INVALID_PARAMETER;
    _SEH2_TRY
    {
        if (Count) RtlCopyMemory(Capture, Slots, Count * sizeof(ULONG));
        RtlAcquireSRWLockShared(&WowRunLock);
        for (Run = WowRuns; Run; Run = Run->Next)
            if (Run->Teb == NtCurrentTeb()) break;
        RtlReleaseSRWLockShared(&WowRunLock);
        if (Run && Rc95Wow64Win32Operation(Operation))
        {
            if (Operation == Rc95Wow64SehDisposition)
                Status = WowSehDisposition(Run, Capture[0]);
            else if (Operation >= Rc95Wow64QueueUserApc && Operation <= Rc95Wow64PopApc)
                Status = (NTSTATUS)WowDispatchApc(Run, Operation, Capture);
            else if (Operation == Rc95Wow64CreateThread)
                Status = (NTSTATUS)WowCreateWorker(Run, Capture);
            else if (Operation >= Rc95Wow64FlsAlloc && Operation <= Rc95Wow64FlsFree)
            {
                RtlAcquireSRWLockExclusive(&Run->Root->SharedLock);
                _SEH2_TRY { Status = (NTSTATUS)WowDispatchFls(Run, Operation, Capture); }
                _SEH2_FINALLY { RtlReleaseSRWLockExclusive(&Run->Root->SharedLock); }
                _SEH2_END;
            }
            else if ((Operation >= Rc95Wow64WinHeapAlloc && Operation <= Rc95Wow64TlsSetValue))
            {
                RtlAcquireSRWLockExclusive(&Run->Root->SharedLock);
                _SEH2_TRY { Status = (NTSTATUS)WowDispatchWin32(Run, Operation, Capture); }
                _SEH2_FINALLY { RtlReleaseSRWLockExclusive(&Run->Root->SharedLock); }
                _SEH2_END;
            }
            else Status = (NTSTATUS)WowDispatchWin32(Run, Operation, Capture);
            _SEH2_YIELD(return Status);
        }
        if (Run && (Operation == Rc95Wow64ReadFile || Operation == Rc95Wow64WriteFile ||
                    Operation == Rc95Wow64DeviceIoControl || Operation == Rc95Wow64FsControl ||
                    Operation == Rc95Wow64QueryDirectoryFile) &&
            (Capture[1] || Capture[2] || Capture[3]))
            Status = WowAsyncSubmit(Run, Capture, Operation);
        else if (Run && Operation == Rc95Wow64CancelIoFileEx)
            Status = WowAsyncCancel(Run, Capture);
        else if (Run && Operation == Rc95Wow64QueueApcThread)
            Status = WowQueueGuestApc(Run, Capture[0], Capture[1], Capture[2], Capture[3], Capture[4], 3);
        else if (Run && (Operation == Rc95Wow64TestAlert ||
                         (Operation == Rc95Wow64Wait && Capture[1]) ||
                         (Operation == Rc95Wow64WaitMultiple && Capture[3]) ||
                         (Operation == Rc95Wow64DelayExecution && Capture[0])))
            Status = WowNativeAlertable(Run, Operation, Capture);
        else if ((Operation >= Rc95Wow64HeapAllocate && Operation <= Rc95Wow64QueryEnvironment) ||
            Operation == Rc95Wow64FsRedirection ||
            (Operation == Rc95Wow64QueryProcess && Capture[0] == MAXULONG))
        {
            if (!Run) Status = STATUS_INVALID_PARAMETER;
            else if (Operation >= Rc95Wow64HeapAllocate && Operation <= Rc95Wow64HeapSize)
            {
                RtlAcquireSRWLockExclusive(&Run->Root->SharedLock);
                _SEH2_TRY { Status = WowDispatchRun(Run, Operation, Capture); }
                _SEH2_FINALLY { RtlReleaseSRWLockExclusive(&Run->Root->SharedLock); }
                _SEH2_END;
            }
            else Status = WowDispatchRun(Run, Operation, Capture);
        }
        else Status = Run ? Rc95Wow64DispatchInternal(Operation, Capture, Count, !Run->FsDisabled) : STATUS_INVALID_PARAMETER;
        if (Run) ((PTEB32)UlongToPtr(Run->Environment.Teb))->LastStatusValue = (ULONG)Status;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        if (Run && Rc95Wow64Win32Operation(Operation) && Operation != Rc95Wow64SehDisposition)
        {
            PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
            Teb->LastErrorValue = RtlNtStatusToDosError(Status);
            Status = (Operation == Rc95Wow64TlsAlloc || Operation == Rc95Wow64FlsAlloc || Operation == Rc95Wow64WinHeapSize ||
                      Operation == Rc95Wow64GetStdHandle || Operation == Rc95Wow64WinWait ||
                      Operation == Rc95Wow64WaitEx || Operation == Rc95Wow64GetPixel ||
                      Operation == Rc95Wow64SetPixel || Operation == Rc95Wow64WinSuspendThread ||
                      Operation == Rc95Wow64WinResumeThread) ?
                      (NTSTATUS)MAXULONG : 0;
        }
    }
    _SEH2_END;
    return Status;
}

static ULONG
WowParameterHandle(HANDLE Handle)
{
    ULONG Value = PtrToUlong(Handle);
    return (ULONG_PTR)Handle == (ULONG_PTR)Rc95Wow64Handle(Value) ? Value : 0;
}

static BOOLEAN
WowPackNativeString(WOW_PARAM_PACKER *Packer, RC95_WOW64_NAME32 *Target,
                    const UNICODE_STRING *Source, const RTL_USER_PROCESS_PARAMETERS *Native,
                    BOOLEAN Offset, BOOLEAN Text)
{
    const VOID *Buffer = Source->Buffer;
    if (Offset && Buffer)
    {
        ULONG_PTR Relative = (ULONG_PTR)Buffer;
        if (Relative > Native->MaximumLength ||
            Source->MaximumLength > Native->MaximumLength - Relative)
            return FALSE;
        Buffer = (const BYTE *)Native + Relative;
    }
    return WowParamsString(Packer, Target, Buffer, Source->Length, Source->MaximumLength, Text);
}

/* Capture under the native PEB lock without aliasing native parameter
 * pointers. The environment remains absolute in RC95's denormalized block. */
static NTSTATUS
WowInitializeParameters(WOW_RUN *Run, const UNICODE_STRING *ImageName, const UNICODE_STRING *CommandLine, BOOLEAN IsImage)
{
    RC95_WOW64_PARAMS32 *Guest = UlongToPtr(Run->Environment.Parameters);
    WOW_PARAM_PACKER Packer;
    PRTL_USER_PROCESS_PARAMETERS Native;
    ULONG i, EnvironmentBytes;
    BOOLEAN Offset;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    UNICODE_STRING Empty = {0};

    if (!WowParamsInit(&Packer, Guest, Run->Environment.Parameters, WOW_PARAMS_SIZE))
        return STATUS_INVALID_PARAMETER;
    RtlAcquirePebLock();
    _SEH2_TRY
    {
        Native = Run->Teb->ProcessEnvironmentBlock->ProcessParameters;
        if (Native && Native->Length >= sizeof(*Native) && Native->MaximumLength >= Native->Length)
        {
            Offset = !(Native->Flags & RTL_USER_PROCESS_PARAMETERS_NORMALIZED);
            Guest->DebugFlags = Native->DebugFlags;
            Guest->ConsoleHandle = WowParameterHandle(Native->ConsoleHandle);
            Guest->ConsoleFlags = Native->ConsoleFlags;
            Guest->StandardInput = WowParameterHandle(Native->StandardInput);
            Guest->StandardOutput = WowParameterHandle(Native->StandardOutput);
            Guest->StandardError = WowParameterHandle(Native->StandardError);
            Guest->CurrentDirectory.Handle = WowParameterHandle(Native->CurrentDirectory.Handle);
            Guest->StartingX = Native->StartingX; Guest->StartingY = Native->StartingY;
            Guest->CountX = Native->CountX; Guest->CountY = Native->CountY;
            Guest->CountCharsX = Native->CountCharsX; Guest->CountCharsY = Native->CountCharsY;
            Guest->FillAttribute = Native->FillAttribute;
            Guest->WindowFlags = Native->WindowFlags; Guest->ShowWindowFlags = Native->ShowWindowFlags;
#define PACK(Field, Text) WowPackNativeString(&Packer, &Guest->Field, &Native->Field, Native, Offset, Text)
            if (PACK(CurrentDirectory.DosPath, TRUE) && PACK(DllPath, TRUE) &&
                PACK(WindowTitle, TRUE) && PACK(DesktopInfo, TRUE) &&
                PACK(ShellInfo, TRUE) && PACK(RuntimeData, FALSE) &&
                (IsImage ?
                  (WowPackNativeString(&Packer, &Guest->ImagePathName, ImageName ? ImageName : &Empty, Native, FALSE, TRUE) &&
                   WowPackNativeString(&Packer, &Guest->CommandLine, CommandLine ? CommandLine : (ImageName ? ImageName : &Empty), Native, FALSE, TRUE)) :
                  (PACK(ImagePathName, TRUE) && PACK(CommandLine, TRUE))))
            {
                Status = STATUS_SUCCESS;
                for (i = 0; i < RTL_NUMBER_OF(Guest->CurrentDirectories); ++i)
                {
                    Guest->CurrentDirectories[i].Flags = Native->CurrentDirectories[i].Flags;
                    Guest->CurrentDirectories[i].Length = Native->CurrentDirectories[i].Length;
                    Guest->CurrentDirectories[i].TimeStamp = Native->CurrentDirectories[i].TimeStamp;
                    if (!WowPackNativeString(&Packer, &Guest->CurrentDirectories[i].DosPath,
                        &Native->CurrentDirectories[i].DosPath, Native, FALSE, TRUE))
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        break;
                    }
                }
                if (NT_SUCCESS(Status))
                {
                    Guest->Length = Guest->MaximumLength = Packer.Used;
                    EnvironmentBytes = WOW_PARAMS_SIZE - Packer.Used;
                    if (Native->EnvironmentSize && Native->EnvironmentSize < EnvironmentBytes)
                        EnvironmentBytes = (ULONG)Native->EnvironmentSize;
#if (NTDDI_VERSION >= NTDDI_WIN7)
                    Guest->EnvironmentVersion = Rc95Wow64BoundedSize(Native->EnvironmentVersion);
#endif
                    if (!WowParamsEnvironment(&Packer, Guest, (const uint16_t *)Native->Environment,
                                              EnvironmentBytes & ~1u))
                        Status = STATUS_INVALID_PARAMETER;
                }
            }
#undef PACK
        }
        else if (!Native)
        {
            /* Native test processes can have no parameter block. */
            Status = STATUS_SUCCESS;
        }
        if (NT_SUCCESS(Status))
        {
            if (!Guest->Length) Guest->MaximumLength = Guest->Length = Packer.Used;
            Guest->Flags = RC95_WOW64_PARAMS_NORMALIZED;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    RtlReleasePebLock();
    return Status;
}

/* A terminated thread may not run its normal cleanup. Retain a thread-object
 * handle so a later entry can reclaim its arena without dereferencing a
 * stale native stack or confusing a recycled TEB with an active thread. */
/* The root arena owns shared PEB/heap/TLS data. Never free it while a
 * linked descendant may still hold an I/O buffer or root pointer. */
static BOOLEAN
WowHasLinkedChildren(WOW_RUN *Root)
{
    WOW_RUN *Other;
    for (Other = WowRuns; Other; Other = Other->Next)
        if (Other != Root && Other->Root == Root) return TRUE;
    return FALSE;
}

static VOID
WowReapRuns(VOID)
{
    WOW_RUN **Link = &WowRuns, *Run;
    LARGE_INTEGER Timeout;
    Timeout.QuadPart = 0;
    while ((Run = *Link) != NULL)
    {
        if (NtWaitForSingleObject(Run->Thread, FALSE, &Timeout) == STATUS_SUCCESS)
        {
            PVOID Base = Run->Arena;
            SIZE_T Size = 0;
            WowAsyncReap(Run);
            if (WowAsyncPending(Run))
            {
                Run->Teb = NULL;
                Link = &Run->Next;
                continue;
            }
            if (Run->Root == Run)
            {
                ULONG i;
                /* Handles also cover workers that have not yet linked
                 * their run. A dead owner cannot add more workers. */
                for (i = 0; i < Run->WorkerCount; ++i)
                    if (Run->Workers[i] &&
                        NtWaitForSingleObject(Run->Workers[i], FALSE, &Timeout) == STATUS_SUCCESS)
                    {
                        NtClose(Run->Workers[i]);
                        Run->Workers[i] = NULL;
                    }
                for (i = 0; i < Run->WorkerCount && !Run->Workers[i]; ++i) { }
                if (i != Run->WorkerCount || WowHasLinkedChildren(Run))
                {
                    Run->Teb = NULL;
                    Link = &Run->Next;
                    continue;
                }
            }
            *Link = Run->Next;
            NtClose(Run->Thread);
            if (Run->ApcEvent) NtClose(Run->ApcEvent);
            NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
        }
        else Link = &Run->Next;
    }
}

static BOOLEAN
WowInterceptX86Service(WOW_RUN *Run, PEXCEPTION_RECORD Record, PCONTEXT Context)
{
    ULONG Operation, Count, Slots, Return = 0, Stack = 0;
    const UCHAR *Code;
    BOOLEAN Fast = FALSE;
    if (Record->ExceptionCode != STATUS_ACCESS_VIOLATION &&
        Record->ExceptionCode != STATUS_PRIVILEGED_INSTRUCTION &&
        Record->ExceptionCode != STATUS_ILLEGAL_INSTRUCTION)
        return FALSE;
    if (Context->Rip > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange((ULONG)Context->Rip, 2)) return FALSE;
    Code = (const UCHAR *)(ULONG_PTR)Context->Rip;
    Slots = (ULONG)Context->Rdx;
    _SEH2_TRY
    {
        if (Code[0] == 0x0f && Code[1] == 0x34)
        {
            /* RC95 KiFastSystemCall sets EDX=ESP. Emulate its return stub:
             * the first word is the return PC, service args start at +8. */
            Stack = Slots;
            if (Stack != (ULONG)Context->Rsp ||
                !Rc95Wow64GuestRange(Stack, 8)) _SEH2_YIELD(return FALSE);
            Return = *(ULONG *)UlongToPtr(Stack);
            if (!Rc95Wow64GuestRange(Return, 1)) _SEH2_YIELD(return FALSE);
            Slots += 8;
            Fast = TRUE;
        }
        else if (Code[0] != 0xcd || Code[1] != 0x2e)
            _SEH2_YIELD(return FALSE);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return FALSE); }
    _SEH2_END;
    Operation = WowX86Service((ULONG)Context->Rax);
    Count = Rc95Wow64ArgumentCount(Operation);
    Context->Rax = Operation ?
        (ULONG)WowDispatchGuest(Operation, UlongToPtr(Slots), Count) :
        (ULONG)STATUS_INVALID_SYSTEM_SERVICE;
    if (Fast)
    {
        Context->Rip = Return;
        Context->Rsp = Stack + sizeof(ULONG);
    }
    else Context->Rip += 2;
    if ((ULONG)Context->Rax == STATUS_USER_APC && WowApcOperation(Operation))
    {
        ULONG Sp = (ULONG)Context->Rsp - sizeof(ULONG);
        /* Resume the same x86 caller after the guest-mode callback loop.
         * Never invoke a PE32 routine from a native APC/exception frame. */
        _SEH2_TRY
        {
            if (Context->Rsp > RC95_WOW64_USER_LIMIT ||
                !Rc95Wow64GuestRange(Sp, sizeof(ULONG)))
                RtlRaiseStatus(STATUS_ACCESS_VIOLATION);
            *(PULONG)UlongToPtr(Sp) = (ULONG)Context->Rip;
            Context->Rsp = Sp;
            Context->Rip = PtrToUlong(Run->Arena) + WOW_GATE_APC32;
            if (Operation == Rc95Wow64TestAlert) Context->Rax = STATUS_SUCCESS;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Context->Rax = (ULONG)_SEH2_GetExceptionCode(); }
        _SEH2_END;
    }
    return TRUE;
}

/* Called by the native exception dispatcher before attempting native unwind.
 * Never interpret an x86 stack as an AMD64 unwind chain. */
BOOLEAN NTAPI
Rc95Wow64PrepareGuestException(PEXCEPTION_RECORD Record, PCONTEXT Context)
{
    WOW_RUN *Run;
    BOOLEAN Handled = FALSE;

    if (Context->SegCs != WOW_CS32) return FALSE;
    RtlAcquireSRWLockShared(&WowRunLock);
    for (Run = WowRuns; Run; Run = Run->Next)
        if (Run->Teb == NtCurrentTeb()) break;
    RtlReleaseSRWLockShared(&WowRunLock);
    if (Run && !Run->Result.Faulted &&
        WowInterceptX86Service(Run, Record, Context))
        return TRUE;
    RtlAcquireSRWLockExclusive(&WowRunLock);
    if (Run && !Run->Result.Faulted)
    {
        /* Capture while the current thread owns its run. Never call a guest
         * handler with the global list lock held. */
        RtlReleaseSRWLockExclusive(&WowRunLock);
        _SEH2_TRY
        {
            if (WowSehBegin(Run, Record, Context)) _SEH2_YIELD(return TRUE);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { }
        _SEH2_END;
        WowSehCapture(Run, Record, Context);
        WowSehAbort(Run, Context);
        return TRUE;
    }
    RtlReleaseSRWLockExclusive(&WowRunLock);
    return Handled;
}

/* Check actual image sections before creating an index or a callback
 * target. The PE directory was mapped with SEC_IMAGE and relocated. */
static BOOLEAN
WowTlsSection(PIMAGE_NT_HEADERS32 Pe, ULONG Rva, ULONG Length, ULONG Flags)
{
    PIMAGE_SECTION_HEADER Section = IMAGE_FIRST_SECTION(Pe);
    ULONG i;
    for (i = 0; i < Pe->FileHeader.NumberOfSections; ++i, ++Section)
    {
        ULONG Start = Section->VirtualAddress, Size = Section->Misc.VirtualSize;
        if ((Section->Characteristics & Flags) == Flags &&
            Rva >= Start && Rva - Start <= Size && Length <= Size - (Rva - Start))
            return TRUE;
    }
    return FALSE;
}

static NTSTATUS
WowInitializeTls(WOW_RUN *Run, ULONG ImageBase, PTEB32 Teb)
{
    WOW_RUN *Root = Run->Root;
    PIMAGE_NT_HEADERS32 Pe;
    IMAGE_DATA_DIRECTORY Directory;
    WOW_TLS_DIRECTORY32 Tls;
    ULONG i;
    C_ASSERT(sizeof(Tls) == sizeof(IMAGE_TLS_DIRECTORY32));
    C_ASSERT(WOW_TLS_EXPANSION * sizeof(ULONG) == PAGE_SIZE);
    Teb->TlsExpansionSlots = PtrToUlong(Run->Arena + WOW_TLS_EXPANSION_OFFSET);
    if (Root == Run && ImageBase)
    {
        Root->ImageBase = ImageBase;
        Pe = (PIMAGE_NT_HEADERS32)RtlImageNtHeader(UlongToPtr(ImageBase));
        if (!Pe) return STATUS_INVALID_IMAGE_FORMAT;
        if (Pe->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_TLS)
        {
            Directory = Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
            if (Directory.Size || Directory.VirtualAddress)
            {
                if (!Directory.VirtualAddress || Directory.Size < sizeof(Tls) ||
                    Directory.VirtualAddress > Pe->OptionalHeader.SizeOfImage ||
                    Directory.Size > Pe->OptionalHeader.SizeOfImage - Directory.VirtualAddress)
                    return STATUS_INVALID_IMAGE_FORMAT;
                RtlCopyMemory(&Tls, UlongToPtr(ImageBase + Directory.VirtualAddress), sizeof(Tls));
                if (!WowTlsCapture(UlongToPtr(ImageBase), ImageBase, Pe->OptionalHeader.SizeOfImage,
                                   &Tls, &Root->StaticTls) ||
                    !WowTlsSection(Pe, Root->StaticTls.IndexRva, sizeof(ULONG), IMAGE_SCN_MEM_WRITE))
                    return STATUS_INVALID_IMAGE_FORMAT;
                for (i = 0; i < Root->StaticTls.Count; ++i)
                    if (!WowTlsSection(Pe, Root->StaticTls.Callback[i] - ImageBase, 1, IMAGE_SCN_MEM_EXECUTE))
                        return STATUS_INVALID_IMAGE_FORMAT;
                if (Root->StaticTls.TemplateSize)
                    RtlCopyMemory(Root->Arena + WOW_TLS_TEMPLATE_OFFSET,
                                  UlongToPtr(ImageBase + Root->StaticTls.TemplateRva),
                                  Root->StaticTls.TemplateSize);
                *(PULONG)UlongToPtr(ImageBase + Root->StaticTls.IndexRva) = 0;
                Root->HasStaticTls = TRUE;
            }
        }
    }
    if (Root->HasStaticTls)
    {
        /* Static index zero in the independent loader TLS vector, not
         * the Win32 TlsAlloc index array. Anonymous arena pages zero-fill. */
        RtlCopyMemory(Run->Arena + WOW_TLS_DATA_OFFSET,
                      Root->Arena + WOW_TLS_TEMPLATE_OFFSET, Root->StaticTls.TemplateSize);
        *(PULONG)(Run->Arena + WOW_TLS_VECTOR_OFFSET) = PtrToUlong(Run->Arena + WOW_TLS_DATA_OFFSET);
        Teb->ThreadLocalStoragePointer = PtrToUlong(Run->Arena + WOW_TLS_VECTOR_OFFSET);
    }
    return STATUS_SUCCESS;
}

static VOID
WowCallTls(WOW_RUN *Run, ULONG Reason, ULONG (NTAPI *Enter)(VOID))
{
    WOW_RUN *Root = Run->Root;
    PULONG Stack = (PULONG)(Run->Arena + WOW_ARENA_SIZE - 20);
    PULONG Target = (PULONG)(Run->Arena + WOW_GATE_STATE_OFFSET + WOW_GATE_ENTRY_TARGET);
    ULONG i;
    for (i = 0; i < Root->StaticTls.Count && !Run->Result.Faulted; ++i)
    {
        Stack[0] = PtrToUlong(Run->Arena) + WOW_GATE_RETURN32;
        Stack[1] = Root->ImageBase;
        Stack[2] = Reason;
        Stack[3] = 0;
        *Target = Root->StaticTls.Callback[i];
        Enter();
    }
}

static NTSTATUS
WowRunImage(ULONG Entry, ULONG Parameter, ULONG ImageBase,
            const UNICODE_STRING *ImageName, const UNICODE_STRING *CommandLine,
            RC95_WOW64_RUN_RESULT *Result, WOW_RUN *Root)
{
    WOW_RUN *Run = NULL, *Other, **Link;
    PVOID Base = NULL, Protect;
    SIZE_T Size = WOW_ARENA_SIZE, ProtectSize;
    PULONG GuestStack;
    ULONG Old, TebAddress, Clear = 0;
    PPEB32 Peb32;
    PTEB32 Teb32;
    PTEB NativeTeb = NtCurrentTeb();
    NTSTATUS Status;
    ULONG (NTAPI *Enter)(VOID);
    CONTEXT SehNative;
    BOOLEAN RetainArena = FALSE;

    if (!Result || !Rc95Wow64GuestRange(Entry, 1) || !NativeTeb->ProcessEnvironmentBlock)
        return STATUS_INVALID_PARAMETER;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 33, &Size,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status)) return Status;
    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange(PtrToUlong(Base), Size))
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Free;
    }

    Run = (WOW_RUN *)((PBYTE)Base + WOW_GATE_STATE_OFFSET + 2048);
    RtlZeroMemory(Run, sizeof(*Run));
    Run->Arena = Base;
    Run->Teb = NativeTeb;
    Run->Root = Root ? Root : Run;
    Run->SehNative = &SehNative;
    RtlInitializeSRWLock(&Run->SharedLock);
    RtlInitializeSRWLock(&Run->ApcLock);

    /* Separate executable code from saved host state; leave a no-access
     * page below the guest stack. The guest is trusted, not sandboxed. */
    GuestStack = (PULONG)(Run->Arena + WOW_ARENA_SIZE - 20);
    GuestStack[0] = PtrToUlong(Base) + WOW_GATE_RETURN32;
    GuestStack[1] = Parameter;
    GuestStack[2] = PtrToUlong(Base) + WOW_GATE_SERVICE32;
    Peb32 = (PPEB32)(Run->Arena + WOW_PEB_OFFSET);
    Teb32 = (PTEB32)(Run->Arena + WOW_TEB_OFFSET);
    TebAddress = PtrToUlong(Teb32);
    GuestStack[3] = TebAddress;
    Run->Environment.Peb = PtrToUlong(Peb32);
    Run->Environment.Teb = TebAddress;
    Run->Environment.Parameters = PtrToUlong(Base) + WOW_PARAMS_OFFSET;
    Run->Environment.Heap = PtrToUlong(Base) + WOW_HEAP_OFFSET;
    Run->Environment.HeapCapacity = WOW_HEAP_SIZE;
    if (Root)
    {
        Run->Environment = Root->Environment;
        Run->Environment.Teb = TebAddress;
        Peb32 = UlongToPtr(Run->Environment.Peb);
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = WowInitializeParameters(Run, ImageName, CommandLine, ImageBase != 0);
        if (!NT_SUCCESS(Status)) goto Free;
        if (!WowHeapInit(UlongToPtr(Run->Environment.Heap), WOW_HEAP_SIZE))
        {
            Status = STATUS_NO_MEMORY;
            goto Free;
        }
    }
    _SEH2_TRY
    {
        if (!Root)
        {
        Rc95Wow64InitializePeb32(Peb32, NativeTeb->ProcessEnvironmentBlock, ImageBase);
        Peb32->ProcessParameters = Run->Environment.Parameters;
        Peb32->ProcessHeap = Run->Environment.Heap;
        Peb32->NumberOfHeaps = 1;
        *(PULONG)UlongToPtr(Peb32->ProcessHeaps) = Run->Environment.Heap;
        if (ImageBase)
        {
            PIMAGE_NT_HEADERS32 Pe = (PIMAGE_NT_HEADERS32)RtlImageNtHeader(UlongToPtr(ImageBase));
            if (!Pe || Pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
                Status = STATUS_INVALID_IMAGE_FORMAT;
            else
            {
                Peb32->ImageSubsystem = Pe->OptionalHeader.Subsystem;
                Peb32->ImageSubsystemMajorVersion = Pe->OptionalHeader.MajorSubsystemVersion;
                Peb32->ImageSubsystemMinorVersion = Pe->OptionalHeader.MinorSubsystemVersion;
            }
        }
        }
        Rc95Wow64InitializeTeb32(Teb32, NativeTeb, Peb32,
                                  PtrToUlong(Base) + WOW_ARENA_SIZE,
                                  PtrToUlong(Base) + WOW_STACK_OFFSET,
                                  PtrToUlong(Base) + WOW_GUARD_OFFSET);
        Teb32->WOW32Reserved = PtrToUlong(Base) + WOW_GATE_SERVICE32;
        if (NT_SUCCESS(Status)) Status = WowInitializeTls(Run, ImageBase, Teb32);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) goto Free;
    WowGateBuild(Base, PtrToUlong(Base), PtrToUlong(Base) + WOW_GATE_STATE_OFFSET,
                 PtrToUlong(GuestStack), PtrToUlong(Base) + WOW_GATE_ENTRY32, (ULONG_PTR)WowDispatchGuest, TRUE);
    WowGateEntry32(Run->Arena + WOW_GATE_ENTRY32, PtrToUlong(Base) + WOW_GATE_STATE_OFFSET + WOW_GATE_ENTRY_TARGET);
    WowApcHelper(Run->Arena + WOW_GATE_APC32, FIELD_OFFSET(TEB32, WOW32Reserved));
    WowSehHelper(Run->Arena + WOW_GATE_SEH32, FIELD_OFFSET(TEB32, WOW32Reserved));
    WowFlsFreeHelper(Run->Arena + WOW_GATE_FLS32, FIELD_OFFSET(TEB32, WOW32Reserved), TRUE);
    if (ImageBase && !Root)
    {
        Status = WowBindImports(ImageBase, Base);
        if (!NT_SUCCESS(Status)) goto Free;
    }
    Protect = Base; ProtectSize = WOW_GATE_CODE_SIZE;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &ProtectSize,
                                    PAGE_EXECUTE_READ, &Old);
    if (!NT_SUCCESS(Status)) goto Free;
    Protect = Run->Arena + WOW_GUARD_OFFSET; ProtectSize = PAGE_SIZE;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &ProtectSize,
                                    PAGE_NOACCESS, &Old);
    if (!NT_SUCCESS(Status)) goto Free;
    Status = NtFlushInstructionCache(NtCurrentProcess(), Base, WOW_GATE_CODE_SIZE);
    if (!NT_SUCCESS(Status)) goto Free;

    Status = NtCreateEvent(&Run->ApcEvent, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status)) goto Free;
    Status = NtDuplicateObject(NtCurrentProcess(), NtCurrentThread(),
                               NtCurrentProcess(), &Run->Thread, SYNCHRONIZE, 0, 0);
    if (!NT_SUCCESS(Status)) goto Free;
    RtlAcquireSRWLockExclusive(&WowRunLock);
    WowReapRuns();
    for (Other = WowRuns; Other; Other = Other->Next)
        if (Other->Teb == Run->Teb) break;
    if (!Other)
    {
        Run->Next = WowRuns;
        WowRuns = Run;
    }
    RtlReleaseSRWLockExclusive(&WowRunLock);
    if (Other)
    {
        NtClose(Run->Thread);
        Status = STATUS_DEVICE_BUSY;
        goto Free;
    }

    Status = NtSetInformationThread(NtCurrentThread(),
                                    (THREADINFOCLASS)RC95_WOW64_THREAD_TEB32_CLASS,
                                    &TebAddress, sizeof(TebAddress));
    if (NT_SUCCESS(Status))
    {
        Enter = (ULONG (NTAPI *)(VOID))Base;
        if (!Root) Run->Initializing = TRUE;
        WowCallTls(Run, Root ? DLL_THREAD_ATTACH : DLL_PROCESS_ATTACH, Enter);
        if (!Root)
        {
            RtlAcquireSRWLockExclusive(&Run->SharedLock);
            Run->Initializing = FALSE;
            RtlReleaseSRWLockExclusive(&Run->SharedLock);
        }
        if (!Run->Result.Faulted)
        {
            GuestStack[0] = PtrToUlong(Base) + WOW_GATE_RETURN32;
            GuestStack[1] = Parameter;
            GuestStack[2] = PtrToUlong(Base) + WOW_GATE_SERVICE32;
            GuestStack[3] = TebAddress;
            *(PULONG)(Run->Arena + WOW_GATE_STATE_OFFSET + WOW_GATE_ENTRY_TARGET) = Entry;
            Run->Result.Value = Enter();
        }
        if (Root)
        {
            if (!Run->Result.Faulted) WowCallTls(Run, DLL_THREAD_DETACH, Enter);
            WowFlsCleanup(Run, Enter);
        }
        WowAsyncDrain(Run);
        if (!Root)
        {
            ULONG i;
            RtlAcquireSRWLockExclusive(&Run->SharedLock);
            Run->Closing = TRUE;
            RtlReleaseSRWLockExclusive(&Run->SharedLock);
            /* The executable image and shared PEB/heap remain mapped until
             * all successfully started guest threads have left the gate. */
            for (i = 0; i < Run->WorkerCount; ++i)
            {
                NtWaitForSingleObject(Run->Workers[i], FALSE, NULL);
                NtClose(Run->Workers[i]);
            }
            RtlAcquireSRWLockExclusive(&WowRunLock);
            /* A force-terminated worker may have a request with no
             * completion worker yet. Reap completed requests only;
             * retain unresolved descendant arenas instead of freeing
             * them or waiting indefinitely under the membership lock. */
            WowReapRuns();
            Run->WorkerCount = 0;
            RtlReleaseSRWLockExclusive(&WowRunLock);
            if (!Run->Result.Faulted) WowCallTls(Run, DLL_PROCESS_DETACH, Enter);
            WowFlsCleanup(Run, Enter);
            WowAsyncDrain(Run);
        }
        Status = NtSetInformationThread(NtCurrentThread(),
                                        (THREADINFOCLASS)RC95_WOW64_THREAD_TEB32_CLASS,
                                        &Clear, sizeof(Clear));
        /* Never release memory still addressed by the current FS descriptor. */
        if (!NT_SUCCESS(Status)) return Status;
        Status = Run->Result.Faulted ? (NTSTATUS)Run->Result.Exception.Code : STATUS_SUCCESS;
    }

    RtlAcquireSRWLockExclusive(&WowRunLock);
    RetainArena = WowAsyncPending(Run) || (!Root && WowHasLinkedChildren(Run));
    if (RetainArena)
    {
        /* FS is cleared; no further calls may discover this run by TEB.
         * Keep its image/arena until all dependent requests are retired. */
        Run->Teb = NULL;
        Run->Closing = TRUE;
    }
    else
    {
        for (Link = &WowRuns; *Link != Run; Link = &(*Link)->Next) { }
        *Link = Run->Next;
    }
    RtlReleaseSRWLockExclusive(&WowRunLock);
    if (!RetainArena) NtClose(Run->Thread);

    /* Return a captured guest fault as data, with the guest NTSTATUS. */
    _SEH2_TRY
    {
        *Result = Run->Result;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (RetainArena) return STATUS_DEVICE_BUSY;

Free:
    if (Run && Run->ApcEvent) NtClose(Run->ApcEvent);
    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
    return Status;
}

typedef struct _WOW_WORK_START
{
    WOW_RUN *Root;
    ULONG Entry, Parameter;
} WOW_WORK_START;

static ULONG NTAPI
WowWorkerStart(PVOID Argument)
{
    WOW_WORK_START Start = *(WOW_WORK_START *)Argument;
    RC95_WOW64_RUN_RESULT Result;
    NTSTATUS Status;
    RtlFreeHeap(RtlGetProcessHeap(), 0, Argument);
    Status = WowRunImage(Start.Entry, Start.Parameter, 0, NULL, NULL, &Result, Start.Root);
    RtlExitUserThread(NT_SUCCESS(Status) ? (NTSTATUS)Result.Value : Status);
    return Status;
}

static ULONG
WowCreateWorker(WOW_RUN *Run, const ULONG *A)
{
    WOW_RUN *Root = Run->Root;
    WOW_WORK_START *Start;
    HANDLE Thread = NULL, Public = NULL;
    CLIENT_ID Id;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    ULONG Result = 0;
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    /* Default attributes, stack size and immediate startup only. */
    if (A[0] || A[1] || A[4] || !Rc95Wow64GuestRange(A[2], 1) ||
        (A[5] && !Rc95Wow64GuestRange(A[5], sizeof(ULONG))))
        goto Error;
    if (A[5])
    {
        _SEH2_TRY { *(volatile ULONG *)UlongToPtr(A[5]) = 0; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        { _SEH2_YIELD(goto Error); }
        _SEH2_END;
    }
    RtlAcquireSRWLockExclusive(&Root->SharedLock);
    if (Root->Closing || Root->Initializing || Root->WorkerCount >= WOW_WORKER_LIMIT)
    {
        Status = STATUS_QUOTA_EXCEEDED;
        goto Unlock;
    }
    Start = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Start));
    if (!Start) { Status = STATUS_NO_MEMORY; goto Unlock; }
    Start->Root = Root; Start->Entry = A[2]; Start->Parameter = A[3];
    Status = RtlCreateUserThread(NtCurrentProcess(), NULL, TRUE, 0, 0, 0,
                                 WowWorkerStart, Start, &Thread, &Id);
    if (NT_SUCCESS(Status))
    {
        Status = NtDuplicateObject(NtCurrentProcess(), Thread, NtCurrentProcess(),
                                   &Public, SYNCHRONIZE | THREAD_QUERY_INFORMATION | THREAD_SET_CONTEXT, 0, 0);
        if (NT_SUCCESS(Status) && ((ULONG_PTR)Public > MAXULONG ||
                                   (ULONG_PTR)Id.UniqueThread > MAXULONG))
            Status = STATUS_INTEGER_OVERFLOW;
        if (NT_SUCCESS(Status) && A[5])
        {
            _SEH2_TRY { *(ULONG *)UlongToPtr(A[5]) = PtrToUlong(Id.UniqueThread); }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
            _SEH2_END;
        }
        if (NT_SUCCESS(Status))
        {
            Root->Workers[Root->WorkerCount++] = Thread;
            Status = NtResumeThread(Thread, NULL);
            if (NT_SUCCESS(Status))
            {
                Result = PtrToUlong(Public);
                goto Unlock;
            }
            Root->Workers[--Root->WorkerCount] = NULL;
        }
        NtTerminateThread(Thread, Status);
        NtWaitForSingleObject(Thread, FALSE, NULL);
        NtClose(Thread);
        if (Public) NtClose(Public);
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Start);
Unlock:
    RtlReleaseSRWLockExclusive(&Root->SharedLock);
Error:
    if (!Result) Teb->LastErrorValue = RtlNtStatusToDosError(Status);
    return Result;
}

BOOLEAN
WowImageRetained(ULONG ImageBase)
{
    WOW_RUN *Run;
    BOOLEAN Retained = FALSE;
    if (!ImageBase) return FALSE;
    RtlAcquireSRWLockShared(&WowRunLock);
    for (Run = WowRuns; Run; Run = Run->Next)
        if (Run->Root == Run && Run->ImageBase == ImageBase)
        {
            Retained = TRUE;
            break;
        }
    RtlReleaseSRWLockShared(&WowRunLock);
    return Retained;
}

NTSTATUS NTAPI
Rc95Wow64RunGuestImage(ULONG Entry, ULONG Parameter, ULONG ImageBase,
                      const UNICODE_STRING *ImageName, const UNICODE_STRING *CommandLine,
                      RC95_WOW64_RUN_RESULT *Result)
{
    return WowRunImage(Entry, Parameter, ImageBase, ImageName, CommandLine, Result, NULL);
}


NTSTATUS NTAPI
Rc95Wow64RunGuest(ULONG Entry, ULONG Parameter, RC95_WOW64_RUN_RESULT *Result)
{
    return Rc95Wow64RunGuestImage(Entry, Parameter, 0, NULL, NULL, Result);
}
