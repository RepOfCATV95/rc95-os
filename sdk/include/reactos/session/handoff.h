/*
 * PROJECT:    RC95-OS Session Manager
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Console device handoff orchestration and rollback
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>
#include <reactos/session/consoleroute.h>

/* Each operation reports TRUE only after completion, including I/O drain.
 * Restore/Discard must be safe even after a partially failed operation. */
typedef struct _RC95_HANDOFF_OPERATIONS
{
    int (*PrepareTarget)(void *, uint32_t);
    int (*QuiesceSource)(void *, uint32_t);
    int (*ActivateTarget)(void *, uint32_t);
    int (*DiscardTarget)(void *, uint32_t);
    int (*RestoreSource)(void *, uint32_t);
    int (*Begin)(void *, uint32_t, uint32_t, uint32_t *);
    int (*Complete)(void *, uint32_t, int);
    void (*Abandon)(void *, uint32_t);
} RC95_HANDOFF_OPERATIONS;

enum RC95_HANDOFF_RESULT
{
    Rc95HandoffSuccess,
    Rc95HandoffRejected,
    Rc95HandoffRolledBack,
    Rc95HandoffDetached
};

/* Prepare must not acquire physical devices or activate an application
 * desktop. Once Begin succeeds the outgoing route is unpublished. Commit
 * happens only after both physical devices and the secure target desktop
 * have been activated. On incomplete recovery do not publish either route. */
static __inline enum RC95_HANDOFF_RESULT
Rc95ExecuteHandoff(const RC95_HANDOFF_OPERATIONS *Ops, void *Context,
                   uint32_t Source, uint32_t Target)
{
    uint32_t Cookie = 0;
    int TargetClean, SourceRestored;

    if (!Ops || !Ops->PrepareTarget || !Ops->QuiesceSource ||
        !Ops->ActivateTarget || !Ops->DiscardTarget || !Ops->RestoreSource ||
        !Ops->Begin || !Ops->Complete || !Ops->Abandon ||
        Source == Target || !Ops->PrepareTarget(Context, Target))
        return Rc95HandoffRejected;

    if (!Ops->Begin(Context, Source, Target, &Cookie))
        return Rc95HandoffRejected;

    /* First isolated console attachment has no physical source. Do not
     * invoke a source endpoint (or attempt to restore a nonexistent one). */
    if (Source == RC95_CONSOLE_NONE)
    {
        if (Ops->ActivateTarget(Context, Target) &&
            Ops->Complete(Context, Cookie, 1))
            return Rc95HandoffSuccess;
        if (Ops->DiscardTarget(Context, Target) &&
            Ops->Complete(Context, Cookie, 0))
            return Rc95HandoffRolledBack;
        Ops->Abandon(Context, Cookie);
        return Rc95HandoffDetached;
    }

    if (Ops->QuiesceSource(Context, Source))
    {
        if (Ops->ActivateTarget(Context, Target) &&
            Ops->Complete(Context, Cookie, 1))
            return Rc95HandoffSuccess;
        TargetClean = Ops->DiscardTarget(Context, Target);
    }
    else
        TargetClean = 1; /* Target never attempted to own the devices. */

    SourceRestored = TargetClean && Ops->RestoreSource(Context, Source);
    if (SourceRestored && Ops->Complete(Context, Cookie, 0))
        return Rc95HandoffRolledBack;

    /* Source is not safely restored, or a session vanished during transfer.
     * Abandoning this generation invalidates the transaction without publishing a stale owner. */
    Ops->Abandon(Context, Cookie);
    return Rc95HandoffDetached;
}
