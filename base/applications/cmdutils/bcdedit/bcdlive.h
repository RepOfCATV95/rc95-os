/*
 * PROJECT:    Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Mounted BCD registry access contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

LONG OpenLiveStore(HKEY *Root, PWSTR Path, DWORD PathCapacity);
LONG VerifyDetachedStore(PCWSTR Path);
LONG SnapshotLiveStore(HKEY Root, BYTE **Image, SIZE_T *Size);
BOOL SetLiveElement(HKEY Root, const RC95BCD_HIVE *Hive, const char *Name,
                    uint32_t Id, const BYTE *Data, uint32_t Length);

BOOL ResolveCurrentBcdEntry(const RC95BCD_HIVE *Hive, char Name[39]);
