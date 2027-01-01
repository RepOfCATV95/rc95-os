/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Guest FLS bitmap and bounded callback frame regression
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include "../fls.h"

int main(void)
{
    unsigned i;
    uint32_t bitmap[4] = {1, 0, 0, 0};
    WOW_FLS_FREE_RESULT frame = {0};
    assert(sizeof(frame) == 140);
    assert(!WowFlsAllocated(bitmap, 0));
    for (i = 1; i < WOW_FLS_COUNT; ++i)
    {
        assert(WowFlsAllocate(bitmap) == i);
        assert(WowFlsAllocated(bitmap, i));
    }
    assert(WowFlsAllocate(bitmap) == UINT32_MAX);
    assert(!WowFlsAllocated(bitmap, UINT32_MAX));
    WowFlsRelease(bitmap, 64);
    assert(!WowFlsAllocated(bitmap, 64));
    assert(WowFlsAllocate(bitmap) == 64);
    WowFlsRelease(bitmap, 0);
    WowFlsRelease(bitmap, WOW_FLS_COUNT);
    assert(bitmap[0] == UINT32_MAX);
    assert(WowFlsAppend(&frame, 1234) && frame.Count == 0);
    frame.Routine = 0x123456;
    assert(WowFlsAppend(&frame, 0) && frame.Count == 0);
    for (i = 1; i <= WOW_FLS_FREE_LIMIT; ++i)
        assert(WowFlsAppend(&frame, i));
    assert(frame.Count == WOW_FLS_FREE_LIMIT);
    assert(!WowFlsAppend(&frame, 100));
    assert(frame.Value[32] == 33);
    puts("WOW64 FLS allocation and callback capture passed");
    return 0;
}
