/*
 * PROJECT:    RC95-OS shared loader ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Bounded Vista firmware snapshot encoding and validation
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95LDR_FIRMWARETABLES_H_
#define _RC95LDR_FIRMWARETABLES_H_
#include <reactos/rc95ldr/loaderblock.h>
#include <string.h>

static inline uint8_t Rc95FirmwareSum(const uint8_t *Bytes, size_t Size)
{
    uint8_t Sum = 0;
    while (Size--) Sum = (uint8_t)(Sum + *Bytes++);
    return Sum;
}

static inline int Rc95ValidAcpiRoot(const void *Data, uint32_t Size)
{
    const uint8_t *Bytes = Data;
    uint32_t Length, Width;
    if (!Bytes || Size < 36u || Size > RC95LDR_NT6_ACPI_MAX) return 0;
    memcpy(&Length, Bytes + 4, sizeof(Length));
    if (!memcmp(Bytes, "RSDT", 4)) Width = 4;
    else if (!memcmp(Bytes, "XSDT", 4)) Width = 8;
    else return 0;
    return Length == Size && ((Size - 36u) % Width == 0) &&
        !Rc95FirmwareSum(Bytes, Size);
}

/* Reparse the copied structure stream independently of firmware inventory.
 * Type 127 is allowed only as the last structure (older tables may omit it). */
static inline int Rc95SmbiosMetrics(const void *Data, uint32_t Size,
                                   uint16_t *Count, uint16_t *Maximum)
{
    const uint8_t *Bytes = Data;
    uint32_t Offset = 0, Number = 0, Largest = 0;
    if (!Bytes || !Size || Size > RC95LDR_NT6_SMBIOS_MAX) return 0;
    while (Offset < Size) {
        uint32_t End, Length;
        if (Size - Offset < 4 || Bytes[Offset + 1] < 4 ||
            Bytes[Offset + 1] > Size - Offset) return 0;
        End = Offset + Bytes[Offset + 1];
        while (End + 1 < Size && (Bytes[End] || Bytes[End + 1])) ++End;
        if (End + 1 >= Size) return 0;
        End += 2;
        Length = End - Offset;
        if (Length > Largest) Largest = Length;
        ++Number;
        if (Bytes[Offset] == 127 && End != Size) return 0;
        Offset = End;
    }
    *Count = (uint16_t)Number;
    *Maximum = (uint16_t)Largest;
    return Number != 0;
}

/* Construct a legacy-format EPS with the physical address of the owned
 * table. This is an RC95 snapshot, not an original firmware entry point. */
static inline int Rc95BuildSmbiosEps(uint8_t *Eps, const void *Table,
    uint32_t Size, uint64_t Physical, uint8_t Major, uint8_t Minor)
{
    uint16_t Count, Maximum, Length;
    uint32_t Address;
    if (!Physical || Physical > UINT32_MAX || Size > UINT32_MAX - Physical ||
        Major < 2 || !Rc95SmbiosMetrics(Table, Size, &Count, &Maximum))
        return 0;
    Address = (uint32_t)Physical;
    Length = (uint16_t)Size;
    memset(Eps, 0, RC95LDR_NT6_SMBIOS_TABLE_OFFSET);
    memcpy(Eps, "_SM_", 4);
    Eps[5] = RC95LDR_NT6_SMBIOS_EPS_SIZE;
    Eps[6] = Major;
    Eps[7] = Minor;
    memcpy(Eps + 8, &Maximum, 2);
    memcpy(Eps + 16, "_DMI_", 5);
    memcpy(Eps + 22, &Length, 2);
    memcpy(Eps + 24, &Address, 4);
    memcpy(Eps + 28, &Count, 2);
    if (Major <= 9 && Minor <= 9) Eps[30] = (uint8_t)((Major << 4) | Minor);
    Eps[21] = (uint8_t)(0u - Rc95FirmwareSum(Eps + 16, 15));
    Eps[4] = (uint8_t)(0u - Rc95FirmwareSum(Eps, RC95LDR_NT6_SMBIOS_EPS_SIZE));
    return 1;
}

static inline size_t Rc95FirmwareAlign(size_t Size)
{
    return (Size + 7u) & ~(size_t)7u;
}
#endif
