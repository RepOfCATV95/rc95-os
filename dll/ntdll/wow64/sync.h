/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Native synchronization and I/O completion port marshalling
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_SYNC_H
#define RC95_WOW64_SYNC_H

C_ASSERT(sizeof(EVENT_BASIC_INFORMATION) == 8);
C_ASSERT(sizeof(SEMAPHORE_BASIC_INFORMATION) == 8);
C_ASSERT(sizeof(IO_COMPLETION_BASIC_INFORMATION) == 4);

#define WOW_WAIT_LIMIT 64u

/* Preflight small output slots before a state-changing native call.
 * Like all user buffers, the caller must keep them mapped until return. */
static NTSTATUS
Wow64ProbeSyncOutput(ULONG Address, ULONG Length)
{
    UCHAR Bytes[sizeof(RC95_WOW64_IOSB32)];
    NTSTATUS Status;
    if (Length > sizeof(Bytes)) return STATUS_INVALID_PARAMETER;
    Status = Wow64ReadGuest(Address, Bytes, Length);
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64WriteGuest(Address, Bytes, Length);
}

static NTSTATUS
Wow64SyncCreate(const ULONG *A, ULONG Op)
{
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name;
    HANDLE Handle = NULL;
    BOOLEAN Open = Op == Rc95Wow64OpenEvent || Op == Rc95Wow64OpenSemaphore ||
                   Op == Rc95Wow64OpenIoCompletion || Op == Rc95Wow64OpenMutant ||
                   Op == Rc95Wow64OpenTimer;
    NTSTATUS Status, Copy;

    if (Open && !A[2]) return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureObject(A[2], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(A[0], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    switch (Op)
    {
        case Rc95Wow64CreateEvent:
            if (A[3] > SynchronizationEvent || A[4] > TRUE)
                return STATUS_INVALID_PARAMETER;
            Status = NtCreateEvent(&Handle, A[1], A[2] ? &Object : NULL,
                                   (EVENT_TYPE)A[3], (BOOLEAN)A[4]);
            break;
        case Rc95Wow64OpenEvent:
            Status = NtOpenEvent(&Handle, A[1], &Object);
            break;
        case Rc95Wow64CreateSemaphore:
            if ((LONG)A[3] < 0 || (LONG)A[4] <= 0 || A[3] > A[4])
                return STATUS_INVALID_PARAMETER;
            Status = NtCreateSemaphore(&Handle, A[1], A[2] ? &Object : NULL,
                                       (LONG)A[3], (LONG)A[4]);
            break;
        case Rc95Wow64OpenSemaphore:
            Status = NtOpenSemaphore(&Handle, A[1], &Object);
            break;
        case Rc95Wow64CreateMutant:
            if (A[3] > TRUE) return STATUS_INVALID_PARAMETER;
            Status = NtCreateMutant(&Handle, A[1], A[2] ? &Object : NULL, (BOOLEAN)A[3]);
            break;
        case Rc95Wow64OpenMutant:
            Status = NtOpenMutant(&Handle, A[1], &Object);
            break;
        case Rc95Wow64CreateTimer:
            if (A[3] > SynchronizationTimer) return STATUS_INVALID_PARAMETER;
            Status = NtCreateTimer(&Handle, A[1], A[2] ? &Object : NULL, (TIMER_TYPE)A[3]);
            break;
        case Rc95Wow64OpenTimer:
            Status = NtOpenTimer(&Handle, A[1], &Object);
            break;
        case Rc95Wow64CreateIoCompletion:
            Status = NtCreateIoCompletion(&Handle, A[1], A[2] ? &Object : NULL, A[3]);
            break;
        case Rc95Wow64OpenIoCompletion:
            Status = NtOpenIoCompletion(&Handle, A[1], &Object);
            break;
        default: return STATUS_NOT_IMPLEMENTED;
    }
    if (!NT_SUCCESS(Status)) return Status;
    Copy = Wow64PublishHandle(A[0], Handle);
    return NT_SUCCESS(Copy) ? Status : Copy;
}

static NTSTATUS
Wow64SyncChange(const ULONG *A, ULONG Op)
{
    HANDLE Handle = Wow64Handle(A[0]);
    ULONG Output;
    LONG Previous = 0;
    NTSTATUS Status;
    if (Op == Rc95Wow64ClearEvent) return NtClearEvent(Handle);
    Output = A[Op == Rc95Wow64ReleaseSemaphore ? 2 : 1];
    if (Output)
    {
        Status = Wow64ProbeSyncOutput(Output, sizeof(Previous));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Op == Rc95Wow64SetEvent)
        Status = NtSetEvent(Handle, Output ? &Previous : NULL);
    else if (Op == Rc95Wow64ResetEvent)
        Status = NtResetEvent(Handle, Output ? &Previous : NULL);
    else if (Op == Rc95Wow64ReleaseMutant)
        Status = NtReleaseMutant(Handle, Output ? &Previous : NULL);
    else
    {
        if ((LONG)A[1] <= 0) return STATUS_INVALID_PARAMETER;
        Status = NtReleaseSemaphore(Handle, (LONG)A[1], Output ? &Previous : NULL);
    }
    if (NT_SUCCESS(Status) && Output)
        return Wow64WriteGuest(Output, &Previous, sizeof(Previous));
    return Status;
}

static NTSTATUS
Wow64SyncQuery(const ULONG *A, ULONG Op)
{
    union
    {
        EVENT_BASIC_INFORMATION Event;
        SEMAPHORE_BASIC_INFORMATION Semaphore;
        IO_COMPLETION_BASIC_INFORMATION Completion;
    } Info;
    ULONG Required = Op == Rc95Wow64QueryIoCompletion ? sizeof(Info.Completion) : sizeof(Info.Event);
    ULONG Returned = 0;
    HANDLE Handle = Wow64Handle(A[0]);
    NTSTATUS Status;

    if (A[1]) return STATUS_INVALID_INFO_CLASS;
    if (A[4] && !Rc95Wow64Disjoint(A[2], min(A[3], Required), A[4], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    if (A[3] != Required)
    {
        if (A[4])
        {
            Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
            if (!NT_SUCCESS(Status)) return Status;
        }
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (Op == Rc95Wow64QueryEvent)
        Status = NtQueryEvent(Handle, EventBasicInformation, &Info.Event, Required, &Returned);
    else if (Op == Rc95Wow64QuerySemaphore)
        Status = NtQuerySemaphore(Handle, SemaphoreBasicInformation, &Info.Semaphore, Required, &Returned);
    else
        Status = NtQueryIoCompletion(Handle, IoCompletionBasicInformation, &Info.Completion, Required, &Returned);
    if (!NT_SUCCESS(Status)) return Status;
    if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
    Status = Wow64WriteGuest(A[2], &Info, Required);
    if (!NT_SUCCESS(Status) || !A[4]) return Status;
    return Wow64WriteGuest(A[4], &Returned, sizeof(Returned));
}

/* Timer callbacks require guest APC delivery, not a native function
 * pointer. Only the explicitly callback-free timer contract is accepted. */
static NTSTATUS
Wow64TimerChange(const ULONG *A, ULONG Op)
{
    BOOLEAN Previous = FALSE;
    ULONG Output = A[Op == Rc95Wow64SetTimer ? 6 : 1];
    LARGE_INTEGER DueTime;
    NTSTATUS Status, Copy;
    if (Op == Rc95Wow64SetTimer)
    {
        if (A[2] || A[3]) return STATUS_NOT_SUPPORTED;
        if (A[4] > TRUE || (LONG)A[5] < 0) return STATUS_INVALID_PARAMETER;
        if (Output && !Rc95Wow64Disjoint(A[1], sizeof(DueTime), Output, sizeof(Previous)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ReadGuest(A[1], &DueTime, sizeof(DueTime));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Output)
    {
        Status = Wow64ProbeSyncOutput(Output, sizeof(Previous));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Op == Rc95Wow64SetTimer)
        Status = NtSetTimer(Wow64Handle(A[0]), &DueTime, NULL, NULL,
                            (BOOLEAN)A[4], (LONG)A[5], Output ? &Previous : NULL);
    else
        Status = NtCancelTimer(Wow64Handle(A[0]), Output ? &Previous : NULL);
    if (NT_SUCCESS(Status) && Output)
    {
        Copy = Wow64WriteGuest(Output, &Previous, sizeof(Previous));
        if (!NT_SUCCESS(Copy)) return Copy;
    }
    return Status;
}

static NTSTATUS
Wow64QueryMutexTimer(const ULONG *A, ULONG Op)
{
    union
    {
        RC95_WOW64_MUTANT_BASIC32 Mutant;
        RC95_WOW64_TIMER_BASIC32 Timer;
    } Guest;
    MUTANT_BASIC_INFORMATION Mutant;
    TIMER_BASIC_INFORMATION Timer;
    ULONG Returned = 0, Required = Op == Rc95Wow64QueryMutant ?
                                    sizeof(Guest.Mutant) : sizeof(Guest.Timer);
    NTSTATUS Status;
    if (A[1]) return STATUS_INVALID_INFO_CLASS;
    if (A[4] && !Rc95Wow64Disjoint(A[2], min(A[3], Required), A[4], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    if (A[3] != Required)
    {
        if (A[4])
        {
            Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
            if (!NT_SUCCESS(Status)) return Status;
        }
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    RtlZeroMemory(&Guest, sizeof(Guest));
    if (Op == Rc95Wow64QueryMutant)
    {
        Status = NtQueryMutant(Wow64Handle(A[0]), MutantBasicInformation,
                               &Mutant, sizeof(Mutant), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != sizeof(Mutant)) return STATUS_INFO_LENGTH_MISMATCH;
        Guest.Mutant.CurrentCount = Mutant.CurrentCount;
        Guest.Mutant.OwnedByCaller = Mutant.OwnedByCaller;
        Guest.Mutant.AbandonedState = Mutant.AbandonedState;
    }
    else
    {
        Status = NtQueryTimer(Wow64Handle(A[0]), TimerBasicInformation,
                              &Timer, sizeof(Timer), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != sizeof(Timer)) return STATUS_INFO_LENGTH_MISMATCH;
        Guest.Timer.TimeRemaining = Timer.TimeRemaining.QuadPart;
        Guest.Timer.SignalState = Timer.SignalState;
    }
    Status = Wow64WriteGuest(A[2], &Guest, Required);
    if (!NT_SUCCESS(Status) || !A[4]) return Status;
    return Wow64WriteGuest(A[4], &Required, sizeof(Required));
}

/* A signal-and-wait is atomic in the native object manager. Do not split
 * it to emulate guest APC delivery; only nonalertable operation is supported. */
static NTSTATUS
Wow64SignalAndWait(const ULONG *A)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    if (A[2]) return STATUS_NOT_SUPPORTED;
    if (A[3])
    {
        Status = Wow64ReadGuest(A[3], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }
    return NtSignalAndWaitForSingleObject(Wow64Handle(A[0]), Wow64Handle(A[1]),
                                          FALSE, A[3] ? &Timeout : NULL);
}

static NTSTATUS
Wow64NativeTime(const ULONG *A, ULONG Op)
{
    LARGE_INTEGER Counter, Frequency;
    ULONG Minimum, Maximum, Actual;
    NTSTATUS Status, Copy;
    if (Op == Rc95Wow64QuerySystemTime || Op == Rc95Wow64QueryPerformanceCounter)
    {
        if (Op == Rc95Wow64QueryPerformanceCounter && A[1] &&
            !Rc95Wow64Disjoint(A[0], sizeof(Counter), A[1], sizeof(Frequency)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ProbeSyncOutput(A[0], sizeof(Counter));
        if (!NT_SUCCESS(Status)) return Status;
        if (Op == Rc95Wow64QueryPerformanceCounter && A[1])
        {
            Status = Wow64ProbeSyncOutput(A[1], sizeof(Frequency));
            if (!NT_SUCCESS(Status)) return Status;
        }
        Status = Op == Rc95Wow64QuerySystemTime ? NtQuerySystemTime(&Counter) :
                 NtQueryPerformanceCounter(&Counter, A[1] ? &Frequency : NULL);
        if (!NT_SUCCESS(Status)) return Status;
        Copy = Wow64WriteGuest(A[0], &Counter, sizeof(Counter));
        if (!NT_SUCCESS(Copy)) return Copy;
        if (Op == Rc95Wow64QueryPerformanceCounter && A[1])
        {
            Copy = Wow64WriteGuest(A[1], &Frequency, sizeof(Frequency));
            if (!NT_SUCCESS(Copy)) return Copy;
        }
        return Status;
    }
    if (Op == Rc95Wow64SetTimerResolution)
    {
        if (A[1] > TRUE) return STATUS_INVALID_PARAMETER;
        Status = Wow64ProbeSyncOutput(A[2], sizeof(Actual));
        if (!NT_SUCCESS(Status)) return Status;
        Status = NtSetTimerResolution(A[0], (BOOLEAN)A[1], &Actual);
        if (NT_SUCCESS(Status) || Status == STATUS_TIMER_RESOLUTION_NOT_SET)
        {
            Copy = Wow64WriteGuest(A[2], &Actual, sizeof(Actual));
            if (!NT_SUCCESS(Copy)) return Copy;
        }
        return Status;
    }
    if (!Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[1], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[2], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(A[1], sizeof(ULONG), A[2], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(A[0], sizeof(Minimum));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(A[1], sizeof(Maximum));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(A[2], sizeof(Actual));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryTimerResolution(&Minimum, &Maximum, &Actual);
    if (!NT_SUCCESS(Status)) return Status;
    Copy = Wow64WriteGuest(A[0], &Minimum, sizeof(Minimum));
    if (!NT_SUCCESS(Copy)) return Copy;
    Copy = Wow64WriteGuest(A[1], &Maximum, sizeof(Maximum));
    if (!NT_SUCCESS(Copy)) return Copy;
    return Wow64WriteGuest(A[2], &Actual, sizeof(Actual));
}

static NTSTATUS
Wow64WaitMultiple(const ULONG *A)
{
    ULONG Slots[WOW_WAIT_LIMIT], i;
    HANDLE Handles[WOW_WAIT_LIMIT];
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (!A[0] || A[0] > WOW_WAIT_LIMIT || A[2] > WaitAny || A[3] > TRUE)
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ReadGuest(A[1], Slots, A[0] * sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    for (i = 0; i < A[0]; ++i) Handles[i] = Wow64Handle(Slots[i]);
    if (A[4])
    {
        Status = Wow64ReadGuest(A[4], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }
    return NtWaitForMultipleObjects(A[0], Handles, (WAIT_TYPE)A[2],
                                    (BOOLEAN)A[3], A[4] ? &Timeout : NULL);
}

static NTSTATUS
Wow64RemoveCompletion(const ULONG *A)
{
    PVOID Key = NULL, Context = NULL;
    ULONG Key32, Context32;
    IO_STATUS_BLOCK Io;
    RC95_WOW64_IOSB32 Guest;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (!Rc95Wow64Disjoint(A[1], sizeof(ULONG), A[2], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(A[1], sizeof(ULONG), A[3], sizeof(Guest)) ||
        !Rc95Wow64Disjoint(A[2], sizeof(ULONG), A[3], sizeof(Guest)))
        return STATUS_INVALID_PARAMETER;
    if (A[4])
    {
        Status = Wow64ReadGuest(A[4], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = Wow64ProbeSyncOutput(A[1], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(A[2], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(A[3], sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Io, sizeof(Io));
    Status = NtRemoveIoCompletion(Wow64Handle(A[0]), &Key, &Context, &Io,
                                  A[4] ? &Timeout : NULL);
    /* TIMEOUT and USER_APC are nonnegative, but neither dequeues a packet. */
    if (Status != STATUS_SUCCESS) return Status;
    /* Completion keys/contexts are opaque values, not handles or user
     * addresses. Reject a mixed native packet rather than truncate it. */
    if ((ULONG_PTR)Key > MAXULONG || (ULONG_PTR)Context > MAXULONG ||
        Io.Information > MAXULONG) return STATUS_INTEGER_OVERFLOW;
    Key32 = PtrToUlong(Key);
    Context32 = PtrToUlong(Context);
    Guest.Status = (ULONG)Io.Status;
    Guest.Information = (ULONG)Io.Information;
    Status = Wow64WriteGuest(A[1], &Key32, sizeof(Key32));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64WriteGuest(A[2], &Context32, sizeof(Context32));
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64WriteGuest(A[3], &Guest, sizeof(Guest));
}
#endif
