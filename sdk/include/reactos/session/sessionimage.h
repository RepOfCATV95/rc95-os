/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Bounds-checked private PE32 and PE32+ relocation primitives
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

static __inline int
Rc95ImageRange(size_t Size, size_t Offset, size_t Length)
{
    return Offset <= Size && Length <= Size - Offset;
}

/* PE section flags, used by the loader before it can safely publish a
 * session-local executable. Header/gap pages are not writable or executable. */
#define RC95_IMAGE_EXECUTE UINT32_C(0x20000000)
#define RC95_IMAGE_WRITE   UINT32_C(0x80000000)

static __inline int
Rc95ImageSectionLayout(uint32_t Size, uint32_t Alignment, uint32_t Rva,
                       uint32_t Extent, uint32_t Characteristics,
                       uint32_t Entry, uint32_t *PreviousEnd, int *EntryExecutable)
{
    if (!Alignment || (Alignment & (Alignment - 1)) ||
        Rva % Alignment || Rva < *PreviousEnd ||
        !Rc95ImageRange(Size, Rva, Extent) ||
        ((Characteristics & RC95_IMAGE_EXECUTE) &&
         (Characteristics & RC95_IMAGE_WRITE)))
        return 0;

    *PreviousEnd = Rva + Extent;
    if (Entry && Entry >= Rva && Entry < *PreviousEnd &&
        (Characteristics & RC95_IMAGE_EXECUTE))
        *EntryExecutable = 1;
    return 1;
}

static __inline uint16_t
Rc95ImageRead16(const uint8_t *Data)
{
    return (uint16_t)(Data[0] | ((uint16_t)Data[1] << 8));
}

static __inline uint32_t
Rc95ImageRead32(const uint8_t *Data)
{
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) |
           ((uint32_t)Data[2] << 16) | ((uint32_t)Data[3] << 24);
}

static __inline void
Rc95ImageWrite32(uint8_t *Data, uint32_t Value)
{
    Data[0] = (uint8_t)Value;
    Data[1] = (uint8_t)(Value >> 8);
    Data[2] = (uint8_t)(Value >> 16);
    Data[3] = (uint8_t)(Value >> 24);
}

static __inline uint64_t
Rc95ImageRead64(const uint8_t *Data)
{
    return (uint64_t)Rc95ImageRead32(Data) |
           ((uint64_t)Rc95ImageRead32(Data + 4) << 32);
}

static __inline void
Rc95ImageWrite64(uint8_t *Data, uint64_t Value)
{
    Rc95ImageWrite32(Data, (uint32_t)Value);
    Rc95ImageWrite32(Data + 4, (uint32_t)(Value >> 32));
}

/* PE32 and PE32+ use the same 32-bit RVAs and 16-bit relocation entries.
 * Validate the complete directory before changing any bytes. Only ABSOLUTE
 * padding and the architecture's native pointer fixup are accepted. */
static __inline int
Rc95SessionRelocateNative(uint8_t *Image, uint32_t Size, uint32_t Headers,
                          uint32_t Directory, uint32_t DirectorySize,
                          uint64_t Delta, int Is64)
{
    uint32_t Pass, Offset, BlockSize, Page, Index, Rva, Entry, Displacement;
    uint32_t Width = Is64 ? 8 : 4;
    uint32_t Type = Is64 ? 10 : 3; /* DIR64 or HIGHLOW */

    if (!Image || Headers > Size || Directory < Headers || !DirectorySize ||
        !Rc95ImageRange(Size, Directory, DirectorySize))
        return 0;
    for (Pass = 0; Pass < 2; ++Pass)
    {
        Offset = 0;
        while (Offset < DirectorySize)
        {
            const uint8_t *Block;
            if (!Rc95ImageRange(DirectorySize, Offset, 8)) return 0;
            Block = Image + Directory + Offset;
            Page = Rc95ImageRead32(Block);
            BlockSize = Rc95ImageRead32(Block + 4);
            if ((Page & UINT32_C(0xfff)) || BlockSize < 8 ||
                (BlockSize & 1) ||
                !Rc95ImageRange(DirectorySize, Offset, BlockSize))
                return 0;

            for (Index = 8; Index < BlockSize; Index += 2)
            {
                Entry = Rc95ImageRead16(Block + Index);
                if ((Entry >> 12) == 0) continue;
                Displacement = Entry & UINT32_C(0xfff);
                if ((Entry >> 12) != Type || Page > UINT32_MAX - Displacement)
                    return 0;
                Rva = Page + Displacement;
                if (Rva < Headers ||
                    !Rc95ImageRange(Size, Rva, Width) ||
                    (Rva < Directory + DirectorySize && Rva + Width > Directory))
                    return 0;
                if (Pass)
                {
                    if (Is64)
                        Rc95ImageWrite64(Image + Rva, Rc95ImageRead64(Image + Rva) + Delta);
                    else
                        Rc95ImageWrite32(Image + Rva, Rc95ImageRead32(Image + Rva) + (uint32_t)Delta);
                }
            }
            Offset += BlockSize;
        }
    }
    return 1;
}

static __inline int
Rc95SessionRelocate32(uint8_t *Image, uint32_t Size, uint32_t Headers,
                      uint32_t Directory, uint32_t DirectorySize, uint32_t Delta)
{
    return Rc95SessionRelocateNative(Image, Size, Headers, Directory, DirectorySize, Delta, 0);
}

static __inline int
Rc95SessionRelocate64(uint8_t *Image, uint32_t Size, uint32_t Headers,
                      uint32_t Directory, uint32_t DirectorySize, uint64_t Delta)
{
    return Rc95SessionRelocateNative(Image, Size, Headers, Directory, DirectorySize, Delta, 1);
}
