/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Host-side validation of the kernel hibernation CPU policy
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <stdint.h>
#include <stdio.h>

typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int32_t LONG;
typedef int BOOLEAN;
#define TRUE 1
#define FALSE 0

#include "../../../../ntoskrnl/po/hibersmp.h"

#define CHECK(X) do { if (!(X)) { puts("Failed: " #X); return 1; } } while (0)

int main(void)
{
    ULONG Count;
    for (Count = 1; Count <= 64; ++Count)
    {
        ULONGLONG Mask = Count == 64 ? UINT64_MAX : (UINT64_C(1) << Count) - 1;
        CHECK(PopHiberValidateProcessorSet(Count, Mask, 64));
        CHECK(!PopHiberValidateProcessorSet(Count, Mask & ~UINT64_C(1), 64));
        if (Count < 64)
            CHECK(!PopHiberValidateProcessorSet(Count, Mask | (UINT64_C(1) << Count), 64));
    }

    CHECK(!PopHiberValidateProcessorSet(0, 0, 64));
    CHECK(!PopHiberValidateProcessorSet(2, 5, 64));
    CHECK(!PopHiberValidateProcessorSet(33, UINT64_MAX, 32));
    CHECK(!PopHiberValidateProcessorSet(65, UINT64_MAX, 128));

    CHECK(PopHiberCpuReachedPhase(PopHiberCpuReady, PopHiberCpuReady));
    CHECK(PopHiberCpuReachedPhase(PopHiberCpuParked, PopHiberCpuParked));
    CHECK(!PopHiberCpuReachedPhase(PopHiberCpuPending, PopHiberCpuParked));
    CHECK(!PopHiberCpuReachedPhase(PopHiberCpuReady, PopHiberCpuParked));
    CHECK(!PopHiberCpuReachedPhase(PopHiberCpuFailed, PopHiberCpuParked));
    CHECK(!PopHiberCpuReachedPhase(PopHiberCpuExited, PopHiberCpuParked));

    CHECK(!PopHiberCanSchedule(PopHiberRestartNone,PopHiberCpuParked));
    CHECK(!PopHiberCanSchedule(PopHiberRestartStaging,PopHiberCpuRestored));
    CHECK(!PopHiberCanSchedule(PopHiberRestartActivate,PopHiberCpuInterruptsReady));
    CHECK(!PopHiberCanSchedule(PopHiberRestartFailed,PopHiberCpuInterruptsReady));
    CHECK(!PopHiberCanSchedule(PopHiberRestartReleased,PopHiberCpuRestored));
    CHECK(PopHiberCanSchedule(PopHiberRestartReleased,PopHiberCpuInterruptsReady));
    puts("Hibernation processor-set and rendezvous-phase tests passed");
    return 0;
}
