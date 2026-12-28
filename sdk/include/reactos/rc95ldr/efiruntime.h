/*
 * PROJECT:    RC95-OS native EFI runtime ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate and translate x86 EFI runtime memory maps
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95LDR_EFI_RUNTIME_H
#define RC95LDR_EFI_RUNTIME_H
#include <reactos/rc95ldr/loaderblock.h>
#include <string.h>

#define RC95_EFI_RUNTIME UINT64_C(0x8000000000000000)
#define RC95_EFI_UC      UINT64_C(0x1)
#define RC95_EFI_WT      UINT64_C(0x4)
#define RC95_EFI_WB      UINT64_C(0x8)
#define RC95_EFI_WP      UINT64_C(0x1000)
#define RC95_EFI_RP      UINT64_C(0x2000)
#define RC95_EFI_XP      UINT64_C(0x4000)
#define RC95_EFI_RO      UINT64_C(0x20000)
#define RC95_EFI_CODE    5u
#define RC95_EFI_DATA    6u
#define RC95_EFI_MMIO    11u
#define RC95_EFI_IO_PORT 12u
#define RC95_EFI_TABLE_SIGNATURE UINT64_C(0x56524553544e5552)
#define RC95_EFI_HEADER_SIZE 24u
#define RC95_EFI_RUNTIME_MIN_SIZE (RC95_EFI_HEADER_SIZE + 11u * 4u)
#define RC95_EFI_AMD64_RUNTIME_MIN_SIZE (RC95_EFI_HEADER_SIZE + 11u * 8u)

/* The UEFI specification defines EFI_STATUS and UINTN as native-width. */
static inline uint64_t
Rc95EfiErrorCode(uint64_t Status, unsigned Width)
{
    uint64_t ErrorBit = Width == 64 ? (UINT64_C(1) << 63) : (UINT64_C(1) << 31);
    return Status & ErrorBit ? Status & (ErrorBit - 1) : 0;
}

static inline uint64_t Rc95EfiVirtualBase(int Amd64)
{
    return Amd64 ? RC95LDR_AMD64_EFI_RUNTIME_BASE : RC95LDR_I386_EFI_RUNTIME_BASE;
}

static inline uint64_t Rc95EfiVirtualEnd(int Amd64)
{
    return Amd64 ? RC95LDR_AMD64_EFI_RUNTIME_END : RC95LDR_I386_EFI_RUNTIME_END;
}
#define RC95_EFI_MAP_MAX_SIZE (256u * 1024u)

typedef struct _RC95_EFI_DESCRIPTOR {
    uint32_t Type;
    uint64_t Physical, Virtual, Pages, Attribute;
} RC95_EFI_DESCRIPTOR;

/* UEFI 2.x descriptor offsets; firmware may append data after byte 40.
 * Never assume the firmware stride equals the compiler's structure size. */
static inline void
Rc95EfiReadDescriptor(const void *Entry, RC95_EFI_DESCRIPTOR *D)
{
    const uint8_t *P = (const uint8_t *)Entry;
    memcpy(&D->Type, P, 4);
    memcpy(&D->Physical, P + 8, 8);
    memcpy(&D->Virtual, P + 16, 8);
    memcpy(&D->Pages, P + 24, 8);
    memcpy(&D->Attribute, P + 32, 8);
}

static inline int
Rc95EfiMapSizeValid(size_t Size, size_t Stride)
{
    return Size && Size <= RC95_EFI_MAP_MAX_SIZE && Stride >= 40u &&
           !(Size % Stride);
}

static inline int
Rc95EfiRuntimeExtentEx(const RC95_EFI_DESCRIPTOR *D, uint64_t *Bytes, int Amd64)
{
    uint64_t Limit = Amd64 ? UINT64_C(0x10000000000000) : UINT64_C(0x100000000);
    if (!(D->Attribute & RC95_EFI_RUNTIME) || !D->Physical ||
        (D->Physical & 4095u) || D->Physical >= Limit ||
        !D->Pages || D->Pages >
            (Limit - D->Physical) / 4096u ||
        (D->Attribute & RC95_EFI_RP) ||
        (D->Type == RC95_EFI_CODE && (D->Attribute & RC95_EFI_XP)) ||
        (D->Type != RC95_EFI_CODE && D->Type != RC95_EFI_DATA &&
         D->Type != RC95_EFI_MMIO && D->Type != RC95_EFI_IO_PORT &&
         D->Type != 0u))
        return 0;
    *Bytes = D->Pages * 4096u;
    return 1;
}

/* Pack in physical-address order, not descriptor order. Adjacent code/data
 * descriptors of a firmware image keep their relative distance even when
 * the memory map is not sorted. Returns zero on overlap or overflow. */
static inline uint64_t
Rc95EfiRuntimeAddressEx(const void *Map, size_t Size, size_t Stride,
                        const RC95_EFI_DESCRIPTOR *D, int Amd64)
{
    uint64_t Va = Rc95EfiVirtualBase(Amd64), End = Rc95EfiVirtualEnd(Amd64), Bytes;
    size_t Off;
    unsigned Matches = 0;
    if (!Map || !Rc95EfiMapSizeValid(Size, Stride) || !Rc95EfiRuntimeExtentEx(D, &Bytes, Amd64))
        return 0;
    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR P;
        uint64_t PBytes;
        Rc95EfiReadDescriptor((const uint8_t *)Map + Off, &P);
        if (!(P.Attribute & RC95_EFI_RUNTIME)) continue;
        if (!Rc95EfiRuntimeExtentEx(&P, &PBytes, Amd64)) return 0;
        if (P.Physical < D->Physical) {
            if (PBytes > D->Physical - P.Physical ||
                PBytes > End - Va)
                return 0;
            Va += PBytes;
        } else if (P.Physical == D->Physical) {
            if (++Matches != 1 || PBytes != Bytes) return 0;
        } else if (P.Physical - D->Physical < Bytes) {
            return 0;
        }
    }
    return Matches == 1 && Bytes <= End - Va ? Va : 0;
}

/* Resolve either physical -> virtual or attest a converted virtual pointer.
 * A callable pointer must reside in an executable runtime-code descriptor. */
static inline uint64_t
Rc95EfiResolveRuntimeEx(const void *Map, size_t Size, size_t Stride,
                        uint64_t Address, size_t Length, int Code, int Virtual, int Amd64)
{
    size_t Off;
    if (!Map || !Address || !Length || !Rc95EfiMapSizeValid(Size, Stride))
        return 0;
    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR D;
        uint64_t Bytes, Base;
        Rc95EfiReadDescriptor((const uint8_t *)Map + Off, &D);
        if (!Rc95EfiRuntimeExtentEx(&D, &Bytes, Amd64) ||
            D.Virtual < Rc95EfiVirtualBase(Amd64) ||
            D.Virtual >= Rc95EfiVirtualEnd(Amd64) ||
            (D.Virtual & 4095u) ||
            Bytes > Rc95EfiVirtualEnd(Amd64) - D.Virtual ||
            (Code ? D.Type != RC95_EFI_CODE : D.Type != RC95_EFI_DATA))
            continue;
        Base = Virtual ? D.Virtual : D.Physical;
        if (Address >= Base && Address - Base < Bytes &&
            Length <= Bytes - (Address - Base))
            return D.Virtual + Address - Base;
    }
    return 0;
}
/* Preserve the existing IA-32 call sites and tests. */
static inline int
Rc95EfiRuntimeExtent(const RC95_EFI_DESCRIPTOR *D, uint64_t *Bytes)
{
    return Rc95EfiRuntimeExtentEx(D, Bytes, 0);
}

static inline uint64_t
Rc95EfiRuntimeAddress(const void *Map, size_t Size, size_t Stride,
                      const RC95_EFI_DESCRIPTOR *D)
{
    return Rc95EfiRuntimeAddressEx(Map, Size, Stride, D, 0);
}

static inline uintptr_t
Rc95EfiResolveRuntime(const void *Map, size_t Size, size_t Stride,
                      uint64_t Address, size_t Length, int Code, int Virtual)
{
    return (uintptr_t)Rc95EfiResolveRuntimeEx(Map, Size, Stride,
                                              Address, Length, Code, Virtual, 0);
}
#endif
