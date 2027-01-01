/*
 * PROJECT:    RC95-OS Kernel and RC95LDR
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Private version-5 hibernation processor table wire format
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define RC95_HIBER_SMP_VERSION 5u
#define RC95_HIBER_SMP_FLAG 0x40u
#define RC95_HIBER_SMP_MAGIC 0x504d5348u /* HSMP */
#define RC95_HIBER_SMP_TABLE_VERSION 1u
#define RC95_HIBER_SMP_MAX_CPUS 64u
#define RC95_HIBER_SMP_STATE_MAX 2048u
#define RC95_HIBER_SMP_FPU 0x20u
#define RC95_HIBER_SMP_FX 0x10u
/* Shared private restore-island sizing contract: two roots/code/stack
 * reserve plus page record, two copy operations, owner index and mark.
 * Round the complete allocation up to 4096 bytes. */
#define RC95_HIBER_RESTORE_RESERVED_BYTES (16u*1024u*1024u)
#define RC95_HIBER_RESTORE_METADATA_PER_PAGE 77u
#define RC95_HIBER_RESTORE_MAX_END UINT64_C(0x2f000000)

/* All fields are little-endian, with no native pointers or implicit padding.
 * The BSP's native state remains in the unchanged v4-sized image header.
 * Reserved in that header becomes the byte length of this payload prefix.
 */
typedef struct _RC95_HIBER_SMP_TABLE
{
    uint32_t Signature, Version, TableSize, RecordSize;
    uint32_t ProcessorCount, BspApicId, ApicBaseLow, ApicBaseHigh;
    uint32_t Checksum, Reserved;
} RC95_HIBER_SMP_TABLE;

typedef struct _RC95_HIBER_SMP_RECORD
{
    uint32_t ProcessorNumber, ApicId, Flags, StateSize;
    uint32_t FxOffset, FxSize, Checksum, Reserved;
    uint8_t State[RC95_HIBER_SMP_STATE_MAX];
} RC95_HIBER_SMP_RECORD;

#define RC95_HIBER_SMP_MAX_TABLE (sizeof(RC95_HIBER_SMP_TABLE) + \
    (RC95_HIBER_SMP_MAX_CPUS - 1u) * sizeof(RC95_HIBER_SMP_RECORD))

/* CRC-32/ISO-HDLC, with the checksum field treated as four zero bytes. */
static __inline uint32_t
Rc95HiberSmpChecksum(const void *Buffer, size_t Size, size_t ChecksumOffset)
{
    const uint8_t *Bytes = (const uint8_t *)Buffer;
    uint32_t Crc = 0xffffffffu;
    size_t I;
    unsigned Bit;
    for (I = 0; I < Size; ++I)
    {
        Crc ^= (I >= ChecksumOffset && I - ChecksumOffset < 4u) ? 0u : Bytes[I];
        for (Bit = 0; Bit < 8; ++Bit)
            Crc = (Crc >> 1) ^ (0xedb88320u & (0u - (Crc & 1u)));
    }
    return ~Crc;
}

static __inline uint32_t
Rc95HiberSmpTableSize(uint32_t Count)
{
    if (Count < 2u || Count > RC95_HIBER_SMP_MAX_CPUS)
        return 0;
    return (uint32_t)(sizeof(RC95_HIBER_SMP_TABLE) +
                     (Count - 1u) * sizeof(RC95_HIBER_SMP_RECORD));
}

/* xAPIC physical base, not the APICBASE MSR's mode/BSP bits. */
static __inline int
Rc95HiberSmpTableValid(const RC95_HIBER_SMP_TABLE *Table, uint32_t Count, uint32_t Size)
{
    return Rc95HiberSmpTableSize(Count) != 0 &&
           Size == Rc95HiberSmpTableSize(Count) &&
           Table->Signature == RC95_HIBER_SMP_MAGIC &&
           Table->Version == RC95_HIBER_SMP_TABLE_VERSION &&
           Table->TableSize == Size && Table->RecordSize == sizeof(RC95_HIBER_SMP_RECORD) &&
           Table->ProcessorCount == Count && Table->BspApicId < 255u &&
           (Table->ApicBaseLow || Table->ApicBaseHigh) &&
           !(Table->ApicBaseLow & 4095u) && Table->ApicBaseHigh <= 0xfu &&
           !Table->Reserved && Table->Checksum == Rc95HiberSmpChecksum(Table,
               sizeof(*Table), offsetof(RC95_HIBER_SMP_TABLE, Checksum));
}

static __inline int
Rc95HiberSmpRecordValid(const RC95_HIBER_SMP_RECORD *Record, uint32_t Number,
                        uint32_t StateSize)
{
    size_t I;
    /* SMP v5 is deliberately FXSAVE-only. No legacy FNSAVE or XSAVE layout. */
    if (!Number || Number >= RC95_HIBER_SMP_MAX_CPUS ||
        Record->ProcessorNumber != Number || Record->ApicId >= 255u ||
        Record->Flags != (RC95_HIBER_SMP_FPU | RC95_HIBER_SMP_FX) ||
        !StateSize || StateSize > RC95_HIBER_SMP_STATE_MAX - 512u ||
        Record->StateSize != StateSize || Record->FxOffset != StateSize ||
        Record->FxSize != 512u || Record->Reserved ||
        Record->Checksum != Rc95HiberSmpChecksum(Record, sizeof(*Record),
                              offsetof(RC95_HIBER_SMP_RECORD, Checksum)))
        return 0;
    for (I = StateSize + 512u; I < sizeof(Record->State); ++I)
        if (Record->State[I]) return 0;
    return 1;
}


/* Common encoder used by the kernel and host round-trip tests. */
static __inline int
Rc95HiberSmpEncodeTable(RC95_HIBER_SMP_TABLE *Table, uint32_t Count,
                       uint32_t BspId, uint32_t BaseLow, uint32_t BaseHigh)
{
    Table->Signature = RC95_HIBER_SMP_MAGIC;
    Table->Version = RC95_HIBER_SMP_TABLE_VERSION;
    Table->TableSize = Rc95HiberSmpTableSize(Count);
    Table->RecordSize = sizeof(RC95_HIBER_SMP_RECORD);
    Table->ProcessorCount = Count;
    Table->BspApicId = BspId;
    Table->ApicBaseLow = BaseLow;
    Table->ApicBaseHigh = BaseHigh;
    Table->Reserved = 0;
    Table->Checksum = Rc95HiberSmpChecksum(Table, sizeof(*Table),
                           offsetof(RC95_HIBER_SMP_TABLE, Checksum));
    return Rc95HiberSmpTableValid(Table, Count, Table->TableSize);
}

static __inline int
Rc95HiberSmpEncodeRecord(RC95_HIBER_SMP_RECORD *Record, uint32_t Number,
                        uint32_t ApicId, const void *State, uint32_t StateSize,
                        const void *Fx)
{
    size_t I;
    if (!State || !Fx || !StateSize || StateSize > RC95_HIBER_SMP_STATE_MAX - 512u)
        return 0;
    Record->ProcessorNumber = Number;
    Record->ApicId = ApicId;
    Record->Flags = RC95_HIBER_SMP_FPU | RC95_HIBER_SMP_FX;
    Record->StateSize = Record->FxOffset = StateSize;
    Record->FxSize = 512u;
    Record->Reserved = 0;
    for (I = 0; I < StateSize; ++I)
        Record->State[I] = ((const uint8_t *)State)[I];
    for (I = 0; I < 512u; ++I)
        Record->State[StateSize + I] = ((const uint8_t *)Fx)[I];
    for (I = StateSize + 512u; I < sizeof(Record->State); ++I)
        Record->State[I] = 0;
    Record->Checksum = Rc95HiberSmpChecksum(Record, sizeof(*Record),
                            offsetof(RC95_HIBER_SMP_RECORD, Checksum));
    return Rc95HiberSmpRecordValid(Record, Number, StateSize);
}
