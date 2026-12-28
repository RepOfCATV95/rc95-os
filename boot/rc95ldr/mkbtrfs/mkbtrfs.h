/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/mkbtrfs.h
 *  PURPOSE:     mkbtrfs public interface: partitioning, Btrfs formatting,
 *               boot sector writing and the RC95LDR text UI front end
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _MKBTRFS_H_
#define _MKBTRFS_H_

#include "rc95ldr.h"
#include "rc95ldr_appsvc.h"
#include "rc95ldrtextui.h"
#include "diskinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------
 * Layout constants (all byte values are Btrfs on-disk constants)
 * --------------------------------------------------------------------- */
#define RC95MKBTRFS_SECTOR_SIZE           4096u
#define RC95MKBTRFS_NODE_SIZE_DEFAULT     16384u
#define RC95MKBTRFS_NODE_SIZE_MIN         4096u
#define RC95MKBTRFS_NODE_SIZE_MAX         65536u
/* The BIOS Btrfs boot sector reads node sizes of 4..16 KiB only. */
#define RC95MKBTRFS_NODE_SIZE_BOOT_MAX    16384u
#define RC95MKBTRFS_MIN_VOLUME_BYTES      (128ull * 1024ull * 1024ull)
#define RC95MKBTRFS_LABEL_MAX             255u
#define RC95MKBTRFS_SUPERBLOCK_SIZE       4096u
#define RC95MKBTRFS_SUPERBLOCK_OFFSET     65536ull
#define RC95MKBTRFS_SUPERBLOCK_MIRROR1    (64ull * 1024ull * 1024ull)
#define RC95MKBTRFS_SUPERBLOCK_MIRROR2    (256ull * 1024ull * 1024ull * 1024ull)
#define RC95MKBTRFS_MAGIC                 0x4D5F53665248425Full /* "_BHRfS_M" */
#define RC95MKBTRFS_RESERVED_BYTES        (1024ull * 1024ull)

/* Workspace for Rc95MkBtrfsFormat / Rc95MkBtrfsVerify. */
#define RC95MKBTRFS_FORMAT_WORKSPACE(NodeSize) \
    ((size_t)(NodeSize) + RC95MKBTRFS_SUPERBLOCK_SIZE)
#define RC95MKBTRFS_FORMAT_WORKSPACE_MAX \
    RC95MKBTRFS_FORMAT_WORKSPACE(RC95MKBTRFS_NODE_SIZE_MAX)

/* Initial single-device, SINGLE-profile chunk geometry. */
#define RC95MKBTRFS_SYSTEM_CHUNK_BYTES    (4ull * 1024ull * 1024ull)
#define RC95MKBTRFS_METADATA_CHUNK_BYTES  (8ull * 1024ull * 1024ull)
#define RC95MKBTRFS_DATA_CHUNK_BYTES      (8ull * 1024ull * 1024ull)

/* ------------------------------------------------------------------------
 * Formatting
 * --------------------------------------------------------------------- */
#define RC95MKBTRFS_FORMAT_PRESERVE_BOOT_AREA 0x00000001u /* keep first 6 KiB */
#define RC95MKBTRFS_FORMAT_NO_MIRROR          0x00000002u /* primary only */
#define RC95MKBTRFS_FORMAT_VALID_FLAGS        0x00000003u

typedef void (*RC95MKBTRFS_PROGRESS)(
    void *Context, const char *Operation, uint32_t Percent);

typedef struct _RC95MKBTRFS_FORMAT_OPTIONS {
    uint32_t StructureSize;             /* sizeof(RC95MKBTRFS_FORMAT_OPTIONS) */
    uint32_t NodeSize;                  /* 0 selects the default (16 KiB) */
    uint32_t Flags;                     /* RC95MKBTRFS_FORMAT_* */
    uint32_t Reserved;
    const char *Label;                  /* optional, NUL terminated, <= 255 */
    /* Any all-zero UUID is generated from Entropy. */
    uint8_t FsUuid[16];
    uint8_t DeviceUuid[16];
    uint8_t ChunkTreeUuid[16];
    uint8_t SubvolumeUuid[16];
    uint64_t Entropy;                   /* platform entropy (tick, RTC, TSC) */
    uint64_t UnixTime;                  /* seconds since 1970; 0 = unknown */
    RC95MKBTRFS_PROGRESS Progress;      /* optional */
    void *ProgressContext;
} RC95MKBTRFS_FORMAT_OPTIONS;

typedef struct _RC95MKBTRFS_FORMAT_RESULT {
    uint64_t TotalBytes;
    uint32_t NodeSize;
    uint32_t Reserved;
    uint64_t SystemChunk;               /* logical == physical */
    uint64_t MetadataChunk;
    uint64_t DataChunk;
    uint64_t ChunkRoot;
    uint64_t RootTreeRoot;
    uint8_t FsUuid[16];
} RC95MKBTRFS_FORMAT_RESULT;

/* Creates an empty single-device Btrfs (SINGLE data/metadata/system, CRC32C,
 * default subvolume 5 with an empty root directory) in the partition-relative
 * window [StartLba, StartLba + BlockCount) of Device. The first 1 MiB is
 * cleared (except the boot area when requested) before the trees are written.
 * Superblock mirrors at 64 MiB and 256 GiB are written when they fit, then the
 * primary superblock. */
RC95LDR_STATUS Rc95MkBtrfsFormat(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba, uint64_t BlockCount,
    const RC95MKBTRFS_FORMAT_OPTIONS *Options,
    uint8_t *Workspace, size_t WorkspaceLength,
    RC95MKBTRFS_FORMAT_RESULT *Result);

/* Read back and verify the primary superblock and every tree block written by
 * Rc95MkBtrfsFormat (checksums, bytenr, fsid, generation). */
RC95LDR_STATUS Rc95MkBtrfsVerify(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba, uint64_t BlockCount,
    uint8_t *Workspace, size_t WorkspaceLength);

/* Standard CRC32C (Castagnoli) as stored in Btrfs checksum fields. */
uint32_t Rc95MkBtrfsCrc32c(const void *Buffer, size_t Length);
/* Btrfs directory-item name hash (crc32c seeded with ~1, no final inversion). */
uint32_t Rc95MkBtrfsNameHash(const char *Name, size_t Length);
/* Version-4 style UUID from a splitmix64 state. */
void Rc95MkBtrfsGenerateUuid(uint64_t *State, uint8_t Uuid[16]);

/* ------------------------------------------------------------------------
 * Partitioning (MBR)
 * --------------------------------------------------------------------- */
/* Writes a fresh, empty MBR. BootCode may be NULL (keeps the sector's current
 * code) or point at RC95MKBTRFS_MBR_BOOTCODE_SIZE bytes. DiskSignature 0
 * selects one from Entropy. */
RC95LDR_STATUS Rc95MkBtrfsInitializeMbr(
    RC95MKBTRFS_DISK *Disk, const uint8_t *BootCode, uint64_t Entropy,
    uint8_t *Scratch, size_t ScratchLength);

/* Creates a primary partition. StartLba 0 and SectorCount 0 select the start
 * and size of the largest free range respectively. */
RC95LDR_STATUS Rc95MkBtrfsCreatePartition(
    RC95MKBTRFS_DISK *Disk, uint64_t StartLba, uint64_t SectorCount,
    uint8_t MbrType, int Active, uint32_t *Slot,
    uint8_t *Scratch, size_t ScratchLength);

/* Make Slot the only active partition. */
RC95LDR_STATUS Rc95MkBtrfsSetActivePartition(
    RC95MKBTRFS_DISK *Disk, uint32_t Slot,
    uint8_t *Scratch, size_t ScratchLength);

/* Remove Slot from the table. With WipeSignatures the partition's boot area
 * and Btrfs superblocks are erased first so the filesystem is not rediscovered
 * if the same extent is recreated. */
RC95LDR_STATUS Rc95MkBtrfsDeletePartition(
    RC95MKBTRFS_DISK *Disk, uint32_t Slot, int WipeSignatures,
    uint8_t *Scratch, size_t ScratchLength);

/* Erase the boot area and every Btrfs superblock location in a window. */
RC95LDR_STATUS Rc95MkBtrfsWipeSignatures(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba, uint64_t BlockCount,
    uint8_t *Scratch, size_t ScratchLength);

/* ------------------------------------------------------------------------
 * Boot sectors (BIOS)
 * --------------------------------------------------------------------- */
#define RC95MKBTRFS_VBR_SIZE              6144u /* 12 x 512-byte sectors */
#define RC95MKBTRFS_VBR_SECTORS           12u
#define RC95MKBTRFS_VBR_PARTITION_LBA_OFFSET 0x1B0u

/* Boot sector images linked into the application when the BIOS boot sector
 * binaries were available at build time (length 0 otherwise). */
extern const unsigned char Rc95MkBtrfsEmbeddedVbr[];
extern const size_t Rc95MkBtrfsEmbeddedVbrLength;
extern const unsigned char Rc95MkBtrfsEmbeddedMbr[];
extern const size_t Rc95MkBtrfsEmbeddedMbrLength;

/* Writes the 12-sector Btrfs VBR image at the start of a partition after
 * patching its PartitionLba field, then reads it back. Only the first 6 KiB of
 * the Btrfs reserved area is touched; the superblock at 64 KiB is not. */
RC95LDR_STATUS Rc95MkBtrfsWriteVbr(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t StartLba, uint64_t BlockCount,
    const uint8_t *Image, size_t ImageLength,
    uint8_t *Scratch, size_t ScratchLength);

/* Writes the 440 bytes of MBR boot code, preserving signature and table. */
RC95LDR_STATUS Rc95MkBtrfsWriteMbrBootCode(
    RC95MKBTRFS_DISK *Disk, const uint8_t *Image, size_t ImageLength,
    uint8_t *Scratch, size_t ScratchLength);

/* ------------------------------------------------------------------------
 * Application
 * --------------------------------------------------------------------- */
#define RC95MKBTRFS_PLATFORM_VERSION      1u
#define RC95MKBTRFS_MAX_DISKS             16u
#define RC95MKBTRFS_APP_WORKSPACE         (RC95MKBTRFS_FORMAT_WORKSPACE(RC95MKBTRFS_NODE_SIZE_BOOT_MAX) \
                                           + 2u * RC95MKBTRFS_SCRATCH_SIZE)

typedef struct _RC95MKBTRFS_PLATFORM {
    uint32_t StructureSize;
    uint32_t Version;                   /* RC95MKBTRFS_PLATFORM_VERSION */
    void *Context;
    const RC95LDR_TEXTUI *TextUi;
    const RC95LDR_TEXTUI_EXT *TextUiExt;/* ReadKey is mandatory */
    RC95LDR_STATUS (*GetDiskCount)(void *Context, uint32_t *Count);
    RC95LDR_STATUS (*OpenDisk)(void *Context, uint32_t Index,
        RC95LDR_BLOCK_DEVICE *Device, char Name[RC95MKBTRFS_NAME_MAX]);
    uint64_t (*GetEntropy)(void *Context);   /* optional */
    uint64_t (*GetUnixTime)(void *Context);  /* optional; 0 = unknown */
    /* Optional overrides for the embedded boot sector images. */
    const uint8_t *VbrImage;
    size_t VbrImageLength;
    const uint8_t *MbrImage;
    size_t MbrImageLength;
    /* Caller-owned, at least RC95MKBTRFS_APP_WORKSPACE bytes. */
    uint8_t *Workspace;
    size_t WorkspaceLength;
} RC95MKBTRFS_PLATFORM;

/* Platform-neutral interactive front end built on the RC95LDR TextUI API.
 * Returns Rc95LdrSuccess when the user exits normally. */
RC95LDR_STATUS Rc95MkBtrfsRun(const RC95MKBTRFS_PLATFORM *Platform);

/* Firmware-neutral application entry. The loader supplies console,
 * keyboard and block I/O through the stable RC95LDR_APP_SERVICES ABI. */
RC95LDR_STATUS Rc95MkBtrfsAppMain(const RC95LDR_APP_SERVICES *Services);
RC95LDR_STATUS RC95LDR_MODULE_ABI Rc95MkBtrfsModuleEntry(
    const RC95LDR_MODULE_HANDOFF *Handoff);

#ifdef __cplusplus
}
#endif
#endif
