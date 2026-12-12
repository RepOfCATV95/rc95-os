/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/create.c
 *  PURPOSE:     MBR initialization and primary partition creation
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "mkbtrfs.h"
#include <string.h>

static uint64_t
SplitMix64(uint64_t *State)
{
    uint64_t Z = (*State += 0x9E3779B97F4A7C15ull);
    Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
    Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
    return Z ^ (Z >> 31);
}

/* Classic CHS tuple for an LBA; geometry 255/63, saturating at 1023/254/63. */
static void
LbaToChs(uint64_t Lba, uint8_t *Chs)
{
    uint32_t Cylinder, Head, Sector;
    if (Lba >= 1024ull * 255ull * 63ull)
    {
        Cylinder = 1023u; Head = 254u; Sector = 63u;
    }
    else
    {
        uint32_t InCylinder = (uint32_t)(Lba % (255u * 63u));
        Cylinder = (uint32_t)(Lba / (255u * 63u));
        Head = InCylinder / 63u;
        Sector = InCylinder % 63u + 1u;
    }
    Chs[0] = (uint8_t)Head;
    Chs[1] = (uint8_t)((Sector & 0x3Fu) | ((Cylinder >> 2) & 0xC0u));
    Chs[2] = (uint8_t)Cylinder;
}

static void
EncodeEntry(uint8_t *Entry, const RC95MKBTRFS_PARTITION *P)
{
    memset(Entry, 0, RC95MKBTRFS_MBR_ENTRY_SIZE);
    if (!P->Present)
        return;
    Entry[0] = P->Active ? RC95MKBTRFS_MBR_ACTIVE : 0;
    LbaToChs(P->StartLba, Entry + 1);
    Entry[4] = P->Type;
    LbaToChs(P->StartLba + P->SectorCount - 1u, Entry + 5);
    Rc95MkBtrfsPut32(Entry + 8, (uint32_t)P->StartLba);
    Rc95MkBtrfsPut32(Entry + 12, (uint32_t)P->SectorCount);
}

/* Rewrite the table (and signature) from the in-memory model. Everything in
 * the first device block outside the 512-byte MBR is preserved. */
static RC95LDR_STATUS
CommitTable(RC95MKBTRFS_DISK *Disk, uint8_t *Scratch, size_t ScratchLength)
{
    RC95LDR_STATUS Status;
    uint32_t Slot;

    Status = Rc95LdrReadBlocks(&Disk->Device, 0, 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    Rc95MkBtrfsPut32(Scratch + RC95MKBTRFS_MBR_SIGNATURE_OFFSET,
                     Disk->Signature);
    for (Slot = 0; Slot < RC95MKBTRFS_MBR_SLOTS; ++Slot)
        EncodeEntry(Scratch + RC95MKBTRFS_MBR_TABLE_OFFSET +
                        Slot * RC95MKBTRFS_MBR_ENTRY_SIZE,
                    &Disk->Partitions[Slot]);
    Rc95MkBtrfsPut16(Scratch + 510, RC95MKBTRFS_MBR_BOOT_SIGNATURE);
    return Rc95MkBtrfsWriteAndFlush(&Disk->Device, 0, 1, Scratch,
                                    ScratchLength);
}

static RC95LDR_STATUS
RequireEditableMbr(const RC95MKBTRFS_DISK *Disk, uint8_t *Scratch,
                   size_t ScratchLength)
{
    if (!Disk || !Scratch || ScratchLength < RC95MKBTRFS_SCRATCH_SIZE ||
        ScratchLength < Disk->Device.BlockSize)
        return Rc95LdrInvalidParameter;
    if (!Disk->Device.Write)
        return Rc95LdrUnsupported;
    if (Disk->Scheme == Rc95MkBtrfsSchemeGpt)
        return Rc95LdrUnsupported;
    if (Disk->Scheme != Rc95MkBtrfsSchemeMbr)
        return Rc95LdrNotFound;           /* initialize the disk first */
    if (Disk->Damaged)
        return Rc95LdrCorruptData;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95MkBtrfsInitializeMbr(RC95MKBTRFS_DISK *Disk, const uint8_t *BootCode,
                         uint64_t Entropy, uint8_t *Scratch,
                         size_t ScratchLength)
{
    RC95LDR_STATUS Status;
    uint64_t State;
    uint32_t Signature;
    uint64_t Blocks;

    if (!Disk || !Scratch || ScratchLength < RC95MKBTRFS_SCRATCH_SIZE ||
        ScratchLength < Disk->Device.BlockSize ||
        Disk->Device.BlockSize < 512u)
        return Rc95LdrInvalidParameter;
    if (!Disk->Device.Write)
        return Rc95LdrUnsupported;

    /* A GPT disk keeps its headers at LBA 1 and in the last LBA. Removing the
     * protective MBR alone would leave a half-alive GPT behind, so retire the
     * headers and the standard 32-sector entry arrays as well. */
    if (Disk->Scheme == Rc95MkBtrfsSchemeGpt)
    {
        Blocks = Disk->Device.BlockCount;
        if (Blocks > 1u)
        {
            uint64_t Front = Blocks - 1u < 33u ? Blocks - 1u : 33u;
            Status = Rc95MkBtrfsZeroBlocks(&Disk->Device, 1, Front, Scratch,
                                           ScratchLength);
            if (Status != Rc95LdrSuccess)
                return Status;
            Front = Blocks - 1u < 33u ? Blocks - 1u : 33u;
            Status = Rc95MkBtrfsZeroBlocks(&Disk->Device, Blocks - Front,
                                           Front, Scratch, ScratchLength);
            if (Status != Rc95LdrSuccess)
                return Status;
        }
    }

    Status = Rc95LdrReadBlocks(&Disk->Device, 0, 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (BootCode)
        memcpy(Scratch, BootCode, RC95MKBTRFS_MBR_BOOTCODE_SIZE);
    else if (Rc95LdrReadU16(Scratch + 510) != RC95MKBTRFS_MBR_BOOT_SIGNATURE)
        memset(Scratch, 0, RC95MKBTRFS_MBR_BOOTCODE_SIZE);

    State = Entropy ^ (Disk->Device.BlockCount * 0x2545F4914F6CDD1Dull) ^
            ((uint64_t)Disk->Index << 56);
    do {
        Signature = (uint32_t)SplitMix64(&State);
    } while (!Signature);

    memset(Scratch + RC95MKBTRFS_MBR_SIGNATURE_OFFSET, 0,
           RC95MKBTRFS_MBR_SIZE - RC95MKBTRFS_MBR_SIGNATURE_OFFSET);
    Rc95MkBtrfsPut32(Scratch + RC95MKBTRFS_MBR_SIGNATURE_OFFSET, Signature);
    Rc95MkBtrfsPut16(Scratch + 510, RC95MKBTRFS_MBR_BOOT_SIGNATURE);
    Status = Rc95MkBtrfsWriteAndFlush(&Disk->Device, 0, 1, Scratch,
                                      ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    return Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
}

RC95LDR_STATUS
Rc95MkBtrfsCreatePartition(RC95MKBTRFS_DISK *Disk, uint64_t StartLba,
                           uint64_t SectorCount, uint8_t MbrType, int Active,
                           uint32_t *SlotOut, uint8_t *Scratch,
                           size_t ScratchLength)
{
    RC95LDR_STATUS Status;
    uint64_t Align, Limit, FreeStart, FreeCount, End;
    uint32_t Slot, Index;

    Status = RequireEditableMbr(Disk, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (!MbrType || MbrType == RC95MKBTRFS_MBR_TYPE_GPT_PROTECTIVE ||
        MbrType == RC95MKBTRFS_MBR_TYPE_EXTENDED ||
        MbrType == RC95MKBTRFS_MBR_TYPE_EXTENDED_LBA ||
        MbrType == RC95MKBTRFS_MBR_TYPE_LINUX_EXT)
        return Rc95LdrInvalidParameter;

    Align = Rc95MkBtrfsAlignBlocks(&Disk->Device);
    if (!Align)
        return Rc95LdrInvalidParameter;
    Limit = Disk->Device.BlockCount;
    if (Limit > RC95MKBTRFS_MBR_MAX_LBA)
        Limit = RC95MKBTRFS_MBR_MAX_LBA;

    for (Slot = 0; Slot < RC95MKBTRFS_MBR_SLOTS; ++Slot)
        if (!Disk->Partitions[Slot].Present)
            break;
    if (Slot == RC95MKBTRFS_MBR_SLOTS)
        return Rc95LdrBufferTooSmall;     /* all four primary slots in use */

    if (!StartLba)
    {
        Status = Rc95MkBtrfsFindFreeRange(Disk, 1, &FreeStart, &FreeCount);
        if (Status != Rc95LdrSuccess)
            return Status;
        StartLba = FreeStart;
        if (!SectorCount || SectorCount > FreeCount)
        {
            if (SectorCount)
                return Rc95LdrOutOfBounds;
            SectorCount = FreeCount;
        }
    }
    else if (!SectorCount)
    {
        /* Extend to the next partition (or the end of the usable disk). */
        uint64_t Stop = Limit / Align * Align;
        for (Index = 0; Index < RC95MKBTRFS_MBR_SLOTS; ++Index)
        {
            const RC95MKBTRFS_PARTITION *P = &Disk->Partitions[Index];
            if (P->Present && P->StartLba > StartLba && P->StartLba < Stop)
                Stop = P->StartLba / Align * Align;
        }
        if (Stop <= StartLba)
            return Rc95LdrOutOfBounds;
        SectorCount = Stop - StartLba;
    }

    if (StartLba < Align || (StartLba % Align) != 0 || !SectorCount ||
        StartLba > Limit || SectorCount > Limit - StartLba)
        return Rc95LdrOutOfBounds;
    End = StartLba + SectorCount;
    for (Index = 0; Index < RC95MKBTRFS_MBR_SLOTS; ++Index)
    {
        const RC95MKBTRFS_PARTITION *P = &Disk->Partitions[Index];
        if (P->Present && StartLba < P->StartLba + P->SectorCount &&
            P->StartLba < End)
            return Rc95LdrAlreadyExists;
    }

    if (Active)
        for (Index = 0; Index < RC95MKBTRFS_MBR_SLOTS; ++Index)
            Disk->Partitions[Index].Active = 0;
    Disk->Partitions[Slot].Present = 1;
    Disk->Partitions[Slot].Active = Active ? 1 : 0;
    Disk->Partitions[Slot].Type = MbrType;
    Disk->Partitions[Slot].StartLba = StartLba;
    Disk->Partitions[Slot].SectorCount = SectorCount;
    Disk->Partitions[Slot].FileSystem = Rc95MkBtrfsFsUnknown;

    Status = CommitTable(Disk, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
    {
        Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
        return Status;
    }
    if (SlotOut)
        *SlotOut = Slot;
    return Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
}

RC95LDR_STATUS
Rc95MkBtrfsSetActivePartition(RC95MKBTRFS_DISK *Disk, uint32_t Slot,
                              uint8_t *Scratch, size_t ScratchLength)
{
    RC95LDR_STATUS Status;
    uint32_t Index;

    Status = RequireEditableMbr(Disk, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Slot >= RC95MKBTRFS_MBR_SLOTS || !Disk->Partitions[Slot].Present ||
        Disk->Partitions[Slot].FileSystem == Rc95MkBtrfsFsExtended)
        return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95MKBTRFS_MBR_SLOTS; ++Index)
        Disk->Partitions[Index].Active = (Index == Slot);
    Status = CommitTable(Disk, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
    {
        Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
        return Status;
    }
    return Rc95MkBtrfsRefreshDisk(Disk, Scratch, ScratchLength);
}
