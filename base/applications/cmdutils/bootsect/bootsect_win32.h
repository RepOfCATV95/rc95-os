/*
 * PROJECT:    RC95-OS Bootsect
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Shared Win32 BIOS volume boot-code installation entry point
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once

#include <windows.h>

/* Returns 0 for success, 1 for failure and 2 for unverified rollback.
 * A non-NULL Source selects the matching staged Boot\PCAT image. */
typedef struct _BOOTSECT_TARGET
{
    DWORD DiskNumber;
    DWORD PartitionNumber;
    LONGLONG StartingOffset;
} BOOTSECT_TARGET;

int BootsectInstallVolume(WCHAR Drive, PCWSTR Source, int CheckOnly,
                          const BOOTSECT_TARGET *Expected);
