/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PE32 TLS metadata and expanded dynamic TLS bitmap tests
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../tls.h"

int main(void)
{
    uint8_t image[512] = {0};
    uint32_t normal[2] = {1, 0}, expansion[32] = {0};
    const uint32_t base = 0x100000;
    WOW_TLS_DIRECTORY32 dir = {base+128, base+132, base+256, base+32, 32, 13u<<20};
    WOW_TLS_IMAGE tls;
    uint32_t i;
    WowTlsStore(image+32, base+80);
    WowTlsStore(image+36, base+96);
    assert(WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    assert(tls.TemplateRva == 128 && tls.TemplateSize == 4 && tls.TotalSize == 36);
    assert(tls.IndexRva == 256 && tls.Count == 2 && tls.Callback[1] == base+96);
    dir.Index = base + 510;
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.Index = base+256; dir.ZeroFill = UINT32_MAX;
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.ZeroFill = 32; dir.End = base+127;
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.End = base+132; dir.Characteristics = 14u<<20;
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.Characteristics = 0; dir.Callbacks = base+508;
    WowTlsStore(image+508, base+80);
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.Callbacks = base+32;
    for (i = 0; i <= WOW_TLS_CALLBACK_LIMIT; ++i) WowTlsStore(image+32+4*i, base+80);
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    WowTlsStore(image+32+4*WOW_TLS_CALLBACK_LIMIT, 0);
    assert(WowTlsCapture(image, base, sizeof(image), &dir, &tls) && tls.Count == WOW_TLS_CALLBACK_LIMIT);
    WowTlsStore(image+32, base+sizeof(image));
    assert(!WowTlsCapture(image, base, sizeof(image), &dir, &tls));
    dir.Callbacks = 0; dir.Start = dir.End = 0;
    assert(WowTlsCapture(image, base, sizeof(image), &dir, &tls) && !tls.TemplateSize && tls.TotalSize == 32);
    for (i = 1; i < WOW_TLS_COUNT; ++i)
    {
        assert(WowTlsAllocate(normal, expansion) == i);
        assert(WowTlsAllocated(normal, expansion, i));
    }
    assert(WowTlsAllocate(normal, expansion) == UINT32_MAX);
    assert(!WowTlsAllocated(normal, expansion, 0));
    assert(!WowTlsAllocated(normal, expansion, WOW_TLS_COUNT));
    WowTlsRelease(normal, expansion, 64);
    WowTlsRelease(normal, expansion, 1087);
    assert(!WowTlsAllocated(normal, expansion, 64));
    assert(WowTlsAllocate(normal, expansion) == 64);
    assert(WowTlsAllocate(normal, expansion) == 1087);
    assert(WowTlsAllocate(normal, expansion) == UINT32_MAX);
    puts("PE32 static TLS capture and expanded TLS allocation passed");
    return 0;
}
