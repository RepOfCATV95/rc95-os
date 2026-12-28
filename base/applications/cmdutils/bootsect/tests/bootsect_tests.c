/*
 * PROJECT:    RC95-OS Bootsect tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Host-side BPB validation, boot-code merging and undo tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../bootsect_core.h"
#include "../bootcode_images.h"

#define SECTOR BOOTSECT_SECTOR_SIZE
#define FIRST_SECTOR 2048
#define FAT16_SECTORS 32768
#define FAT32_SECTORS 131072
#define NTFS_SECTORS 32768

typedef struct _FAKE_VOLUME
{
    uint8_t Front[8 * SECTOR];
    uint8_t Backup[BOOTSECT_MAX_SECTOR_SIZE];
    unsigned SectorBytes;
    uint64_t BackupSector;
    unsigned Reads, Writes, Flushes;
    uint64_t WriteOrder[10];
    unsigned FailRead, FailWrite, FailFlush, CorruptWrite, FailRestore;
} FAKE_VOLUME;

static void
Put16(uint8_t *Field, unsigned Value)
{
    Field[0] = (uint8_t)Value;
    Field[1] = (uint8_t)(Value >> 8);
}

static void
Put32(uint8_t *Field, uint32_t Value)
{
    Put16(Field, Value & 0xFFFF);
    Put16(Field + 2, Value >> 16);
}

static void
Base(FAKE_VOLUME *Volume)
{
    uint8_t *B = Volume->Front;

    memset(Volume, 0, sizeof(*Volume));
    memset(Volume->Front, 0xCC, sizeof(Volume->Front));
    memset(Volume->Backup, 0xA5, sizeof(Volume->Backup));
    memset(B, 0, 0x5A);
    B[0] = 0xEB;
    B[1] = 0x3C;
    B[2] = 0x90;
    B[510] = 0x55;
    B[511] = 0xAA;
    Put16(B + 0x0B, SECTOR);
    B[0x0D] = 1;
    Put32(B + 0x1C, FIRST_SECTOR);
    Volume->SectorBytes = SECTOR;
    Volume->BackupSector = BOOTSECT_NO_BACKUP;
}

static void
Fat16(FAKE_VOLUME *Volume)
{
    uint8_t *B = Volume->Front;
    Base(Volume);
    memcpy(B + 3, "RC95FAT ", 8);
    Put16(B + 0x0E, 1);
    B[0x10] = 2;
    Put16(B + 0x11, 512);
    Put16(B + 0x13, FAT16_SECTORS);
    Put16(B + 0x16, 128);
    Put16(B + 0x18, 63);
    Put16(B + 0x1A, 255);
    B[0x26] = 0x29;
    memcpy(B + 0x36, "FAT16   ", 8);
    /* Filesystem boot code in 0x3E..0x59 must not affect RC95 execution. */
    memset(B + 0x3E, 0xDD, 0x5A - 0x3E);
}

static void
Fat32(FAKE_VOLUME *Volume)
{
    uint8_t *B = Volume->Front;
    Base(Volume);
    memcpy(B + 3, "RC95FAT ", 8);
    Put16(B + 0x0E, 32);
    B[0x10] = 2;
    Put32(B + 0x20, FAT32_SECTORS);
    Put32(B + 0x24, 1024);
    Put32(B + 0x2C, 2);
    Put16(B + 0x30, 1);
    Put16(B + 0x32, 6);
    B[0x42] = 0x29;
    memcpy(B + 0x52, "FAT32   ", 8);
    Volume->BackupSector = 6;
}

static void
Ntfs(FAKE_VOLUME *Volume)
{
    uint8_t *B = Volume->Front;
    Base(Volume);
    memcpy(B + 3, "NTFS    ", 8);
    B[0x0D] = 8;
    Put32(B + 0x28, NTFS_SECTORS - 1);
    Put32(B + 0x30, 4);
    Put32(B + 0x38, 8);
    B[0x40] = 0xF6;  /* -10 = 1024-byte FILE records */
    B[0x44] = 1;     /* 1 cluster = 4096-byte INDX records */
    B[0x48] = 42;
    Volume->BackupSector = NTFS_SECTORS - 1;
}

static uint8_t *
Address(FAKE_VOLUME *Volume, uint64_t Sector, unsigned Count)
{
    /* The FAT32 backup is in the reserved area, not a contiguous VBR image. */
    if (Sector == Volume->BackupSector && Count == 1)
        return Volume->Backup;

    assert(Sector < sizeof(Volume->Front) / Volume->SectorBytes &&
           Count <= sizeof(Volume->Front) / Volume->SectorBytes - Sector);
    return Volume->Front + Sector * Volume->SectorBytes;
}

static int
FakeRead(void *Context, uint64_t Sector, unsigned Count, void *Buffer)
{
    FAKE_VOLUME *Volume = Context;
    assert(Count);
    if (++Volume->Reads == Volume->FailRead)
        return 0;
    memcpy(Buffer, Address(Volume, Sector, Count), Count * Volume->SectorBytes);
    return 1;
}

static int
FakeWrite(void *Context, uint64_t Sector, unsigned Count, const void *Buffer)
{
    FAKE_VOLUME *Volume = Context;
    uint8_t *Target = Address(Volume, Sector, Count);
    unsigned Write = ++Volume->Writes;

    assert(Write <= sizeof(Volume->WriteOrder) / sizeof(Volume->WriteOrder[0]));
    Volume->WriteOrder[Write - 1] = Sector;
    if (Write == Volume->FailWrite)
    {
        /* Model a failed I/O which has already modified some bytes. */
        memcpy(Target, Buffer, 97);
        return 0;
    }
    if (Write == Volume->FailRestore)
        return 0;
    memcpy(Target, Buffer, Count * Volume->SectorBytes);
    if (Write == Volume->CorruptWrite)
        Target[87] ^= 0x55;
    return 1;
}

static int
FakeFlush(void *Context)
{
    FAKE_VOLUME *Volume = Context;
    return ++Volume->Flushes != Volume->FailFlush;
}

static BOOTSECT_RESULT
Layout(FAKE_VOLUME *Volume, uint64_t Sectors, BOOTSECT_LAYOUT *Result)
{
    return BootsectGetLayout(Volume->Front, Volume->SectorBytes, Sectors, FIRST_SECTOR, Result);
}

static BOOTSECT_RESULT
Update(FAKE_VOLUME *Volume, BOOTSECT_LAYOUT *Layout, int Check, int *Changed)
{
    uint8_t Primary[BOOTSECT_MAX_SECTOR_SIZE];
    BOOTSECT_IO Io = { Volume, FakeRead, FakeWrite, FakeFlush };

    memcpy(Primary, Volume->Front, Volume->SectorBytes);
    return BootsectUpdate(&Io, Layout, Primary, Check, Changed);
}

static void
Validation(void)
{
    FAKE_VOLUME V;
    BOOTSECT_LAYOUT L;

    Fat16(&V);
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectSuccess);
    assert(L.FileSystem == BootsectFat16 && L.ImageSectors == 1 &&
           L.BackupSector == BOOTSECT_NO_BACKUP);
    assert(BootsectGetLayout(V.Front, 4096, FAT16_SECTORS, FIRST_SECTOR, &L) ==
           BootsectUnsupportedSectorSize);
    assert(BootsectGetLayout(V.Front, SECTOR, FAT16_SECTORS, FIRST_SECTOR + 1, &L) ==
           BootsectUnsupportedLayout);
    assert(BootsectGetLayout(V.Front, SECTOR, FAT16_SECTORS, UINT32_MAX - 5, &L) ==
           BootsectUnsupportedLayout);
    assert(Layout(&V, FAT16_SECTORS - 1, &L) == BootsectInvalidBpb);
    V.Front[511] = 0;
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectInvalidBpb);

    Fat16(&V);
    Put16(V.Front + 0x13, 2880);
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectUnsupportedFilesystem);
    Put16(V.Front + 0x13, FAT16_SECTORS);
    Put16(V.Front + 0x16, 1);
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectInvalidBpb);
    Fat16(&V);
    V.Front[0x0D] = 3;
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectUnsupportedLayout);

    Fat32(&V);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectSuccess);
    assert(L.FileSystem == BootsectFat32 && L.ImageSectors == 1 && L.BackupSector == 6);
    Put16(V.Front + 0x32, 0);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectSuccess);
    assert(L.BackupSector == BOOTSECT_NO_BACKUP);
    Put16(V.Front + 0x32, 0xFFFF);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectSuccess);
    assert(L.BackupSector == BOOTSECT_NO_BACKUP);
    Put16(V.Front + 0x32, 1);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectInvalidBpb);
    Put16(V.Front + 0x32, 32);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectInvalidBpb);
    Put16(V.Front + 0x32, 6);
    Put16(V.Front + 0x28, 0x81);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectUnsupportedLayout);
    Fat32(&V);
    Put32(V.Front + 0x2C, 0);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectInvalidBpb);

    Ntfs(&V);
    assert(Layout(&V, NTFS_SECTORS, &L) == BootsectSuccess);
    assert(L.FileSystem == BootsectNtfs && L.ImageSectors == 8 &&
           L.BackupSector == NTFS_SECTORS - 1);
    assert(Layout(&V, NTFS_SECTORS + 1, &L) == BootsectUnsupportedLayout);
    V.Front[0x40] = 0xF3;
    assert(Layout(&V, NTFS_SECTORS, &L) == BootsectUnsupportedLayout);
    Ntfs(&V);
    Put32(V.Front + 0x30, NTFS_SECTORS);
    assert(Layout(&V, NTFS_SECTORS, &L) == BootsectInvalidBpb);
    Ntfs(&V);
    V.Front[0x10] = 2;
    assert(Layout(&V, NTFS_SECTORS, &L) == BootsectInvalidBpb);
}

static void
Install(void (*Build)(FAKE_VOLUME *), uint64_t Sectors,
        const uint8_t *Image, unsigned ExpectedWrites)
{
    FAKE_VOLUME V, Original;
    BOOTSECT_LAYOUT L;
    int Changed;

    Build(&V);
    Original = V;
    assert(Layout(&V, Sectors, &L) == BootsectSuccess);
    assert(Update(&V, &L, 1, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == 0 && V.Flushes == 0);
    assert(!memcmp(Original.Front, V.Front, sizeof(V.Front)));
    assert(!memcmp(Original.Backup, V.Backup, sizeof(V.Backup)));

    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == ExpectedWrites);
    assert(V.WriteOrder[ExpectedWrites - 1] == 0);
    assert(!memcmp(V.Front, Image, 3));
    assert(!memcmp(V.Front + 3, Original.Front + 3, L.BpbEnd - 3));
    assert(!memcmp(V.Front + L.BpbEnd, Image + L.BpbEnd, SECTOR - L.BpbEnd));
    if (L.BackupSector != BOOTSECT_NO_BACKUP)
    {
        assert(V.WriteOrder[ExpectedWrites - 2] == L.BackupSector);
        assert(!memcmp(V.Backup, V.Front, SECTOR));
    }
    if (L.ImageSectors == 8)
    {
        assert(V.WriteOrder[0] == 1);
        assert(!memcmp(V.Front + SECTOR, Image + SECTOR, 7 * SECTOR));
    }
    else
    {
        assert(!memcmp(V.Front + SECTOR, Original.Front + SECTOR, 7 * SECTOR));
    }

    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && !Changed);
    assert(V.Writes == ExpectedWrites); /* Idempotent */
}

static void
Rollback(void)
{
    FAKE_VOLUME V, Original;
    BOOTSECT_LAYOUT L;
    int Changed;
    unsigned Failure;

    for (Failure = 1; Failure <= 3; ++Failure)
    {
        Ntfs(&V);
        Original = V;
        assert(Layout(&V, NTFS_SECTORS, &L) == BootsectSuccess);
        V.FailWrite = Failure;
        assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
        assert(V.Writes == Failure * 2);
        assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
        assert(!memcmp(V.Backup, Original.Backup, sizeof(V.Backup)));
    }

    Fat32(&V);
    Original = V;
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectSuccess);
    V.FailRead = 2; /* Backup capture fails before any write. */
    assert(Update(&V, &L, 0, &Changed) == BootsectReadFailed && V.Writes == 0);

    Fat32(&V);
    Original = V;
    V.FailFlush = 2;
    assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
    assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
    assert(!memcmp(V.Backup, Original.Backup, sizeof(V.Backup)));

    Fat32(&V);
    Original = V;
    V.CorruptWrite = 1; /* Readback detects corruption despite successful write. */
    assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
    assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
    assert(!memcmp(V.Backup, Original.Backup, sizeof(V.Backup)));

    Fat32(&V);
    V.FailWrite = 2;
    V.FailRestore = 3;
    assert(Update(&V, &L, 0, &Changed) == BootsectRestoreFailed);

    Fat16(&V);
    Original = V;
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectSuccess);
    V.FailWrite = 1;
    assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
    assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
}

static void
NoBackupAndChangedVolume(void)
{
    FAKE_VOLUME V;
    BOOTSECT_LAYOUT L;
    BOOTSECT_IO Io = { &V, FakeRead, FakeWrite, FakeFlush };
    uint8_t Primary[SECTOR];
    int Changed;

    Fat32(&V);
    Put16(V.Front + 0x32, 0xFFFF);
    assert(Layout(&V, FAT32_SECTORS, &L) == BootsectSuccess);
    memcpy(Primary, V.Front, sizeof(Primary));
    V.Front[0x43] ^= 1;
    assert(BootsectUpdate(&Io, &L, Primary, 0, &Changed) == BootsectChangedVolume);
    assert(!V.Writes);

    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == 1 && V.WriteOrder[0] == 0);
    assert(V.Backup[0] == 0xA5);
}


static void
RepairZeroHiddenSectors(void (*Build)(FAKE_VOLUME *), uint64_t Sectors)
{
    FAKE_VOLUME V, Original;
    BOOTSECT_LAYOUT L;
    int Changed;

    Build(&V);
    Put32(V.Front + 0x1C, 0);
    Original = V;
    assert(Layout(&V, Sectors, &L) == BootsectSuccess);
    assert(L.FirstSector == FIRST_SECTOR);
    assert(Update(&V, &L, 1, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == 0 && !memcmp(V.Front, Original.Front, sizeof(V.Front)));

    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && Changed);
    assert(V.Front[0x1C] == 0 && V.Front[0x1D] == 8 &&
           V.Front[0x1E] == 0 && V.Front[0x1F] == 0);
    assert(!memcmp(V.Front + 3, Original.Front + 3, 0x1C - 3));
    assert(!memcmp(V.Front + 0x20, Original.Front + 0x20, L.BpbEnd - 0x20));
    if (L.BackupSector != BOOTSECT_NO_BACKUP)
        assert(!memcmp(V.Backup, V.Front, SECTOR));
    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && !Changed);

    V = Original;
    V.FailWrite = 1;
    assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
    assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
    assert(!memcmp(V.Backup, Original.Backup, sizeof(V.Backup)));
}

static void
StagedImage(void)
{
    FAKE_VOLUME V;
    BOOTSECT_LAYOUT L;
    BOOTSECT_IO Io = { &V, FakeRead, FakeWrite, FakeFlush };
    uint8_t Image[512];
    int Changed;

    Fat16(&V);
    assert(Layout(&V, FAT16_SECTORS, &L) == BootsectSuccess);
    memcpy(Image, Rc95Fat16Image, sizeof(Image));
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Image, 511, 0, &Changed) == BootsectInvalidImage);
    Image[3] = 1;
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Image, sizeof(Image), 0, &Changed) == BootsectInvalidImage);
    Image[3] = 0;
    Image[510] = 0;
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Image, sizeof(Image), 0, &Changed) == BootsectInvalidImage);
    assert(V.Reads == 0 && V.Writes == 0);
    Image[510] = 0x55;
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Image, sizeof(Image), 1, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == 0);
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Image, sizeof(Image), 0, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == 1);
}

static void
Native4Kn(void (*Build)(FAKE_VOLUME *), uint64_t Sectors,
          const uint8_t *Image, unsigned ImageBytes)
{
    FAKE_VOLUME V, Original;
    BOOTSECT_LAYOUT L;
    BOOTSECT_IO Io = { &V, FakeRead, FakeWrite, FakeFlush };
    uint8_t Staged[BOOTSECT_MAX_IMAGE_BYTES];
    unsigned ExpectedWrites, Error, Write;
    int Changed;

    Build(&V);
    V.SectorBytes = BOOTSECT_MAX_SECTOR_SIZE;
    Put16(V.Front + 0x0B, V.SectorBytes);
    Put32(V.Front + 0x1C, 0);
    if (Build == Ntfs)
    {
        V.Front[0x0D] = 1;
        V.Front[0x40] = 1;
    }
    Original = V;
    assert(Layout(&V, Sectors, &L) == BootsectSuccess);
    assert(L.BytesPerSector == 4096 && L.ImageSectors == 1);
    ExpectedWrites = L.BackupSector == BOOTSECT_NO_BACKUP ? 1 : 2;
    assert(Update(&V, &L, 1, &Changed) == BootsectSuccess && Changed);
    assert(!V.Writes && !V.Flushes);

    /* A staged 512-only (or otherwise mismatched) image must not be used. */
    memcpy(Staged, Image, ImageBytes);
    Staged[L.BpbEnd] ^= 1;
    assert(BootsectUpdateWithImage(&Io, &L, V.Front, Staged, ImageBytes,
                                   0, &Changed) == BootsectInvalidImage);
    assert(!V.Writes);
    memcpy(Staged, V.Front, sizeof(Staged));
    Staged[4095] ^= 1;
    assert(BootsectUpdateWithImage(&Io, &L, Staged, Image, ImageBytes,
                                   0, &Changed) == BootsectChangedVolume);
    assert(!V.Writes);

    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && Changed);
    assert(V.Writes == ExpectedWrites && V.WriteOrder[V.Writes - 1] == 0);
    assert(!memcmp(V.Front, Image, 3));
    assert(!memcmp(V.Front + L.BpbEnd, Image + L.BpbEnd, ImageBytes - L.BpbEnd));
    assert(V.Front[0x1C] == 0 && V.Front[0x1D] == 8);
    assert(!memcmp(V.Front + 3, Original.Front + 3, 0x1C - 3));
    assert(!memcmp(V.Front + 0x20, Original.Front + 0x20, L.BpbEnd - 0x20));
    assert(!memcmp(V.Front + ImageBytes, Original.Front + ImageBytes,
                   sizeof(V.Front) - ImageBytes));
    if (L.BackupSector != BOOTSECT_NO_BACKUP)
    {
        assert(V.WriteOrder[0] == L.BackupSector);
        assert(!memcmp(V.Backup, V.Front, ImageBytes));
        assert(!memcmp(V.Backup + ImageBytes, Original.Backup + ImageBytes,
                       sizeof(V.Backup) - ImageBytes));
    }
    assert(Update(&V, &L, 0, &Changed) == BootsectSuccess && !Changed);
    assert(V.Writes == ExpectedWrites);

    /* Exercise partial writes, flush errors and read-back corruption at
     * every publication point, checking whole 4096-byte undo images. */
    for (Error = 0; Error < 3; ++Error)
    {
        for (Write = 1; Write <= ExpectedWrites; ++Write)
        {
            V = Original;
            if (Error == 0)
                V.FailWrite = Write;
            else if (Error == 1)
                V.FailFlush = Write;
            else
                V.CorruptWrite = Write;
            assert(Update(&V, &L, 0, &Changed) == BootsectRestored);
            assert(!memcmp(V.Front, Original.Front, sizeof(V.Front)));
            assert(!memcmp(V.Backup, Original.Backup, sizeof(V.Backup)));
        }
    }

    if (Build == Ntfs)
    {
        V = Original;
        V.Front[0x40] = 0xF6;
        assert(Layout(&V, Sectors, &L) == BootsectUnsupportedLayout);
    }
    assert(BootsectGetLayout(Original.Front, 2048, Sectors, FIRST_SECTOR, &L) ==
           BootsectUnsupportedSectorSize);
}

int main(void)
{
    Validation();
    Install(Fat16, FAT16_SECTORS, Rc95Fat16Image, 1);
    Install(Fat32, FAT32_SECTORS, Rc95Fat32Image, 2);
    Install(Ntfs, NTFS_SECTORS, Rc95NtfsImage, 3);
    Rollback();
    NoBackupAndChangedVolume();
    StagedImage();
    RepairZeroHiddenSectors(Fat16, FAT16_SECTORS);
    RepairZeroHiddenSectors(Fat32, FAT32_SECTORS);
    RepairZeroHiddenSectors(Ntfs, NTFS_SECTORS);
    Native4Kn(Fat16, FAT16_SECTORS, Rc95Fat16Image, sizeof(Rc95Fat16Image));
    Native4Kn(Fat32, FAT32_SECTORS, Rc95Fat32Image, sizeof(Rc95Fat32Image));
    Native4Kn(Ntfs, NTFS_SECTORS, Rc95NtfsImage, sizeof(Rc95NtfsImage));
    puts("bootsect: all host regression tests passed");
    return 0;
}
