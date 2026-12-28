/*
 * PROJECT:    RC95-OS loader filesystems
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Unified RAM disk with WIM support
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_RAMDISK_WIM_H_
#define _RC95LDR_RAMDISK_WIM_H_
/*
 * Unified RAM disk with WIM support.
 *
 * A RAM disk is a caller-owned memory image. This layer classifies it and
 * exposes it in the shape the rest of the loader consumes:
 *
 *   Raw  - a bare disk/partition image; block device, optionally writable.
 *   Sdi  - an $SDI0001 container; the block device covers the PART or DISK
 *          blob (this is the classic boot.sdi path), optionally writable.
 *   Wim  - a Windows Imaging file, either handed over directly or carried as
 *          the WIM blob of an SDI. The block device covers the exact WIM bytes
 *          read-only (it is what a kernel ramdisk driver would expose), and
 *          Rc95LdrRamDiskMountWim turns one image of it into an
 *          RC95LDR_VOLUME so winload can read \WINNT\System32\... from it.
 *
 * The image stays owned by the caller and must outlive the RAMDISK.
 * Writes (Raw/Sdi only) are volatile. A WIM ramdisk is always read-only:
 * requesting Writable for it fails with Rc95LdrUnsupported.
 */
#include "rc95ldr_ramdisk.h"
#include "rc95ldr_sdi.h"
#include "rc95ldr_wim_provider.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum _RC95LDR_RAMDISK_KIND {
    Rc95LdrRamDiskAuto = 0,
    Rc95LdrRamDiskRaw  = 1,
    Rc95LdrRamDiskSdi  = 2,
    Rc95LdrRamDiskWim  = 3
} RC95LDR_RAMDISK_KIND;

typedef struct _RC95LDR_RAMDISK_OPTIONS {
    RC95LDR_RAMDISK_KIND Kind;     /* Auto detects from the image signature. */
    uint32_t BlockSize;            /* 0 selects 512. */
    uint32_t Writable;             /* Raw/Sdi only. */
    size_t MaximumSdiSize;         /* 0 selects RC95LDR_SDI_DEFAULT_MAX_IMAGE. */
    uint64_t MaximumResourceSize;  /* WIM limits; 0 selects provider default. */
    uint64_t MaximumFileSize;
    const RC95LDR_WIM_ALLOCATOR *Allocator; /* Required for WIM mounts. */
} RC95LDR_RAMDISK_OPTIONS;

typedef struct _RC95LDR_RAMDISK {
    RC95LDR_RAMDISK_KIND Kind;     /* Resolved kind, never Auto once open. */
    RC95LDR_SDI_IMAGE_INFO Sdi;    /* Valid when FromSdi. */
    uint32_t FromSdi;
    uint8_t *Payload;              /* Bytes the block device covers. */
    size_t PayloadSize;            /* Exact payload bytes (WIM: not rounded). */
    RC95LDR_RAMDISK_CONTEXT Block;
    RC95LDR_BLOCK_DEVICE Device;
    RC95LDR_RAMDISK_OPTIONS Options;
    RC95LDR_WIM_CONTEXT Wim;
    uint32_t WimOpen;              /* Rc95LdrWimOpenMemory succeeded. */
    uint32_t WimMounted;           /* An image is currently mounted. */
    uint32_t Opened;
} RC95LDR_RAMDISK;

/* "MSWIM\0\0\0" signature check. */
int Rc95LdrRamDiskLooksLikeWim(const void *Image, size_t ImageSize);

RC95LDR_STATUS Rc95LdrRamDiskOpen(
    void *Image, size_t ImageSize, const RC95LDR_RAMDISK_OPTIONS *Options,
    RC95LDR_RAMDISK *RamDisk);

/* Parses the WIM header (WIM kind only) without selecting an image. */
RC95LDR_STATUS Rc95LdrRamDiskWimInfo(
    RC95LDR_RAMDISK *RamDisk, WIM_HEADER_INFO *Header, size_t *ImageCount);

/* Image indices are 0-based, matching Rc95LdrWimSelectImage. Pass
 * RC95LDR_RAMDISK_BOOT_IMAGE to select the image named by the WIM header's
 * (1-based) BootIndex, or the first image when the header names none. A
 * previous mount is released first, invalidating its RC95LDR_VOLUME. */
#define RC95LDR_RAMDISK_BOOT_IMAGE ((size_t)-1)
RC95LDR_STATUS Rc95LdrRamDiskMountWim(
    RC95LDR_RAMDISK *RamDisk, size_t ImageIndex, RC95LDR_VOLUME *Volume,
    WIM_IMAGE_INFO *ImageInfo);
RC95LDR_STATUS Rc95LdrRamDiskMountWimByName(
    RC95LDR_RAMDISK *RamDisk, const char *ImageName, RC95LDR_VOLUME *Volume,
    WIM_IMAGE_INFO *ImageInfo);

void Rc95LdrRamDiskClose(RC95LDR_RAMDISK *RamDisk);
#ifdef __cplusplus
}
#endif
#endif
