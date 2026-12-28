/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/delete.c
 *  PURPOSE:     Partition deletion and filesystem signature erasure
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "mkbtrfs.h"
#include <string.h>

#define WIPE_BOOT_AREA_BYTES 16384u

/* Zero [ByteOffset, ByteOffset + Length) of the window when it lies inside it. */
static RC95LDR_STATUS
WipeRange(const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba,
          uint64_t BlockCount, uint64_t ByteOffset, uint32_t Length,
          uint8_t *Scratch, size_t ScratchLength)
{
    uint64_t BlockSize = Device->BlockSize;
    uint64_t FirstBlock = ByteOffset / BlockSize;
    uint64_t Blocks = ((uint64_t)Length + BlockSize - 1u) / BlockSize;

    if (FirstBlock >= BlockCount)
        return Rc95LdrSuccess;
    if (Blocks > BlockCount - FirstBlock)
        Blocks = BlockCount - FirstBlock;
    return Rc95MkBtrfsZeroBlocks(Device, StartLba + FirstBlock, Blocks,
                                 Scratch, ScratchLength);
}

RC95LDR_STATUS
Rc95MkBtrfsWipeSignatures(const RC95LDR_BLOCK_DEVICE *Device,
                          uint64_t StartLba, uint64_t BlockCount,
                          uint8_t *Scratch, size_t ScratchLength)
{
    RC95LDR_STATUS Status;

    if (!Device || !Scratch || !Device->BlockSize ||
        ScratchLength < Device->BlockSize)
        return Rc95LdrInvalidParameter;
    if (!Device->Write)
        return Rc95LdrUnsupported;
    if (StartLba > Device->BlockCount ||
        BlockCount > Device->BlockCount - StartLba)
        return Rc95LdrOutOfBounds;

    /* Boot sector / VBR, FAT and NTFS parameter blocks, ext superblock. */
    Status = WipeRange(Device, StartLba, BlockCount, 0, WIPE_BOOT_AREA_BYTES,
                       Scratch, ScratchLength);
    if (Status == Rc95LdrSuccess)
        Status = WipeRange(Device, StartLba, BlockCount,
                           RC95MKBTRFS_SUPERBLOCK_OFFSET,
                           RC95MKBTRFS_SUPERBLOCK_SIZE, Scratch,
                           ScratchLength);
    if (Status == Rc95LdrSuccess)
        Status = WipeRange(Device, StartLba, BlockCount,
                           RC95MKBTRFS_SUPERBLOCK_MIRROR1,
                           RC95MKBTRFS_SUPERBLOCK_SIZE, Scratch,
                           ScratchLength);
    if (Status == Rc95LdrSuccess)
        Status = WipeRange(Device, StartLba, BlockCount,
                           RC95MKBTRFS_SUPERBLOCK_MIRROR2,
                           RC95MKBTRFS_SUPERBLOCK_SIZE, Scratch,
                           ScratchLength);
    return Status;
}

RC95LDR_STATUS
Rc95MkBtrfsDeletePartition(RC95MKBTRFS_DISK *Disk, uint32_t Slot,
                           int WipeSignatures, uint8_t *Scratch,
                           size_t ScratchLength)
{
    RC95LDR_STATUS Status;
    RC95MKBTRFS_PARTITION Saved;

    if (!Disk || !Scratch || ScratchLength < RC95MKBTRFS_SCRATCH_SIZE ||
        ScratchLength < Disk->Device.BlockSize ||
        Slot >= RC95MKBTRFS_MBR_SLOTS)
        return Rc95LdrInvalidParameter;
    if (!Disk->Device.Write)
        return Rc95LdrUnsupported;
    if (Disk->Scheme == Rc95MkBtrfsSchemeGpt)
        return Rc95LdrUnsupported;
    if (Disk->Scheme != Rc95MkBtrfsSchemeMbr)
        return Rc95LdrNotFound;
    if (Disk->Damaged)
        return Rc95LdrCorruptData;
    if (!Disk->Partitions[Slot].Present)
        return Rc95LdrNotFound;

    Saved = Disk->Partitions[Slot];
    if (WipeSignatures && Saved.FileSystem != Rc95MkBtrfsFsExtended)
    {
        Status = Rc95MkBtrfsWipeSignatures(&Disk->Device, Saved.StartLba,
                                           Saved.SectorCount, Scratch,
                                           ScratchLength);
        if (Status != Rc95LdrSuccess)
            return Status;
    }

    /* Rebuild the table from the model with the slot cleared. */
    Status = Rc95LdrReadBlocks(&Disk->Device, 0, 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    memset(Scratch + RC95MKBTRFS_MBR_TABLE_OFFSET +
               Slot * RC95MKBTRFS_MBR_ENTRY_SIZE,
           0, RC95MKBTRFS_MBR_ENTRY_SIZE);
    Rc95MkBtrfsPut16(Scratch + 510, RC95MKBTRFS_MBR_BOOT_SIGNATURE);
    Status = Rc95MkBtrfsWriteAndFlush(&Disk->Device, 0, 1, Scratch,
                                      ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    return Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
}
