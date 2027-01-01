/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Private hibernation processor rendezvous policy
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

typedef enum _POP_HIBER_CPU_PHASE
{
    PopHiberCpuPending,
    PopHiberCpuReady,
    PopHiberCpuParked,
    PopHiberCpuRestored,
    PopHiberCpuInterruptsReady,
    PopHiberCpuExited,
    PopHiberCpuFailed
} POP_HIBER_CPU_PHASE;

/*
 * This implementation uses the kernel's existing single-group processor
 * numbering and a BSP at index zero. Refuse sparse or inconsistent masks
 * rather than omit a CPU from the snapshot.
 */
static __inline BOOLEAN
PopHiberValidateProcessorSet(ULONG Count, ULONGLONG ActiveMask, ULONG Limit)
{
    ULONGLONG Expected;

    if (!Count || Count > Limit || Count > 64)
        return FALSE;

    Expected = Count == 64 ? ~0ULL : (1ULL << Count) - 1ULL;
    return ActiveMask == Expected;
}

/* Each processor publishes its phase only after writing its state. */
static __inline BOOLEAN
PopHiberCpuReachedPhase(LONG Observed, POP_HIBER_CPU_PHASE Required)
{
    return Observed == (LONG)Required;
}


/* Restored processors must not return to scheduling until all local
 * interrupt state is staged, then all local timers/LVTs are activated,
 * and finally the BSP has restored the shared I/O routes. */
typedef enum _POP_HIBER_RESTART_PHASE
{
    PopHiberRestartNone,
    PopHiberRestartStaging,
    PopHiberRestartActivate,
    PopHiberRestartReleased,
    PopHiberRestartFailed
} POP_HIBER_RESTART_PHASE;

static __inline BOOLEAN
PopHiberCanSchedule(LONG RestartPhase, LONG CpuPhase)
{
    return RestartPhase == PopHiberRestartReleased &&
           CpuPhase == PopHiberCpuInterruptsReady;
}
