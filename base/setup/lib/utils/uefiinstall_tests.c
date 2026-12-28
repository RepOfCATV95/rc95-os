/*
 * PROJECT:     CATV 95 Setup
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Host regression tests for UEFI installation policy and encoding
 * COPYRIGHT:   Copyright 2026 Republic of CATV 95
 */
#include "gptinstallpolicy.h"
#include "efibootoption.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static uint64_t get(const uint8_t *b, unsigned n)
{
    uint64_t v = 0;
    while (n) v = (v << 8) | b[--n];
    return v;
}

int main(void)
{
    uint8_t b[256], guid[16];
    size_t i, n, hd, file, end;
    const char desc[] = "Republic of CATV 95";
    const char path[] = "\\EFI\\catv95\\Boot\\rc95ldr.efi";

    assert(Rc95GptEspBytes(512) == 100 * RC95_GPT_MIB);
    assert(Rc95GptEspBytes(4096) == 512 * RC95_GPT_MIB);
    assert(!Rc95GptEspBytes(2048));
    assert(!Rc95GptInstallFits(0, UINT64_MAX, 1));
    assert(!Rc95GptInstallFits(4096, 131072, 1024));
    assert(Rc95GptInstallFits(512, (1024 + 120) * 2048ULL, 1024));
    assert(!Rc95GptInstallFits(512, (1024 + 120) * 2048ULL - 1, 1024));
    assert(Rc95GptInstallFits(4096, (1024 + 532) * 256ULL, 1024));
    assert(!Rc95GptInstallFits(4096, (1024 + 532) * 256ULL - 1, 1024));
    for (i = 0; i < sizeof(guid); ++i) guid[i] = (uint8_t)(i + 1);
    memset(b, 0xa5, sizeof(b));
    assert(!Rc95EfiBuildOption(b, 4, 1, 256, 131072, guid));
    assert(!Rc95EfiBuildOption(b, sizeof(b), 0, 256, 131072, guid));
    n = Rc95EfiBuildOption(b, sizeof(b), 3, 0x100000001ULL, 131072, guid);
    assert(n && b[n] == 0xa5 && get(b, 4) == 1);
    hd = 6 + 2 * sizeof(desc);
    assert(get(b + 4, 2) == n - hd);
    for (i = 0; i < sizeof(desc); ++i) assert(get(b + 6 + 2*i, 2) == (uint8_t)desc[i]);
    assert(b[hd] == 4 && b[hd+1] == 1 && get(b+hd+2, 2) == 42);
    assert(get(b+hd+4, 4) == 3 && get(b+hd+8, 8) == 0x100000001ULL);
    assert(get(b+hd+16, 8) == 131072 && !memcmp(b+hd+24, guid, 16));
    assert(b[hd+40] == 2 && b[hd+41] == 2);
    file = hd + 42;
    assert(b[file] == 4 && b[file+1] == 4 && get(b+file+2, 2) == 4 + 2*sizeof(path));
    for (i = 0; i < sizeof(path); ++i) assert(get(b+file+4+2*i, 2) == (uint8_t)path[i]);
    end = file + 4 + 2 * sizeof(path);
    assert(end + 4 == n && b[end] == 0x7f && b[end+1] == 0xff && get(b+end+2, 2) == 4);
    puts("UEFI installation policy and load-option encoding passed");
    return 0;
}
