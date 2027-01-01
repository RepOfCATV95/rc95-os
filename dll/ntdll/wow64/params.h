/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bounded packing of normalized guest process parameters
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_PARAMS_H
#define RC95_WOW64_PARAMS_H
#include <reactos/rc95wow64.h>
#include <string.h>

typedef struct
{
    uint8_t *Buffer;
    uint32_t Base, Capacity, Used;
} WOW_PARAM_PACKER;

RC95_WOW64_INLINE int WowParamsInit(WOW_PARAM_PACKER *p, void *buffer, uint32_t base, uint32_t capacity)
{
    if (capacity < sizeof(RC95_WOW64_PARAMS32) || !Rc95Wow64GuestRange(base, capacity)) return 0;
    p->Buffer = buffer; p->Base = base; p->Capacity = capacity; p->Used = sizeof(RC95_WOW64_PARAMS32);
    memset(buffer, 0, capacity);
    return 1;
}
RC95_WOW64_INLINE int WowParamsString(WOW_PARAM_PACKER *p, RC95_WOW64_NAME32 *out,
                                     const void *source, uint16_t length, uint16_t maximum, int text)
{
    uint32_t space;
    if (length > maximum || (text && ((length | maximum) & 1)) ||
        (length && !source) || (maximum && !source)) return 0;
    if (!source) return 1;
    space = maximum;
    if (text && space < (uint32_t)length + 2) space = (uint32_t)length + 2;
    if (space > UINT16_MAX || space > p->Capacity - p->Used) return 0;
    if (!space) return 1;
    if (length) memcpy(p->Buffer + p->Used, source, length);
    out->Length = length; out->MaximumLength = (uint16_t)space;
    out->Buffer = p->Base + p->Used;
    /* A binary RuntimeData string may have an odd byte count. */
    space = (space + 1u) & ~1u;
    if (space > p->Capacity - p->Used) return 0;
    p->Used += space;
    return 1;
}
RC95_WOW64_INLINE int WowParamsEnvironment(WOW_PARAM_PACKER *p, RC95_WOW64_PARAMS32 *out,
                                          const uint16_t *environment, uint32_t bytes)
{
    uint32_t units, i, length;
    if (!environment) return 1;
    if (bytes < 2 || (bytes & 1)) return 0;
    units = bytes / 2;
    /* Empty native environment blocks may contain a single terminator. */
    if (!environment[0]) length = 4;
    else
    {
        for (i = 1; i < units; ++i)
            if (!environment[i] && !environment[i - 1]) break;
        if (i == units) return 0;
        length = (i + 1u) * 2u;
    }
    if (length > p->Capacity - p->Used) return 0;
    if (environment[0]) memcpy(p->Buffer + p->Used, environment, length);
    out->Environment = p->Base + p->Used;
    out->EnvironmentSize = length;
    p->Used += length;
    return 1;
}
#endif
