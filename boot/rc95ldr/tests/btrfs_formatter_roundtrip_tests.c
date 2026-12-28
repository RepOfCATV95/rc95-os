/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Mount real mkbtrfs output through the native Btrfs reader
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldr_btrfs.h"
#include "mkbtrfs.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Btrfs roundtrip line %d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct _DISK {
    FILE *File;
    uint32_t BlockSize;
} DISK;

static RC95LDR_STATUS
ReadDisk(void *Context, uint64_t Lba, uint32_t Blocks, void *Buffer, size_t Length)
{
    DISK *D = Context;
    if (Length != (size_t)Blocks * D->BlockSize ||
        fseek(D->File, (long)(Lba * D->BlockSize), SEEK_SET) ||
        fread(Buffer, 1, Length, D->File) != Length)
        return Rc95LdrIoError;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
WriteDisk(void *Context, uint64_t Lba, uint32_t Blocks, const void *Buffer, size_t Length)
{
    DISK *D = Context;
    if (Length != (size_t)Blocks * D->BlockSize ||
        fseek(D->File, (long)(Lba * D->BlockSize), SEEK_SET) ||
        fwrite(Buffer, 1, Length, D->File) != Length)
        return Rc95LdrIoError;
    return Rc95LdrSuccess;
}

static int
Roundtrip(uint32_t BlockSize)
{
    static uint8_t Workspace[RC95MKBTRFS_FORMAT_WORKSPACE_MAX];
    static RC95LDR_BTRFS_VOLUME Volume;
    RC95LDR_BTRFS_INODE Inode;
    RC95MKBTRFS_FORMAT_OPTIONS Options;
    RC95MKBTRFS_FORMAT_RESULT Result;
    RC95LDR_BLOCK_DEVICE Device;
    DISK Disk;
    uint64_t Start = 8, Blocks = RC95MKBTRFS_MIN_VOLUME_BYTES / BlockSize;

    Disk.File = tmpfile();
    CHECK(Disk.File != NULL);
    Disk.BlockSize = BlockSize;
    CHECK(!fseek(Disk.File, (long)((Start + Blocks) * BlockSize - 1), SEEK_SET));
    CHECK(fputc(0, Disk.File) != EOF);
    memset(&Options, 0, sizeof(Options));
    Options.StructureSize = sizeof(Options);
    Options.Entropy = 95;
    memset(&Device, 0, sizeof(Device));
    Device.DeviceContext = &Disk;
    Device.BlockSize = BlockSize;
    Device.BlockCount = Start + Blocks;
    Device.Read = ReadDisk;
    Device.Write = WriteDisk;
    CHECK(Rc95MkBtrfsFormat(&Device, Start, Blocks, &Options, Workspace,
          sizeof(Workspace), &Result) == Rc95LdrSuccess);
    CHECK(Rc95LdrBtrfsMountPartition(&Volume, &Device, Start, Blocks,
          Workspace, sizeof(Workspace)) == Rc95LdrSuccess);
    CHECK(Rc95LdrBtrfsLoadChunkTree(&Volume, Workspace, sizeof(Workspace)) == Rc95LdrSuccess);
    CHECK(Rc95LdrBtrfsLoadRootTree(&Volume, Workspace, sizeof(Workspace)) == Rc95LdrSuccess);
    CHECK(Volume.CsumTreeRoot && Volume.CsumTreeGeneration);
    {
        uint32_t Crc;
        CHECK(Rc95LdrBtrfsLookupDataChecksum(&Volume, 0, Workspace,
              sizeof(Workspace), &Crc) == Rc95LdrNotFound);
    }
    CHECK(Rc95LdrBtrfsReadInode(&Volume, 256, Workspace, sizeof(Workspace), &Inode) == Rc95LdrSuccess);
    CHECK((Inode.Mode & 0170000u) == 0040000u);
    CHECK(Volume.PartitionDevice.Write == NULL);
    Rc95LdrBtrfsUnmount(&Volume);
    fclose(Disk.File);
    return 0;
}

/* Sparse device that keeps only the superblock copies. */
static const uint64_t SuperOffsets[3] = {
    RC95MKBTRFS_SUPERBLOCK_OFFSET, RC95MKBTRFS_SUPERBLOCK_MIRROR1,
    RC95MKBTRFS_SUPERBLOCK_MIRROR2
};
static uint8_t SuperCopies[3][RC95MKBTRFS_SUPERBLOCK_SIZE];

static RC95LDR_STATUS
CaptureWrite(void *Context, uint64_t Lba, uint32_t Blocks, const void *Buffer, size_t Length)
{
    unsigned I;
    (void)Context;
    (void)Blocks;
    for (I = 0; I < 3u; ++I)
        if (Lba == SuperOffsets[I] / 4096u && Length == sizeof(SuperCopies[I]))
            memcpy(SuperCopies[I], Buffer, Length);
    return Rc95LdrSuccess;
}

static int
LargeVolumeMirrors(void)
{
    static uint8_t Workspace[RC95MKBTRFS_FORMAT_WORKSPACE_MAX];
    RC95MKBTRFS_FORMAT_OPTIONS Options;
    RC95MKBTRFS_FORMAT_RESULT Result;
    RC95LDR_BLOCK_DEVICE Device;
    unsigned I;

    memset(&Options, 0, sizeof(Options));
    Options.StructureSize = sizeof(Options);
    memset(&Device, 0, sizeof(Device));
    Device.BlockSize = 4096u;
    Device.BlockCount = (RC95MKBTRFS_SUPERBLOCK_MIRROR2 +
                         RC95MKBTRFS_MIN_VOLUME_BYTES) / 4096u;
    Device.Write = CaptureWrite;
    CHECK(Rc95MkBtrfsFormat(&Device, 0, Device.BlockCount, &Options, Workspace,
          sizeof(Workspace), &Result) == Rc95LdrSuccess);
    for (I = 0; I < 3u; ++I)
    {
        const uint8_t *S = SuperCopies[I];
        CHECK(Rc95LdrReadU64(S + 64) == RC95MKBTRFS_MAGIC);
        CHECK(Rc95LdrReadU64(S + 48) == SuperOffsets[I]);
        CHECK(Rc95LdrReadU32(S) ==
              Rc95MkBtrfsCrc32c(S + 32, RC95MKBTRFS_SUPERBLOCK_SIZE - 32u));
    }
    return 0;
}

int main(void)
{
    if (Roundtrip(512) || Roundtrip(4096) || LargeVolumeMirrors())
        return 1;
    puts("Btrfs formatter/loader roundtrip passed (512-byte and 4 KiB blocks)");
    return 0;
}
