/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise AMD64 EFI state assembly and Microsoft x64 ABI
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <cpuid.h>
#include <stdint.h>
#include <stdio.h>

#define MS_ABI __attribute__((ms_abi))

uint64_t MS_ABI ExpEfiReadXcr0(void);
void MS_ABI ExpEfiXSave(void *Buffer, uint64_t Mask);
void MS_ABI ExpEfiXRstor(void *Buffer, uint64_t Mask);
void MS_ABI ExpEfiFxSave(void *Buffer);
void MS_ABI ExpEfiFxRstor(void *Buffer);

static unsigned int ReadMxcsr(void)
{
    unsigned int Value;
    __asm__ volatile("stmxcsr %0" : "=m"(Value));
    return Value;
}

static void WriteMxcsr(unsigned int Value)
{
    __asm__ volatile("ldmxcsr %0" : : "m"(Value));
}

int main(void)
{
    _Alignas(64) unsigned char Legacy[512] = {0};
    _Alignas(64) unsigned char Extended[576] = {0};
    unsigned int Initial = ReadMxcsr();
    unsigned int Changed = Initial ^ 0x2000u;
    unsigned int Eax, Ebx, Ecx, Edx;

    ExpEfiFxSave(Legacy);
    WriteMxcsr(Changed);
    ExpEfiFxRstor(Legacy);
    if (ReadMxcsr() != Initial)
        return 1;

    if (!__get_cpuid(1, &Eax, &Ebx, &Ecx, &Edx) || !(Ecx & bit_OSXSAVE))
    {
        puts("FXSAVE round-trip passed; OSXSAVE is not enabled");
        return 0;
    }

    /* Limit this user-mode test to x87/SSE components, whose standard
     * XSAVE layout fits in 576 bytes, regardless of other enabled features. */
    if ((ExpEfiReadXcr0() & 3u) != 3u)
        return 2;
    ExpEfiXSave(Extended, 3u);
    WriteMxcsr(Changed);
    ExpEfiXRstor(Extended, 3u);
    if (ReadMxcsr() != Initial)
        return 3;

    puts("FXSAVE and XSAVE round-trips passed");
    return 0;
}
