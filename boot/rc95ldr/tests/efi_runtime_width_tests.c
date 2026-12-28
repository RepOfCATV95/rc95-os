/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    IA-32 and AMD64 runtime descriptor, pointer and status validation
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/rc95ldr/efiruntime.h>
#include <assert.h>
#include <stdio.h>

#define STRIDE 48u

static void
WriteDescriptor(uint8_t *Map, unsigned Index, uint32_t Type, uint64_t Physical,
                uint64_t Virtual, uint64_t Pages, uint64_t Attributes)
{
    uint8_t *Entry = Map + Index * STRIDE;
    memcpy(Entry, &Type, 4);
    memcpy(Entry + 8, &Physical, 8);
    memcpy(Entry + 16, &Virtual, 8);
    memcpy(Entry + 24, &Pages, 8);
    memcpy(Entry + 32, &Attributes, 8);
}

static void
CheckLayout(int Amd64)
{
    uint8_t Map[3 * STRIDE] = {0};
    RC95_EFI_DESCRIPTOR Code, Data;
    uint64_t Start = Amd64 ? UINT64_C(0x123456000) : UINT64_C(0x12345000);
    uint64_t Base = Rc95EfiVirtualBase(Amd64), Bytes;
    unsigned MinSize = Amd64 ? RC95_EFI_AMD64_RUNTIME_MIN_SIZE : RC95_EFI_RUNTIME_MIN_SIZE;
    /* The final firmware map need not be sorted. */
    WriteDescriptor(Map, 0, RC95_EFI_DATA, Start + 8192, Base + 8192, 1,
                    RC95_EFI_RUNTIME | RC95_EFI_WB | RC95_EFI_XP);
    WriteDescriptor(Map, 1, 7, Start + 16384, 0, 1, RC95_EFI_WB);
    WriteDescriptor(Map, 2, RC95_EFI_CODE, Start, Base, 2,
                    RC95_EFI_RUNTIME | RC95_EFI_WB | RC95_EFI_RO);
    Rc95EfiReadDescriptor(Map, &Data);
    Rc95EfiReadDescriptor(Map + 2 * STRIDE, &Code);
    assert(Rc95EfiRuntimeExtentEx(&Code, &Bytes, Amd64) && Bytes == 8192);
    assert(Rc95EfiRuntimeAddressEx(Map, sizeof(Map), STRIDE, &Code, Amd64) == Base);
    assert(Rc95EfiRuntimeAddressEx(Map, sizeof(Map), STRIDE, &Data, Amd64) == Base + 8192);
    assert(Rc95EfiResolveRuntimeEx(Map, sizeof(Map), STRIDE, Data.Physical,
                                   MinSize, 0, 0, Amd64) == Data.Virtual);
    assert(Rc95EfiResolveRuntimeEx(Map, sizeof(Map), STRIDE, Code.Virtual + 7,
                                   1, 1, 1, Amd64) == Code.Virtual + 7);
    assert(!Rc95EfiResolveRuntimeEx(Map, sizeof(Map), STRIDE, Data.Virtual,
                                    1, 1, 1, Amd64));
    assert(!Rc95EfiResolveRuntimeEx(Map, sizeof(Map), STRIDE, Data.Virtual + 4095,
                                    2, 0, 1, Amd64));
    assert(!Rc95EfiResolveRuntimeEx(Map, sizeof(Map) - 1, STRIDE, Data.Virtual,
                                    1, 0, 1, Amd64));
    if (Amd64)
        assert(!Rc95EfiRuntimeExtentEx(&Code, &Bytes, 0));
    /* Duplicate/overlapping descriptor. */
    WriteDescriptor(Map, 1, RC95_EFI_CODE, Start + 4096, 0, 1,
                    RC95_EFI_RUNTIME | RC95_EFI_WB);
    assert(!Rc95EfiRuntimeAddressEx(Map, sizeof(Map), STRIDE, &Code, Amd64));
    /* Exceed the fixed architecture aperture. */
    WriteDescriptor(Map, 1, RC95_EFI_CODE, Start + 16384, 0,
                    (Rc95EfiVirtualEnd(Amd64) - Base) / 4096 + 1,
                    RC95_EFI_RUNTIME | RC95_EFI_WB);
    Rc95EfiReadDescriptor(Map + STRIDE, &Code);
    assert(!Rc95EfiRuntimeAddressEx(Map, sizeof(Map), STRIDE, &Code, Amd64));
    Code.Attribute |= RC95_EFI_XP;
    assert(!Rc95EfiRuntimeExtentEx(&Code, &Bytes, Amd64));
}

int main(void)
{
    CheckLayout(0);
    CheckLayout(1);
    assert((RC95LDR_AMD64_EFI_RUNTIME_BASE >> 39) ==
           ((RC95LDR_AMD64_EFI_RUNTIME_END - 1) >> 39));
    assert(RC95LDR_AMD64_EFI_RUNTIME_BASE >=
           RC95LDR_RC95_AMD64_BOOT_BASE + RC95LDR_RC95_AMD64_BOOT_LIMIT);
    assert(Rc95EfiErrorCode(UINT64_C(0x8000000e), 32) == 14);
    assert(Rc95EfiErrorCode(UINT64_C(0x800000000000000e), 64) == 14);
    assert(Rc95EfiErrorCode(UINT64_C(0x8000000000000005), 64) == 5);
    assert(Rc95EfiErrorCode(UINT64_C(0x800000000000001a), 64) == 26);
    assert(Rc95EfiErrorCode(UINT64_C(0x8000000e), 64) == 0);
    assert(Rc95EfiErrorCode(1, 32) == 0);
    puts("IA-32 and AMD64 EFI runtime width and mapping tests passed");
    return 0;
}
