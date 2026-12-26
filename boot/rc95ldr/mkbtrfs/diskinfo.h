/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/diskinfo.h
 *  PURPOSE:     Disk and MBR partition model used by mkbtrfs
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _MKBTRFS_DISKINFO_H_
#define _MKBTRFS_DISKINFO_H_

#include "rc95ldr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95MKBTRFS_MBR_SLOTS             4u
#define RC95MKBTRFS_MBR_SIZE              512u
#define RC95MKBTRFS_MBR_BOOTCODE_SIZE     440u  /* bytes before the disk signature */
#define RC95MKBTRFS_MBR_SIGNATURE_OFFSET  440u
#define RC95MKBTRFS_MBR_TABLE_OFFSET      446u
#define RC95MKBTRFS_MBR_ENTRY_SIZE        16u
#define RC95MKBTRFS_MBR_BOOT_SIGNATURE    0xAA55u
#define RC95MKBTRFS_MBR_ACTIVE            0x80u

#define RC95MKBTRFS_MBR_TYPE_FAT32_CHS    0x0Bu
#define RC95MKBTRFS_MBR_TYPE_FAT32_LBA    0x0Cu
#define RC95MKBTRFS_MBR_TYPE_NTFS         0x07u
#define RC95MKBTRFS_MBR_TYPE_EXTENDED     0x05u
#define RC95MKBTRFS_MBR_TYPE_EXTENDED_LBA 0x0Fu
#define RC95MKBTRFS_MBR_TYPE_LINUX_EXT    0x85u
#define RC95MKBTRFS_MBR_TYPE_BTRFS        0x83u /* Linux native; carries Btrfs */
#define RC95MKBTRFS_MBR_TYPE_GPT_PROTECTIVE 0xEEu

/* MBR LBA fields are 32 bits wide. */
#define RC95MKBTRFS_MBR_MAX_LBA           0x100000000ull

/* New partitions start on, and are a multiple of, 1 MiB. */
#define RC95MKBTRFS_ALIGN_BYTES           (1024ull * 1024ull)

/* Scratch storage required by the disk/partition routines. It must also be at
 * least one device block long. */
#define RC95MKBTRFS_SCRATCH_SIZE          4096u
#define RC95MKBTRFS_NAME_MAX              24u

typedef enum _RC95MKBTRFS_SCHEME {
    Rc95MkBtrfsSchemeNone = 0,          /* no valid MBR signature (blank disk) */
    Rc95MkBtrfsSchemeMbr,               /* classic MBR: fully managed */
    Rc95MkBtrfsSchemeGpt                /* protective MBR: read-only here */
} RC95MKBTRFS_SCHEME;

typedef enum _RC95MKBTRFS_FS {
    Rc95MkBtrfsFsUnknown = 0,
    Rc95MkBtrfsFsBtrfs,
    Rc95MkBtrfsFsNtfs,
    Rc95MkBtrfsFsFat,
    Rc95MkBtrfsFsExtended               /* container, not a filesystem */
} RC95MKBTRFS_FS;

typedef struct _RC95MKBTRFS_PARTITION {
    uint8_t Present;
    uint8_t Active;
    uint8_t Type;                       /* MBR type byte */
    uint8_t FileSystem;                 /* RC95MKBTRFS_FS */
    uint64_t StartLba;                  /* device blocks */
    uint64_t SectorCount;               /* device blocks */
} RC95MKBTRFS_PARTITION;

typedef struct _RC95MKBTRFS_DISK {
    RC95LDR_BLOCK_DEVICE Device;        /* snapshot of the platform device */
    uint32_t Index;
    char Name[RC95MKBTRFS_NAME_MAX];
    uint8_t Scheme;                     /* RC95MKBTRFS_SCHEME */
    uint8_t Damaged;                    /* MBR present but inconsistent */
    uint8_t Reserved[2];
    uint32_t Signature;                 /* MBR disk signature */
    RC95MKBTRFS_PARTITION Partitions[RC95MKBTRFS_MBR_SLOTS];
} RC95MKBTRFS_DISK;

/* Snapshot Device, read the MBR and classify every primary slot. Scratch must
 * be at least max(RC95MKBTRFS_SCRATCH_SIZE, Device->BlockSize) bytes. */
RC95LDR_STATUS Rc95MkBtrfsOpenDisk(
    const RC95LDR_BLOCK_DEVICE *Device, uint32_t Index, const char *Name,
    uint8_t *Scratch, size_t ScratchLength, RC95MKBTRFS_DISK *Disk);

/* Re-read the MBR after a modification. */
RC95LDR_STATUS Rc95MkBtrfsRefreshDisk(
    RC95MKBTRFS_DISK *Disk, uint8_t *Scratch, size_t ScratchLength);

/* Write Count blocks of zeroes through Device using Scratch as the source. */
RC95LDR_STATUS Rc95MkBtrfsZeroBlocks(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t Lba, uint64_t Count,
    uint8_t *Scratch, size_t ScratchLength);

/* Write blocks and flush the device when it has a flush callback. */
RC95LDR_STATUS Rc95MkBtrfsWriteAndFlush(
    const RC95LDR_BLOCK_DEVICE *Device, uint64_t Lba, uint32_t Count,
    const void *Buffer, size_t BufferLength);

/* Largest aligned free range of at least MinSectors device blocks. */
RC95LDR_STATUS Rc95MkBtrfsFindFreeRange(
    const RC95MKBTRFS_DISK *Disk, uint64_t MinSectors,
    uint64_t *StartLba, uint64_t *SectorCount);

/* Number of device blocks per RC95MKBTRFS_ALIGN_BYTES (0 for odd geometry). */
uint64_t Rc95MkBtrfsAlignBlocks(const RC95LDR_BLOCK_DEVICE *Device);

/* "123 MiB" style text; Out must hold at least 16 characters. */
void Rc95MkBtrfsFormatSize(uint64_t Bytes, char *Out);
/* Decimal text of Value; Out must hold at least 21 characters. */
void Rc95MkBtrfsFormatU64(uint64_t Value, char *Out);

/* Little-endian stores (the matching loads are Rc95LdrReadU16/32/64). */
void Rc95MkBtrfsPut16(void *Destination, uint16_t Value);
void Rc95MkBtrfsPut32(void *Destination, uint32_t Value);
void Rc95MkBtrfsPut64(void *Destination, uint64_t Value);

const char *Rc95MkBtrfsPartitionTypeName(uint8_t Type);
const char *Rc95MkBtrfsFileSystemName(uint8_t FileSystem);
const char *Rc95MkBtrfsSchemeName(uint8_t Scheme);

#ifdef __cplusplus
}
#endif
#endif
