/*
 * PROJECT:   Registry manipulation library
 * LICENSE:   GPL - See COPYING in the top level directory
 * COPYRIGHT: Copyright 2005 Filip Navara <navaraf@reactos.org>
 *            Copyright 2005 Hartmut Birr
 *            Copyright 2001 - 2005 Eric Kohl
 */

#include "cmlib.h"

PHBIN CMAPI
HvpAddBin(
    PHHIVE RegistryHive,
    ULONG Size,
    HSTORAGE_TYPE Storage)
{
    PHMAP_ENTRY BlockList;
    PHBIN Bin;
    ULONG BinSize, i, BitmapSize = 0, BlockCount, OldBlockListSize, NewBlockListSize;
    PULONG BitmapBuffer = NULL;
    PHCELL Block;

    if (Storage >= HTYPE_COUNT || Size > ((ULONG)MAXULONG >> 1) - sizeof(HBIN) - (HBLOCK_SIZE - 1))
        return NULL;

    BinSize = ROUND_UP(Size + sizeof(HBIN), HBLOCK_SIZE);
    BlockCount = BinSize / HBLOCK_SIZE;
    OldBlockListSize = RegistryHive->Storage[Storage].Length;

    /* Cell indices reserve the high bit for volatile storage. */
    if (OldBlockListSize > ((ULONG)MAXULONG >> 1) / HBLOCK_SIZE ||
        BlockCount > ((ULONG)MAXULONG >> 1) / HBLOCK_SIZE - OldBlockListSize)
        return NULL;
    NewBlockListSize = OldBlockListSize + BlockCount;

    Bin = RegistryHive->Allocate(BinSize, TRUE, TAG_CM);
    if (!Bin)
        return NULL;
    RtlZeroMemory(Bin, BinSize);

    BlockList = RegistryHive->Allocate(sizeof(HMAP_ENTRY) * NewBlockListSize,
                                       TRUE, TAG_CM);
    if (!BlockList)
    {
        RegistryHive->Free(Bin, 0);
        return NULL;
    }
    if (OldBlockListSize)
        RtlCopyMemory(BlockList, RegistryHive->Storage[Storage].BlockList,
                      OldBlockListSize * sizeof(HMAP_ENTRY));

    if (Storage == Stable)
    {
        BitmapSize = ROUND_UP(NewBlockListSize, sizeof(ULONG) * 8) / 8;
        if (BitmapSize > RegistryHive->DirtyVector.SizeOfBitMap / 8)
        {
            BitmapBuffer = RegistryHive->Allocate(BitmapSize, TRUE, TAG_CM);
            if (!BitmapBuffer)
            {
                RegistryHive->Free(BlockList, 0);
                RegistryHive->Free(Bin, 0);
                return NULL;
            }
            RtlZeroMemory(BitmapBuffer, BitmapSize);
            if (RegistryHive->DirtyVector.SizeOfBitMap)
                RtlCopyMemory(BitmapBuffer, RegistryHive->DirtyVector.Buffer,
                              RegistryHive->DirtyVector.SizeOfBitMap / 8);
        }
    }

    /* No fallible allocation remains. Publish all new storage together. */
    Bin->Signature = HV_HBIN_SIGNATURE;
    Bin->FileOffset = OldBlockListSize * HBLOCK_SIZE;
    Bin->Size = BinSize;
    Block = (PHCELL)(Bin + 1);
    Block->Size = (LONG)(BinSize - sizeof(HBIN));
    for (i = 0; i < BlockCount; ++i)
    {
        BlockList[OldBlockListSize + i].BlockAddress = (ULONG_PTR)Bin + i * HBLOCK_SIZE;
        BlockList[OldBlockListSize + i].BinAddress = (ULONG_PTR)Bin;
    }

    if (OldBlockListSize)
        RegistryHive->Free(RegistryHive->Storage[Storage].BlockList, 0);
    RegistryHive->Storage[Storage].BlockList = BlockList;
    RegistryHive->Storage[Storage].Length = NewBlockListSize;

    if (Storage == Stable)
    {
        if (BitmapBuffer)
        {
            if (RegistryHive->DirtyVector.Buffer)
                RegistryHive->Free(RegistryHive->DirtyVector.Buffer, 0);
            RtlInitializeBitMap(&RegistryHive->DirtyVector, BitmapBuffer, BitmapSize * 8);
        }
        RtlSetBits(&RegistryHive->DirtyVector, OldBlockListSize, BlockCount);
        RegistryHive->DirtyCount += BlockCount;
        RegistryHive->BaseBlock->Length = NewBlockListSize * HBLOCK_SIZE;
    }

    return Bin;
}
