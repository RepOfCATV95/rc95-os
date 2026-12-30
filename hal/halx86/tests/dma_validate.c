/*
 * PROJECT:    RC95-OS HAL tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    DMA range and scatter/gather sizing regressions
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef uint64_t ULONGLONG;
typedef uint32_t ULONG;
typedef int BOOLEAN;
#define PAGE_SIZE 4096u
#define PAGE_SHIFT 12u
#include "../generic/dmavalidate.h"

int main(void)
{
    /* Inclusive DMA limits must work even if the signed LARGE_INTEGER is -1. */
    assert(HalpDmaRangeFits(0xfffff000ULL, 4096, UINT32_MAX));
    assert(!HalpDmaRangeFits(0xfffff000ULL, 4097, UINT32_MAX));
    assert(HalpDmaRangeFits(0x100000000ULL, 4096, UINT64_MAX));
    assert(!HalpDmaRangeFits(0x100000000ULL, 4096, UINT32_MAX));
    assert(HalpDmaRangeFits(UINT64_MAX, 1, UINT64_MAX));
    assert(!HalpDmaRangeFits(UINT64_MAX, 2, UINT64_MAX));
    assert(!HalpDmaRangeFits(0, 0, UINT64_MAX));

    assert(HalpDmaSpanPages(0, 4096) == 1);
    assert(HalpDmaSpanPages(4095, 2) == 2);
    assert(HalpDmaSpanPages(4095, 1024 * 1024) == 257);
    assert(HalpDmaSpanPages(4095, UINT32_MAX) == 1048577);
    assert(HalpDmaSpanPages(0, 0) == 0);
    assert(HalpDmaSubrangeFits(128, 512, 640));
    assert(!HalpDmaSubrangeFits(128, 513, 640));
    assert(!HalpDmaSubrangeFits(UINT64_MAX, 1, UINT32_MAX));
    puts("HAL DMA validation tests passed");
    return 0;
}
