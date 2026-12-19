/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/diskinfo.c
 *  PURPOSE:     Disk and MBR partition discovery, block helpers, formatting
 *               of sizes for the text UI
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "mkbtrfs.h"
#include <string.h>

#define BTRFS_MAGIC_OFFSET_IN_SUPERBLOCK 64u

void
Rc95MkBtrfsPut16(void *Destination, uint16_t Value)
{
    uint8_t *D = (uint8_t *)Destination;
    D[0] = (uint8_t)Value;
    D[1] = (uint8_t)(Value >> 8);
}

void
Rc95MkBtrfsPut32(void *Destination, uint32_t Value)
{
    uint8_t *D = (uint8_t *)Destination;
    unsigned I;
    for (I = 0; I < 4; ++I)
        D[I] = (uint8_t)(Value >> (8 * I));
}

void
Rc95MkBtrfsPut64(void *Destination, uint64_t Value)
{
    uint8_t *D = (uint8_t *)Destination;
    unsigned I;
    for (I = 0; I < 8; ++I)
        D[I] = (uint8_t)(Value >> (8 * I));
}

static int
BlockSizeValid(uint32_t BlockSize)
{
    return BlockSize >= 512u && BlockSize <= 4096u &&
           (BlockSize & (BlockSize - 1u)) == 0;
}

uint64_t
Rc95MkBtrfsAlignBlocks(const RC95LDR_BLOCK_DEVICE *Device)
{
    if (!Device || !BlockSizeValid(Device->BlockSize))
        return 0;
    return RC95MKBTRFS_ALIGN_BYTES / Device->BlockSize;
}

RC95LDR_STATUS
Rc95MkBtrfsWriteAndFlush(const RC95LDR_BLOCK_DEVICE *Device, uint64_t Lba,
                         uint32_t Count, const void *Buffer,
                         size_t BufferLength)
{
    RC95LDR_STATUS Status;
    if (!Device)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrWriteBlocks(Device, Lba, Count, Buffer, BufferLength);
    if (Status == Rc95LdrSuccess && Device->Flush)
        Status = Device->Flush(Device->DeviceContext);
    return Status;
}

RC95LDR_STATUS
Rc95MkBtrfsZeroBlocks(const RC95LDR_BLOCK_DEVICE *Device, uint64_t Lba,
                      uint64_t Count, uint8_t *Scratch, size_t ScratchLength)
{
    uint64_t PerWrite;
    RC95LDR_STATUS Status = Rc95LdrSuccess;

    if (!Device || !Scratch || !BlockSizeValid(Device->BlockSize))
        return Rc95LdrInvalidParameter;
    if (ScratchLength < Device->BlockSize)
        return Rc95LdrBufferTooSmall;
    if (Lba > Device->BlockCount || Count > Device->BlockCount - Lba)
        return Rc95LdrOutOfBounds;

    PerWrite = ScratchLength / Device->BlockSize;
    if (PerWrite > 0x10000u)
        PerWrite = 0x10000u;
    memset(Scratch, 0, (size_t)(PerWrite * Device->BlockSize));
    while (Count && Status == Rc95LdrSuccess)
    {
        uint64_t Chunk = Count < PerWrite ? Count : PerWrite;
        Status = Rc95LdrWriteBlocks(Device, Lba, (uint32_t)Chunk, Scratch,
                                    (size_t)(Chunk * Device->BlockSize));
        Lba += Chunk;
        Count -= Chunk;
    }
    if (Status == Rc95LdrSuccess && Device->Flush)
        Status = Device->Flush(Device->DeviceContext);
    return Status;
}

static int
IsExtendedType(uint8_t Type)
{
    return Type == RC95MKBTRFS_MBR_TYPE_EXTENDED ||
           Type == RC95MKBTRFS_MBR_TYPE_EXTENDED_LBA ||
           Type == RC95MKBTRFS_MBR_TYPE_LINUX_EXT;
}

/* Cheap content probe: never fails the caller, unreadable media is Unknown. */
static uint8_t
ProbeFileSystem(const RC95LDR_BLOCK_DEVICE *Device, uint64_t Start,
                uint64_t Count, uint8_t *Scratch, size_t ScratchLength)
{
    uint64_t SuperblockLba = 65536u / Device->BlockSize;

    if (Rc95LdrReadBlocks(Device, Start, 1, Scratch, ScratchLength) ==
        Rc95LdrSuccess)
    {
        if (!memcmp(Scratch + 3, "NTFS    ", 8))
            return Rc95MkBtrfsFsNtfs;
        if (!memcmp(Scratch + 82, "FAT32   ", 8) ||
            (!memcmp(Scratch + 54, "FAT", 3) &&
             Scratch[510] == 0x55 && Scratch[511] == 0xAA))
            return Rc95MkBtrfsFsFat;
    }
    if (Count > SuperblockLba &&
        Rc95LdrReadBlocks(Device, Start + SuperblockLba, 1, Scratch,
                          ScratchLength) == Rc95LdrSuccess &&
        !memcmp(Scratch + BTRFS_MAGIC_OFFSET_IN_SUPERBLOCK, "_BHRfS_M", 8))
        return Rc95MkBtrfsFsBtrfs;
    return Rc95MkBtrfsFsUnknown;
}

RC95LDR_STATUS
Rc95MkBtrfsOpenDisk(const RC95LDR_BLOCK_DEVICE *Device, uint32_t Index,
                    const char *Name, uint8_t *Scratch, size_t ScratchLength,
                    RC95MKBTRFS_DISK *Disk)
{
    uint8_t Table[RC95MKBTRFS_MBR_SLOTS * RC95MKBTRFS_MBR_ENTRY_SIZE];
    uint32_t Slot, Other;
    RC95LDR_STATUS Status;
    size_t NameLength = 0;

    if (!Device || !Disk || !Scratch || !Device->Read ||
        !BlockSizeValid(Device->BlockSize) || !Device->BlockCount)
        return Rc95LdrInvalidParameter;
    if (ScratchLength < RC95MKBTRFS_SCRATCH_SIZE ||
        ScratchLength < Device->BlockSize)
        return Rc95LdrBufferTooSmall;

    memset(Disk, 0, sizeof(*Disk));
    Disk->Device = *Device;
    Disk->Index = Index;
    if (Name)
        while (Name[NameLength] && NameLength < RC95MKBTRFS_NAME_MAX - 1u)
        {
            Disk->Name[NameLength] = Name[NameLength];
            ++NameLength;
        }

    Status = Rc95LdrReadBlocks(&Disk->Device, 0, 1, Scratch, ScratchLength);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Rc95LdrReadU16(Scratch + 510) != RC95MKBTRFS_MBR_BOOT_SIGNATURE)
    {
        Disk->Scheme = Rc95MkBtrfsSchemeNone;
        return Rc95LdrSuccess;
    }

    Disk->Scheme = Rc95MkBtrfsSchemeMbr;
    Disk->Signature = Rc95LdrReadU32(Scratch + RC95MKBTRFS_MBR_SIGNATURE_OFFSET);
    memcpy(Table, Scratch + RC95MKBTRFS_MBR_TABLE_OFFSET, sizeof(Table));

    for (Slot = 0; Slot < RC95MKBTRFS_MBR_SLOTS; ++Slot)
    {
        const uint8_t *E = Table + Slot * RC95MKBTRFS_MBR_ENTRY_SIZE;
        RC95MKBTRFS_PARTITION *P = &Disk->Partitions[Slot];
        uint64_t Start = Rc95LdrReadU32(E + 8);
        uint64_t Count = Rc95LdrReadU32(E + 12);

        if (E[4] == RC95MKBTRFS_MBR_TYPE_GPT_PROTECTIVE)
        {
            Disk->Scheme = Rc95MkBtrfsSchemeGpt;
            memset(Disk->Partitions, 0, sizeof(Disk->Partitions));
            Disk->Damaged = 0;
            return Rc95LdrSuccess;
        }
        if (E[0] != 0 && E[0] != RC95MKBTRFS_MBR_ACTIVE)
            Disk->Damaged = 1;
        if (!E[4] || !Count)
            continue;
        if (!Start || Start >= Disk->Device.BlockCount ||
            Count > Disk->Device.BlockCount - Start)
        {
            Disk->Damaged = 1;
            continue;
        }
        P->Present = 1;
        P->Active = E[0] == RC95MKBTRFS_MBR_ACTIVE;
        P->Type = E[4];
        P->StartLba = Start;
        P->SectorCount = Count;
        P->FileSystem = IsExtendedType(E[4]) ? Rc95MkBtrfsFsExtended
                                             : Rc95MkBtrfsFsUnknown;
    }

    for (Slot = 0; Slot < RC95MKBTRFS_MBR_SLOTS; ++Slot)
        for (Other = Slot + 1; Other < RC95MKBTRFS_MBR_SLOTS; ++Other)
        {
            const RC95MKBTRFS_PARTITION *A = &Disk->Partitions[Slot];
            const RC95MKBTRFS_PARTITION *B = &Disk->Partitions[Other];
            if (A->Present && B->Present &&
                A->StartLba < B->StartLba + B->SectorCount &&
                B->StartLba < A->StartLba + A->SectorCount)
                Disk->Damaged = 1;
        }

    for (Slot = 0; Slot < RC95MKBTRFS_MBR_SLOTS; ++Slot)
    {
        RC95MKBTRFS_PARTITION *P = &Disk->Partitions[Slot];
        if (P->Present && P->FileSystem != Rc95MkBtrfsFsExtended)
            P->FileSystem = ProbeFileSystem(&Disk->Device, P->StartLba,
                                            P->SectorCount, Scratch,
                                            ScratchLength);
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95MkBtrfsRefreshDisk(RC95MKBTRFS_DISK *Disk, uint8_t *Scratch,
                       size_t ScratchLength)
{
    RC95LDR_BLOCK_DEVICE Device;
    char Name[RC95MKBTRFS_NAME_MAX];
    uint32_t Index;

    if (!Disk)
        return Rc95LdrInvalidParameter;
    Device = Disk->Device;
    Index = Disk->Index;
    memcpy(Name, Disk->Name, sizeof(Name));
    Name[RC95MKBTRFS_NAME_MAX - 1u] = 0;
    return Rc95MkBtrfsOpenDisk(&Device, Index, Name, Scratch, ScratchLength,
                               Disk);
}

static uint64_t
AlignUp(uint64_t Value, uint64_t Align)
{
    return (Value + Align - 1u) / Align * Align;
}

RC95LDR_STATUS
Rc95MkBtrfsFindFreeRange(const RC95MKBTRFS_DISK *Disk, uint64_t MinSectors,
                         uint64_t *StartLba, uint64_t *SectorCount)
{
    uint64_t Align, Limit, Cursor, BestStart = 0, BestCount = 0;
    uint32_t Order[RC95MKBTRFS_MBR_SLOTS], N = 0, I, J;

    if (!Disk || !StartLba || !SectorCount)
        return Rc95LdrInvalidParameter;
    Align = Rc95MkBtrfsAlignBlocks(&Disk->Device);
    if (!Align)
        return Rc95LdrInvalidParameter;

    Limit = Disk->Device.BlockCount;
    if (Limit > RC95MKBTRFS_MBR_MAX_LBA)
        Limit = RC95MKBTRFS_MBR_MAX_LBA;
    Limit = Limit / Align * Align;

    for (I = 0; I < RC95MKBTRFS_MBR_SLOTS; ++I)
        if (Disk->Partitions[I].Present)
        {
            for (J = N; J > 0 && Disk->Partitions[Order[J - 1u]].StartLba >
                                     Disk->Partitions[I].StartLba; --J)
                Order[J] = Order[J - 1u];
            Order[J] = I;
            ++N;
        }

    Cursor = Align;                      /* the first MiB stays reserved */
    for (I = 0; I <= N; ++I)
    {
        uint64_t GapStart = AlignUp(Cursor, Align);
        uint64_t GapEnd = Limit;
        if (I < N)
        {
            const RC95MKBTRFS_PARTITION *P = &Disk->Partitions[Order[I]];
            if (P->StartLba < GapEnd)
                GapEnd = P->StartLba;
            GapEnd = GapEnd / Align * Align;
            if (P->StartLba + P->SectorCount > Cursor)
                Cursor = P->StartLba + P->SectorCount;
        }
        if (GapEnd > GapStart && GapEnd - GapStart > BestCount)
        {
            BestStart = GapStart;
            BestCount = GapEnd - GapStart;
        }
    }
    if (!BestCount || BestCount < MinSectors)
        return Rc95LdrNotFound;
    *StartLba = BestStart;
    *SectorCount = BestCount;
    return Rc95LdrSuccess;
}

void
Rc95MkBtrfsFormatU64(uint64_t Value, char *Out)
{
    char Reverse[21];
    unsigned N = 0, I;
    do {
        Reverse[N++] = (char)('0' + (unsigned)(Value % 10u));
        Value /= 10u;
    } while (Value);
    for (I = 0; I < N; ++I)
        Out[I] = Reverse[N - 1u - I];
    Out[N] = 0;
}

void
Rc95MkBtrfsFormatSize(uint64_t Bytes, char *Out)
{
    static const char *const Units[] = { "KiB", "MiB", "GiB", "TiB" };
    unsigned Unit = 0, Length;
    uint64_t Whole;
    uint64_t Scale = 1024ull;

    while (Unit < 3u && Bytes >= Scale * 1024ull)
    {
        Scale *= 1024ull;
        ++Unit;
    }
    Whole = Bytes / Scale;
    Rc95MkBtrfsFormatU64(Whole, Out);
    Length = (unsigned)strlen(Out);
    if (Unit >= 2u)
    {
        unsigned Tenth = (unsigned)((Bytes % Scale) * 10u / Scale);
        Out[Length++] = '.';
        Out[Length++] = (char)('0' + Tenth);
    }
    Out[Length++] = ' ';
    memcpy(Out + Length, Units[Unit], 4);
}

const char *
Rc95MkBtrfsPartitionTypeName(uint8_t Type)
{
    switch (Type)
    {
        case RC95MKBTRFS_MBR_TYPE_BTRFS:       return "Linux (Btrfs)";
        case RC95MKBTRFS_MBR_TYPE_NTFS:        return "NTFS/HPFS";
        case 0x01: case 0x04: case 0x06: case 0x0E:
        case RC95MKBTRFS_MBR_TYPE_FAT32_CHS:
        case RC95MKBTRFS_MBR_TYPE_FAT32_LBA:   return "FAT";
        case RC95MKBTRFS_MBR_TYPE_EXTENDED:
        case RC95MKBTRFS_MBR_TYPE_EXTENDED_LBA:return "Extended";
        case RC95MKBTRFS_MBR_TYPE_LINUX_EXT:   return "Linux extended";
        case RC95MKBTRFS_MBR_TYPE_GPT_PROTECTIVE: return "GPT protective";
        default:                               return "Other";
    }
}

const char *
Rc95MkBtrfsFileSystemName(uint8_t FileSystem)
{
    switch (FileSystem)
    {
        case Rc95MkBtrfsFsBtrfs:    return "Btrfs";
        case Rc95MkBtrfsFsNtfs:     return "NTFS";
        case Rc95MkBtrfsFsFat:      return "FAT";
        case Rc95MkBtrfsFsExtended: return "-";
        default:                    return "unknown";
    }
}

const char *
Rc95MkBtrfsSchemeName(uint8_t Scheme)
{
    switch (Scheme)
    {
        case Rc95MkBtrfsSchemeMbr: return "MBR";
        case Rc95MkBtrfsSchemeGpt: return "GPT (read-only here)";
        default:                   return "no partition table";
    }
}
