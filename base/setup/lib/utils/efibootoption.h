/*
 * PROJECT:     CATV 95 Setup
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     UEFI load-option serialization
 * COPYRIGHT:   Copyright 2026 Republic of CATV 95
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

static inline void
Rc95EfiPut(uint8_t *Out, uint64_t Value, unsigned Bytes)
{
    while (Bytes--)
    {
        *Out++ = (uint8_t)Value;
        Value >>= 8;
    }
}

/* ASCII literals are serialized as UTF-16LE, independent of host wchar_t. */
static inline size_t
Rc95EfiBuildOption(uint8_t *Out, size_t Capacity, uint32_t Partition,
                  uint64_t Start, uint64_t Length, const uint8_t Guid[16])
{
    static const char Description[] = "Republic of CATV 95";
    static const char Path[] = "\\EFI\\catv95\\Boot\\rc95ldr.efi";
    const size_t PathLength = 42 + 4 + 2 * sizeof(Path) + 4;
    const size_t Size = 6 + 2 * sizeof(Description) + PathLength;
    size_t i, Pos;
    if (!Out || !Guid || Capacity < Size || !Partition || !Start || !Length)
        return 0;
    Rc95EfiPut(Out, 1, 4); /* LOAD_OPTION_ACTIVE */
    Rc95EfiPut(Out + 4, PathLength, 2);
    for (i = 0; i < sizeof(Description); ++i)
        Rc95EfiPut(Out + 6 + 2 * i, (uint8_t)Description[i], 2);
    Pos = 6 + 2 * sizeof(Description);
    Out[Pos] = 4; Out[Pos + 1] = 1; /* Hard Drive Media Device Path */
    Rc95EfiPut(Out + Pos + 2, 42, 2);
    Rc95EfiPut(Out + Pos + 4, Partition, 4);
    Rc95EfiPut(Out + Pos + 8, Start, 8);
    Rc95EfiPut(Out + Pos + 16, Length, 8);
    for (i = 0; i < 16; ++i) Out[Pos + 24 + i] = Guid[i];
    Out[Pos + 40] = 2; Out[Pos + 41] = 2; /* GPT, GUID signature */
    Pos += 42;
    Out[Pos] = 4; Out[Pos + 1] = 4; /* File Path Media Device Path */
    Rc95EfiPut(Out + Pos + 2, 4 + 2 * sizeof(Path), 2);
    for (i = 0; i < sizeof(Path); ++i)
        Rc95EfiPut(Out + Pos + 4 + 2 * i, (uint8_t)Path[i], 2);
    Pos += 4 + 2 * sizeof(Path);
    Out[Pos] = 0x7f; Out[Pos + 1] = 0xff;
    Rc95EfiPut(Out + Pos + 2, 4, 2);
    return Size;
}
