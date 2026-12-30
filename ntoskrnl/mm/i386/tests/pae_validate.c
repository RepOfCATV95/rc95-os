/*
 * PROJECT:    RC95-OS Kernel tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate PAE physical range and large page arithmetic
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t ULONGLONG;
typedef uint32_t ULONG;
typedef int BOOLEAN;
#include "../../../include/internal/i386/paevalidate.h"

int main(void)
{
    assert(MiPaeLimitFromBits(31) == (1ULL << 32));
    assert(MiPaeLimitFromBits(36) == (1ULL << 36));
    assert(MiPaeLimitFromBits(52) == (1ULL << 38));
    assert(MiPaePhysicalRangeFits(0x100000000ULL, 4096, MiPaeLimitFromBits(36)));
    assert(MiPaePhysicalRangeFits((1ULL << 36) - 4096, 4096, 1ULL << 36));
    assert(!MiPaePhysicalRangeFits((1ULL << 36) - 4096, 4097, 1ULL << 36));
    assert(!MiPaePhysicalRangeFits(1ULL << 38, 1, 1ULL << 38));
    assert(!MiPaePhysicalRangeFits(0, 0, 1ULL << 38));
    /* 64-bit PFN above 4GiB, with bit 12 (large-page PAT) set. */
    assert(MiPaeLargePagePhysical(0x100001, 0xc0123456) == 0x100123456ULL);
    assert(MiPaeLargePagePhysical(0x100000, 0xc01fffff) == 0x1001fffffULL);
    puts("PAE physical arithmetic tests passed");
    return 0;
}
