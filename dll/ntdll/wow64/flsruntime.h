/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Guest thread FLS lifecycle and callback capture
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_FLS_RUNTIME_H
#define RC95_WOW64_FLS_RUNTIME_H

/* The fiber APIs are not implemented: each guest thread has one FLS
 * context. Keep private data in the arena, separate from TLS and guest
 * PEB/TEB fields whose native layouts are not established here. */
static PULONG WowFlsValues(WOW_RUN *Run)
{
    return (PULONG)(Run->Arena + WOW_FLS_OFFSET);
}
static PULONG WowFlsCallbacks(WOW_RUN *Run)
{
    return WowFlsValues(Run->Root) + WOW_FLS_COUNT;
}

/* Root SharedLock held by dispatch. The run-list lock protects other
 * threads' arenas from reclamation during capture/clear. */
static ULONG
WowDispatchFls(WOW_RUN *Run, ULONG Operation, const ULONG *A)
{
    PPEB32 Peb = UlongToPtr(Run->Environment.Peb);
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    PULONG Values = WowFlsValues(Run), Callbacks = WowFlsCallbacks(Run);
    ULONG Index = A[0], Offset;
    WOW_FLS_FREE_RESULT Frame;
    WOW_RUN *Other;

    if (Operation == Rc95Wow64FlsAlloc)
    {
        if (A[0] && !Rc95Wow64GuestRange(A[0], 1))
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, MAXULONG);
        Index = WowFlsAllocate(Peb->FlsBitmapBits);
        if (Index == MAXULONG)
            return WowWinError(Teb, ERROR_NO_MORE_ITEMS, MAXULONG);
        Callbacks[Index] = A[0];
        if (Peb->FlsHighIndex < Index) Peb->FlsHighIndex = Index;
        return Index;
    }
    if (!WowFlsAllocated(Peb->FlsBitmapBits, Index))
        return WowWinError(Teb, ERROR_INVALID_PARAMETER, 0);
    if (Operation == Rc95Wow64FlsGetValue)
    {
        Teb->LastErrorValue = ERROR_SUCCESS;
        return Values[Index];
    }
    if (Operation == Rc95Wow64FlsSetValue)
    {
        if (Run->FlsClosing)
            return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
        Values[Index] = A[1];
        return TRUE;
    }
    /* Only the actual caller's guest stack or SEH stack can receive the
     * private callback frame. Capture it before committing the free. */
    if (A[1] < PtrToUlong(Run->Arena))
        return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
    Offset = A[1] - PtrToUlong(Run->Arena);
    if ((Offset & 3) ||
        !((Offset >= WOW_STACK_OFFSET && Offset <= WOW_ARENA_SIZE - sizeof(Frame)) ||
          (Offset >= WOW_SEH_OFFSET && Offset <= WOW_GUARD_OFFSET - sizeof(Frame))))
        return WowWinError(Teb, ERROR_INVALID_PARAMETER, FALSE);
    RtlZeroMemory(&Frame, sizeof(Frame));
    Frame.Routine = Callbacks[Index];
    RtlAcquireSRWLockShared(&WowRunLock);
    _SEH2_TRY
    {
        for (Other = WowRuns; Other; Other = Other->Next)
            if (Other->Root == Run->Root &&
                !WowFlsAppend(&Frame, WowFlsValues(Other)[Index]))
                _SEH2_YIELD(return WowWinError(Teb, ERROR_NO_MORE_ITEMS, FALSE));
        RtlCopyMemory(UlongToPtr(A[1]), &Frame, sizeof(Frame));
        for (Other = WowRuns; Other; Other = Other->Next)
            if (Other->Root == Run->Root)
                WowFlsValues(Other)[Index] = 0;
        Callbacks[Index] = 0;
        WowFlsRelease(Peb->FlsBitmapBits, Index);
    }
    _SEH2_FINALLY { RtlReleaseSRWLockShared(&WowRunLock); }
    _SEH2_END;
    return TRUE;
}

/* Normal thread exit calls each still-allocated non-null callback once.
 * Clear the value under the shared lock before invoking guest code;
 * concurrent FlsFree and normal exit cannot both claim the same value. */
static VOID
WowFlsCleanup(WOW_RUN *Run, ULONG (NTAPI *Enter)(VOID))
{
    PPEB32 Peb = UlongToPtr(Run->Environment.Peb);
    PULONG Values = WowFlsValues(Run), Callbacks = WowFlsCallbacks(Run);
    PULONG Stack = (PULONG)(Run->Arena + WOW_ARENA_SIZE - 20);
    PULONG Target = (PULONG)(Run->Arena + WOW_GATE_STATE_OFFSET + WOW_GATE_ENTRY_TARGET);
    ULONG Index, Routine, Value;
    Run->FlsClosing = TRUE;
    for (Index = 1; Index < WOW_FLS_COUNT; ++Index)
    {
        RtlAcquireSRWLockExclusive(&Run->Root->SharedLock);
        Routine = WowFlsAllocated(Peb->FlsBitmapBits, Index) ? Callbacks[Index] : 0;
        Value = Values[Index];
        Values[Index] = 0;
        RtlReleaseSRWLockExclusive(&Run->Root->SharedLock);
        if (Routine && Value && !Run->Result.Faulted)
        {
            Stack[0] = PtrToUlong(Run->Arena) + WOW_GATE_RETURN32;
            Stack[1] = Value;
            Stack[2] = Stack[3] = 0;
            *Target = Routine;
            Enter();
        }
    }
}
#endif
