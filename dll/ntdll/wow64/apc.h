/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Cooperative guest Win32 APC queues and alertable waits
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_APC_H
#define RC95_WOW64_APC_H

/* Both Win32 and native guest queue calls target a controlled thread in
 * the current root. Access checks and thread identity are shared. */
static NTSTATUS
WowQueueGuestApc(WOW_RUN *Run, ULONG Thread, ULONG Routine, ULONG Arg1,
                 ULONG Arg2, ULONG Arg3, ULONG Count)
{
    HANDLE Handle = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(Thread), Duplicate = NULL;
    LARGE_INTEGER Poll;
    NTSTATUS Status;
    WOW_RUN *Target;
    THREAD_BASIC_INFORMATION Basic;
    OBJECT_BASIC_INFORMATION Object;
    WOW_APC *Apc;

    if (!Rc95Wow64GuestRange(Routine, 1)) return STATUS_INVALID_PARAMETER;
    if (Thread != MAXULONG - 1)
    {
        Status = NtDuplicateObject(NtCurrentProcess(), Handle, NtCurrentProcess(),
                                   &Duplicate, 0, 0, DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(Status)) return Status;
        Handle = Duplicate;
        Status = NtQueryObject(Handle, ObjectBasicInformation, &Object, sizeof(Object), NULL);
        if (NT_SUCCESS(Status) && !(Object.GrantedAccess & THREAD_SET_CONTEXT))
            Status = STATUS_ACCESS_DENIED;
        if (!NT_SUCCESS(Status))
        {
            NtClose(Duplicate);
            return Status;
        }
    }
    Status = NtQueryInformationThread(Handle, ThreadBasicInformation, &Basic, sizeof(Basic), NULL);
    if (!NT_SUCCESS(Status))
    {
        if (Duplicate) NtClose(Duplicate);
        return Status;
    }
    Poll.QuadPart = 0;
    RtlAcquireSRWLockExclusive(&WowRunLock);
    for (Target = WowRuns; Target; Target = Target->Next)
        if (Target->Root == Run->Root && Target->Teb == Basic.TebBaseAddress &&
            Target->Teb && Target->Teb->ClientId.UniqueThread == Basic.ClientId.UniqueThread &&
            NtWaitForSingleObject(Target->Thread, FALSE, &Poll) == STATUS_TIMEOUT) break;
    if (!Target) Status = STATUS_INVALID_HANDLE;
    else
    {
        /* Global membership lock pins Target, its own lock serializes queue
         * publication with native I/O completion workers and guest pops. */
        if (!WowLockLiveApcQueue(Target))
        {
            RtlReleaseSRWLockExclusive(&WowRunLock);
            if (Duplicate) NtClose(Duplicate);
            return STATUS_THREAD_IS_TERMINATING;
        }
        if (Target->ApcCount + Target->ApcReserved >= WOW_APC_LIMIT) Status = STATUS_QUOTA_EXCEEDED;
        else
        {
            Apc = &Target->Apcs[Target->ApcCount++];
            Apc->Routine = Routine;
            Apc->Argument = Arg1;
            Apc->Argument2 = Arg2;
            Apc->Argument3 = Arg3;
            Apc->Count = Count;
            NtSetEvent(Target->ApcEvent, NULL);
            Status = STATUS_SUCCESS;
        }
        RtlReleaseSRWLockExclusive(&Target->ApcLock);
    }
    RtlReleaseSRWLockExclusive(&WowRunLock);
    if (Duplicate) NtClose(Duplicate);
    return Status;
}

/* Include the cooperative APC notification event in guest alertable
 * WaitAny without changing the caller's returned wait/abandoned index.
 * Multi-object WaitAll cannot be emulated by adding an APC event. */
static NTSTATUS
WowNativeAlertable(WOW_RUN *Run, ULONG Op, const ULONG *A)
{
    HANDLE Handles[64];
    ULONG Slots[63], Count = 0, i, TimeoutAddress;
    LARGE_INTEGER Timeout, Poll;
    PLARGE_INTEGER Deadline = NULL;
    NTSTATUS Status;

    Handles[0] = Run->ApcEvent;
    if (Op == Rc95Wow64TestAlert)
    {
        Poll.QuadPart = 0;
        return NtWaitForSingleObject(Handles[0], FALSE, &Poll) == STATUS_SUCCESS ?
               STATUS_USER_APC : NtTestAlert();
    }
    if (Op == Rc95Wow64DelayExecution)
    {
        if (A[0] != TRUE || !A[1]) return STATUS_INVALID_PARAMETER;
        TimeoutAddress = A[1];
    }
    else if (Op == Rc95Wow64Wait)
    {
        if (A[1] != TRUE) return STATUS_INVALID_PARAMETER;
        Count = 1;
        Handles[1] = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]);
        TimeoutAddress = A[2];
    }
    else
    {
        if (!A[0] || A[0] > 64 || A[2] > WaitAny || A[3] != TRUE)
            return STATUS_INVALID_PARAMETER;
        if (A[0] > 63 || (A[2] == WaitAll && A[0] != 1)) return STATUS_NOT_SUPPORTED;
        Count = A[0];
        if (!Rc95Wow64GuestRange(A[1], Count * sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
        RtlCopyMemory(Slots, UlongToPtr(A[1]), Count * sizeof(ULONG));
        for (i = 0; i < Count; ++i)
            Handles[i + 1] = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(Slots[i]);
        TimeoutAddress = A[4];
    }
    if (TimeoutAddress)
    {
        if (!Rc95Wow64GuestRange(TimeoutAddress, sizeof(Timeout))) return STATUS_ACCESS_VIOLATION;
        RtlCopyMemory(&Timeout, UlongToPtr(TimeoutAddress), sizeof(Timeout));
        Deadline = &Timeout;
    }
    Status = NtWaitForMultipleObjects(Count + 1, Handles, WaitAny, TRUE, Deadline);
    if (Status == STATUS_WAIT_0) return STATUS_USER_APC;
    if (Op == Rc95Wow64DelayExecution && Status == STATUS_TIMEOUT) return STATUS_SUCCESS;
    if ((Status > STATUS_WAIT_0 && Status <= (NTSTATUS)(STATUS_WAIT_0 + Count)) ||
        (Status > STATUS_ABANDONED_WAIT_0 && Status <= (NTSTATUS)(STATUS_ABANDONED_WAIT_0 + Count)))
        --Status;
    return Status;
}

static ULONG
WowDispatchApc(WOW_RUN *Run, ULONG Op, const ULONG *A)
{
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    HANDLE Handles[2];
    LARGE_INTEGER Timeout;
    ULONG Milliseconds;
    NTSTATUS Status;
    BOOL Alertable;

    if (Op == Rc95Wow64QueueUserApc)
    {
        Status = WowQueueGuestApc(Run, A[1], A[0], A[2], 0, 0, 1);
        return NT_SUCCESS(Status) ? 1 : WowWinStatus(Teb, Status, 0);
    }
    if (Op == Rc95Wow64PopApc)
    {
        ULONG Result = 0;
        if (!Rc95Wow64GuestRange(A[0], sizeof(WOW_APC))) return 0;
        RtlAcquireSRWLockExclusive(&Run->ApcLock);
        _SEH2_TRY
        {
            if (Run->ApcCount)
            {
                RtlCopyMemory(UlongToPtr(A[0]), &Run->Apcs[0], sizeof(WOW_APC));
                --Run->ApcCount;
                RtlMoveMemory(Run->Apcs, Run->Apcs + 1, Run->ApcCount * sizeof(WOW_APC));
                if (!Run->ApcCount) NtClearEvent(Run->ApcEvent);
                Result = 1;
            }
        }
        _SEH2_FINALLY { RtlReleaseSRWLockExclusive(&Run->ApcLock); }
        _SEH2_END;
        return Result;
    }

    Milliseconds = A[Op == Rc95Wow64SleepEx ? 0 : 1];
    Alertable = A[Op == Rc95Wow64SleepEx ? 1 : 2] != 0;
    Timeout.QuadPart = -(LONGLONG)Milliseconds * 10000;
    if (Op == Rc95Wow64SleepEx)
    {
        if (Alertable)
        {
            Status = NtWaitForSingleObject(Run->ApcEvent, FALSE,
                                           Milliseconds == INFINITE ? NULL : &Timeout);
            if (Status == STATUS_SUCCESS) return WAIT_IO_COMPLETION;
        }
        else
        {
            if (Milliseconds == INFINITE) Timeout.QuadPart = -0x7fffffffffffffffLL;
            Status = NtDelayExecution(FALSE, &Timeout);
        }
        return NT_SUCCESS(Status) ? 0 : WowWinStatus(Teb, Status, WAIT_FAILED);
    }

    Handles[0] = Run->ApcEvent;
    Handles[1] = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]);
    if (Alertable)
    {
        Status = NtWaitForMultipleObjects(2, Handles, WaitAny, FALSE,
                                          Milliseconds == INFINITE ? NULL : &Timeout);
        if (Status == STATUS_WAIT_0) return WAIT_IO_COMPLETION;
        if (Status == STATUS_WAIT_0 + 1 || Status == STATUS_ABANDONED_WAIT_0 + 1) --Status;
    }
    else Status = NtWaitForSingleObject(Handles[1], FALSE, Milliseconds == INFINITE ? NULL : &Timeout);
    return NT_SUCCESS(Status) ? (ULONG)Status : WowWinStatus(Teb, Status, WAIT_FAILED);
}
#endif
