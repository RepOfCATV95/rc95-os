/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Checks built BIOS PE modules against the BIOS module loader's rules
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#define _GNU_SOURCE 1
#include "rc95ldrpe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s: PE module check failed at %d: %s\n", Path, __LINE__, #x); return 1; } } while (0)

/* Mirrors bios/module.c: the checks applied before an image may be entered. */
static int CheckModule(const char *Path)
{
    FILE *F = fopen(Path, "rb");
    long L;
    uint8_t *Data, *Image;
    RC95LDR_PE_INFO Info;
    size_t Pages;
    uint32_t I;
    int InText = 0;

    CHECK(F);
    fseek(F, 0, SEEK_END); L = ftell(F); fseek(F, 0, SEEK_SET);
    Data = (uint8_t *)malloc((size_t)L);
    CHECK(Data && fread(Data, 1, (size_t)L, F) == (size_t)L);
    fclose(F);

    CHECK(Rc95LdrPeValidate(Data, (size_t)L, 0x014c /* i386 */, &Info) == Rc95LdrSuccess);
    CHECK(Info.Format == Rc95LdrPe32 && Info.Machine == 0x014c);
    CHECK((Info.Characteristics & 0x0002u) != 0);     /* executable image */
    CHECK((Info.Characteristics & 0x2000u) == 0);     /* not a DLL */
    CHECK(Info.SizeOfImage && Info.EntryPointRva < Info.SizeOfImage);
    CHECK(Info.ImportSize == 0);                      /* the loader maps without a resolver */
    CHECK(Info.RelocationSize != 0);                  /* it is relocated to its allocation */

    /* The entry point must lie in an executable section. */
    for (I = 0; I < Info.SectionCount; ++I) {
        const RC95LDR_PE_SECTION_INFO *S = &Info.Sections[I];
        if (Info.EntryPointRva >= S->VirtualAddress && Info.EntryPointRva - S->VirtualAddress < S->VirtualSize) {
            InText = (S->Characteristics & 0x20000000u) != 0;
        }
    }
    CHECK(InText);

    /* Map exactly as the loader does: page-aligned allocation below 4 GiB
     * (an i386 image), destination base = the allocation address. */
    Pages = (Info.SizeOfImage + 4095u) / 4096u;
    Image = (uint8_t *)mmap(NULL, Pages * 4096u, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(Image != (uint8_t *)MAP_FAILED);
    CHECK(Rc95LdrPeMap(Data, (size_t)L, &Info, Image, Pages * 4096u, (uint64_t)(uintptr_t)Image) == Rc95LdrSuccess);
    CHECK(Image[0] == 'M' && Image[1] == 'Z');
    /* the entry point holds code, not zero padding */
    { unsigned Nonzero = 0, K; for (K = 0; K < 16; ++K) Nonzero |= Image[Info.EntryPointRva + K]; CHECK(Nonzero); }
    printf("%s: accepted (image %#x bytes, entry rva %#x, %u sections)\n", Path, Info.SizeOfImage, Info.EntryPointRva, Info.SectionCount);
    munmap(Image, Pages * 4096u);
    free(Data);
    return 0;
}

int main(int argc, char **argv)
{
    int I, Bad = 0;
    if (argc < 2) { fprintf(stderr, "usage: %s module.exe...\n", argv[0]); return 2; }
    for (I = 1; I < argc; ++I) Bad |= CheckModule(argv[I]);
    return Bad;
}
