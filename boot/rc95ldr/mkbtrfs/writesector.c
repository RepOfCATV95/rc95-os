/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/writesector.c
 *  PURPOSE:     Writes a Btrfs VBR to an active partition
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "mkbtrfs.h"

#include <string.h>

/* The VBR image is 12 consecutive 512-byte sectors starting with the 0x55AA
 * boot sector; its PartitionLba dword (offset 0x1B0) is patched in at write
 * time so the boot code can find the partition without an MBR entry. */

RC95LDR_STATUS
Rc95MkBtrfsWriteVbr(const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba,
                    uint64_t BlockCount, const uint8_t *Image,
                    size_t ImageLength, uint8_t *Scratch, size_t ScratchLength)
{
    uint8_t Patched[RC95MKBTRFS_VBR_SIZE];
    uint64_t Blocks, Index;
    RC95LDR_STATUS Status;

    if (!Device || !Image || !Scratch)
        return Rc95LdrInvalidParameter;
    if (!Device->Write)
        return Rc95LdrUnsupported;
    /* The boot code addresses the disk in 512-byte units. */
    if (Device->BlockSize != 512u)
        return Rc95LdrUnsupported;
    if (ImageLength != RC95MKBTRFS_VBR_SIZE ||
        Image[510] != 0x55 || Image[511] != 0xAA)
        return Rc95LdrInvalidParameter;
    if (StartLba >= RC95MKBTRFS_MBR_MAX_LBA - 1u)
        return Rc95LdrUnsupported;         /* PartitionLba is 32 bits */
    if (StartLba > Device->BlockCount ||
        BlockCount > Device->BlockCount - StartLba)
        return Rc95LdrOutOfBounds;
    /* Keep clear of the superblock at 64 KiB and demand a Btrfs behind it. */
    if (BlockCount * Device->BlockSize <=
        RC95MKBTRFS_SUPERBLOCK_OFFSET + RC95MKBTRFS_SUPERBLOCK_SIZE)
        return Rc95LdrBufferTooSmall;
    if (ScratchLength < Device->BlockSize)
        return Rc95LdrBufferTooSmall;

    /* Refuse to place a boot sector on something that is not a Btrfs. */
    Status = Rc95LdrReadBlocks(Device,
                 StartLba + RC95MKBTRFS_SUPERBLOCK_OFFSET / Device->BlockSize,
                 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Rc95LdrReadU64(Scratch + 64) != RC95MKBTRFS_MAGIC)
        return Rc95LdrNotFound;

    memcpy(Patched, Image, sizeof(Patched));
    Rc95MkBtrfsPut32(Patched + RC95MKBTRFS_VBR_PARTITION_LBA_OFFSET,
                     (uint32_t)StartLba);
    Blocks = RC95MKBTRFS_VBR_SECTORS;
    Status = Rc95MkBtrfsWriteAndFlush(Device, StartLba, (uint32_t)Blocks,
                                      Patched, sizeof(Patched));
    if (Status != Rc95LdrSuccess)
        return Status;

    for (Index = 0; Index < Blocks; ++Index)
    {
        Status = Rc95LdrReadBlocks(Device, StartLba + Index, 1, Scratch,
                                   ScratchLength);
        if (Status != Rc95LdrSuccess)
            return Status;
        if (memcmp(Scratch, Patched + Index * 512u, 512u) != 0)
            return Rc95LdrIoError;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95MkBtrfsWriteMbrBootCode(RC95MKBTRFS_DISK *Disk, const uint8_t *Image,
                            size_t ImageLength, uint8_t *Scratch,
                            size_t ScratchLength)
{
    RC95LDR_STATUS Status;

    if (!Disk || !Image || !Scratch ||
        ScratchLength < RC95MKBTRFS_SCRATCH_SIZE ||
        ScratchLength < Disk->Device.BlockSize ||
        ImageLength != RC95MKBTRFS_MBR_SIZE ||
        Image[510] != 0x55 || Image[511] != 0xAA)
        return Rc95LdrInvalidParameter;
    if (!Disk->Device.Write)
        return Rc95LdrUnsupported;
    if (Disk->Scheme != Rc95MkBtrfsSchemeMbr)
        return Disk->Scheme == Rc95MkBtrfsSchemeGpt ? Rc95LdrUnsupported
                                                    : Rc95LdrNotFound;
    Status = Rc95LdrReadBlocks(&Disk->Device, 0, 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    /* Only code up to the disk signature; the table stays untouched. */
    memcpy(Scratch, Image, RC95MKBTRFS_MBR_BOOTCODE_SIZE);
    Status = Rc95MkBtrfsWriteAndFlush(&Disk->Device, 0, 1, Scratch,
                                      ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    return Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
}
