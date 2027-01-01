/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bounded PE32 HIGHLOW relocation traversal
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_RELOC_H
#define RC95_WOW64_RELOC_H
#include <reactos/rc95wow64.h>

typedef int (*WOW_RELOC_PATCH)(void *, uint32_t);

RC95_WOW64_INLINE uint32_t
WowRelocRead32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Public PE/COFF base-relocation blocks: DWORD page RVA and block size,
 * followed by 16-bit type/offset entries. ABSOLUTE pads; HIGHLOW patches
 * a DWORD. Validate the whole directory before permitting mutation. */
RC95_WOW64_INLINE int
WowRelocWalk(const uint8_t *image, uint32_t size, uint32_t headers,
             uint32_t rva, uint32_t length, WOW_RELOC_PATCH patch, void *context)
{
    uint32_t cursor = 0;
    if (headers > size || rva < headers || rva >= size ||
        length < 8 || length > size - rva)
        return 0;
    while (cursor < length)
    {
        const uint8_t *block = image + rva + cursor;
        uint32_t page, bytes, i;
        if (length - cursor < 8) return 0;
        page = WowRelocRead32(block);
        bytes = WowRelocRead32(block + 4);
        if ((page & 0xfff) || page >= size || bytes < 8 ||
            bytes > length - cursor || (bytes & 1))
            return 0;
        for (i = 8; i < bytes; i += 2)
        {
            uint32_t type = block[i + 1] >> 4;
            uint32_t offset = block[i] | ((uint32_t)(block[i + 1] & 15) << 8);
            uint32_t target;
            if (!type) continue;
            if (type != 3 || offset > 0xffc || offset > size - page)
                return 0;
            target = page + offset;
            if (target < headers || target >= size || size - target < 4 ||
                (target < rva + length && rva < target + 4))
                return 0;
            if (patch && !patch(context, target)) return 0;
        }
        cursor += bytes;
    }
    return 1;
}
#endif
