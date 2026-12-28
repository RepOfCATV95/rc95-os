/*
 * PROJECT:     Republic of CATV 95 Boot Configuration Data boot file creation tool
 * LICENSE:     GPL-3.0-or-later
 * FILE:        base/applications/cmdutils/bcdboot/bcdboot.h
 * PURPOSE:     Deploy BIOS and UEFI boot environment files.
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include "rc95bcd.h"
#include "rc95bcdwalk.h"

typedef struct _DESTINATION_PARTITION
{
    DWORD DiskNumber;
    DWORD PartitionNumber;
    LARGE_INTEGER StartingOffset;
    DWORD PartitionStyle;
    DWORD MbrSignature;
    GUID GptDiskId;
    GUID GptPartitionId;
} DESTINATION_PARTITION;

typedef enum _BOOT_MODE
{
    BootModeBios,
    BootModeUefi,
    BootModeAll
} BOOT_MODE;

BOOL
ResolveDestinationPartition(PCWSTR PartDest, DESTINATION_PARTITION *aPart);

VOID
Usage(VOID);

BOOL
JoinPath(WCHAR *Buffer, SIZE_T cchBuffer, PCWSTR Left, PCWSTR Right);

BOOL
EnsureDirectory(PCWSTR Path);

BOOL
CopyBootFile(PCWSTR SourceRoot, PCWSTR SourceRelative,
             PCWSTR DestinationRoot, PCWSTR DestinationRelative, BOOL Verbose);

BOOL
ValidateBcdStore(PCWSTR Path, BOOL Verbose, BOOL RequireWindowsLoader);

VOID
WriteU32LE(BYTE *Buffer, uint32_t Value);

BOOL
GuidText(const GUID *Guid, char Text[39]);

BOOL
MakePartitionDevice(const DESTINATION_PARTITION *Partition,
                     BYTE Device[64], DWORD *DeviceLength);

BOOL
CreateBcdElement(void *Image, SIZE_T Size, void *Scratch,
                 uint32_t ElementsCell,
                 uint32_t ElementId, uint32_t Type,
                 const void *Data, uint32_t Length);

BOOL
CreateWindowsLoaderObject(PCWSTR StorePath,
                          const DESTINATION_PARTITION *Partition,
                          PCWSTR SystemRoot,
                          BOOT_MODE Mode, BOOL Verbose, BOOL PreserveSettings, BOOL PreserveOrder);

BOOL
CopyBcdTemplate(PCWSTR WindowsDirectory,
                PCWSTR SourceRelative,
                PCWSTR SystemVolume,
                PCWSTR DestinationRelative,
                const DESTINATION_PARTITION *Partition,
                PCWSTR SystemRoot,
                BOOT_MODE Mode, BOOL Verbose, BOOL PreserveOrder);
