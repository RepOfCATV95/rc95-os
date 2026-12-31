/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Time zone selection and conversion interface
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
typedef struct
{
    DYNAMIC_TIME_ZONE_INFORMATION Info;
    WCHAR Display[256];
} TD_ZONE;
BOOL TdCurrentZone(TD_ZONE *zone);
BOOL TdEditZone(HWND owner, TD_ZONE *zone);
BOOL TdApplyZone(const TD_ZONE *zone);
BOOL TdFillZones(HWND combo, LPCWSTR selected);
VOID TdFreeZones(HWND combo);
const TD_ZONE *TdSelectedZone(HWND combo);
BOOL TdZoneLocalTime(const TD_ZONE *zone, const SYSTEMTIME *utc, SYSTEMTIME *local);
BOOL TdZoneUtcTime(const TD_ZONE *zone, const SYSTEMTIME *local, SYSTEMTIME *utc);
