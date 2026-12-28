/*
 * PROJECT:    RC95-OS Bootsect
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate, merge and transactionally update native BIOS VBRs
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <string.h>
#include "bootsect_core.h"
#include "bootcode_images.h"

static uint32_t
Read16(const uint8_t *Data)
{
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8);
}

static uint32_t
Read32(const uint8_t *Data)
{
    return Read16(Data) | (Read16(Data + 2) << 16);
}

static uint64_t
Read64(const uint8_t *Data)
{
    return Read32(Data) | ((uint64_t)Read32(Data + 4) << 32);
}

static int
PowerOfTwo(unsigned Value)
{
    return Value && !(Value & (Value - 1));
}

/* The current RC95LDR NTFS bootstrap supports 512..4096-byte records. */
static int
NtfsRecordSize(unsigned Field, unsigned ClusterBytes, unsigned SectorBytes)
{
    unsigned Bytes;

    if (Field >= 128)
    {
        unsigned Shift = 256 - Field;
        if (Shift < 9 || Shift > 12)
            return 0;
        Bytes = 1u << Shift;
    }
    else
    {
        Bytes = Field * ClusterBytes;
    }

    return Bytes >= SectorBytes && Bytes <= 4096 && PowerOfTwo(Bytes);
}

BOOTSECT_RESULT
BootsectGetLayout(
    const uint8_t *Boot,
    unsigned BytesPerSector,
    uint64_t VolumeSectors,
    uint64_t FirstSector,
    BOOTSECT_LAYOUT *Layout)
{
    uint64_t Total, FatSectors, DataStart, Clusters, FatEntries;
    unsigned Spc, Reserved, FatCount, RootEntries, Fat16Size;
    unsigned FsInfo, Backup;

    memset(Layout, 0, sizeof(*Layout));
    Layout->BackupSector = BOOTSECT_NO_BACKUP;

    if ((BytesPerSector != BOOTSECT_SECTOR_SIZE &&
         BytesPerSector != BOOTSECT_MAX_SECTOR_SIZE) ||
        Read16(Boot + 0x0B) != BytesPerSector)
        return BootsectUnsupportedSectorSize;

    if (Boot[510] != 0x55 || Boot[511] != 0xAA ||
        (Boot[0] != 0xEB && Boot[0] != 0xE9))
        return BootsectInvalidBpb;

    /*
     * All three native VBRs calculate absolute LBAs in 32-bit registers,
     * and use the BPB hidden-sector field for the partition start.
     */
    if (!VolumeSectors || FirstSector > UINT32_MAX ||
        VolumeSectors - 1 > UINT32_MAX - FirstSector ||
        (Read32(Boot + 0x1C) && Read32(Boot + 0x1C) != FirstSector))
        return BootsectUnsupportedLayout;

    /* The RC95 formatters may leave HiddenSectors zero (e.g. GPT FAT or
     * when the NTFS partition query was unavailable). Use the independently
     * queried partition start; never accept a conflicting nonzero value. */
    Layout->FirstSector = (uint32_t)FirstSector;
    Layout->BytesPerSector = BytesPerSector;

    Spc = Boot[0x0D];
    if (!PowerOfTwo(Spc) || Spc > 128)
        return BootsectUnsupportedLayout;

    Reserved = Read16(Boot + 0x0E);
    FatCount = Boot[0x10];
    RootEntries = Read16(Boot + 0x11);
    Fat16Size = Read16(Boot + 0x16);

    if (memcmp(Boot + 3, "NTFS    ", 8) == 0)
    {
        uint64_t Mft, Mirror;

        Total = Read64(Boot + 0x28);
        if (Reserved || FatCount || RootEntries || Read16(Boot + 0x13) ||
            Fat16Size || Read32(Boot + 0x20) || Total < 16)
            return BootsectInvalidBpb;

        /*
         * NTFS reserves its final partition sector for the backup VBR,
         * outside the addressable sector count. Require that layout
         * before writing the backup (as used by the RC95 NTFS formatter).
         */
        if (Total != VolumeSectors - 1 ||
            !NtfsRecordSize(Boot[0x40], Spc * BytesPerSector, BytesPerSector) ||
            !NtfsRecordSize(Boot[0x44], Spc * BytesPerSector, BytesPerSector))
            return BootsectUnsupportedLayout;

        Clusters = Total / Spc;
        Mft = Read64(Boot + 0x30);
        Mirror = Read64(Boot + 0x38);
        if (!Mft || Mft >= Clusters || Mirror >= Clusters || Mft == Mirror)
            return BootsectInvalidBpb;
        if (Mft >= ((uint64_t)1 << 31))
            return BootsectUnsupportedLayout;

        Layout->FileSystem = BootsectNtfs;
        Layout->ImageSectors = BOOTSECT_MAX_IMAGE_BYTES / BytesPerSector;
        Layout->BpbEnd = 0x54;
        Layout->BackupSector = Total;
        return BootsectSuccess;
    }

    /* Do not interpret unrelated OEM-based file systems as FAT. */
    if (!memcmp(Boot + 3, "EXFAT   ", 8) ||
        !memcmp(Boot + 3, "ReFS    ", 8))
        return BootsectUnsupportedFilesystem;

    Total = Read16(Boot + 0x13);
    if (Total)
    {
        if (Read32(Boot + 0x20))
            return BootsectInvalidBpb;
    }
    else
    {
        Total = Read32(Boot + 0x20);
    }

    if (!Reserved || !FatCount || FatCount > 2 || !Total || Total > VolumeSectors)
        return BootsectInvalidBpb;

    FatSectors = Fat16Size ? Fat16Size : Read32(Boot + 0x24);
    if (!FatSectors)
        return BootsectInvalidBpb;

    DataStart = Reserved + FatSectors * FatCount +
                ((uint64_t)RootEntries * 32 + BytesPerSector - 1) / BytesPerSector;
    if (DataStart >= Total)
        return BootsectInvalidBpb;

    Clusters = (Total - DataStart) / Spc;
    if (Clusters < 4085)
        return BootsectUnsupportedFilesystem; /* FAT12 is not FAT16. */

    if (Clusters < 65525)
    {
        FatEntries = FatSectors * (BytesPerSector / 2);
        if (!RootEntries || !Fat16Size || FatEntries < Clusters + 2)
            return BootsectInvalidBpb;

        Layout->FileSystem = BootsectFat16;
        Layout->ImageSectors = 1;
        Layout->BpbEnd = 0x5A;
        return BootsectSuccess;
    }

    FatEntries = FatSectors * (BytesPerSector / 4);
    if (Fat16Size || RootEntries || Read16(Boot + 0x13) ||
        Read16(Boot + 0x2A) || Clusters > 0x0FFFFFEEu ||
        FatEntries < Clusters + 2 ||
        Read32(Boot + 0x2C) < 2 || Read32(Boot + 0x2C) >= Clusters + 2)
        return BootsectInvalidBpb;

    /* The native FAT32 VBR reads the first FAT, not an alternate active FAT. */
    if ((Read16(Boot + 0x28) & 0x80) && (Read16(Boot + 0x28) & 0x0F))
        return BootsectUnsupportedLayout;

    FsInfo = Read16(Boot + 0x30);
    Backup = Read16(Boot + 0x32);
    if ((FsInfo != 0xFFFF && FsInfo && FsInfo >= Reserved) ||
        (Backup != 0xFFFF && Backup &&
         (Backup >= Reserved || Backup == FsInfo)))
        return BootsectInvalidBpb;

    Layout->FileSystem = BootsectFat32;
    Layout->ImageSectors = 1;
    Layout->BpbEnd = 0x5A;
    if (Backup && Backup != 0xFFFF)
        Layout->BackupSector = Backup;

    return BootsectSuccess;
}

/* One contiguous write, with its undo image captured before any writes. */
typedef struct _BOOTSECT_RANGE
{
    uint64_t Sector;
    unsigned Count;
    const uint8_t *Before;
    const uint8_t *After;
    int Attempted;
} BOOTSECT_RANGE;

static int
VerifyRange(const BOOTSECT_IO *Io, const BOOTSECT_RANGE *Range,
            const uint8_t *Expected, uint8_t *Scratch, unsigned SectorBytes)
{
    return Io->Read(Io->Context, Range->Sector, Range->Count, Scratch) &&
           !memcmp(Scratch, Expected, Range->Count * SectorBytes);
}

BOOTSECT_RESULT
BootsectUpdateWithImage(
    const BOOTSECT_IO *Io,
    const BOOTSECT_LAYOUT *Layout,
    const uint8_t *Primary,
    const uint8_t *Image,
    unsigned ImageBytes,
    int CheckOnly,
    int *Changed)
{
    uint8_t Before[BOOTSECT_MAX_IMAGE_BYTES];
    uint8_t After[sizeof(Before)], Scratch[sizeof(Before)];
    uint8_t BackupBefore[BOOTSECT_MAX_SECTOR_SIZE], BackupAfter[sizeof(BackupBefore)];
    unsigned Length, ExpectedBytes, Count = 0, Index;
    unsigned SectorBytes = Layout->BytesPerSector;
    const uint8_t *NativeImage;
    BOOTSECT_RANGE Ranges[3];
    int Restored = 1;

    *Changed = 0;
    if (SectorBytes != BOOTSECT_SECTOR_SIZE &&
        SectorBytes != BOOTSECT_MAX_SECTOR_SIZE)
        return BootsectUnsupportedSectorSize;

    switch (Layout->FileSystem)
    {
        case BootsectFat16:
            if (Layout->ImageSectors != 1 || Layout->BpbEnd != 0x5a)
                return BootsectInvalidImage;
            NativeImage = Rc95Fat16Image;
            ExpectedBytes = sizeof(Rc95Fat16Image);
            break;
        case BootsectFat32:
            if (Layout->ImageSectors != 1 || Layout->BpbEnd != 0x5a)
                return BootsectInvalidImage;
            NativeImage = Rc95Fat32Image;
            ExpectedBytes = sizeof(Rc95Fat32Image);
            break;
        case BootsectNtfs:
            if (Layout->ImageSectors != BOOTSECT_MAX_IMAGE_BYTES / SectorBytes ||
                Layout->BpbEnd != 0x54)
                return BootsectInvalidImage;
            NativeImage = Rc95NtfsImage;
            ExpectedBytes = sizeof(Rc95NtfsImage);
            break;
        default: return BootsectUnsupportedFilesystem;
    }

    Length = Layout->ImageSectors * SectorBytes;
    if (!Image || ImageBytes != ExpectedBytes || Image[0] != 0xeb ||
        Image[1] != Layout->BpbEnd - 2 || Image[2] != 0x90 ||
        Image[510] != 0x55 || Image[511] != 0xaa)
        return BootsectInvalidImage;
    /* Older staged bootstrap images assume 512-byte sectors. Require
     * the known compatible native image on 4Kn rather than writing an
     * older image that cannot address the volume correctly. */
    if (SectorBytes == BOOTSECT_MAX_SECTOR_SIZE &&
        memcmp(Image, NativeImage, ImageBytes))
        return BootsectInvalidImage;
    for (Index = 3; Index < Layout->BpbEnd; ++Index)
        if (Image[Index])
            return BootsectInvalidImage;

    if (!Io->Read(Io->Context, 0, Layout->ImageSectors, Before))
        return BootsectReadFailed;
    if (memcmp(Before, Primary, SectorBytes))
        return BootsectChangedVolume;

    memcpy(After, Before, Length);
    memcpy(After, Image, ImageBytes);
    memcpy(After + 3, Before + 3, Layout->BpbEnd - 3);

    /* A zero formatter HiddenSectors field would make the BIOS bootstrap
     * read from the beginning of the disk rather than this partition. */
    if (Read32(Before + 0x1C) && Read32(Before + 0x1C) != Layout->FirstSector)
        return BootsectChangedVolume;
    for (Index = 0; Index < 4; ++Index)
        After[0x1C + Index] = (uint8_t)(Layout->FirstSector >> (Index * 8));

    memset(Ranges, 0, sizeof(Ranges));

    /* Publish the NTFS second stage and backup before replacing sector zero. */
    if (Layout->ImageSectors > 1)
    {
        Ranges[Count].Sector = 1;
        Ranges[Count].Count = Layout->ImageSectors - 1;
        Ranges[Count].Before = Before + SectorBytes;
        Ranges[Count++].After = After + SectorBytes;
    }
    if (Layout->BackupSector != BOOTSECT_NO_BACKUP)
    {
        if (!Io->Read(Io->Context, Layout->BackupSector, 1, BackupBefore))
            return BootsectReadFailed;
        /* A FAT image occupies only the first 512 bytes of a 4Kn sector.
         * Preserve the backup's independent tail, not the primary's tail. */
        memcpy(BackupAfter, BackupBefore, SectorBytes);
        memcpy(BackupAfter, After, ImageBytes < SectorBytes ? ImageBytes : SectorBytes);
        Ranges[Count].Sector = Layout->BackupSector;
        Ranges[Count].Count = 1;
        Ranges[Count].Before = BackupBefore;
        Ranges[Count++].After = BackupAfter;
    }
    Ranges[Count].Sector = 0;
    Ranges[Count].Count = 1;
    Ranges[Count].Before = Before;
    Ranges[Count++].After = After;

    for (Index = 0; Index < Count; ++Index)
    {
        BOOTSECT_RANGE *Range = &Ranges[Index];
        if (memcmp(Range->Before, Range->After, Range->Count * SectorBytes))
            *Changed = 1;
    }

    if (CheckOnly || !*Changed)
        return BootsectSuccess;

    for (Index = 0; Index < Count; ++Index)
    {
        BOOTSECT_RANGE *Range = &Ranges[Index];

        if (!memcmp(Range->Before, Range->After, Range->Count * SectorBytes))
            continue;

        /* Even a reported failure may have modified part of the range. */
        Range->Attempted = 1;
        if (!Io->Write(Io->Context, Range->Sector, Range->Count, Range->After) ||
            !Io->Flush(Io->Context) ||
            !VerifyRange(Io, Range, Range->After, Scratch, SectorBytes))
            goto Rollback;
    }

    return BootsectSuccess;

Rollback:
    /* Restore each attempted range, in reverse publication order. */
    for (Index = Count; Index != 0; --Index)
    {
        BOOTSECT_RANGE *Range = &Ranges[Index - 1];
        if (Range->Attempted &&
            !Io->Write(Io->Context, Range->Sector, Range->Count, Range->Before))
            Restored = 0;
    }
    if (!Io->Flush(Io->Context))
        Restored = 0;

    for (Index = 0; Index < Count; ++Index)
    {
        BOOTSECT_RANGE *Range = &Ranges[Index];
        if (Range->Attempted && !VerifyRange(Io, Range, Range->Before, Scratch, SectorBytes))
            Restored = 0;
    }

    return Restored ? BootsectRestored : BootsectRestoreFailed;
}

BOOTSECT_RESULT
BootsectUpdate(
    const BOOTSECT_IO *Io,
    const BOOTSECT_LAYOUT *Layout,
    const uint8_t *Primary,
    int CheckOnly,
    int *Changed)
{
    const uint8_t *Image;
    unsigned Size;
    switch (Layout->FileSystem)
    {
        case BootsectFat16: Image = Rc95Fat16Image; Size = sizeof(Rc95Fat16Image); break;
        case BootsectFat32: Image = Rc95Fat32Image; Size = sizeof(Rc95Fat32Image); break;
        case BootsectNtfs: Image = Rc95NtfsImage; Size = sizeof(Rc95NtfsImage); break;
        default: return BootsectUnsupportedFilesystem;
    }
    return BootsectUpdateWithImage(Io, Layout, Primary, Image, Size, CheckOnly, Changed);
}
