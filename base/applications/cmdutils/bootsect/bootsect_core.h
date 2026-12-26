/*
 * PROJECT:    RC95-OS Bootsect
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Native RC95LDR volume boot-record installation contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include <stdint.h>

#define BOOTSECT_SECTOR_SIZE 512
#define BOOTSECT_MAX_SECTORS 8
#define BOOTSECT_NO_BACKUP UINT64_MAX

typedef enum _BOOTSECT_FS
{
    BootsectFat16,
    BootsectFat32,
    BootsectNtfs
} BOOTSECT_FS;

typedef enum _BOOTSECT_RESULT
{
    BootsectSuccess,
    BootsectUnsupportedSectorSize,
    BootsectInvalidBpb,
    BootsectUnsupportedFilesystem,
    BootsectUnsupportedLayout,
    BootsectReadFailed,
    BootsectChangedVolume,
    BootsectRestored,
    BootsectRestoreFailed,
    BootsectInvalidImage
} BOOTSECT_RESULT;

typedef struct _BOOTSECT_LAYOUT
{
    BOOTSECT_FS FileSystem;
    unsigned ImageSectors;
    unsigned BpbEnd;             /* Exclusive end of formatter-owned bytes */
    uint64_t BackupSector;       /* Relative to start of the volume */
    uint32_t FirstSector;        /* Validated absolute partition LBA */
} BOOTSECT_LAYOUT;

/* Callbacks transfer complete 512-byte logical sectors or return zero. */
typedef struct _BOOTSECT_IO
{
    void *Context;
    int (*Read)(void *Context, uint64_t Sector, unsigned Count, void *Buffer);
    int (*Write)(void *Context, uint64_t Sector, unsigned Count, const void *Buffer);
    int (*Flush)(void *Context);
} BOOTSECT_IO;

BOOTSECT_RESULT
BootsectGetLayout(
    const uint8_t *Boot,
    unsigned BytesPerSector,
    uint64_t VolumeSectors,
    uint64_t FirstSector,
    BOOTSECT_LAYOUT *Layout);

BOOTSECT_RESULT
BootsectUpdate(
    const BOOTSECT_IO *Io,
    const BOOTSECT_LAYOUT *Layout,
    const uint8_t *Primary,
    int CheckOnly,
    int *Changed);

/* A staged PCAT image has the same formatter-owned zero BPB and exact size
 * as the embedded image. No raw writes occur if that contract is invalid. */
BOOTSECT_RESULT
BootsectUpdateWithImage(
    const BOOTSECT_IO *Io,
    const BOOTSECT_LAYOUT *Layout,
    const uint8_t *Primary,
    const uint8_t *Image,
    unsigned ImageBytes,
    int CheckOnly,
    int *Changed);
