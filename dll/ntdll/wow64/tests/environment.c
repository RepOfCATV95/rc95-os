/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Guest process parameter packing and backed heap regression tests
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include "../params.h"
#include "../heap.h"

int main(void)
{
    union { uint64_t Align; uint8_t Bytes[4096]; } memory = {0};
    RC95_WOW64_PARAMS32 *params = (void *)memory.Bytes;
    WOW_PARAM_PACKER pack;
    const uint16_t text[] = {'R','C','9','5',0};
    const uint16_t env[] = {'A','=','B',0,'X','=','Y',0,0};
    const uint16_t bad[] = {'A',0,'B',0};
    uint32_t a,b,c,at,i;
    assert(sizeof(RC95_WOW64_PARAMS32) == 0x298);
    assert(offsetof(RC95_WOW64_PARAMS32, CommandLine) == 0x40);
    assert(offsetof(RC95_WOW64_PARAMS32, Environment) == 0x48);
    assert(WowParamsInit(&pack, memory.Bytes, 0x100000, sizeof(memory.Bytes)));
    assert(WowParamsString(&pack, &params->CommandLine, text, 8, 8, 1));
    assert(params->CommandLine.Length == 8 && params->CommandLine.MaximumLength == 10);
    at = params->CommandLine.Buffer - pack.Base;
    assert(!memcmp(memory.Bytes + at, text, sizeof(text)));
    assert(!WowParamsString(&pack, &params->DllPath, text, 3, 4, 1));
    assert(!WowParamsString(&pack, &params->DllPath, NULL, 2, 4, 1));
    assert(!WowParamsEnvironment(&pack, params, bad, sizeof(bad)));
    assert(WowParamsEnvironment(&pack, params, env, sizeof(env)));
    assert(params->EnvironmentSize == sizeof(env));
    assert(!memcmp(memory.Bytes + params->Environment - pack.Base, env, sizeof(env)));
    assert(!WowParamsInit(&pack, memory.Bytes, RC95_WOW64_USER_LIMIT, sizeof(memory.Bytes)));

    assert(WowHeapInit(memory.Bytes, sizeof(memory.Bytes)));
    a = WowHeapAlloc(memory.Bytes, sizeof(memory.Bytes), 32, RC95_WOW64_HEAP_ZERO_MEMORY);
    b = WowHeapAlloc(memory.Bytes, sizeof(memory.Bytes), 64, 0);
    assert(a && b && !(a & 15) && !(b & 15));
    for (i = 0; i < 32; ++i) assert(!memory.Bytes[a+i]);
    memset(memory.Bytes+a, 0x5a, 32);
    assert(!WowHeapRealloc(memory.Bytes, sizeof(memory.Bytes), a, 128, RC95_WOW64_HEAP_IN_PLACE_ONLY));
    c = WowHeapRealloc(memory.Bytes, sizeof(memory.Bytes), a, 128, RC95_WOW64_HEAP_ZERO_MEMORY);
    assert(c && c != a);
    for (i = 0; i < 128; ++i) assert(memory.Bytes[c+i] == (i < 32 ? 0x5a : 0));
    assert(!WowHeapFree(memory.Bytes, sizeof(memory.Bytes), a));
    assert(!WowHeapFree(memory.Bytes, sizeof(memory.Bytes), b+1));
    assert(WowHeapFree(memory.Bytes, sizeof(memory.Bytes), b));
    assert(WowHeapFree(memory.Bytes, sizeof(memory.Bytes), c));
    assert(!WowHeapFree(memory.Bytes, sizeof(memory.Bytes), c));
    a = WowHeapAlloc(memory.Bytes, sizeof(memory.Bytes), 4000, 0);
    assert(a && !WowHeapAlloc(memory.Bytes, sizeof(memory.Bytes), UINT32_MAX, 0));
    assert(WowHeapRealloc(memory.Bytes, sizeof(memory.Bytes), a, 16, RC95_WOW64_HEAP_IN_PLACE_ONLY) == a);
    assert(WowHeapAlloc(memory.Bytes, sizeof(memory.Bytes), 3900, 0));
    assert(WowHeapValidate(memory.Bytes, sizeof(memory.Bytes)));
    WowHeapBlock(memory.Bytes, sizeof(WOW_HEAP))->Size = 0;
    assert(!WowHeapValidate(memory.Bytes, sizeof(memory.Bytes)));
    puts("WOW64 parameter packing and process heap tests passed");
    return 0;
}
