/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bounded guest FLS slots and private free-callback frame
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_FLS_H
#define RC95_WOW64_FLS_H
#include "tls.h"

#define WOW_FLS_COUNT 128u
#define WOW_FLS_FREE_LIMIT 33u
typedef struct
{
    uint32_t Count, Routine, Value[WOW_FLS_FREE_LIMIT];
} WOW_FLS_FREE_RESULT;

RC95_WOW64_INLINE int
WowFlsAllocated(void *bitmap, uint32_t index)
{
    uint8_t *bits = (uint8_t *)bitmap;
    return index && index < WOW_FLS_COUNT &&
           (bits[index / 8] & (1u << (index % 8)));
}
RC95_WOW64_INLINE uint32_t
WowFlsAllocate(void *bitmap)
{
    uint8_t *bits = (uint8_t *)bitmap;
    uint32_t index;
    for (index = 1; index < WOW_FLS_COUNT; ++index)
    {
        if (!WowFlsAllocated(bitmap, index))
        {
            bits[index / 8] |= (uint8_t)(1u << (index % 8));
            return index;
        }
    }
    return UINT32_MAX;
}
RC95_WOW64_INLINE void
WowFlsRelease(void *bitmap, uint32_t index)
{
    uint8_t *bits = (uint8_t *)bitmap;
    if (index && index < WOW_FLS_COUNT)
        bits[index / 8] &= (uint8_t)~(1u << (index % 8));
}
RC95_WOW64_INLINE int
WowFlsAppend(WOW_FLS_FREE_RESULT *frame, uint32_t value)
{
    if (!frame->Routine || !value) return 1;
    if (frame->Count >= WOW_FLS_FREE_LIMIT) return 0;
    frame->Value[frame->Count++] = value;
    return 1;
}
#endif
