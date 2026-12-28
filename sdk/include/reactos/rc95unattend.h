/*
 * PROJECT:    RC95-OS Setup
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Versioned unattended installation answer document
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_UNATTEND_H
#define RC95_UNATTEND_H

#include <stddef.h>
#include <stdint.h>

#define RC95_ANSWER_MAX_BYTES 16384
#define RC95_ANSWER_NAMESPACE "urn:rc95:unattend:1"

typedef struct _RC95_ANSWER
{
    uint32_t Enabled, LocaleID, ImageIndex, FormatPartition, FileSystem;
    uint32_t DiskStyle, MbrSignature;
    uint8_t DiskGuid[16], PartitionGuid[16];
    uint64_t PartitionOffset, PartitionLength;
    uint32_t TimeZoneIndex, DisableAutoDaylightTimeSet, RappsDownload, InstallationType;
    uint32_t BitsPerPel, XResolution, YResolution, VRefresh;
    char InstallationDirectory[80], FullName[51], OrgName[51], ComputerName[16];
    char ThemeFile[260];
    uint32_t HasTimeZone, HasInstallationType, HasFileSystem;
} RC95_ANSWER;

/* Return 1 for valid, 0 for invalid. Never publish a partial document. */
int Rc95ParseAnswer(const void *Data, size_t Size, RC95_ANSWER *Answer);

#endif
