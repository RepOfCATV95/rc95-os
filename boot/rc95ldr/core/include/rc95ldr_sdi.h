/*
 * PROJECT:    RC95-OS loader core
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    System Deployment Image ($SDI0001) parser
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_SDI_H_
#define _RC95LDR_SDI_H_
/*
 * System Deployment Image ($SDI0001) parsing. Firmware neutral: shared by the
 * BIOS and UEFI ramdisk paths. The parser validates every range against the
 * supplied image and never dereferences outside it.
 *
 * Supported blob types: BOOT, LOAD, PART, DISK and WIM. A WIM blob is a
 * complete Windows Imaging file used as the ramdisk payload (boot.wim carried
 * inside the SDI). WIM is mutually exclusive with PART and DISK because both
 * would claim to be "the ramdisk".
 */
#include "rc95ldr.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_SDI_MAX_SECTIONS 8u
#define RC95LDR_SDI_HEADER_SIZE 4096u
#define RC95LDR_SDI_TOC_OFFSET 1024u
#define RC95LDR_SDI_TOC_ENTRY_SIZE 64u
#define RC95LDR_SDI_TOC_ENTRIES 8u
#define RC95LDR_SDI_TYPE_BOOT 0x544f4f42u
#define RC95LDR_SDI_TYPE_LOAD 0x44414f4cu
#define RC95LDR_SDI_TYPE_PART 0x54524150u
#define RC95LDR_SDI_TYPE_DISK 0x4b534944u
#define RC95LDR_SDI_TYPE_WIM  0x004d4957u /* "WIM\0" */
#define RC95LDR_SDI_DEFAULT_MAX_IMAGE (64u * 1024u * 1024u)

typedef enum _RC95LDR_SDI_RAMDISK_KIND {
    Rc95LdrSdiRamdiskNone=0, Rc95LdrSdiRamdiskPartition=1,
    Rc95LdrSdiRamdiskDisk=2, Rc95LdrSdiRamdiskWim=3
} RC95LDR_SDI_RAMDISK_KIND;
typedef struct _RC95LDR_SDI_SECTION {
    uint32_t Type, Attributes;
    uint64_t Offset, Size;
} RC95LDR_SDI_SECTION;
typedef struct _RC95LDR_SDI_IMAGE_INFO {
    uint32_t MemoryType, PageAlignmentFactor, SectionCount, RamdiskKind;
    uint8_t RuntimeGuid[16], RamdiskPartitionType, Reserved[7];
    uint64_t BootCodeOffset, BootCodeSize, RamdiskOffset, RamdiskSize;
    RC95LDR_SDI_SECTION Sections[RC95LDR_SDI_MAX_SECTIONS];
} RC95LDR_SDI_IMAGE_INFO;

/* MaximumImageSize==0 selects RC95LDR_SDI_DEFAULT_MAX_IMAGE. */
RC95LDR_STATUS Rc95LdrSdiParse(const void *Image, size_t ImageSize,
    size_t MaximumImageSize, RC95LDR_SDI_IMAGE_INFO *Info);
/* Non-zero when the buffer starts with the "$SDI0001" signature. */
int Rc95LdrSdiHasSignature(const void *Image, size_t ImageSize);
#ifdef __cplusplus
}
#endif
#endif
