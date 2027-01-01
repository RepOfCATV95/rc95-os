/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Checked PE32 static TLS metadata and expanded TLS slot allocation
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_TLS_H
#define RC95_WOW64_TLS_H
#include <reactos/rc95wow64.h>

#define WOW_TLS_BYTES (64u * 1024u)
#define WOW_TLS_CALLBACK_LIMIT 32u
#define WOW_TLS_INLINE 64u
#define WOW_TLS_EXPANSION 1024u
#define WOW_TLS_COUNT (WOW_TLS_INLINE + WOW_TLS_EXPANSION)

/* IMAGE_TLS_DIRECTORY32 from the published PE/COFF format: four VAs,
 * zero-fill length and characteristics. No native pointer is represented. */
typedef struct
{
    uint32_t Start, End, Index, Callbacks, ZeroFill, Characteristics;
} WOW_TLS_DIRECTORY32;
typedef struct
{
    uint32_t TemplateRva, TemplateSize, TotalSize, IndexRva, Count;
    uint32_t Callback[WOW_TLS_CALLBACK_LIMIT];
} WOW_TLS_IMAGE;

RC95_WOW64_INLINE int
WowTlsRva(uint32_t base, uint32_t size, uint32_t address, uint32_t length, uint32_t *rva)
{
    if (address < base || address - base > size || length > size - (address - base)) return 0;
    *rva = address - base;
    return 1;
}

RC95_WOW64_INLINE uint32_t WowTlsU32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

RC95_WOW64_INLINE int
WowTlsCapture(const uint8_t *image, uint32_t base, uint32_t size,
              const WOW_TLS_DIRECTORY32 *directory, WOW_TLS_IMAGE *out)
{
    uint32_t i, rva, value, ignored;
    out->TemplateRva = out->TemplateSize = out->TotalSize = out->Count = 0;
    if (!Rc95Wow64GuestRange(base, size) ||
        (directory->Characteristics & ~UINT32_C(0x00f00000)) ||
        (directory->Characteristics >> 20) > 13 ||
        directory->End < directory->Start ||
        !WowTlsRva(base, size, directory->Index, 4, &out->IndexRva) ||
        (directory->Index & 3)) return 0;
    out->TemplateSize = directory->End - directory->Start;
    if ((directory->Start || directory->End) &&
        !WowTlsRva(base, size, directory->Start, out->TemplateSize, &out->TemplateRva))
        return 0;
    if (out->TemplateSize > WOW_TLS_BYTES ||
        directory->ZeroFill > WOW_TLS_BYTES - out->TemplateSize) return 0;
    out->TotalSize = out->TemplateSize + directory->ZeroFill;
    if (!directory->Callbacks) return 1;
    if ((directory->Callbacks & 3) ||
        !WowTlsRva(base, size, directory->Callbacks, 4, &rva)) return 0;
    for (i = 0; i <= WOW_TLS_CALLBACK_LIMIT; ++i)
    {
        if (rva > size || 4 > size - rva) return 0;
        value = WowTlsU32(image + rva);
        if (!value) return 1;
        if (i == WOW_TLS_CALLBACK_LIMIT || !WowTlsRva(base, size, value, 1, &ignored)) return 0;
        out->Callback[out->Count++] = value;
        rva += 4;
    }
    return 0;
}

/* Access as bytes so the helpers also work with ULONG-backed NDK
 * bitmaps where the compiler's uint32_t and ULONG are distinct types. */
RC95_WOW64_INLINE uint8_t *WowTlsBitmap(void *normal, void *expansion, uint32_t index)
{
    if (index < WOW_TLS_INLINE) return (uint8_t *)normal + (index >> 5) * 4;
    if (index < WOW_TLS_COUNT) return (uint8_t *)expansion + ((index - WOW_TLS_INLINE) >> 5) * 4;
    return NULL;
}
RC95_WOW64_INLINE void WowTlsStore(uint8_t *bit, uint32_t value)
{
    unsigned i;
    for (i = 0; i < 4; ++i) bit[i] = (uint8_t)(value >> (i * 8));
}
RC95_WOW64_INLINE int WowTlsAllocated(void *normal, void *expansion, uint32_t index)
{
    uint8_t *bit = WowTlsBitmap(normal, expansion, index);
    return index && bit && (WowTlsU32(bit) & (UINT32_C(1) << (index & 31)));
}
RC95_WOW64_INLINE uint32_t WowTlsAllocate(void *normal, void *expansion)
{
    uint32_t i, value, mask;
    uint8_t *bit;
    for (i = 1; i < WOW_TLS_COUNT; ++i)
    {
        bit = WowTlsBitmap(normal, expansion, i);
        value = WowTlsU32(bit);
        mask = UINT32_C(1) << (i & 31);
        if (!(value & mask))
        {
            WowTlsStore(bit, value | mask);
            return i;
        }
    }
    return UINT32_MAX;
}
RC95_WOW64_INLINE void WowTlsRelease(void *normal, void *expansion, uint32_t index)
{
    uint8_t *bit = WowTlsBitmap(normal, expansion, index);
    if (index && bit) WowTlsStore(bit, WowTlsU32(bit) & ~(UINT32_C(1) << (index & 31)));
}
#endif
