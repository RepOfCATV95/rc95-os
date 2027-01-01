/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Cooperative guest Win32 APC queues and alertable waits
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_APC_H
#define RC95_WOW64_APC_H

static ULONG
WowDispatchApc(WOW_RUN *Run, ULONG Op, const ULONG *A)
{
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    HANDLE Handles[2];
    LARGE_INTEGER Timeout, Poll;
    ULONG Milliseconds;
    NTSTATUS Status;
    WOW_RUN *Target;
    THREAD_BASIC_INFORMATION Basic;
    OBJECT_BASIC_INFORMATION Object;
    BOOL Alertable;
    WOW_APC *Apc;

    if (Op == Rc95Wow64QueueUserApc)
    {
        if (!Rc95Wow64GuestRange(A[0], 1))
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, 0);
        Handles[0] = (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[1]);
        if (A[1] != MAXULONG - 1)
        {
            Status = NtQueryObject(Handles[0], ObjectBasicInformation, &Object, sizeof(Object), NULL);
            if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, 0);
            if (!(Object.GrantedAccess & THREAD_SET_CONTEXT))
                return WowWinError(Teb, ERROR_ACCESS_DENIED, 0);
        }
        Status = NtQueryInformationThread(Handles[0], ThreadBasicInformation, &Basic, sizeof(Basic), NULL);
        if (!NT_SUCCESS(Status)) return WowWinStatus(Teb, Status, 0);
        Poll.QuadPart = 0;
        RtlAcquireSRWLockExclusive(&WowRunLock);
        for (Target = WowRuns; Target; Target = Target->Next)
            if (Target->Root == Run->Root && Target->Teb == Basic.TebBaseAddress &&
                Target->Teb && Target->Teb->ClientId.UniqueThread == Basic.ClientId.UniqueThread &&
                NtWaitForSingleObject(Target->Thread, FALSE, &Poll) == STATUS_TIMEOUT) break;
        if (!Target) Status = STATUS_INVALID_HANDLE;
        else if (Target->ApcCount == WOW_APC_LIMIT) Status = STATUS_QUOTA_EXCEEDED;
        else
        {
            Apc = &Target->Apcs[Target->ApcCount++];
            Apc->Routine = A[0];
            Apc->Argument = A[2];
            NtSetEvent(Target->ApcEvent, NULL);
            Status = STATUS_SUCCESS;
        }
        RtlReleaseSRWLockExclusive(&WowRunLock);
        return NT_SUCCESS(Status) ? 1 : WowWinStatus(Teb, Status, 0);
    }
    if (Op == Rc95Wow64PopApc)
    {
        ULONG Result = 0;
        if (!Rc95Wow64GuestRange(A[0], sizeof(WOW_APC))) return 0;
        RtlAcquireSRWLockExclusive(&WowRunLock);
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
        _SEH2_FINALLY { RtlReleaseSRWLockExclusive(&WowRunLock); }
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
