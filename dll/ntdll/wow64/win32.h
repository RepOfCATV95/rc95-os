/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Controlled x86 Win32 import services and guest TLS
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_WIN32_H
#define RC95_WOW64_WIN32_H

static ULONG
WowWinError(PTEB32 Teb, ULONG Error, ULONG Result)
{
    Teb->LastErrorValue = Error;
    return Result;
}

static ULONG
WowWinStatus(PTEB32 Teb, NTSTATUS Status, ULONG Result)
{
    return WowWinError(Teb, RtlNtStatusToDosError(Status), Result);
}

static PVOID
WowNativeExport(PCWSTR Module, PCSTR Name)
{
    UNICODE_STRING Dll;
    ANSI_STRING Function;
    PVOID Base, Address = NULL;
    /* Only use native modules already loaded by the trusted host. Never
     * resolve an arbitrary guest-supplied name or search a guest directory. */
    RtlInitUnicodeString(&Dll, Module);
    RtlInitAnsiString(&Function, Name);
    if (NT_SUCCESS(LdrGetDllHandle(NULL, NULL, &Dll, &Base)))
        LdrGetProcedureAddress(Base, &Function, 0, &Address);
    return Address;
}

static NTSTATUS
WowCaptureGuiText(ULONG Address, PWCHAR Buffer, ULONG Capacity)
{
    ULONG i;
    if (!Address) { Buffer[0] = 0; return STATUS_SUCCESS; }
    for (i = 0; i < Capacity; ++i)
    {
        if (!Rc95Wow64GuestRange(Address, (i + 1) * sizeof(WCHAR)))
            return STATUS_ACCESS_VIOLATION;
        Buffer[i] = ((PWCHAR)UlongToPtr(Address))[i];
        if (!Buffer[i]) return STATUS_SUCCESS;
    }
    return STATUS_NAME_TOO_LONG;
}

static ULONG
WowMessageBox(PTEB32 Teb, const ULONG *A)
{
    /* Snapshot both strings, with a strict limit and no guest callbacks. */
    typedef INT (WINAPI *MESSAGEBOX)(HANDLE, PCWSTR, PCWSTR, UINT);
    MESSAGEBOX Proc = (MESSAGEBOX)WowNativeExport(L"user32.dll", "MessageBoxW");
    PWCHAR Text, Caption;
    ULONG Result = 0;
    NTSTATUS Status;
    if (!Proc) return WowWinError(Teb, ERROR_CALL_NOT_IMPLEMENTED, 0);
    Text = RtlAllocateHeap(RtlGetProcessHeap(), 0, 8192 * sizeof(WCHAR));
    if (!Text) return WowWinError(Teb, ERROR_NOT_ENOUGH_MEMORY, 0);
    Caption = Text + 4096;
    _SEH2_TRY
    {
        Status = WowCaptureGuiText(A[1], Text, 4096);
        if (NT_SUCCESS(Status)) Status = WowCaptureGuiText(A[2], Caption, 4096);
        if (NT_SUCCESS(Status))
        {
            NtCurrentTeb()->LastErrorValue = Teb->LastErrorValue;
            Result = Proc(UlongToPtr(A[0]),
                          A[1] ? Text : NULL, A[2] ? Caption : NULL, A[3]);
            Teb->LastErrorValue = NtCurrentTeb()->LastErrorValue;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    RtlFreeHeap(RtlGetProcessHeap(), 0, Text);
    return NT_SUCCESS(Status) ? Result : WowWinStatus(Teb, Status, 0);
}

typedef struct _WOW_OVERLAPPED32
{
    RC95_WOW64_IOSB32 Io;
    ULONG Offset, OffsetHigh, Event;
} WOW_OVERLAPPED32;

static ULONG
WowWinFile(WOW_RUN *Run, PTEB32 Teb, ULONG Op, const ULONG *A)
{
    ULONG Slots[9] = {0}, Output, Overlap;
    WOW_OVERLAPPED32 Capture;
    RC95_WOW64_IOSB32 *Io;
    NTSTATUS Status;
    if (Op == Rc95Wow64GetOverlappedResult)
    {
        Output = A[2]; Overlap = A[1];
        if (!Rc95Wow64GuestRange(Overlap, sizeof(Capture)) ||
            !Rc95Wow64GuestRange(Output, sizeof(ULONG)) ||
            !Rc95Wow64Disjoint(Output, sizeof(ULONG), Overlap, sizeof(Capture)))
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Capture = *(WOW_OVERLAPPED32 *)UlongToPtr(Overlap);
        Io = UlongToPtr(Overlap);
        if (Capture.Io.Status == STATUS_PENDING)
        {
            if (!A[3]) return WowWinError(Teb, ERROR_IO_INCOMPLETE, FALSE);
            if (!(Capture.Event & ~1u))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            Status = NtWaitForSingleObject((HANDLE)(ULONG_PTR)Rc95Wow64Handle(Capture.Event & ~1u), FALSE, NULL);
            if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, FALSE);
            if (*(volatile ULONG *)&Io->Status == STATUS_PENDING)
                return WowWinError(Teb, ERROR_IO_INCOMPLETE, FALSE);
        }
        *(ULONG *)UlongToPtr(Output) = Io->Information;
        return NT_SUCCESS((NTSTATUS)Io->Status) ? TRUE : WowWinStatus(Teb, Io->Status, FALSE);
    }
    Output = A[3]; Overlap = A[4];
    if ((!Overlap && !Output) || (Output &&
        (!Rc95Wow64GuestRange(Output, sizeof(ULONG)) ||
         !Rc95Wow64Disjoint(Output, sizeof(ULONG), A[1], A[2]))))
        return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
    if (Overlap)
    {
        if (!Rc95Wow64GuestRange(Overlap, sizeof(Capture)) ||
            !Rc95Wow64Disjoint(Overlap, sizeof(Capture), A[1], A[2]) ||
            (Output && !Rc95Wow64Disjoint(Output, sizeof(ULONG), Overlap, sizeof(Capture))))
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Capture = *(WOW_OVERLAPPED32 *)UlongToPtr(Overlap);
        if (Capture.Event == 1)
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Slots[1] = Capture.Event & ~1u;
        /* Low event bit suppresses the native completion packet. */
        Slots[3] = (Capture.Event & 1) ? 0 : Overlap;
        Slots[4] = Overlap;
        Slots[7] = Overlap + FIELD_OFFSET(WOW_OVERLAPPED32, Offset);
        Io = UlongToPtr(Overlap);
    }
    else
    {
        Slots[4] = PtrToUlong(&Run->WinIo);
        Io = &Run->WinIo;
        Io->Status = STATUS_PENDING; Io->Information = 0;
    }
    if (Output) *(ULONG *)UlongToPtr(Output) = 0;
    Slots[0] = A[0]; Slots[5] = A[1]; Slots[6] = A[2];
    if (Overlap) Status = WowAsyncSubmit(Run, Slots, Op == Rc95Wow64WinWriteFile ? Rc95Wow64WriteFile : Rc95Wow64ReadFile);
    else Status = Rc95Wow64DispatchInternal(Op == Rc95Wow64WinWriteFile ?
                           Rc95Wow64WriteFile : Rc95Wow64ReadFile, Slots, 9, !Run->FsDisabled);
    if (Status == STATUS_PENDING) return WowWinError(Teb, ERROR_IO_PENDING, FALSE);
    if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, FALSE);
    if (Output) *(ULONG *)UlongToPtr(Output) = Io->Information;
    return TRUE;
}

/* Architecture-neutral DeviceIoControl buffers are marshalled through
 * the native control bridge. The OVERLAPPED layout remains five DWORDs;
 * no native OVERLAPPED or I/O status structure is exposed to the guest. */
static ULONG
WowWinControl(WOW_RUN *Run, PTEB32 Teb, const ULONG *A)
{
    ULONG Slots[10] = {0};
    ULONG Overlap = A[7], Returned = A[6];
    RC95_WOW64_IOSB32 *Io;
    WOW_OVERLAPPED32 Capture;
    NTSTATUS Status;
    if ((!Overlap && !Returned) ||
        (Returned && (!Rc95Wow64GuestRange(Returned, sizeof(ULONG)) ||
                      !Rc95Wow64Disjoint(Returned, sizeof(ULONG), A[2], A[3]) ||
                      !Rc95Wow64Disjoint(Returned, sizeof(ULONG), A[4], A[5]))))
        return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
    if (Overlap)
    {
        if (!Rc95Wow64GuestRange(Overlap, sizeof(Capture)) ||
            !Rc95Wow64Disjoint(Overlap, sizeof(Capture), A[2], A[3]) ||
            !Rc95Wow64Disjoint(Overlap, sizeof(Capture), A[4], A[5]) ||
            (Returned && !Rc95Wow64Disjoint(Returned, sizeof(ULONG), Overlap, sizeof(Capture))))
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Capture = *(WOW_OVERLAPPED32 *)UlongToPtr(Overlap);
        if (Capture.Event == 1) return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Slots[1] = Capture.Event & ~1u;
        Slots[3] = (Capture.Event & 1) ? 0 : Overlap;
        Slots[4] = Overlap;
        Io = UlongToPtr(Overlap);
    }
    else
    {
        Slots[4] = PtrToUlong(&Run->WinIo);
        Io = &Run->WinIo;
        Io->Status = STATUS_PENDING; Io->Information = 0;
    }
    Slots[0] = A[0]; Slots[5] = A[1]; Slots[6] = A[2]; Slots[7] = A[3];
    Slots[8] = A[4]; Slots[9] = A[5];
    if (Returned) *(volatile ULONG *)UlongToPtr(Returned) = 0;
    if (Overlap) Status = WowAsyncSubmit(Run, Slots, Rc95Wow64DeviceIoControl);
    else Status = Rc95Wow64DispatchInternal(Rc95Wow64DeviceIoControl, Slots, 10, !Run->FsDisabled);
    if (Status == STATUS_PENDING) return WowWinError(Teb, ERROR_IO_PENDING, FALSE);
    if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, FALSE);
    if (Returned) *(ULONG *)UlongToPtr(Returned) = Io->Information;
    return TRUE;
}

static ULONG
WowDispatchGui(PTEB32 Teb, ULONG Op, const ULONG *A)
{
    PVOID Proc;
    HANDLE Handle;
    ULONG Value;
    typedef INT (WINAPI *INT1)(INT);
    typedef HANDLE (WINAPI *HANDLE1)(HANDLE);
    typedef HANDLE (WINAPI *STOCK1)(INT);
    typedef INT (WINAPI *INT2)(HANDLE, HANDLE);
    typedef INT (WINAPI *CAP2)(HANDLE, INT);
    typedef BOOL (WINAPI *BOOL1)(HANDLE);
    typedef DWORD (WINAPI *PIXEL3)(HANDLE, INT, INT);
    typedef DWORD (WINAPI *PIXEL4)(HANDLE, INT, INT, DWORD);
    typedef HANDLE (WINAPI *HANDLE0)(VOID);
    typedef BOOL (WINAPI *RECT2)(HANDLE, LONG *);
    typedef BOOL (WINAPI *POINT1)(LONG *);
    LONG Coordinates[4];

    /* USER/GDI handles are scalar values; never truncate a native pointer. */
    NtCurrentTeb()->LastErrorValue = Teb->LastErrorValue;
    switch (Op)
    {
        case Rc95Wow64GetSystemMetrics:
            Proc = WowNativeExport(L"user32.dll", "GetSystemMetrics");
            if (!Proc) break;
            Value = ((INT1)Proc)((INT)A[0]); goto Return;
        case Rc95Wow64GetDC:
            Proc = WowNativeExport(L"user32.dll", "GetDC");
            if (!Proc) break;
            Handle = ((HANDLE1)Proc)(UlongToPtr(A[0]));
            goto HandleResult;
        case Rc95Wow64ReleaseDC:
            Proc = WowNativeExport(L"user32.dll", "ReleaseDC");
            if (!Proc) break;
            Value = ((INT2)Proc)(UlongToPtr(A[0]),
                                 UlongToPtr(A[1]));
            goto Return;
        case Rc95Wow64GetDeviceCaps:
            Proc = WowNativeExport(L"gdi32.dll", "GetDeviceCaps");
            if (!Proc) break;
            Value = ((CAP2)Proc)(UlongToPtr(A[0]), (INT)A[1]);
            goto Return;
        case Rc95Wow64GetStockObject:
            Proc = WowNativeExport(L"gdi32.dll", "GetStockObject");
            if (!Proc) break;
            Handle = ((STOCK1)Proc)((INT)A[0]); goto HandleResult;
        case Rc95Wow64DeleteObject:
            Proc = WowNativeExport(L"gdi32.dll", "DeleteObject");
            if (!Proc) break;
            Value = ((BOOL1)Proc)(UlongToPtr(A[0])); goto Return;
        case Rc95Wow64GetDesktopWindow:
            Proc = WowNativeExport(L"user32.dll", "GetDesktopWindow");
            if (!Proc) break;
            Handle = ((HANDLE0)Proc)(); goto HandleResult;
        case Rc95Wow64GetClientRect:
        case Rc95Wow64GetWindowRect:
            if (!Rc95Wow64GuestRange(A[1], sizeof(Coordinates)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            Proc = WowNativeExport(L"user32.dll", Op == Rc95Wow64GetClientRect ? "GetClientRect" : "GetWindowRect");
            if (!Proc) break;
            Value = ((RECT2)Proc)(UlongToPtr(A[0]), Coordinates);
            if (Value) RtlCopyMemory(UlongToPtr(A[1]), Coordinates, sizeof(Coordinates));
            goto Return;
        case Rc95Wow64GetCursorPos:
            if (!Rc95Wow64GuestRange(A[0], 2 * sizeof(LONG)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            Proc = WowNativeExport(L"user32.dll", "GetCursorPos");
            if (!Proc) break;
            Value = ((POINT1)Proc)(Coordinates);
            if (Value) RtlCopyMemory(UlongToPtr(A[0]), Coordinates, 2 * sizeof(LONG));
            goto Return;
        case Rc95Wow64SetPixel:
            Proc = WowNativeExport(L"gdi32.dll", "SetPixel");
            if (!Proc) break;
            Value = ((PIXEL4)Proc)(UlongToPtr(A[0]), (INT)A[1], (INT)A[2], A[3]);
            goto Return;
        case Rc95Wow64GetPixel:
            Proc = WowNativeExport(L"gdi32.dll", "GetPixel");
            if (!Proc) break;
            Value = ((PIXEL3)Proc)(UlongToPtr(A[0]),
                                   (INT)A[1], (INT)A[2]);
            goto Return;
    }
    return WowWinError(Teb, ERROR_CALL_NOT_IMPLEMENTED,
                       (Op == Rc95Wow64GetPixel || Op == Rc95Wow64SetPixel) ? MAXULONG : 0);
HandleResult:
    if ((ULONG_PTR)Handle > MAXULONG)
    {
        if (Op == Rc95Wow64GetDC)
        {
            Proc = WowNativeExport(L"user32.dll", "ReleaseDC");
            if (Proc) ((INT2)Proc)(UlongToPtr(A[0]), Handle);
        }
        return WowWinError(Teb, ERROR_ARITHMETIC_OVERFLOW, 0);
    }
    Value = PtrToUlong(Handle);
Return:
    Teb->LastErrorValue = NtCurrentTeb()->LastErrorValue;
    return Value;
}

static ULONG
WowDispatchWin32(WOW_RUN *Run, ULONG Op, const ULONG *A)
{
    PPEB32 Peb = UlongToPtr(Run->Environment.Peb);
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    RC95_WOW64_PARAMS32 *Params = UlongToPtr(Run->Environment.Parameters);
    PVOID Heap = UlongToPtr(Run->Environment.Heap);
    ULONG Index, Offset, Block, Failure;
    PULONG Slot;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    WOW_RUN *Other;

    switch (Op)
    {
        case Rc95Wow64WinVirtualAlloc:
        case Rc95Wow64WinVirtualFree:
        case Rc95Wow64WinVirtualProtect:
        {
            ULONG Slots[6];
            Run->WinRegion[0] = A[0];
            Run->WinRegion[1] = A[1];
            Slots[0] = MAXULONG;
            Slots[1] = PtrToUlong(&Run->WinRegion[0]);
            if (Op == Rc95Wow64WinVirtualAlloc)
            {
                Slots[2] = 0;
                Slots[3] = PtrToUlong(&Run->WinRegion[1]);
                Slots[4] = A[2]; Slots[5] = A[3];
                Status = Rc95Wow64DispatchInternal(Rc95Wow64AllocateMemory, Slots, 6, !Run->FsDisabled);
                return NT_SUCCESS(Status) ? Run->WinRegion[0] : WowWinStatus(Teb, Status, 0);
            }
            Slots[2] = PtrToUlong(&Run->WinRegion[1]);
            Slots[3] = A[2];
            if (Op == Rc95Wow64WinVirtualFree)
                Status = Rc95Wow64DispatchInternal(Rc95Wow64FreeMemory, Slots, 4, !Run->FsDisabled);
            else
            {
                Slots[4] = A[3];
                Status = Rc95Wow64DispatchInternal(Rc95Wow64ProtectMemory, Slots, 5, !Run->FsDisabled);
            }
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        }
        case Rc95Wow64WinVirtualQuery:
        {
            ULONG Slots[5] = {MAXULONG, A[0], A[1], A[2], 0};
            Status = Rc95Wow64DispatchInternal(Rc95Wow64QueryMemory, Slots, 5, !Run->FsDisabled);
            return NT_SUCCESS(Status) ? sizeof(RC95_WOW64_MEMORY32) : WowWinStatus(Teb, Status, 0);
        }
        case Rc95Wow64WinFlushInstructionCache:
            Status = Rc95Wow64DispatchInternal(Rc95Wow64FlushInstructionCache, A, 3, !Run->FsDisabled);
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        case Rc95Wow64WinSuspendThread:
        case Rc95Wow64WinResumeThread:
        {
            ULONG Slots[2] = {A[0], PtrToUlong(&Run->WinRegion[0])};
            Status = Rc95Wow64DispatchInternal(Op == Rc95Wow64WinSuspendThread ?
                         Rc95Wow64SuspendThread : Rc95Wow64ResumeThread, Slots, 2, !Run->FsDisabled);
            return NT_SUCCESS(Status) ? Run->WinRegion[0] : WowWinStatus(Teb, Status, MAXULONG);
        }
        case Rc95Wow64WinReadFile:
        case Rc95Wow64WinWriteFile:
        case Rc95Wow64GetOverlappedResult:
            return WowWinFile(Run, Teb, Op, A);
        case Rc95Wow64WinCancelIoEx:
        {
            ULONG Slots[3] = {A[0], A[1], PtrToUlong(&Run->WinIo)};
            Status = WowAsyncCancel(Run, Slots);
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        }
        case Rc95Wow64WinDeviceIoControl:
            return WowWinControl(Run, Teb, A);
        case Rc95Wow64WinDuplicateHandle:
        {
            ULONG Slots[7] = {A[0], A[1], A[2], A[3], A[4], A[5] ? OBJ_INHERIT : 0, A[6]};
            Status = Rc95Wow64DispatchInternal(Rc95Wow64DuplicateObject, Slots, 7, !Run->FsDisabled);
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        }
        case Rc95Wow64WinOpenProcess:
        case Rc95Wow64WinOpenThread:
        {
            HANDLE Handle = NULL;
            OBJECT_ATTRIBUTES Object;
            CLIENT_ID Client;
            if (!A[2]) return WowWinError(Teb, ERROR_INVALID_PARAMETER, 0);
            InitializeObjectAttributes(&Object, NULL, A[1] ? OBJ_INHERIT : 0, NULL, NULL);
            Client.UniqueProcess = Op == Rc95Wow64WinOpenProcess ? UlongToPtr(A[2]) : NULL;
            Client.UniqueThread = Op == Rc95Wow64WinOpenThread ? UlongToPtr(A[2]) : NULL;
            Status = Op == Rc95Wow64WinOpenProcess ?
                NtOpenProcess(&Handle, A[0], &Object, &Client) :
                NtOpenThread(&Handle, A[0], &Object, &Client);
            if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, 0);
            if ((HANDLE)(ULONG_PTR)Rc95Wow64Handle(PtrToUlong(Handle)) != Handle)
            {
                NtClose(Handle);
                return WowWinError(Teb, ERROR_ARITHMETIC_OVERFLOW, 0);
            }
            return PtrToUlong(Handle);
        }
        case Rc95Wow64WinGetExitCodeProcess:
        case Rc95Wow64WinGetExitCodeThread:
        {
            PROCESS_BASIC_INFORMATION Process;
            THREAD_BASIC_INFORMATION Thread;
            ULONG ExitCode = 0;
            HANDLE Handle = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]);
            if (!Rc95Wow64GuestRange(A[1], sizeof(ULONG)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            if (Op == Rc95Wow64WinGetExitCodeProcess)
            {
                Status = NtQueryInformationProcess(Handle, ProcessBasicInformation, &Process, sizeof(Process), NULL);
                if (NT_SUCCESS(Status)) ExitCode = Process.ExitStatus;
            }
            else
            {
                Status = NtQueryInformationThread(Handle, ThreadBasicInformation, &Thread, sizeof(Thread), NULL);
                if (NT_SUCCESS(Status)) ExitCode = Thread.ExitStatus;
            }
            if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, FALSE);
            *(PULONG)UlongToPtr(A[1]) = ExitCode;
            return TRUE;
        }
        case Rc95Wow64WinFlushFileBuffers:
        {
            ULONG Slots[2] = {A[0], PtrToUlong(&Run->WinIo)};
            Status = Rc95Wow64DispatchInternal(Rc95Wow64FlushBuffersFile, Slots, 2, !Run->FsDisabled);
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        }
        case Rc95Wow64WinGetFileSizeEx:
        {
            FILE_STANDARD_INFORMATION Info;
            IO_STATUS_BLOCK Io;
            if (!Rc95Wow64GuestRange(A[1], sizeof(LARGE_INTEGER)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            RtlZeroMemory(&Io, sizeof(Io));
            Status = NtQueryInformationFile((HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]),
                                             &Io, &Info, sizeof(Info), FileStandardInformation);
            if (Status != STATUS_SUCCESS) return WowWinStatus(Teb, Status, FALSE);
            if (Io.Information != sizeof(Info)) return WowWinStatus(Teb, STATUS_INFO_LENGTH_MISMATCH, FALSE);
            RtlCopyMemory(UlongToPtr(A[1]), &Info.EndOfFile, sizeof(Info.EndOfFile));
            return TRUE;
        }
        case Rc95Wow64MessageBoxW: return WowMessageBox(Teb, A);
        case Rc95Wow64GetLastError: return Teb->LastErrorValue;
        case Rc95Wow64SetLastError: Teb->LastErrorValue = A[0]; return 0;
        case Rc95Wow64IsWow64Process:
        {
            ULONG_PTR Peb32;
            if (!Rc95Wow64GuestRange(A[1], sizeof(ULONG)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            Status = NtQueryInformationProcess((HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]),
                        ProcessWow64Information, &Peb32, sizeof(Peb32), NULL);
            if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, FALSE);
            *(ULONG *)UlongToPtr(A[1]) = Peb32 != 0;
            return TRUE;
        }
        case Rc95Wow64GetCurrentProcess: return MAXULONG;
        case Rc95Wow64GetCurrentThread: return MAXULONG - 1;
        case Rc95Wow64GetCurrentProcessId: return Teb->ClientId.UniqueProcess;
        case Rc95Wow64GetCurrentThreadId: return Teb->ClientId.UniqueThread;
        case Rc95Wow64GetProcessHeap: return Run->Environment.Heap;
        case Rc95Wow64GetCommandLineW: return Params->CommandLine.Buffer;
        case Rc95Wow64GetModuleHandleW:
            if (!A[0]) return Peb->ImageBaseAddress;
            return WowWinError(Teb, ERROR_MOD_NOT_FOUND, 0);
        case Rc95Wow64GetStdHandle:
            switch (A[0])
            {
                case (ULONG)STD_INPUT_HANDLE: return Params->StandardInput;
                case (ULONG)STD_OUTPUT_HANDLE: return Params->StandardOutput;
                case (ULONG)STD_ERROR_HANDLE: return Params->StandardError;
                default: return WowWinError(Teb, ERROR_INVALID_PARAMETER, MAXULONG);
            }
        case Rc95Wow64WinCloseHandle:
            Status = NtClose((HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]));
            return NT_SUCCESS(Status) ? TRUE : WowWinStatus(Teb, Status, FALSE);
        case Rc95Wow64Sleep:
        case Rc95Wow64WinWait:
            Index = A[Op == Rc95Wow64Sleep ? 0 : 1];
            Timeout.QuadPart = -(LONGLONG)Index * 10000;
            if (Op == Rc95Wow64Sleep)
            {
                if (Index == INFINITE) Timeout.QuadPart = (-0x7fffffffffffffffLL);
                NtDelayExecution(FALSE, &Timeout);
                return 0;
            }
            Status = NtWaitForSingleObject((HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]),
                                            FALSE, Index == INFINITE ? NULL : &Timeout);
            return NT_SUCCESS(Status) ? (ULONG)Status : WowWinStatus(Teb, Status, WAIT_FAILED);
        case Rc95Wow64DisableFsRedirection:
            if (!Rc95Wow64GuestRange(A[0], sizeof(ULONG)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            *(ULONG *)UlongToPtr(A[0]) = Run->FsDisabled;
            Run->FsDisabled = TRUE;
            return TRUE;
        case Rc95Wow64RevertFsRedirection:
            if (A[0] > TRUE) return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
            Run->FsDisabled = (BOOLEAN)A[0];
            return TRUE;
        case Rc95Wow64TlsAlloc:
            Index = WowTlsAllocate(Peb->TlsBitmapBits, Peb->TlsExpansionBitmapBits);
            return Index == MAXULONG ? WowWinError(Teb, ERROR_NO_MORE_ITEMS, TLS_OUT_OF_INDEXES) : Index;
        case Rc95Wow64TlsFree:
        case Rc95Wow64TlsGetValue:
        case Rc95Wow64TlsSetValue:
            Index = A[0];
            if (!WowTlsAllocated(Peb->TlsBitmapBits, Peb->TlsExpansionBitmapBits, Index))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, 0);
            Slot = Index < WOW_TLS_INLINE ? &Teb->TlsSlots[Index] :
                (PULONG)(Run->Arena + WOW_TLS_EXPANSION_OFFSET) + Index - WOW_TLS_INLINE;
            if (Op == Rc95Wow64TlsGetValue)
            {
                Teb->LastErrorValue = ERROR_SUCCESS;
                return *Slot;
            }
            if (Op == Rc95Wow64TlsSetValue) { *Slot = A[1]; return TRUE; }
            RtlAcquireSRWLockShared(&WowRunLock);
            _SEH2_TRY
            {
                for (Other = WowRuns; Other; Other = Other->Next)
                    if (Other->Root == Run->Root)
                    {
                        PTEB32 OtherTeb = UlongToPtr(Other->Environment.Teb);
                        Slot = Index < WOW_TLS_INLINE ? &OtherTeb->TlsSlots[Index] :
                            (PULONG)(Other->Arena + WOW_TLS_EXPANSION_OFFSET) + Index - WOW_TLS_INLINE;
                        *Slot = 0;
                    }
                WowTlsRelease(Peb->TlsBitmapBits, Peb->TlsExpansionBitmapBits, Index);
            }
            _SEH2_FINALLY { RtlReleaseSRWLockShared(&WowRunLock); }
            _SEH2_END;
            return TRUE;
        case Rc95Wow64WinHeapAlloc:
        case Rc95Wow64WinHeapFree:
        case Rc95Wow64WinHeapReAlloc:
        case Rc95Wow64WinHeapSize:
            Failure = Op == Rc95Wow64WinHeapSize ? MAXULONG : 0;
            if (A[0] != Run->Environment.Heap || !WowHeapValidate(Heap, WOW_HEAP_SIZE))
                return WowWinError(Teb, ERROR_INVALID_HANDLE, Failure);
            if (A[1] & ~(RC95_WOW64_HEAP_ZERO_MEMORY |
                         (Op == Rc95Wow64WinHeapReAlloc ? RC95_WOW64_HEAP_IN_PLACE_ONLY : 0)))
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, Failure);
            if (Op == Rc95Wow64WinHeapAlloc)
            {
                Offset = WowHeapAlloc(Heap, WOW_HEAP_SIZE, A[2], A[1]);
                return Offset ? Run->Environment.Heap + Offset :
                                WowWinError(Teb, ERROR_NOT_ENOUGH_MEMORY, 0);
            }
            if (A[2] < Run->Environment.Heap)
                return WowWinError(Teb, ERROR_INVALID_PARAMETER, Failure);
            Offset = A[2] - Run->Environment.Heap;
            Block = WowHeapFind(Heap, WOW_HEAP_SIZE, Offset);
            if (!Block) return WowWinError(Teb, ERROR_INVALID_PARAMETER, Failure);
            if (Op == Rc95Wow64WinHeapSize) return WowHeapBlock(Heap, Block)->Requested;
            if (Op == Rc95Wow64WinHeapFree) return WowHeapFree(Heap, WOW_HEAP_SIZE, Offset);
            Offset = WowHeapRealloc(Heap, WOW_HEAP_SIZE, Offset, A[3], A[1]);
            return Offset ? Run->Environment.Heap + Offset :
                            WowWinError(Teb, ERROR_NOT_ENOUGH_MEMORY, 0);
        default:
            return WowDispatchGui(Teb, Op, A);
    }
}
#endif
