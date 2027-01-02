/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise production WOW64 thunk code with mock native services
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>
#include <ntdll.h>
#include <reactos/rc95wow64.h>

TEST_SHARED TestShared = {{'C',':','\\','R','C','9','5',0}};
static WCHAR LastPath[512];
static unsigned LastAccess;
static void RecordName(POBJECT_ATTRIBUTES Object, ULONG Access)
{
    assert(Object->ObjectName->Length < sizeof(LastPath));
    memset(LastPath, 0, sizeof(LastPath));
    memcpy(LastPath, Object->ObjectName->Buffer, Object->ObjectName->Length);
    LastAccess = Access;
}
NTSTATUS NtCancelIoFile(HANDLE File, PIO_STATUS_BLOCK Io)
{
    (void)File;
    Io->Status = STATUS_SUCCESS;
    Io->Information = 0;
    return STATUS_SUCCESS;
}
static uintptr_t ExpectedSelector;
NTSTATUS NtCancelIoFileEx(HANDLE File, PIO_STATUS_BLOCK Selector, PIO_STATUS_BLOCK Io)
{
    assert((uintptr_t)File == 0x400 && (uintptr_t)Selector == ExpectedSelector);
    Io->Status = STATUS_SUCCESS; Io->Information = 0;
    return STATUS_SUCCESS;
}
NTSTATUS NtDeviceIoControlFile(HANDLE File, HANDLE Event, PVOID Apc, PVOID Context,
    PIO_STATUS_BLOCK Io, ULONG Code, PVOID Input, ULONG InLen, PVOID Output, ULONG OutLen)
{
    assert((uintptr_t)File == 0x400 && !Event && !Apc && !Context);
    assert((Code & ~3u) == 0x222000 && (Code & 3u) != 3 && InLen == 4 && OutLen == 4);
    assert(*(ULONG *)Input == 0x12345678);
    if (Code & 3u) assert(*(ULONG *)Output == 0x87654321);
    *(ULONG *)Output = 0xabcdef12;
    Io->Status = STATUS_SUCCESS; Io->Information = 4;
    return STATUS_SUCCESS;
}
NTSTATUS NtFsControlFile(HANDLE File, HANDLE Event, PVOID Apc, PVOID Context,
    PIO_STATUS_BLOCK Io, ULONG Code, PVOID Input, ULONG InLen, PVOID Output, ULONG OutLen)
{
    return NtDeviceIoControlFile(File, Event, Apc, Context, Io, Code, Input, InLen, Output, OutLen);
}
NTSTATUS NtOpenFile(PHANDLE H, ULONG A, POBJECT_ATTRIBUTES O, PIO_STATUS_BLOCK I, ULONG S, ULONG M)
{
    (void)S; assert(M == FILE_SYNCHRONOUS_IO_NONALERT);
    RecordName(O,A); *H=(HANDLE)(uintptr_t)0x400; I->Status=0; I->Information=1; return 0;
}
NTSTATUS NtCreateFile(PHANDLE H, ULONG A, POBJECT_ATTRIBUTES O, PIO_STATUS_BLOCK I, PLARGE_INTEGER Z, ULONG F, ULONG S, ULONG D, ULONG M, PVOID E, ULONG L)
{ (void)Z; (void)F; (void)D; (void)E; (void)L; return NtOpenFile(H,A,O,I,S,M); }
NTSTATUS NtDuplicateObject(HANDLE P,HANDLE H,HANDLE T,PHANDLE O,ULONG A,ULONG B,ULONG F)
{ (void)P;(void)A;assert(T==NtCurrentProcess() && (B==0 || B==OBJ_INHERIT));
  assert(F==DUPLICATE_SAME_ACCESS || F==0);*O=H;return 0; }
static unsigned MetadataCalls;
static ULONG FileMode = FILE_SYNCHRONOUS_IO_NONALERT;
static BOOLEAN BadInformation;
NTSTATUS NtQueryInformationFile(HANDLE H,PIO_STATUS_BLOCK I,PVOID O,ULONG L,FILE_INFORMATION_CLASS C)
{
    (void)H;
    if (C == FileModeInformation)
    {
        assert(L == sizeof(FILE_MODE_INFORMATION));
        ((FILE_MODE_INFORMATION *)O)->Mode = FileMode;
    }
    else
    {
        assert(C == FileInternalInformation && L == 8);
        memset(O, 0x42, L); ++MetadataCalls;
    }
    I->Status = 0; I->Information = BadInformation ? (SIZE_T)L+1 : L;
    return 0;
}
NTSTATUS NtQueryVolumeInformationFile(HANDLE H,PIO_STATUS_BLOCK I,PVOID O,ULONG L,FS_INFORMATION_CLASS C)
{
    assert((uintptr_t)H == 0x400 && C == FileFsDeviceInformation && L == 8);
    memset(O, 0x43, L); I->Status = 0; I->Information = L; ++MetadataCalls; return 0;
}
NTSTATUS NtQueryDirectoryFile(HANDLE H,HANDLE E,PVOID A,PVOID C,PIO_STATUS_BLOCK I,PVOID O,ULONG L,
                              FILE_INFORMATION_CLASS K,BOOLEAN Single,PUNICODE_STRING N,BOOLEAN Restart)
{
    assert((uintptr_t)H == 0x400 && !E && !A && !C && K == FileNamesInformation && L == 16);
    assert(Single && Restart && N && N->Length == 4 && N->Buffer[0] == 'X');
    memset(O, 0, L); ((ULONG *)O)[2] = 4; ((WCHAR *)O)[6] = 'X'; ((WCHAR *)O)[7] = 'Y';
    I->Status = 0; I->Information = L; ++MetadataCalls; return 0;
}
NTSTATUS NtFlushBuffersFile(HANDLE H,PIO_STATUS_BLOCK I)
{
    assert((uintptr_t)H == 0x400);
    I->Status = 0; I->Information = 0; ++MetadataCalls; return 0;
}
NTSTATUS NtQueryKey(HANDLE H,KEY_INFORMATION_CLASS C,PVOID D,ULONG L,PULONG R)
{
    assert((uintptr_t)H == 0x400 && C == KeyBasicInformation);
    *R = 4; ++MetadataCalls;
    if (L < 4) return STATUS_BUFFER_TOO_SMALL;
    memset(D, 0x44, 4); return 0;
}
NTSTATUS NtEnumerateKey(HANDLE H,ULONG Index,KEY_INFORMATION_CLASS C,PVOID D,ULONG L,PULONG R)
{
    assert(Index == 2); return NtQueryKey(H,C,D,L,R);
}
NTSTATUS NtEnumerateValueKey(HANDLE H,ULONG Index,KEY_VALUE_INFORMATION_CLASS C,PVOID D,ULONG L,PULONG R)
{
    assert(Index == 2 && C == KeyValueBasicInformation);
    return NtQueryKey(H,KeyBasicInformation,D,L,R);
}
static unsigned FileAssociations;
NTSTATUS NtSetInformationFile(HANDLE H, PIO_STATUS_BLOCK I, PVOID O, ULONG L, FILE_INFORMATION_CLASS C)
{
    FILE_COMPLETION_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400);
    if (C == FilePositionInformation)
    {
        assert(L == 8 && ((LARGE_INTEGER *)O)->QuadPart == 123);
        ++MetadataCalls; I->Status = 0; I->Information = 0; return 0;
    }
    assert(L == sizeof(*Info) && C == FileCompletionInformation);
    assert((uintptr_t)Info->Port == 0x500 && (uintptr_t)Info->Key == 0xf0000000u);
    ++FileAssociations;
    I->Status = STATUS_SUCCESS; I->Information = 0;
    return STATUS_SUCCESS;
}
NTSTATUS NtReadFile(HANDLE H,HANDLE E,PVOID A,PVOID C,PIO_STATUS_BLOCK I,PVOID B,ULONG N,PLARGE_INTEGER O,ULONG *K)
{ (void)H;(void)E;(void)A;(void)C;(void)O;(void)K;memset(B,0x5a,N);I->Status=0;I->Information=N;return 0; }
NTSTATUS NtWriteFile(HANDLE H,HANDLE E,PVOID A,PVOID C,PIO_STATUS_BLOCK I,PVOID B,ULONG N,PLARGE_INTEGER O,ULONG *K)
{ (void)H;(void)E;(void)A;(void)C;(void)B;(void)O;(void)K;I->Status=0;I->Information=N;return 0; }
NTSTATUS NtOpenKey(PHANDLE H,ULONG A,POBJECT_ATTRIBUTES O)
{ RecordName(O,A);*H=(HANDLE)(uintptr_t)0x400;return 0; }
NTSTATUS NtCreateKey(PHANDLE H,ULONG A,POBJECT_ATTRIBUTES O,ULONG T,PUNICODE_STRING C,ULONG F,ULONG *D)
{ (void)T;(void)C;(void)F;if(D)*D=1;return NtOpenKey(H,A,O); }
NTSTATUS NtDeleteKey(HANDLE H) { (void)H;return 0; }
NTSTATUS NtDeleteValueKey(HANDLE H,PUNICODE_STRING N) { (void)H;(void)N;return 0; }
NTSTATUS NtQueryValueKey(HANDLE H,PUNICODE_STRING N,KEY_VALUE_INFORMATION_CLASS C,PVOID D,ULONG L,ULONG *R)
{ (void)H;(void)N;(void)C;*R=4;if(L<4)return STATUS_BUFFER_TOO_SMALL;memset(D,0x71,4);return 0; }
NTSTATUS NtSetValueKey(HANDLE H,PUNICODE_STRING N,ULONG T,ULONG Y,PVOID D,ULONG L)
{ (void)H;(void)N;(void)T;(void)Y;assert(L==0||D);return 0; }
NTSTATUS NtDelayExecution(BOOLEAN A,PLARGE_INTEGER I) { (void)A;(void)I;return 0; }

static unsigned Calls, Closes;
static uintptr_t NextHandle = 0x400;
static uintptr_t GuestPeb = 0x12340000;
static uintptr_t ContextValue = 0x12345678;

typedef struct
{
    RC95_WOW64_MESSAGE32 Header;
    ULONG Data;
} MESSAGE;
typedef struct
{
    ALPC_MESSAGE_ATTRIBUTES Header;
    ALPC_CONTEXT_ATTR Context;
} NATIVE_ATTRIBUTES;

NTSTATUS NtClose(HANDLE Handle)
{
    assert(Handle != NULL);
    ++Closes;
    return STATUS_SUCCESS;
}
static LONG EventState, SemaphoreCount, SemaphoreMaximum;
static ULONG CompletionInfo;
static uintptr_t CompletionKey, CompletionContext;
static NTSTATUS CompletionStatus, RemoveStatus;
static NTSTATUS MockCreate(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    assert(Access == 1);
    if (Object) assert(Object->Length == sizeof(*Object));
    *H = (HANDLE)NextHandle;
    ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtCreateEvent(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O, EVENT_TYPE Type, BOOLEAN State)
{
    assert(Type == SynchronizationEvent);
    EventState = State;
    return MockCreate(H, Access, O);
}
NTSTATUS NtOpenEvent(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O)
{ assert(O && O->ObjectName); return MockCreate(H, Access, O); }
NTSTATUS NtSetEvent(HANDLE H, LONG *Previous)
{
    assert((uintptr_t)H == 0x400);
    if (Previous) *Previous = EventState;
    EventState = 1; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtResetEvent(HANDLE H, LONG *Previous)
{
    assert((uintptr_t)H == 0x400);
    if (Previous) *Previous = EventState;
    EventState = 0; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtClearEvent(HANDLE H) { return NtResetEvent(H, NULL); }
NTSTATUS NtQueryEvent(HANDLE H, EVENT_INFORMATION_CLASS C, PVOID O, ULONG L, PULONG R)
{
    EVENT_BASIC_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400 && C == EventBasicInformation && L == sizeof(*Info));
    Info->EventType = SynchronizationEvent; Info->EventState = EventState;
    *R = L; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtCreateSemaphore(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O, LONG Count, LONG Maximum)
{
    SemaphoreCount = Count; SemaphoreMaximum = Maximum;
    return MockCreate(H, Access, O);
}
NTSTATUS NtOpenSemaphore(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O)
{ assert(O && O->ObjectName); return MockCreate(H, Access, O); }
NTSTATUS NtReleaseSemaphore(HANDLE H, LONG Count, LONG *Previous)
{
    assert((uintptr_t)H == 0x400);
    if (Previous) *Previous = SemaphoreCount;
    SemaphoreCount += Count;
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtQuerySemaphore(HANDLE H, SEMAPHORE_INFORMATION_CLASS C, PVOID O, ULONG L, PULONG R)
{
    SEMAPHORE_BASIC_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400 && C == SemaphoreBasicInformation && L == sizeof(*Info));
    Info->CurrentCount = SemaphoreCount; Info->MaximumCount = SemaphoreMaximum;
    *R = L; ++Calls; return STATUS_SUCCESS;
}
static BOOLEAN MutexOwned, TimerArmed;
NTSTATUS NtCreateMutant(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O, BOOLEAN Owner)
{ MutexOwned = Owner; return MockCreate(H, Access, O); }
NTSTATUS NtOpenMutant(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O)
{ return MockCreate(H, Access, O); }
NTSTATUS NtReleaseMutant(HANDLE H, LONG *Previous)
{
    assert((uintptr_t)H == 0x400 && MutexOwned);
    if (Previous) *Previous = 0;
    MutexOwned = FALSE; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtQueryMutant(HANDLE H, MUTANT_INFORMATION_CLASS C, PVOID O, ULONG L, PULONG R)
{
    MUTANT_BASIC_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400 && C == MutantBasicInformation && L == sizeof(*Info));
    memset(O, 0xab, L);
    Info->CurrentCount = MutexOwned ? 0 : 1; Info->OwnedByCaller = MutexOwned;
    Info->AbandonedState = FALSE; *R = L; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtCreateTimer(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O, TIMER_TYPE Type)
{ assert(Type == SynchronizationTimer); TimerArmed = FALSE; return MockCreate(H, Access, O); }
NTSTATUS NtOpenTimer(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O)
{ return MockCreate(H, Access, O); }
NTSTATUS NtSetTimer(HANDLE H, PLARGE_INTEGER Due, PVOID Apc, PVOID Context,
                    BOOLEAN Wake, LONG Period, BOOLEAN *Previous)
{
    assert((uintptr_t)H == 0x400 && Due->QuadPart == -100000 && !Apc && !Context && !Wake && Period == 5);
    if (Previous) *Previous = TimerArmed;
    TimerArmed = TRUE; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtCancelTimer(HANDLE H, BOOLEAN *Previous)
{
    assert((uintptr_t)H == 0x400);
    if (Previous) *Previous = TimerArmed;
    TimerArmed = FALSE; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtQueryTimer(HANDLE H, TIMER_INFORMATION_CLASS C, PVOID O, ULONG L, PULONG R)
{
    TIMER_BASIC_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400 && C == TimerBasicInformation && L == sizeof(*Info));
    memset(O, 0xab, L); Info->TimeRemaining.QuadPart = 12345;
    Info->SignalState = TimerArmed; *R = L; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtSignalAndWaitForSingleObject(HANDLE Signal, HANDLE Wait, BOOLEAN Alert, PLARGE_INTEGER Timeout)
{
    assert((uintptr_t)Signal == 0x400 && (uintptr_t)Wait == 0x500 && !Alert && Timeout->QuadPart == -100000);
    ++Calls; return 0x102;
}
NTSTATUS NtQuerySystemTime(PLARGE_INTEGER Time)
{ Time->QuadPart = INT64_C(0x123456789abcdef); ++Calls; return STATUS_SUCCESS; }
NTSTATUS NtQueryPerformanceCounter(PLARGE_INTEGER Counter, PLARGE_INTEGER Frequency)
{ Counter->QuadPart = INT64_C(0x123456789); if (Frequency) Frequency->QuadPart = 10000000; ++Calls; return STATUS_SUCCESS; }
NTSTATUS NtQueryTimerResolution(PULONG Minimum, PULONG Maximum, PULONG Actual)
{ *Minimum = 156250; *Maximum = 5000; *Actual = 10000; ++Calls; return STATUS_SUCCESS; }
NTSTATUS NtSetTimerResolution(ULONG Requested, BOOLEAN Set, PULONG Actual)
{ assert(Requested == 10000); *Actual = 10000; ++Calls; return Set ? STATUS_SUCCESS : STATUS_TIMER_RESOLUTION_NOT_SET; }
NTSTATUS NtYieldExecution(void) { ++Calls; return 0x40000024; }
NTSTATUS NtWaitForMultipleObjects(ULONG Count, HANDLE *H, WAIT_TYPE Type, BOOLEAN Alertable, PLARGE_INTEGER T)
{
    assert(Count == 2 && (uintptr_t)H[0] == 0x400 && (uintptr_t)H[1] == UINTPTR_MAX - 1);
    assert(Type == WaitAny && !Alertable && T && T->QuadPart == 0);
    ++Calls; return 1;
}
NTSTATUS NtCreateIoCompletion(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O, ULONG Threads)
{ assert(Threads == 2); return MockCreate(H, Access, O); }
NTSTATUS NtOpenIoCompletion(PHANDLE H, ULONG Access, POBJECT_ATTRIBUTES O)
{ assert(O && O->ObjectName); return MockCreate(H, Access, O); }
NTSTATUS NtQueryIoCompletion(HANDLE H, IO_COMPLETION_INFORMATION_CLASS C, PVOID O, ULONG L, PULONG R)
{
    IO_COMPLETION_BASIC_INFORMATION *Info = O;
    assert((uintptr_t)H == 0x400 && C == IoCompletionBasicInformation && L == sizeof(*Info));
    Info->Depth = 1; *R = L; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtSetIoCompletion(HANDLE H, PVOID Key, PVOID Context, NTSTATUS Status, ULONG Info)
{
    assert((uintptr_t)H == 0x400);
    CompletionKey = (uintptr_t)Key; CompletionContext = (uintptr_t)Context;
    CompletionStatus = Status; CompletionInfo = Info;
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRemoveIoCompletion(HANDLE H, PVOID *Key, PVOID *Context, PIO_STATUS_BLOCK Io, PLARGE_INTEGER T)
{
    assert((uintptr_t)H == 0x400 && T && T->QuadPart == 0);
    ++Calls;
    if (RemoveStatus != STATUS_SUCCESS) return RemoveStatus;
    *Key = (PVOID)CompletionKey; *Context = (PVOID)CompletionContext;
    Io->Status = CompletionStatus; Io->Information = CompletionInfo;
    return STATUS_SUCCESS;
}

NTSTATUS NtQueryInformationProcess(HANDLE Handle, int Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    assert((uintptr_t)Handle == UINTPTR_MAX || (uintptr_t)Handle == 0x400);
    if (Class == ProcessWow64Information)
    {
        assert(Size == sizeof(ULONG_PTR)); *(ULONG_PTR *)Output = GuestPeb;
    }
    else if (Class == ProcessBasicInformation)
    {
        PROCESS_BASIC_INFORMATION *B = Output;
        assert(Size == sizeof(*B));
        *B = (PROCESS_BASIC_INFORMATION){0x103, (PVOID)UINT64_C(0x100000000), 7, 8, 42, 41};
    }
    else if (Class == ProcessTimes)
    {
        assert(Size == sizeof(KERNEL_USER_TIMES)); memset(Output, 0x11, Size);
    }
    else
    {
        assert((Class == ProcessHandleCount || Class == ProcessSessionInformation || Class == ProcessPriorityBoost || Class == ProcessDefaultHardErrorMode) && Size == 4);
        *(ULONG *)Output = 9;
    }
    if (Returned) *Returned = Size;
    ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtQueryInformationThread(HANDLE Handle, THREADINFOCLASS Class, PVOID Output, ULONG Size, PULONG Returned)
{
    assert((uintptr_t)Handle == 0x400 || Handle == NtCurrentThread());
    if ((ULONG)Class == RC95_WOW64_THREAD_BASIC32_CLASS)
    {
        RC95_WOW64_THREAD_BASIC32 *T = Output;
        assert(Size == sizeof(*T)); *T = (RC95_WOW64_THREAD_BASIC32){0x103, 0x40000, 42,
            Handle == NtCurrentThread() ? 99u : 88u, 7, 8, 8};
    }
    else if (Class == ThreadPriorityBoost) { assert(Size == 4); *(ULONG *)Output = 1; }
    else { assert(Class == ThreadTimes && Size == sizeof(KERNEL_USER_TIMES)); memset(Output, 0x22, Size); }
    if (Returned) *Returned = Size;
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtOpenProcess(PHANDLE Handle, ULONG Access, POBJECT_ATTRIBUTES Object, CLIENT_ID *Client)
{
    assert(Access == 1 && !Object->ObjectName && (uintptr_t)Client->UniqueProcess == 0xf0000000u &&
           !Client->UniqueThread); *Handle = (HANDLE)NextHandle; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtOpenThread(PHANDLE Handle, ULONG Access, POBJECT_ATTRIBUTES Object, CLIENT_ID *Client)
{
    assert(Access == 1 && !Object->ObjectName && (uintptr_t)Client->UniqueThread == 0xf0000000u);
    *Handle = (HANDLE)NextHandle; ++Calls; return STATUS_SUCCESS;
}
static ULONG SuspendCount;
static BOOLEAN ContextFail, BadSectionResult, FlushFail;
NTSTATUS NtSuspendThread(HANDLE Thread, PULONG Previous)
{
    assert((uintptr_t)Thread == 0x400);
    if (Previous) *Previous = SuspendCount;
    ++SuspendCount; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtResumeThread(HANDLE Thread, PULONG Previous)
{
    assert((uintptr_t)Thread == 0x400 && SuspendCount);
    if (Previous) *Previous = SuspendCount;
    --SuspendCount; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS RtlWow64GetThreadContext(HANDLE Thread, WOW64_CONTEXT *Context)
{
    assert((uintptr_t)Thread == 0x400 && SuspendCount && Context->ContextFlags == 0x10002);
    if (ContextFail) return STATUS_NOT_SUPPORTED;
    Context->Payload[100] = 0xabcdef01; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS RtlWow64SetThreadContext(HANDLE Thread, WOW64_CONTEXT *Context)
{
    assert((uintptr_t)Thread == 0x400 && SuspendCount && Context->ContextFlags == 0x10002);
    assert(Context->Payload[100] == 0xabcdef01); ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtSetInformationThread(HANDLE Thread, THREADINFOCLASS Class, PVOID Input, ULONG Length)
{
    assert((uintptr_t)Thread == 0x400);
    assert(Class == ThreadAffinityMask && Length == sizeof(ULONG_PTR) &&
           *(ULONG_PTR *)Input == UINT64_C(0x80000000));
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtSetInformationProcess(HANDLE Process, PROCESSINFOCLASS Class, PVOID Input, ULONG Length)
{
    assert((uintptr_t)Process == 0x400);
    assert(Class == ProcessPriorityBoost && Length == sizeof(ULONG) && *(ULONG *)Input == 1);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtFlushInstructionCache(HANDLE Process, PVOID Base, SIZE_T Size)
{
    assert(Process == NtCurrentProcess() && (!Base ? !Size : Size == 4096));
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtLockVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG Map)
{
    assert(Process == NtCurrentProcess() && (uintptr_t)*Base == 0x40001 && *Size == 4096 && Map == MAP_PROCESS);
    *Base = (PVOID)0x40000; *Size = 8192; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtUnlockVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG Map)
{
    assert(Process == NtCurrentProcess() && (uintptr_t)*Base == 0x40000 && *Size == 8192 && Map == MAP_PROCESS);
    ++Calls; return STATUS_UNSUCCESSFUL;
}
NTSTATUS NtFlushVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, PIO_STATUS_BLOCK Io)
{
    assert(Process == NtCurrentProcess() && (uintptr_t)*Base == 0x40000 && *Size == 8192);
    Io->Status = FlushFail ? STATUS_NOT_IMPLEMENTED : STATUS_SUCCESS;
    Io->Information = FlushFail ? 0 : 8192; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtQuerySection(HANDLE Handle, SECTION_INFORMATION_CLASS Class, PVOID Output, SIZE_T Size, PSIZE_T Returned)
{
    SECTION_BASIC_INFORMATION *Info = Output;
    assert((uintptr_t)Handle == 0x400 && Class == SectionBasicInformation && Size == sizeof(*Info));
    Info->BaseAddress = BadSectionResult ? (PVOID)UINT64_C(0x100000000) : (PVOID)0x40000;
    Info->Attributes = 0x08000000; Info->Size.QuadPart = INT64_C(0x100001000);
    *Returned = Size; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtReadVirtualMemory(HANDLE Handle, PVOID Base, PVOID Buffer, SIZE_T Length, PSIZE_T Count)
{
    assert((uintptr_t)Handle == UINTPTR_MAX);
    memcpy(Buffer, Base, Length); *Count = Length; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtWriteVirtualMemory(HANDLE Handle, PVOID Base, PVOID Buffer, SIZE_T Length, PSIZE_T Count)
{
    return NtReadVirtualMemory(Handle, Buffer, Base, Length, Count);
}
int RtlValidSid(PSID Value)
{
    SID *S = Value;
    return S->Revision == SID_REVISION && S->SubAuthorityCount <= SID_MAX_SUB_AUTHORITIES;
}
int RtlValidAcl(PACL A) { return A->Revision == 2 && A->AclSize >= 8 && A->AceCount == 0; }
NTSTATUS NtAlpcCreatePort(PHANDLE Handle, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port)
{
    assert(Object && Object->Length == sizeof(*Object));
    assert(Object->ObjectName->Length == 4 && Object->ObjectName->Buffer[0] == 'X');
    assert(Port && Port->MaxMessageLength == 44);
    if (Object->SecurityDescriptor)
    {
        const unsigned char *D = Object->SecurityDescriptor;
        assert(D[0] == 1 && *(const ULONG *)(D + 16) == 20 && D[20] == 2);
    }
    if (Object->SecurityQualityOfService)
    {
        SECURITY_QUALITY_OF_SERVICE *Qos = Object->SecurityQualityOfService;
        assert(Qos->Length == sizeof(*Qos) && Qos->ImpersonationLevel == 2 &&
               Qos->ContextTrackingMode == 1 && Qos->EffectiveOnly == 1);
    }
    *Handle = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
static void CheckMessage(PPORT_MESSAGE Message)
{
    assert(Message->u1.s1.TotalLength == 44 && Message->u1.s1.DataLength == 4);
    assert(*(ULONG *)(Message + 1) == 0xabcdef01);
}
static void Context(PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    NATIVE_ATTRIBUTES *A = (NATIVE_ATTRIBUTES *)Attributes;
    if (A && A->Header.AllocatedAttributes)
    {
        A->Header.ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
        A->Context.PortContext = (void *)ContextValue;
        A->Context.MessageContext = (void *)(uintptr_t)7;
        A->Context.MessageId = A->Context.Sequence = 7;
    }
}
static NTSTATUS Reply(PPORT_MESSAGE Message, PSIZE_T Length)
{
    if (!Message) return STATUS_SUCCESS;
    if (*Length < 44)
    {
        *Length = 44;
        return STATUS_BUFFER_TOO_SMALL;
    }
    memset(Message, 0, 44);
    Message->u1.s1.TotalLength = 44; Message->u1.s1.DataLength = 4;
    Message->u2.s2.Type = 2; Message->MessageId = 7;
    *(ULONG *)(Message + 1) = 0x10203040;
    *Length = 44;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcConnectPort(PHANDLE Handle, PUNICODE_STRING Name, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port, ULONG Flags, PSID RequiredSid, PPORT_MESSAGE Message, PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES Out, PALPC_MESSAGE_ATTRIBUTES In, PLARGE_INTEGER Timeout)
{
    NTSTATUS Status;
    (void)Object; (void)Port; (void)Flags; (void)Timeout;
    assert(Name->Length == 4 && Name->Buffer[0] == 'X');
    assert(RequiredSid && RtlValidSid(RequiredSid));
    CheckMessage(Message); ++Calls;
    Status = Reply(Message, Length);
    if (Status == STATUS_SUCCESS) *Handle = (HANDLE)NextHandle;
    Context(Out); Context(In);
    return Status;
}
NTSTATUS NtAlpcAcceptConnectPort(PHANDLE Handle, HANDLE Listener, ULONG Flags, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port, PVOID PortContext, PPORT_MESSAGE Request, PALPC_MESSAGE_ATTRIBUTES Attributes, BOOLEAN Accept)
{
    (void)Listener; (void)Flags; (void)Object; (void)Port; (void)PortContext; (void)Attributes;
    CheckMessage(Request); ++Calls;
    if (Accept) *Handle = (HANDLE)NextHandle;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcSendWaitReceivePort(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send, PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout)
{
    (void)Port; (void)Flags; (void)Timeout;
    if (Send) CheckMessage(Send);
    ++Calls;
    Context(SendAttributes);
    if (Receive && *Length >= 44) Context(ReceiveAttributes);
    return Reply(Receive, Length);
}
NTSTATUS NtRc95AlpcSendWithSecurity(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SA, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES RA, PLARGE_INTEGER Timeout, ULONG Id)
{
    assert(Id == 0xf0000011u);
    return NtAlpcSendWaitReceivePort(Port, Flags, Send, SA, Receive, Length, RA, Timeout);
}
NTSTATUS NtRc95AlpcSendWithGrant(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SA, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES RA, PLARGE_INTEGER Timeout, HANDLE Grant, ULONG Access, ULONG Policy)
{
    assert(Access == 1);
    if (Policy & RC95_ALPC_SEND_SECTION_GRANT)
        assert((uintptr_t)Grant == 0xf0000000u);
    else assert((uintptr_t)Grant == 0x500 && Policy == RC95_ALPC_SEND_NO_IMPERSONATION);
    return NtAlpcSendWaitReceivePort(Port, Flags, Send, SA, Receive, Length, RA, Timeout);
}
NTSTATUS NtAlpcDisconnectPort(HANDLE Port, ULONG Flags)
{
    assert((uintptr_t)Port == 0x400 && Flags == 0); ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcCancelMessage(HANDLE Port, ULONG Flags, PALPC_CONTEXT_ATTR ContextAttr)
{
    assert((uintptr_t)Port == 0x400 && Flags == 0 && ContextAttr->MessageId == 7); ++Calls;
    return STATUS_SUCCESS;
}

static uintptr_t Allocation = 0x20000;
static uintptr_t SectionId = 0x80000001u;
static unsigned Releases, SectionDeletes;

NTSTATUS NtAllocateVirtualMemory(HANDLE Process, PVOID *Base, ULONG_PTR ZeroBits, PSIZE_T Size, ULONG Type, ULONG Protect)
{
    assert((uintptr_t)Process == UINTPTR_MAX && ZeroBits == 33);
    assert(Type == (MEM_RESERVE | MEM_COMMIT) && Protect == 4);
    *Base = (PVOID)Allocation;
    *Size = (*Size + 4095) & ~(SIZE_T)4095;
    ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtFreeVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG Type)
{
    assert((uintptr_t)Process == UINTPTR_MAX && *Base == (PVOID)Allocation);
    assert(*Size == 0 && Type == MEM_RELEASE);
    ++Calls; ++Releases;
    return STATUS_SUCCESS;
}
NTSTATUS NtProtectVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG New, ULONG *Old)
{
    assert((uintptr_t)Process == UINTPTR_MAX && *Base == (PVOID)Allocation && *Size == 4096 && New == 2);
    *Old = 4; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtQueryVirtualMemory(HANDLE Process, PVOID Address, int Class, PVOID Output, SIZE_T Size, PSIZE_T Returned)
{
    MEMORY_BASIC_INFORMATION *Info = Output;
    assert((uintptr_t)Process == UINTPTR_MAX && Class == MemoryBasicInformation && Size == sizeof(*Info));
    Info->BaseAddress = Info->AllocationBase = Address;
    Info->RegionSize = UINT64_C(0x100000000);
    Info->Protect = Info->AllocationProtect = 4;
    Info->State = MEM_COMMIT; Info->Type = 0x20000;
    *Returned = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtWaitForSingleObject(HANDLE Handle, BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    assert((uintptr_t)Handle == 0x400 && !Alertable && Timeout && Timeout->QuadPart == -1);
    ++Calls; return 0x102;
}
NTSTATUS NtAlpcQueryInformation(HANDLE Handle, ALPC_PORT_INFORMATION_CLASS Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    assert((uintptr_t)Handle == 0x400);
    if (Class == AlpcBasicInformation)
    {
        ALPC_BASIC_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->PortContext = (PVOID)ContextValue;
        Info->SequenceNo = 9;
    }
    else if ((unsigned)Class == RC95_ALPC_REQUEST_INFORMATION_CLASS)
    {
        RC95_ALPC_REQUEST_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        Info->OutstandingRequests = 3; Info->RequestLimit = 64;
    }
    else if ((unsigned)Class == RC95_ALPC_COMPLETION_INFORMATION_CLASS)
    {
        RC95_ALPC_COMPLETION_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        *Info = (RC95_ALPC_COMPLETION_INFORMATION){1, 3, RC95_ALPC_COMPLETION_LIMIT, 0, {8, 7, 1, 44}};
    }
    else if ((unsigned)Class == RC95_ALPC_SECTION_INFORMATION_CLASS)
    {
        RC95_ALPC_SECTION_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        *Info = (RC95_ALPC_SECTION_INFORMATION){1, 4096, 16, 8192};
    }
    else if ((unsigned)Class == RC95_ALPC_REPLY_INFORMATION_CLASS)
    {
        RC95_ALPC_REPLY_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        Info->RetainedReplies = 1; Info->RetainedNativeBytes = 44; Info->NativeByteLimit = 4096;
    }
    else if ((unsigned)Class == RC95_ALPC_QUEUE_INFORMATION_CLASS)
    {
        RC95_ALPC_QUEUE_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        Info->QueuedMessages = 2; Info->QueuedNativeBytes = 96;
        Info->MessageLimit = 64; Info->NativeByteLimit = 4096;
    }
    else if ((unsigned)Class == RC95_ALPC_RESOURCE_INFORMATION_CLASS)
    {
        RC95_ALPC_RESOURCE_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->Reservations = 1;
        Info->RetiredReservations = 2;
        Info->ReservedNativeBytes = 192;
    }
    else
    {
        ALPC_PORT_ATTRIBUTES *Info = Output;
        assert(Class == AlpcPortInformation && Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->MaxMessageLength = 44;
        Info->MaxSectionSize = 4096;
        Info->MaxTotalSectionSize = 8192;
    }
    *Returned = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcSetInformation(HANDLE Handle, ALPC_PORT_INFORMATION_CLASS Class, PVOID Input, ULONG Size)
{
    assert((uintptr_t)Handle == 0x400);
    if (Class == AlpcPortInformation)
    {
        ALPC_PORT_ATTRIBUTES *Port = Input;
        assert(Size == sizeof(*Port) && Port->MaxMessageLength == 44);
    }
    else if ((unsigned)Class == RC95_ALPC_REQUEST_INFORMATION_CLASS)
    {
        RC95_ALPC_REQUEST_INFORMATION *Info = Input;
        assert(Size == sizeof(*Info) && !Info->OutstandingRequests && Info->RequestLimit == 5);
    }
    else if ((unsigned)Class == RC95_ALPC_SECTION_INFORMATION_CLASS)
    {
        RC95_ALPC_SECTION_INFORMATION *Info = Input;
        assert(Size == sizeof(*Info) && !Info->RegisteredSections && !Info->RegisteredBytes &&
               Info->SectionLimit == 2 && Info->ByteLimit == 8192);
    }
    else if ((unsigned)Class == RC95_ALPC_REPLY_INFORMATION_CLASS)
    {
        RC95_ALPC_REPLY_INFORMATION *Info = Input;
        assert(Size == sizeof(*Info) && !Info->RetainedReplies &&
               !Info->RetainedNativeBytes && Info->NativeByteLimit == 256);
    }
    else if ((unsigned)Class == RC95_ALPC_QUEUE_INFORMATION_CLASS)
    {
        RC95_ALPC_QUEUE_INFORMATION *Info = Input;
        assert(Size == sizeof(*Info) && !Info->QueuedMessages && !Info->QueuedNativeBytes);
        assert(Info->MessageLimit == 2 && Info->NativeByteLimit == 256);
    }
    else
    {
        ALPC_PORT_ASSOCIATE_COMPLETION_PORT *Port = Input;
        assert(Class == AlpcAssociateCompletionPortInformation && Size == sizeof(*Port));
        assert((uintptr_t)Port->CompletionPort == 0x500 && (uintptr_t)Port->CompletionKey == 0xf0000000);
    }
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcOpenPortSection(HANDLE Port, ALPC_HANDLE Id, ULONG Access, PHANDLE Out)
{
    assert((uintptr_t)Port == 0x400 && (uintptr_t)Id == 0xf0000000u && Access == 1);
    *Out = (HANDLE)NextHandle; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcOfferHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context, HANDLE Handle, ULONG Access)
{
    assert((uintptr_t)Port == 0x400 && Context->MessageId == 7 &&
           (uintptr_t)Handle == 0x500 && Access == 1);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcRedeemHandle(HANDLE Port, PPORT_MESSAGE Message, ULONG Access, PHANDLE Out)
{
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7 && Access == 1);
    *Out = (HANDLE)NextHandle; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcRevokeHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context)
{
    assert((uintptr_t)Port == 0x400 && Context->MessageId == 7);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcOfferSection(HANDLE Port, PALPC_CONTEXT_ATTR Context, ALPC_HANDLE Id, ULONG Access)
{
    assert((uintptr_t)Port == 0x400 && Context->MessageId == 7 &&
           (uintptr_t)Id == 0xf0000000u && Access == 1);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcRevokeSecurity(HANDLE Port, PALPC_CONTEXT_ATTR Context)
{
    assert((uintptr_t)Port == 0x400 && Context->MessageId == 7);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcAckCompletion(HANDLE Port, ULONG Sequence)
{
    assert((uintptr_t)Port == 0x400 && Sequence == 8);
    ++Calls; return STATUS_SUCCESS;
}
static BOOLEAN BadCompletionCount;
NTSTATUS NtRc95AlpcQueryCompletions(HANDLE Port, PVOID Records, ULONG Capacity, PULONG Returned)
{
    RC95_ALPC_COMPLETION_RECORD *R = Records;
    assert((uintptr_t)Port == 0x400 && Capacity == 2);
    R[0] = (RC95_ALPC_COMPLETION_RECORD){8, 7, 1, 44};
    R[1] = (RC95_ALPC_COMPLETION_RECORD){9, 8, 2, 44};
    *Returned = BadCompletionCount ? 3 : 2; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcAckCompletions(HANDLE Port, ULONG Sequence, ULONG Count)
{
    assert((uintptr_t)Port == 0x400 && Sequence == 8 && Count == 2); ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcCreateCompletionSnapshot(HANDLE Port, PHANDLE Output)
{
    assert((uintptr_t)Port == 0x400); *Output = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcOpenCompletionList(HANDLE Port, PHANDLE Output)
{
    return NtRc95AlpcCreateCompletionSnapshot(Port, Output);
}

NTSTATUS NtRc95AlpcQueryPortSection(HANDLE Port, ALPC_HANDLE Id, PVOID Output)
{
    RC95_ALPC_PORT_SECTION_INFO *Info = Output;
    assert((uintptr_t)Port == 0x400 && (uintptr_t)Id == 0xf0000000u);
    *Info = (RC95_ALPC_PORT_SECTION_INFO){4096, 5, RC95_ALPC_SECTION_READ_ONLY, 0};
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcRevokeRequestCapabilities(HANDLE Port, PALPC_CONTEXT_ATTR Context, ULONG Flags)
{
    assert((uintptr_t)Port == 0x400 && Context->MessageId == 7 && Flags == RC95_ALPC_REVOKE_MASK);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcCloseCompletionList(HANDLE Port)
{
    assert((uintptr_t)Port == 0x400); ++Calls; return STATUS_SUCCESS;
}

static BOOLEAN SecurityRevoked;
NTSTATUS NtRc95AlpcCreateSecurityContext(HANDLE Port, PULONG Output)
{
    assert((uintptr_t)Port == 0x400);
    SecurityRevoked = FALSE; *Output = 0xf0000011u; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcQuerySecurityContext(HANDLE Port, ULONG Id, PVOID Output)
{
    RC95_ALPC_SECURITY_CONTEXT_INFO *Info = Output;
    assert((uintptr_t)Port == 0x400 && Id == 0xf0000011u);
    *Info = (RC95_ALPC_SECURITY_CONTEXT_INFO){Id, SecurityRevoked ? RC95_ALPC_SECURITY_REVOKED :
        RC95_ALPC_SECURITY_ACTIVE, SecurityRevoked ? 0 : 1, 0};
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcRevokeSecurityContext(HANDLE Port, ULONG Id)
{
    assert((uintptr_t)Port == 0x400 && Id == 0xf0000011u);
    SecurityRevoked = TRUE; ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcDeleteSecurityContext(HANDLE Port, ULONG Id)
{
    assert((uintptr_t)Port == 0x400 && Id == 0xf0000011u);
    ++Calls; return STATUS_SUCCESS;
}
static BOOLEAN BadAcceptedSection;
NTSTATUS NtRc95AlpcAcceptSectionGrant(HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, PVOID Output)
{
    RC95_ALPC_ACCEPTED_SECTION_INFO *Info = Output;
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7 && Flags == RC95_ALPC_SECTION_READ_ONLY);
    *Info = (RC95_ALPC_ACCEPTED_SECTION_INFO){(ULONG)SectionId, 4096,
        SECTION_QUERY | SECTION_MAP_READ | (BadAcceptedSection ? SECTION_MAP_WRITE : 0), Flags};
    ++Calls; return STATUS_SUCCESS;
}
static unsigned ViewDeletes;
static BOOLEAN BadView;
NTSTATUS NtRc95AlpcMapSectionView(HANDLE Port, ALPC_HANDLE Id, ULONG Protection, ULONG Size, PVOID Output)
{
    RC95_ALPC_VIEW_INFORMATION *Info = Output;
    assert((uintptr_t)Port == 0x400 && (uintptr_t)Id == 0xf0000000u);
    assert(Protection == 4 && Size == 4096);
    *Info = (RC95_ALPC_VIEW_INFORMATION){77, 0xf0000000u, BadView ? 0x7ffef000u : 0x60000u, 4096, 4, 0};
    if (BadView) Info->Size = 8192;
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcQuerySectionView(HANDLE Port, ULONG Id, PVOID Output)
{
    RC95_ALPC_VIEW_INFORMATION *Info = Output;
    assert((uintptr_t)Port == 0x400 && Id == 77);
    *Info = (RC95_ALPC_VIEW_INFORMATION){77, 0xf0000000u, 0x60000u, 4096, 4, 0};
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtRc95AlpcDeleteSectionView(HANDLE Port, ULONG Id)
{
    assert((uintptr_t)Port == 0x400 && Id == 77);
    ++ViewDeletes; ++Calls; return STATUS_SUCCESS;
}

NTSTATUS NtAlpcCreatePortSection(HANDLE Port, ULONG Flags, HANDLE Section, SIZE_T Size, PALPC_HANDLE Id, PSIZE_T Actual)
{
    assert((uintptr_t)Port == 0x400 && !Flags && !Section && Size == 4096);
    *Id = (ALPC_HANDLE)SectionId; *Actual = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcCreateResourceReserve(HANDLE Port, ULONG Flags, SIZE_T Size, PALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && Size == 64);
    *Id = (ALPC_HANDLE)SectionId; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcDeleteResourceReserve(HANDLE Port, ULONG Flags, ALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && (uintptr_t)Id == SectionId);
    ++SectionDeletes; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcDeletePortSection(HANDLE Port, ULONG Flags, ALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && (uintptr_t)Id == SectionId);
    ++SectionDeletes; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcOpenSenderProcess(PHANDLE Out, HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    assert((uintptr_t)Port == 0x400 && !Flags && Access == 1 && !Object);
    assert(Message->MessageId == 7 && Message->u1.s1.TotalLength == 44);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcOpenSenderThread(PHANDLE Out, HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    return NtAlpcOpenSenderProcess(Out, Port, Message, Flags, Access, Object);
}
NTSTATUS NtAlpcImpersonateClientOfPort(HANDLE Port, PPORT_MESSAGE Message, ULONG Flags)
{
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7 && !Flags);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtAlpcQueryInformationMessage(HANDLE Port, PPORT_MESSAGE Message, ALPC_MESSAGE_INFORMATION_CLASS Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7);
    if ((unsigned)Class == RC95_ALPC_MESSAGE_STATE_CLASS)
    {
        RC95_ALPC_MESSAGE_STATE *Info = Output;
        *Returned = sizeof(*Info); ++Calls;
        if (Size < sizeof(*Info)) return STATUS_BUFFER_TOO_SMALL;
        *Info = (RC95_ALPC_MESSAGE_STATE){RC95_ALPC_REQUEST_DELIVERED, STATUS_PENDING,
                                         RC95_ALPC_REQUEST_ASYNC, 0, 0};
        return STATUS_SUCCESS;
    }
    if ((unsigned)Class == RC95_ALPC_MESSAGE_GRANT_CLASS)
    {
        RC95_ALPC_GRANT_INFORMATION *Info = Output;
        *Returned = sizeof(*Info); ++Calls;
        if (Size < sizeof(*Info)) return STATUS_BUFFER_TOO_SMALL;
        *Info = (RC95_ALPC_GRANT_INFORMATION){RC95_ALPC_GRANT_OFFERED, 1, RC95_ALPC_GRANT_EVENT};
        return STATUS_SUCCESS;
    }
    assert(Class == AlpcMessageTokenModifiedIdInformation);
    *Returned = 8; ++Calls;
    if (Size < 8) return STATUS_BUFFER_TOO_SMALL;
    memset(Output, 0x5a, 8);
    return STATUS_SUCCESS;
}

static uintptr_t Mapped = 0x30000;
static unsigned Unmaps;
NTSTATUS NtCreateSection(PHANDLE Out, ULONG Access, POBJECT_ATTRIBUTES Object, PLARGE_INTEGER Size, ULONG Protect, ULONG Attributes, HANDLE File)
{
    assert(Access == 1 && !Object && Size && Size->QuadPart == 4096 && Protect == 4 && Attributes == 0x8000000 && !File);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtOpenSection(PHANDLE Out, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    assert(Access == 1 && Object && Object->ObjectName);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtMapViewOfSection(HANDLE Section, HANDLE Process, PVOID *Base, ULONG_PTR ZeroBits, SIZE_T Commit, PLARGE_INTEGER Offset, PSIZE_T Size, SECTION_INHERIT Inherit, ULONG Type, ULONG Protect)
{
    assert((uintptr_t)Section == 0x400 && (uintptr_t)Process == UINTPTR_MAX && ZeroBits == 33);
    assert(!Commit && Offset && Offset->QuadPart == 0 && *Size == 4096 && Inherit == ViewUnmap && !Type && Protect == 4);
    *Base = (PVOID)Mapped; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtUnmapViewOfSection(HANDLE Process, PVOID Base)
{
    assert((uintptr_t)Process == UINTPTR_MAX && Base == (PVOID)Mapped);
    ++Calls; ++Unmaps;
    return STATUS_SUCCESS;
}

static void Init(MESSAGE *Message)
{
    memset(Message, 0, sizeof(*Message));
    Message->Header.TotalLength = sizeof(*Message);
    Message->Header.DataLength = sizeof(Message->Data);
    Message->Data = 0xabcdef01;
}

int main(void)
{
    unsigned char *Memory = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    ULONG Slots[RC95_WOW64_MAX_ARGS] = {0}, *Output, *Length;
    RC95_WOW64_NAME32 *Name;
    RC95_WOW64_OBJECT32 *Object;
    RC95_WOW64_PORT32 *Port;
    RC95_WOW64_QOS32 *Qos;
    RC95_WOW64_ATTRIBUTES32 *Attributes;
    MESSAGE *Send, *Receive;
    SID *ServerSid;
    unsigned Before;

    assert(Memory != MAP_FAILED && (uintptr_t)Memory + 4095 <= RC95_WOW64_USER_LIMIT);
    Output = (ULONG *)(Memory + 0);
    Length = (ULONG *)(Memory + 4);
    Send = (MESSAGE *)(Memory + 32);
    Receive = (MESSAGE *)(Memory + 96);
    Attributes = (RC95_WOW64_ATTRIBUTES32 *)(Memory + 160);
    Name = (RC95_WOW64_NAME32 *)(Memory + 224);
    Object = (RC95_WOW64_OBJECT32 *)(Memory + 256);
    Port = (RC95_WOW64_PORT32 *)(Memory + 320);
    ServerSid = (SID *)(Memory + 400);
    Qos = (RC95_WOW64_QOS32 *)(Memory + 512);
    Name->Length = Name->MaximumLength = 4;
    Name->Buffer = PtrToUlong(Memory + 480);
    ((uint16_t *)(Memory + 480))[0] = 'X';
    Object->Length = sizeof(*Object);
    Object->ObjectName = PtrToUlong(Name);
    Port->MaxMessageLength = 28;
    Attributes->AllocatedAttributes = RC95_WOW64_CONTEXT_ATTRIBUTE;
    ServerSid->Revision = SID_REVISION;
    ServerSid->SubAuthorityCount = 1;
    Init(Send);

    Slots[0] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryAbi, Slots, 1) == STATUS_SUCCESS && *Output == RC95_WOW64_ABI_VERSION);
    Slots[0] = 0xffffffff; Slots[1] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryProcess, Slots, 2) == STATUS_SUCCESS && *Output == GuestPeb);
    GuestPeb = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryProcess, Slots, 2) == STATUS_INTEGER_OVERFLOW);
    Slots[1] = PtrToUlong(&Send->Data); Slots[2] = PtrToUlong(&Receive->Data);
    Slots[3] = 4; Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64ReadMemory, Slots, 5) == STATUS_SUCCESS && Receive->Data == Send->Data && *Length == 4);
    Slots[2] = RC95_WOW64_USER_LIMIT; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64ReadMemory, Slots, 5) == STATUS_ACCESS_VIOLATION && Calls == Before);

    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = PtrToUlong(Object); Slots[2] = PtrToUlong(Port);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS && *Output == NextHandle);
    NextHandle = UINT64_C(0x100000000);
    Before = Closes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INTEGER_OVERFLOW && Closes == Before + 1);
    NextHandle = 0x400;
    Object->SecurityDescriptor = PtrToUlong(Memory + 1800);
    memset(Memory + 1800, 0, 32);
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_NOT_SUPPORTED && Calls == Before);
    /* Relative SD, one empty ACL at offset 20, no native pointers. */
    Memory[1800] = 1;
    *(USHORT *)(Memory + 1802) = SE_SELF_RELATIVE | SE_DACL_PRESENT;
    *(ULONG *)(Memory + 1816) = 20;
    Memory[1820] = 2;
    *(USHORT *)(Memory + 1822) = 8;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS);
    *(ULONG *)(Memory + 1816) = 4092;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_SECURITY_DESCR);
    Object->SecurityDescriptor = 0;
    Qos->Length = sizeof(*Qos); Qos->ImpersonationLevel = 2;
    Qos->ContextTrackingMode = Qos->EffectiveOnly = 1;
    Object->SecurityQos = PtrToUlong(Qos);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS);
    Qos->ImpersonationLevel = 4; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Qos->ImpersonationLevel = 2; Qos->Reserved = 1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Qos->Reserved = 0; Object->SecurityQos = 0;
    Port->QosLength = 12; Port->ImpersonationLevel = 4;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Port->QosLength = Port->ImpersonationLevel = 0;

    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = PtrToUlong(Name);
    Slots[5] = PtrToUlong(ServerSid); Slots[6] = PtrToUlong(Send); Slots[7] = PtrToUlong(Length);
    *Length = 24; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcConnect, Slots, 11) == STATUS_INVALID_PARAMETER && Calls == Before);
    *Length = sizeof(*Send);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcConnect, Slots, 11) == STATUS_SUCCESS && *Length == sizeof(*Send) && Send->Data == 0x10203040);
    Init(Send);
    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = 0x400; Slots[6] = PtrToUlong(Send); Slots[8] = 1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAccept, Slots, 9) == STATUS_SUCCESS);
    Slots[8] = 0; *Output = 0xdeadbeef;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAccept, Slots, 9) == STATUS_SUCCESS && *Output == 0xdeadbeef);

    memset(Slots, 0, sizeof(Slots)); Slots[0] = 0x400; Slots[2] = PtrToUlong(Send);
    Slots[4] = PtrToUlong(Receive); Slots[5] = PtrToUlong(Length); Slots[6] = PtrToUlong(Attributes);
    *Length = 24; Receive->Data = 0xdeadbeef;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_BUFFER_TOO_SMALL);
    assert(*Length == sizeof(*Receive) && Receive->Data == 0xdeadbeef);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_SUCCESS);
    assert(Receive->Data == 0x10203040 && Receive->Header.TotalLength == 28);
    assert(Attributes->Context.MessageId == 7 && Attributes->ValidAttributes == RC95_WOW64_CONTEXT_ATTRIBUTE);

    Slots[8] = 0x500; Slots[9] = 1; Slots[10] = RC95_ALPC_SEND_NO_IMPERSONATION;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithGrant, Slots, 11) == STATUS_SUCCESS);
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithGrant, Slots, 10) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[1] = ALPC_MSGFLG_RELEASE_MESSAGE;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithGrant, Slots, 11) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[1] = 0;
    Slots[8] = 0xf0000000; Slots[10] = RC95_ALPC_SEND_SECTION_GRANT;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithGrant, Slots, 11) == STATUS_SUCCESS);
    Slots[8] = 0xf0000011u;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithSecurity, Slots, 9) == STATUS_SUCCESS);
    Slots[8] = 0; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithSecurity, Slots, 9) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[8] = 0xf0000011u; Slots[1] = ALPC_MSGFLG_RELEASE_MESSAGE;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendWithSecurity, Slots, 9) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[1] = 0;
    ContextValue = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_INTEGER_OVERFLOW);
    assert(Attributes->ValidAttributes == 0);
    ContextValue = 0x12345678;
    Slots[2] = PtrToUlong(&Attributes->Context);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCancel, Slots, 3) == STATUS_SUCCESS);
    Slots[1] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDisconnect, Slots, 2) == STATUS_SUCCESS);
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDisconnect, Slots, 1) == STATUS_INVALID_PARAMETER);
    assert(Rc95Wow64Dispatch(999, Slots, 1) == STATUS_NOT_IMPLEMENTED && Calls == Before);
    /* VM slots are native-sized only inside the bridge; aliases and
     * invalid rounding must fail before any native syscall. */
    memset(Slots, 0, sizeof(Slots));
    Slots[0] = UINT32_MAX; Slots[1] = PtrToUlong(Output);
    Slots[3] = PtrToUlong(Length); Slots[4] = MEM_RESERVE | MEM_COMMIT; Slots[5] = 4;
    *Output = 0; *Length = 17;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_SUCCESS);
    assert(*Output == Allocation && *Length == 4096);
    Before = Calls; Slots[3] = Slots[1];
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[3] = PtrToUlong(Length); *Output = RC95_WOW64_USER_LIMIT; *Length = 2;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INVALID_PARAMETER && Calls == Before);
    *Output = 0; *Length = 4096; Allocation = UINT64_C(0x100000000);
    Before = Releases;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INTEGER_OVERFLOW && Releases == Before + 1);
    Allocation = 0x20000; *Output = Allocation;
    Slots[2] = PtrToUlong(Length); Slots[3] = 2; Slots[4] = PtrToUlong(Memory + 16);
    assert(Rc95Wow64Dispatch(Rc95Wow64ProtectMemory, Slots, 5) == STATUS_SUCCESS);
    assert(*(ULONG *)(Memory + 16) == 4);
    *Length = 0; Slots[3] = MEM_RELEASE;
    assert(Rc95Wow64Dispatch(Rc95Wow64FreeMemory, Slots, 4) == STATUS_SUCCESS);
    Slots[1] = 0x20000; Slots[2] = PtrToUlong(Memory + 512); Slots[3] = 0; Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryMemory, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
    assert(*Length == sizeof(RC95_WOW64_MEMORY32));
    Slots[3] = *Length;
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryMemory, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_WOW64_MEMORY32 *)(Memory + 512))->RegionSize == RC95_WOW64_USER_LIMIT + 1 - 0x20000);
    Slots[0] = 0x400; Slots[1] = 0; Slots[2] = PtrToUlong(Memory + 600);
    *(int64_t *)(Memory + 600) = -1;
    assert(Rc95Wow64Dispatch(Rc95Wow64Wait, Slots, 3) == 0x102);

    Slots[1] = AlpcBasicInformation; Slots[2] = PtrToUlong(Memory + 640);
    Slots[3] = sizeof(RC95_WOW64_ALPC_BASIC32); Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_WOW64_ALPC_BASIC32 *)(Memory + 640))->PortContext == ContextValue);
    ContextValue = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INTEGER_OVERFLOW);
    ContextValue = 0x12345678;
    Slots[1] = AlpcPortInformation; Slots[2] = PtrToUlong(Port); Slots[3] = sizeof(*Port);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS && Port->MaxMessageLength == 28);
    Slots[1] = RC95_ALPC_RESOURCE_INFORMATION_CLASS;
    Slots[2] = PtrToUlong(Output); Slots[3] = sizeof(RC95_ALPC_RESOURCE_INFORMATION)-1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INVALID_PARAMETER);
    Slots[2] = PtrToUlong(Memory + 1600);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
    Slots[3]++;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_ALPC_RESOURCE_INFORMATION *)(Memory + 1600))->RetiredReservations == 2);
    assert(((RC95_ALPC_RESOURCE_INFORMATION *)(Memory + 1600))->ReservedNativeBytes == 192);
    {
        RC95_ALPC_QUEUE_INFORMATION *Queue = (RC95_ALPC_QUEUE_INFORMATION *)(Memory + 1600);
        Slots[1] = RC95_ALPC_QUEUE_INFORMATION_CLASS;
        Slots[3] = sizeof(*Queue)-1;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
        assert(*Length == sizeof(*Queue));
        Slots[3]++;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
        assert(Queue->QueuedMessages == 2 && Queue->QueuedNativeBytes == 96);
        assert(Queue->NativeByteLimit == 4096);
        Queue->QueuedMessages = Queue->QueuedNativeBytes = 0;
        Queue->MessageLimit = 2; Queue->NativeByteLimit = 256;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
        Slots[3]--;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_INFO_LENGTH_MISMATCH);
    }
    {
        RC95_ALPC_REQUEST_INFORMATION *Requests = (RC95_ALPC_REQUEST_INFORMATION *)(Memory + 1600);
        Slots[1] = RC95_ALPC_REQUEST_INFORMATION_CLASS;
        Slots[2] = PtrToUlong(Requests); Slots[3] = sizeof(*Requests);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
        assert(Requests->OutstandingRequests == 3 && Requests->RequestLimit == 64 && *Length == sizeof(*Requests));
        Requests->OutstandingRequests = 0; Requests->RequestLimit = 5;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
        Slots[3] = sizeof(*Requests)-1;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_INFO_LENGTH_MISMATCH);
    }
    {
        RC95_ALPC_REPLY_INFORMATION *Replies = (RC95_ALPC_REPLY_INFORMATION *)(Memory + 1600);
        Slots[1] = RC95_ALPC_REPLY_INFORMATION_CLASS;
        Slots[2] = PtrToUlong(Replies); Slots[3] = sizeof(*Replies);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
        assert(Replies->RetainedReplies == 1 && Replies->RetainedNativeBytes == 44 &&
               Replies->NativeByteLimit == 4096 && *Length == sizeof(*Replies));
        *Replies = (RC95_ALPC_REPLY_INFORMATION){0, 0, 256};
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
        Slots[3]--;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_INFO_LENGTH_MISMATCH);
    }
    Slots[1] = AlpcPortInformation; Slots[2] = PtrToUlong(Port); Slots[3] = sizeof(*Port);

    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
    Slots[1] = AlpcAssociateCompletionPortInformation; Slots[2] = PtrToUlong(Memory + 680); Slots[3] = 8;
    ((RC95_WOW64_COMPLETION32 *)(Memory + 680))->CompletionKey = 0xf0000000u;
    ((RC95_WOW64_COMPLETION32 *)(Memory + 680))->CompletionPort = 0x500;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);

    Slots[1] = Slots[2] = 0; Slots[3] = 4096; Slots[4] = PtrToUlong(Output); Slots[5] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSection, Slots, 6) == STATUS_SUCCESS && *Output == SectionId && *Length == 4096);
    Slots[2] = *Output;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteSection, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = 0; SectionId = UINT64_C(0x100000000); Before = SectionDeletes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSection, Slots, 6) == STATUS_INTEGER_OVERFLOW && SectionDeletes == Before + 1);
    SectionId = 0x80000001u;
    Slots[0] = 0x400; Slots[1] = 0; Slots[2] = 48; Slots[3] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_SUCCESS && *Output == SectionId);
    Slots[2] = *Output;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteReserve, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = 48; SectionId = UINT64_C(0x100000000); Before = SectionDeletes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_INTEGER_OVERFLOW && SectionDeletes == Before + 1);
    SectionId = 0x80000001u;
    Slots[2] = RC95_WOW64_ALPC_LIMIT;
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[0] = PtrToUlong(Output); Slots[1] = 0x400; Slots[2] = PtrToUlong(Receive);
    Slots[3] = 0; Slots[4] = 1; Slots[5] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenSenderProcess, Slots, 6) == STATUS_SUCCESS && *Output == NextHandle);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenSenderThread, Slots, 6) == STATUS_SUCCESS);
    Slots[0] = 0x400; Slots[1] = PtrToUlong(Receive); Slots[2] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcImpersonate, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = AlpcMessageTokenModifiedIdInformation; Slots[3] = PtrToUlong(Memory + 700);
    Slots[4] = 4; Slots[5] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_BUFFER_TOO_SMALL && *Length == 8);
    Slots[4] = 8;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_SUCCESS && *(ULONG *)(Memory + 700) == 0x5a5a5a5a);
    Slots[2] = RC95_ALPC_MESSAGE_STATE_CLASS;
    Slots[4] = 4;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_BUFFER_TOO_SMALL &&
           *Length == sizeof(RC95_ALPC_MESSAGE_STATE));
    Slots[4] = sizeof(RC95_ALPC_MESSAGE_STATE);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_SUCCESS);
    assert(((RC95_ALPC_MESSAGE_STATE *)(Memory + 700))->State == RC95_ALPC_REQUEST_DELIVERED);
    {
        ULONG *FileInfo = (ULONG *)(Memory + 1600);
        RC95_WOW64_IOSB32 *Io = (RC95_WOW64_IOSB32 *)(Memory + 1616);
        FileInfo[0] = 0x500; FileInfo[1] = 0xf0000000u;
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Io); Slots[2] = PtrToUlong(FileInfo);
        Slots[3] = 8; Slots[4] = FileCompletionInformation;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationFile, Slots, 5) == STATUS_SUCCESS &&
               FileAssociations == 1 && Io->Status == STATUS_SUCCESS && Io->Information == 0);
        Slots[3] = 7;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationFile, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
        Slots[3] = 8; Slots[1] = Slots[2];
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationFile, Slots, 5) == STATUS_INVALID_PARAMETER &&
               FileAssociations == 1);
    }

    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[3] = PtrToUlong(Memory + 720);
    *(int64_t *)(Memory + 720) = 4096; Slots[4] = 4; Slots[5] = 0x8000000;
    assert(Rc95Wow64Dispatch(Rc95Wow64CreateSection, Slots, 7) == STATUS_SUCCESS && *Output == NextHandle);
    Slots[2] = PtrToUlong(Object);
    assert(Rc95Wow64Dispatch(Rc95Wow64OpenSection, Slots, 3) == STATUS_SUCCESS);
    Slots[0] = 0x400; Slots[1] = UINT32_MAX; Slots[2] = PtrToUlong(Output); Slots[3] = Slots[4] = 0;
    Slots[5] = PtrToUlong(Memory + 720); *(int64_t *)(Memory + 720) = 0;
    Slots[6] = PtrToUlong(Length); Slots[7] = ViewUnmap; Slots[8] = 0; Slots[9] = 4;
    *Output = 0; *Length = 4096;
    assert(Rc95Wow64Dispatch(Rc95Wow64MapSection, Slots, 10) == STATUS_SUCCESS && *Output == Mapped);
    Mapped = UINT64_C(0x100000000); Before = Unmaps; *Output = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64MapSection, Slots, 10) == STATUS_INTEGER_OVERFLOW && Unmaps == Before + 1);
    Mapped = 0x30000; Slots[0] = UINT32_MAX; Slots[1] = Mapped;
    assert(Rc95Wow64Dispatch(Rc95Wow64UnmapSection, Slots, 2) == STATUS_SUCCESS);
    /* Native service receives a stable, rewritten counted name and no
     * native-sized IO_STATUS_BLOCK leaks over adjacent guest storage. */
    {
        const char *FilePath = "\\??\\C:\\RC95\\System32\\sample.dll";
        const char *KeyPath = "\\Registry\\Machine\\Software\\Test";
        const char *ExpectedFile = "\\??\\C:\\RC95\\SysWOW64\\sample.dll";
        const char *ExpectedKey = "\\Registry\\Machine\\Software\\Wow6432Node\\Test";
        WCHAR *Text = (WCHAR *)(Memory + 1024);
        RC95_WOW64_IOSB32 *Io = (RC95_WOW64_IOSB32 *)(Memory + 800);
        unsigned i;
        Name->Buffer = PtrToUlong(Text);
        Name->Length = Name->MaximumLength = strlen(FilePath) * 2;
        for (i = 0; FilePath[i]; ++i) Text[i] = FilePath[i];
        Object->SecurityQos = 0;
        memset(Slots, 0, sizeof(Slots));
        Slots[0] = PtrToUlong(Output); Slots[1] = SYNCHRONIZE;
        Slots[2] = PtrToUlong(Object); Slots[3] = PtrToUlong(Io);
        Slots[5] = FILE_SYNCHRONOUS_IO_NONALERT;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenFile, Slots, 6) == STATUS_SUCCESS);
        for (i = 0; ExpectedFile[i]; ++i) assert(LastPath[i] == ExpectedFile[i]);
        assert(!LastPath[i] && Io->Status == 0 && Io->Information == 1);
        Slots[3] = Slots[0];
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenFile, Slots, 6) == STATUS_INVALID_PARAMETER);
        memset(Slots, 0, sizeof(Slots));
        Slots[0] = 0x400; Slots[4] = PtrToUlong(Io); Slots[5] = PtrToUlong(Memory + 1500); Slots[6] = 16;
        assert(Rc95Wow64Dispatch(Rc95Wow64ReadFile, Slots, 9) == STATUS_SUCCESS && Io->Information == 16);
        assert(Memory[1500] == 0x5a && Memory[1515] == 0x5a);
        Slots[2] = 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64ReadFile, Slots, 9) == STATUS_NOT_SUPPORTED);
        Name->Length = Name->MaximumLength = strlen(KeyPath) * 2;
        for (i = 0; KeyPath[i]; ++i) Text[i] = KeyPath[i];
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = PtrToUlong(Object);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_SUCCESS);
        for (i = 0; ExpectedKey[i]; ++i) assert(LastPath[i] == ExpectedKey[i]);
        assert(!LastPath[i] && LastAccess == 1);
        Slots[1] |= KEY_WOW64_64KEY;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_SUCCESS);
        for (i = 0; KeyPath[i]; ++i) assert(LastPath[i] == KeyPath[i]);
        assert(!LastPath[i] && LastAccess == 1);
        Slots[1] |= KEY_WOW64_32KEY;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_INVALID_PARAMETER);
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Name); Slots[2] = KeyValuePartialInformation;
        Slots[3] = PtrToUlong(Memory + 1600); Slots[4] = 2; Slots[5] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryValueKey, Slots, 6) == STATUS_BUFFER_TOO_SMALL && *Length == 4);
        Slots[4] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryValueKey, Slots, 6) == STATUS_SUCCESS && Memory[1600] == 0x71);
    }
    {
        ULONG *Data = (ULONG *)(Memory + 1600);
        RC95_WOW64_IOSB32 *Io = (RC95_WOW64_IOSB32 *)(Memory + 1640);
        memset(Slots, 0, sizeof(Slots));
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Io); Slots[2] = PtrToUlong(Data);
        Slots[3] = 8; Slots[4] = FileInternalInformation;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationFile, Slots, 5) == STATUS_SUCCESS);
        assert(Io->Information == 8 && Data[0] == 0x42424242);
        BadInformation = TRUE; Data[0] = 0;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationFile, Slots, 5) == STATUS_INTEGER_OVERFLOW);
        assert(Io->Information == 0 && !Data[0]); BadInformation = FALSE;
        Slots[4] = FileRenameInformation; Before = MetadataCalls;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationFile, Slots, 5) == STATUS_INVALID_INFO_CLASS &&
               MetadataCalls == Before);
        Slots[4] = FileFsDeviceInformation;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryVolumeInformationFile, Slots, 5) == STATUS_SUCCESS &&
               Data[0] == 0x43434343);
        Slots[4] = FilePositionInformation; *(int64_t *)Data = 123;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationFile, Slots, 5) == STATUS_SUCCESS);
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushBuffersFile, Slots, 2) == STATUS_SUCCESS);
        memset(Slots, 0, sizeof(Slots)); Slots[0] = 0x400;
        Slots[4] = PtrToUlong(Io); Slots[5] = PtrToUlong(Data);
        Slots[6] = 16; Slots[7] = FileNamesInformation; Slots[8] = 1;
        Slots[9] = PtrToUlong(Name); Slots[10] = 1;
        Name->Length = Name->MaximumLength = 4;
        ((WCHAR *)(uintptr_t)Name->Buffer)[0] = 'X';
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryDirectoryFile, Slots, 11) == STATUS_SUCCESS &&
               Io->Information == 16 && Data[2] == 4);
        FileMode = 0; Before = MetadataCalls;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryDirectoryFile, Slots, 11) == STATUS_NOT_SUPPORTED &&
               MetadataCalls == Before);
        FileMode = FILE_SYNCHRONOUS_IO_NONALERT;
        Slots[1] = 0x500;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryDirectoryFile, Slots, 11) == STATUS_NOT_SUPPORTED);
        Slots[1] = KeyBasicInformation; Slots[2] = PtrToUlong(Data);
        Slots[3] = 0; Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryKey, Slots, 5) == STATUS_BUFFER_TOO_SMALL && *Length == 4);
        Slots[3] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryKey, Slots, 5) == STATUS_SUCCESS && Data[0] == 0x44444444);
        Slots[1] = 2; Slots[2] = KeyBasicInformation; Slots[3] = PtrToUlong(Data);
        Slots[4] = 4; Slots[5] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64EnumerateKey, Slots, 6) == STATUS_SUCCESS && *Length == 4);
        assert(Rc95Wow64Dispatch(Rc95Wow64EnumerateValueKey, Slots, 6) == STATUS_SUCCESS);
        Slots[5] = Slots[3]; Before = MetadataCalls;
        assert(Rc95Wow64Dispatch(Rc95Wow64EnumerateValueKey, Slots, 6) == STATUS_INVALID_PARAMETER &&
               MetadataCalls == Before);
    }
    /* Native synchronization and IOCP thunks: signed count validation,
     * preflight, handle rollback, multiwait capture and unsigned tokens. */
    {
        ULONG *Data = (ULONG *)(Memory + 2000);
        RC95_WOW64_IOSB32 *Io = (RC95_WOW64_IOSB32 *)(Memory + 2024);
        int64_t *Timeout = (int64_t *)(Memory + 2040);
        *Timeout = 0;
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = 0;
        Slots[3] = SynchronizationEvent; Slots[4] = 0;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateEvent, Slots, 5) == STATUS_SUCCESS && *Output == 0x400);
        Slots[4] = 2; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateEvent, Slots, 5) == STATUS_INVALID_PARAMETER && Before == Calls);
        Slots[4] = 0; NextHandle = UINT64_C(0x100000000); Before = Closes;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateEvent, Slots, 5) == STATUS_INTEGER_OVERFLOW && Closes == Before + 1);
        NextHandle = 0x400;
        Slots[2] = PtrToUlong(Object);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenEvent, Slots, 3) == STATUS_SUCCESS);
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64SetEvent, Slots, 2) == STATUS_SUCCESS && !*Output);
        Slots[1] = 0; Slots[2] = PtrToUlong(Data); Slots[3] = 8; Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryEvent, Slots, 5) == STATUS_SUCCESS && Data[1] == 1 && *Length == 8);
        Slots[3] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryEvent, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH && *Length == 8);
        Slots[3] = 8; Slots[4] = Slots[2];
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryEvent, Slots, 5) == STATUS_INVALID_PARAMETER);
        Slots[1] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64ResetEvent, Slots, 2) == STATUS_SUCCESS && *Output == 1);
        assert(Rc95Wow64Dispatch(Rc95Wow64ClearEvent, Slots, 1) == STATUS_SUCCESS);
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = 0; Slots[3] = 1; Slots[4] = 3;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateSemaphore, Slots, 5) == STATUS_SUCCESS);
        Slots[3] = UINT32_MAX; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateSemaphore, Slots, 5) == STATUS_INVALID_PARAMETER && Before == Calls);
        Slots[2] = PtrToUlong(Object);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenSemaphore, Slots, 3) == STATUS_SUCCESS);
        Slots[0] = 0x400; Slots[1] = 1; Slots[2] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64ReleaseSemaphore, Slots, 3) == STATUS_SUCCESS && *Output == 1);
        Slots[1] = 0; Slots[2] = PtrToUlong(Data); Slots[3] = 8; Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QuerySemaphore, Slots, 5) == STATUS_SUCCESS && Data[0] == 2 && Data[1] == 3);
        {
            RC95_WOW64_MUTANT_BASIC32 *Mutant = (void*)Data;
            RC95_WOW64_TIMER_BASIC32 *Timer = (void*)Data;
            Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = 0; Slots[3] = 1;
            assert(Rc95Wow64Dispatch(Rc95Wow64CreateMutant, Slots, 4) == STATUS_SUCCESS);
            Slots[3] = 2; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64CreateMutant, Slots, 4) == STATUS_INVALID_PARAMETER && Calls == Before);
            Slots[2] = PtrToUlong(Object);
            assert(Rc95Wow64Dispatch(Rc95Wow64OpenMutant, Slots, 3) == STATUS_SUCCESS);
            Slots[0] = 0x400; Slots[1] = 0; Slots[2] = PtrToUlong(Data);
            Slots[3] = sizeof(*Mutant); Slots[4] = PtrToUlong(Length);
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryMutant, Slots, 5) == STATUS_SUCCESS &&
                   Mutant->OwnedByCaller && !Mutant->Reserved[0] && !Mutant->Reserved[1] && *Length == 8);
            Slots[1] = 1; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryMutant, Slots, 5) == STATUS_INVALID_INFO_CLASS && Calls == Before);
            Slots[1] = PtrToUlong(Output);
            assert(Rc95Wow64Dispatch(Rc95Wow64ReleaseMutant, Slots, 2) == STATUS_SUCCESS && !*Output);
            Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = 0; Slots[3] = SynchronizationTimer;
            assert(Rc95Wow64Dispatch(Rc95Wow64CreateTimer, Slots, 4) == STATUS_SUCCESS);
            Slots[2] = PtrToUlong(Object);
            assert(Rc95Wow64Dispatch(Rc95Wow64OpenTimer, Slots, 3) == STATUS_SUCCESS);
            *Timeout = -100000; *Output = 0xaabbccdd;
            Slots[0] = 0x400; Slots[1] = PtrToUlong(Timeout); Slots[2] = 0; Slots[3] = 0;
            Slots[4] = 0; Slots[5] = 5; Slots[6] = PtrToUlong(Output);
            assert(Rc95Wow64Dispatch(Rc95Wow64SetTimer, Slots, 7) == STATUS_SUCCESS &&
                   *Output == 0xaabbcc00);
            Slots[2] = 0x1234; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64SetTimer, Slots, 7) == STATUS_NOT_SUPPORTED && Calls == Before);
            Slots[2] = 0; Slots[6] = Slots[1];
            assert(Rc95Wow64Dispatch(Rc95Wow64SetTimer, Slots, 7) == STATUS_INVALID_PARAMETER && Calls == Before);
            Slots[1] = 0; Slots[2] = PtrToUlong(Data); Slots[3] = sizeof(*Timer); Slots[4] = PtrToUlong(Length);
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryTimer, Slots, 5) == STATUS_SUCCESS &&
                   Timer->TimeRemaining == 12345 && Timer->SignalState && *Length == 16 &&
                   !memcmp(Timer->Reserved, "\0\0\0\0\0\0\0", 7));
            Slots[1] = PtrToUlong(Output);
            assert(Rc95Wow64Dispatch(Rc95Wow64CancelTimer, Slots, 2) == STATUS_SUCCESS &&
                   *Output == 0xaabbcc01);
            Slots[0] = 0x400; Slots[1] = 0x500; Slots[2] = 0; Slots[3] = PtrToUlong(Timeout);
            assert(Rc95Wow64Dispatch(Rc95Wow64SignalAndWait, Slots, 4) == 0x102);
            Slots[2] = 1; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64SignalAndWait, Slots, 4) == STATUS_NOT_SUPPORTED && Calls == Before);
            Slots[0] = PtrToUlong(Data); Slots[1] = PtrToUlong(Data + 2);
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryPerformanceCounter, Slots, 2) == STATUS_SUCCESS &&
                   Data[0] == 0x23456789 && Data[1] == 1 && Data[2] == 10000000 && !Data[3]);
            Slots[1] = Slots[0]; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryPerformanceCounter, Slots, 2) == STATUS_INVALID_PARAMETER && Calls == Before);
            assert(Rc95Wow64Dispatch(Rc95Wow64QuerySystemTime, Slots, 1) == STATUS_SUCCESS &&
                   Data[0] == 0x89abcdef && Data[1] == 0x01234567);
            Slots[1] = PtrToUlong(Data + 1); Slots[2] = PtrToUlong(Data + 2);
            assert(Rc95Wow64Dispatch(Rc95Wow64QueryTimerResolution, Slots, 3) == STATUS_SUCCESS &&
                   Data[0] == 156250 && Data[1] == 5000 && Data[2] == 10000);
            Slots[0] = 10000; Slots[1] = 0;
            assert(Rc95Wow64Dispatch(Rc95Wow64SetTimerResolution, Slots, 3) == STATUS_TIMER_RESOLUTION_NOT_SET &&
                   Data[2] == 10000);
            Slots[1] = 1;
            assert(Rc95Wow64Dispatch(Rc95Wow64SetTimerResolution, Slots, 3) == STATUS_SUCCESS);
            assert(Rc95Wow64Dispatch(Rc95Wow64YieldExecution, NULL, 0) == 0x40000024);
            *Timeout = 0;
        }
        Data[0] = 0x400; Data[1] = UINT32_MAX-1;
        Slots[0] = 2; Slots[1] = PtrToUlong(Data); Slots[2] = WaitAny; Slots[3] = 0; Slots[4] = PtrToUlong(Timeout);
        assert(Rc95Wow64Dispatch(Rc95Wow64WaitMultiple, Slots, 5) == 1);
        Slots[0] = 65; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64WaitMultiple, Slots, 5) == STATUS_INVALID_PARAMETER && Calls == Before);
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = 0; Slots[3] = 2;
        assert(Rc95Wow64Dispatch(Rc95Wow64CreateIoCompletion, Slots, 4) == STATUS_SUCCESS);
        Slots[2] = PtrToUlong(Object);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenIoCompletion, Slots, 3) == STATUS_SUCCESS);
        Slots[0] = 0x400; Slots[1] = 0; Slots[2] = PtrToUlong(Data); Slots[3] = 4; Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryIoCompletion, Slots, 5) == STATUS_SUCCESS && Data[0] == 1 && *Length == 4);
        Slots[1] = 0xf0000000; Slots[2] = 0xffffffff; Slots[3] = STATUS_ACCESS_VIOLATION; Slots[4] = 44;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetIoCompletion, Slots, 5) == STATUS_SUCCESS);
        assert(CompletionKey == 0xf0000000u && CompletionContext == UINT32_MAX);
        Slots[1] = PtrToUlong(Data); Slots[2] = PtrToUlong(Data+1); Slots[3] = PtrToUlong(Io); Slots[4] = PtrToUlong(Timeout);
        assert(Rc95Wow64Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5) == STATUS_SUCCESS);
        assert(Data[0] == 0xf0000000u && Data[1] == UINT32_MAX && Io->Status == (ULONG)STATUS_ACCESS_VIOLATION && Io->Information == 44);
        RemoveStatus = 0x102; Data[0] = 0x123; Io->Information = 0x456;
        assert(Rc95Wow64Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5) == 0x102 && Data[0] == 0x123 && Io->Information == 0x456);
        RemoveStatus = STATUS_SUCCESS;
        CompletionContext = UINT64_C(0x100000000);
        assert(Rc95Wow64Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5) == STATUS_INTEGER_OVERFLOW && Data[0] == 0x123);
        Slots[2] = Slots[1]; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5) == STATUS_INVALID_PARAMETER && Calls == Before);
    }
    {
        RC95_WOW64_IOSB32 *Io = (void *)(Memory + 1600);
        ULONG *Input = (void *)(Memory + 1620), *Result = Input + 1;
        RC95_ALPC_SECTION_INFORMATION *Info = (void *)(Memory + 1640);
        RC95_ALPC_GRANT_INFORMATION *Grant = (void *)(Memory + 1680);
        RC95_WOW64_CONTEXT32 *Context = (void *)(Memory + 1700);
        memset(Slots, 0, sizeof(Slots));
        *Input = 0x12345678;
        Slots[0] = 0x400; Slots[4] = PtrToUlong(Io); Slots[5] = 0x222000;
        Slots[6] = PtrToUlong(Input); Slots[7] = 4; Slots[8] = PtrToUlong(Result); Slots[9] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64DeviceIoControl, Slots, 10) == STATUS_SUCCESS &&
               *Result == 0xabcdef12 && Io->Information == 4);
        assert(Rc95Wow64Dispatch(Rc95Wow64FsControl, Slots, 10) == STATUS_SUCCESS);
        Slots[5] |= 1; *Result = 0x87654321;
        assert(Rc95Wow64Dispatch(Rc95Wow64FsControl, Slots, 10) == STATUS_SUCCESS && *Result == 0x87654321);
        Slots[5] = 0x222002;
        assert(Rc95Wow64Dispatch(Rc95Wow64FsControl, Slots, 10) == STATUS_SUCCESS && *Result == 0xabcdef12);
        Slots[5] |= 3;
        assert(Rc95Wow64Dispatch(Rc95Wow64FsControl, Slots, 10) == STATUS_NOT_SUPPORTED);
        Slots[5] &= ~3u; Slots[8] = Slots[4];
        assert(Rc95Wow64Dispatch(Rc95Wow64FsControl, Slots, 10) == STATUS_INVALID_PARAMETER);
        Slots[1] = 0; Slots[2] = PtrToUlong(Io);
        assert(Rc95Wow64Dispatch(Rc95Wow64CancelIoFileEx, Slots, 3) == STATUS_SUCCESS);
        Slots[1] = Slots[2];
        assert(Rc95Wow64Dispatch(Rc95Wow64CancelIoFileEx, Slots, 3) == STATUS_INVALID_PARAMETER);
        Slots[1] = PtrToUlong(Memory + 1800); ExpectedSelector = Slots[1];
        assert(Rc95Wow64Dispatch(Rc95Wow64CancelIoFileEx, Slots, 3) == STATUS_SUCCESS);
        ExpectedSelector = 0;
        Slots[1] = RC95_ALPC_SECTION_INFORMATION_CLASS; Slots[2] = PtrToUlong(Info);
        Slots[3] = sizeof(*Info); Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS &&
               Info->RegisteredBytes == 4096 && *Length == sizeof(*Info));
        *Info = (RC95_ALPC_SECTION_INFORMATION){0, 0, 2, 8192};
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
        NextHandle = 0x400; Slots[1] = 0xf0000000; Slots[2] = 1; Slots[3] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenPortSection, Slots, 4) == STATUS_SUCCESS && *Output == 0x400);
        memset(Context, 0, sizeof(*Context)); Context->MessageId = 7;
        Slots[1] = PtrToUlong(Context); Slots[2] = 0x500; Slots[3] = 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOfferHandle, Slots, 4) == STATUS_SUCCESS);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRevokeHandle, Slots, 2) == STATUS_SUCCESS);
        Slots[2] = 0xf0000000; Slots[3] = 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOfferSection, Slots, 4) == STATUS_SUCCESS);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRevokeSecurity, Slots, 2) == STATUS_SUCCESS);
        {
            RC95_ALPC_COMPLETION_INFORMATION *Completion = (void *)(Memory + 1800);
            Slots[1] = RC95_ALPC_COMPLETION_INFORMATION_CLASS; Slots[2] = PtrToUlong(Completion);
            Slots[3] = sizeof(*Completion); Slots[4] = PtrToUlong(Length);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS &&
                   Completion->Head.Sequence == 8 && Completion->Dropped == 3 && *Length == sizeof(*Completion));
            Slots[1] = Completion->Head.Sequence;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAckCompletion, Slots, 2) == STATUS_SUCCESS);
            Slots[1] = PtrToUlong(Completion); Slots[2] = 2; Slots[3] = PtrToUlong(Length);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryCompletions, Slots, 4) == STATUS_SUCCESS &&
                   *Length == 2 && ((RC95_ALPC_COMPLETION_RECORD *)Completion)[1].Sequence == 9);
            BadCompletionCount = TRUE;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryCompletions, Slots, 4) == STATUS_INTEGER_OVERFLOW);
            BadCompletionCount = FALSE;
            Slots[3] = Slots[1]; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryCompletions, Slots, 4) == STATUS_INVALID_PARAMETER &&
                   Calls == Before);
            Slots[1] = 8;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAckCompletions, Slots, 3) == STATUS_SUCCESS);
            Slots[1] = PtrToUlong(Output);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateCompletionSnapshot, Slots, 2) == STATUS_SUCCESS &&
                   *Output == NextHandle);
            NextHandle = UINT64_C(0x100000000); Before = Closes;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateCompletionSnapshot, Slots, 2) == STATUS_INTEGER_OVERFLOW &&
                   Closes == Before + 1);
            NextHandle = 0x400;
        }
        Slots[0] = UINT32_MAX; Slots[1] = 0x500; Slots[2] = UINT32_MAX; Slots[3] = PtrToUlong(Output);
        Slots[4] = 0; Slots[5] = OBJ_INHERIT; Slots[6] = DUPLICATE_SAME_ACCESS;
        assert(Rc95Wow64Dispatch(Rc95Wow64DuplicateObject, Slots, 7) == STATUS_SUCCESS && *Output == 0x500);
        Slots[2] = 0x400;
        assert(Rc95Wow64Dispatch(Rc95Wow64DuplicateObject, Slots, 7) == STATUS_NOT_SUPPORTED);
        Slots[0] = 0x400;
        Init(Send); Send->Header.MessageId = 7;
        Slots[1] = PtrToUlong(Send); Slots[2] = 1; Slots[3] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRedeemHandle, Slots, 4) == STATUS_SUCCESS && *Output == 0x400);
        Slots[3] = Slots[1]; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRedeemHandle, Slots, 4) == STATUS_INVALID_PARAMETER && Calls == Before);
        Slots[2] = RC95_ALPC_MESSAGE_GRANT_CLASS; Slots[3] = PtrToUlong(Grant);
        Slots[4] = sizeof(*Grant); Slots[5] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_SUCCESS &&
               Grant->State == RC95_ALPC_GRANT_OFFERED && *Length == sizeof(*Grant));
    }
    {
        RC95_WOW64_PROCESS_BASIC32 *P = (void *)(Memory + 1700);
        RC95_WOW64_THREAD_BASIC32 *T = (void *)P;
        RC95_WOW64_CLIENT_ID32 *Cid = (void *)(Memory + 1760);
        RC95_WOW64_OBJECT32 *Obj = (void *)(Memory + 1780);
        memset(Obj, 0, sizeof(*Obj)); Obj->Length = sizeof(*Obj);
        memset(Slots, 0, sizeof(Slots)); Slots[0] = 0x400;
        Slots[1] = ProcessBasicInformation; Slots[2] = PtrToUlong(P);
        Slots[3] = sizeof(*P)-1; Slots[4] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationProcess, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH &&
               *Length == sizeof(*P));
        Slots[3] = sizeof(*P); GuestPeb = 0x12340000;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationProcess, Slots, 5) == STATUS_SUCCESS &&
               P->Peb == GuestPeb && P->ProcessId == 42);
        GuestPeb = 0;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationProcess, Slots, 5) == STATUS_NOT_SUPPORTED);
        Slots[1] = ProcessWow64Information; Slots[3] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationProcess, Slots, 5) == STATUS_SUCCESS &&
               *(ULONG *)P == 0);
        Slots[1] = ThreadBasicInformation; Slots[3] = sizeof(*T);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationThread, Slots, 5) == STATUS_SUCCESS &&
               T->Teb == 0x40000 && T->ThreadId == 88 && *Length == sizeof(*T));
        Slots[1] = ThreadTimes; Slots[3] = sizeof(KERNEL_USER_TIMES);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationThread, Slots, 5) == STATUS_SUCCESS &&
               *(ULONG *)P == 0x22222222);
        Slots[4] = Slots[2]; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryInformationThread, Slots, 5) == STATUS_INVALID_PARAMETER && Calls == Before);
        Cid->ProcessId = 0xf0000000u; Cid->ThreadId = 0;
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = PtrToUlong(Obj); Slots[3] = PtrToUlong(Cid);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenProcess, Slots, 4) == STATUS_SUCCESS && *Output == NextHandle);
        Cid->ThreadId = 0xf0000000u; Cid->ProcessId = 0;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenThread, Slots, 4) == STATUS_SUCCESS && *Output == NextHandle);
        NextHandle = UINT64_C(0x100000000); Before = Closes;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenThread, Slots, 4) == STATUS_INTEGER_OVERFLOW && Closes == Before+1);
        NextHandle = 0x400;
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Output);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenCompletionList, Slots, 2) == STATUS_SUCCESS && *Output == 0x400);
    }
    {
        ULONG *Base = (ULONG *)(Memory + 2000), *Size = Base + 1, *Old = Base + 2;
        RC95_WOW64_IOSB32 *Io = (void *)(Base + 4);
        RC95_WOW64_SECTION_BASIC32 *Section = (void *)(Base + 8);
        RC95_ALPC_PORT_SECTION_INFO *Info = (void *)Section;
        WOW64_CONTEXT *Context = (void *)(Memory + 2304);
        RC95_WOW64_CONTEXT32 *MessageContext = (void *)(Memory + 3100);
        memset(Slots, 0, sizeof(Slots)); Slots[0] = 0x400; Slots[1] = 0xf0000000u;
        Slots[2] = PtrToUlong(Info);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPortSection, Slots, 3) == STATUS_SUCCESS &&
               Info->Flags == RC95_ALPC_SECTION_READ_ONLY && Info->Size == 4096);
        {
            RC95_ALPC_VIEW_INFORMATION *View = (void *)(Memory + 2128);
            unsigned Closed = Closes;
            Slots[0] = 0x400; Slots[1] = 0xf0000000u;
            Slots[2] = 4; Slots[3] = 4096; Slots[4] = PtrToUlong(View);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcMapSectionView, Slots, 5) == STATUS_SUCCESS &&
                   View->Id == 77 && View->Base == 0x60000 && View->Size == 4096 && Closes == Closed + 1);
            BadView = TRUE;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcMapSectionView, Slots, 5) == STATUS_INVALID_PARAMETER &&
                   ViewDeletes == 1 && Closes == Closed + 2);
            BadView = FALSE;
            Before = Calls;
            Slots[4] = RC95_WOW64_USER_LIMIT - 4;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcMapSectionView, Slots, 5) == STATUS_ACCESS_VIOLATION &&
                   Calls == Before && Closes == Closed + 2);
            Slots[1] = 77; Slots[2] = PtrToUlong(View);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQuerySectionView, Slots, 3) == STATUS_SUCCESS &&
                   View->SectionId == 0xf0000000u && View->Protection == 4);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteSectionView, Slots, 2) == STATUS_SUCCESS && ViewDeletes == 2);
        }
        {
            RC95_ALPC_SECURITY_CONTEXT_INFO *Security = (void *)(Memory + 2160);
            RC95_ALPC_ACCEPTED_SECTION_INFO *Accepted = (void *)(Memory + 2180);
            unsigned Deleted;
            Slots[0] = 0x400; Slots[1] = PtrToUlong(Output);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSecurityContext, Slots, 2) == STATUS_SUCCESS && *Output == 0xf0000011u);
            Slots[1] = *Output; Slots[2] = PtrToUlong(Security);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQuerySecurityContext, Slots, 3) == STATUS_SUCCESS &&
                   Security->State == RC95_ALPC_SECURITY_ACTIVE && Security->OutstandingRequests == 1);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRevokeSecurityContext, Slots, 2) == STATUS_SUCCESS);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQuerySecurityContext, Slots, 3) == STATUS_SUCCESS &&
                   Security->State == RC95_ALPC_SECURITY_REVOKED && !Security->OutstandingRequests);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteSecurityContext, Slots, 2) == STATUS_SUCCESS);
            Slots[1] = RC95_WOW64_USER_LIMIT - 1; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSecurityContext, Slots, 2) == STATUS_ACCESS_VIOLATION && Calls == Before);
            Receive->Header.MessageId = 7;
            Slots[1] = PtrToUlong(Receive); Slots[2] = RC95_ALPC_SECTION_READ_ONLY;
            Slots[3] = PtrToUlong(Accepted);
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAcceptSectionGrant, Slots, 4) == STATUS_SUCCESS &&
                   Accepted->Id == SectionId && Accepted->Access == (SECTION_QUERY | SECTION_MAP_READ));
            BadAcceptedSection = TRUE; Deleted = SectionDeletes;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAcceptSectionGrant, Slots, 4) == STATUS_INVALID_PARAMETER &&
                   SectionDeletes == Deleted + 1);
            BadAcceptedSection = FALSE; Slots[3] = Slots[1]; Before = Calls;
            assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAcceptSectionGrant, Slots, 4) == STATUS_INVALID_PARAMETER && Calls == Before);
        }
        memset(MessageContext, 0, sizeof(*MessageContext)); MessageContext->MessageId = 7;
        Slots[1] = PtrToUlong(MessageContext); Slots[2] = RC95_ALPC_REVOKE_MASK;
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcRevokeRequestCapabilities, Slots, 3) == STATUS_SUCCESS);
        assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCloseCompletionList, Slots, 1) == STATUS_SUCCESS);
        Slots[0] = UINT32_MAX; Slots[1] = 0; Slots[2] = 0;
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushInstructionCache, Slots, 3) == STATUS_SUCCESS);
        Slots[1] = RC95_WOW64_USER_LIMIT - 1; Slots[2] = 4096; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushInstructionCache, Slots, 3) == STATUS_INVALID_PARAMETER &&
               Calls == Before);
        *Base = 0x40001; *Size = 4096; Slots[1] = PtrToUlong(Base); Slots[2] = PtrToUlong(Size);
        Slots[3] = MAP_PROCESS;
        assert(Rc95Wow64Dispatch(Rc95Wow64LockVirtualMemory, Slots, 4) == STATUS_SUCCESS &&
               *Base == 0x40000 && *Size == 8192);
        assert(Rc95Wow64Dispatch(Rc95Wow64UnlockVirtualMemory, Slots, 4) == STATUS_UNSUCCESSFUL);
        Slots[3] = PtrToUlong(Base);
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushVirtualMemory, Slots, 4) == STATUS_INVALID_PARAMETER);
        Slots[3] = PtrToUlong(Io); FlushFail = TRUE;
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushVirtualMemory, Slots, 4) == STATUS_NOT_IMPLEMENTED &&
               Io->Status == (ULONG)STATUS_NOT_IMPLEMENTED && *Size == 8192);
        FlushFail = FALSE;
        assert(Rc95Wow64Dispatch(Rc95Wow64FlushVirtualMemory, Slots, 4) == STATUS_SUCCESS &&
               Io->Information == 8192);
        Slots[0] = 0x400; Slots[1] = SectionBasicInformation; Slots[2] = PtrToUlong(Section);
        Slots[3] = sizeof(*Section); Slots[4] = PtrToUlong(Old);
        assert(Rc95Wow64Dispatch(Rc95Wow64QuerySection, Slots, 5) == STATUS_SUCCESS &&
               Section->SizeHigh == 1 && Section->SizeLow == 4096 && *Old == sizeof(*Section));
        BadSectionResult = TRUE;
        assert(Rc95Wow64Dispatch(Rc95Wow64QuerySection, Slots, 5) == STATUS_INTEGER_OVERFLOW);
        BadSectionResult = FALSE;
        Slots[1] = PtrToUlong(Old);
        assert(Rc95Wow64Dispatch(Rc95Wow64SuspendThread, Slots, 2) == STATUS_SUCCESS && *Old == 0);
        assert(Rc95Wow64Dispatch(Rc95Wow64ResumeThread, Slots, 2) == STATUS_SUCCESS && *Old == 1 && !SuspendCount);
        Slots[1] = ThreadAffinityMask; Slots[2] = PtrToUlong(Old); Slots[3] = sizeof(*Old); *Old = 0x80000000u;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationThread, Slots, 4) == STATUS_SUCCESS);
        Slots[1] = RC95_WOW64_THREAD_TEB32_CLASS; Before = Calls;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationThread, Slots, 4) == STATUS_INVALID_INFO_CLASS && Calls == Before);
        Slots[1] = ProcessPriorityBoost; *Old = 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetInformationProcess, Slots, 4) == STATUS_SUCCESS);
        memset(Context, 0, sizeof(*Context)); Context->ContextFlags = 0x10002; Slots[1] = PtrToUlong(Context);
        assert(Rc95Wow64Dispatch(Rc95Wow64GetContextThread, Slots, 2) == STATUS_SUCCESS &&
               Context->Payload[100] == 0xabcdef01 && !SuspendCount);
        ContextFail = TRUE;
        assert(Rc95Wow64Dispatch(Rc95Wow64GetContextThread, Slots, 2) == STATUS_NOT_SUPPORTED && !SuspendCount);
        ContextFail = FALSE;
        assert(Rc95Wow64Dispatch(Rc95Wow64SetContextThread, Slots, 2) == STATUS_SUCCESS && !SuspendCount);
        Slots[0] = UINT32_MAX - 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64GetContextThread, Slots, 2) == STATUS_INVALID_PARAMETER && !SuspendCount);
    }
    assert(munmap(Memory, 4096) == 0);
    puts("WOW64 production thunk mock-service tests passed");
    return 0;
}
