/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Registry-backed time zone selection
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"
#include <tzlib.h>

static const WCHAR ZonesPath[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones";

static BOOL ReadZone(HKEY root, LPCWSTR name, TD_ZONE *zone)
{
    HKEY key;
    REG_TZI_FORMAT data;
    DWORD size = sizeof(data), type = 0;
    BOOL ok;
    ZeroMemory(zone, sizeof(*zone));
    if (RegOpenKeyExW(root, name, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return FALSE;
    ok = RegQueryValueExW(key, L"TZI", NULL, &type, (BYTE *)&data, &size) == ERROR_SUCCESS &&
         type == REG_BINARY && size == sizeof(data) &&
         TdReadString(key, L"Std", zone->Info.StandardName, ARRAYSIZE(zone->Info.StandardName));
    if (ok)
    {
        TdReadString(key, L"Dlt", zone->Info.DaylightName, ARRAYSIZE(zone->Info.DaylightName));
        if (!TdReadString(key, L"Display", zone->Display, ARRAYSIZE(zone->Display)))
            StringCchCopyW(zone->Display, ARRAYSIZE(zone->Display), name);
        ok = SUCCEEDED(StringCchCopyW(zone->Info.TimeZoneKeyName,
                                ARRAYSIZE(zone->Info.TimeZoneKeyName), name));
        zone->Info.Bias = data.Bias;
        zone->Info.StandardBias = data.StandardBias;
        zone->Info.DaylightBias = data.DaylightBias;
        zone->Info.StandardDate = data.StandardDate;
        zone->Info.DaylightDate = data.DaylightDate;
    }
    RegCloseKey(key);
    return ok;
}

BOOL TdCurrentZone(TD_ZONE *zone)
{
    HKEY root, settings;
    TIME_ZONE_INFORMATION current;
    TD_ZONE entry;
    DWORD disabled = 0, size = sizeof(disabled), type = 0, index;
    BOOL found = FALSE;
    ZeroMemory(zone, sizeof(*zone));
    if (GetTimeZoneInformation(&current) == TIME_ZONE_ID_INVALID)
        return FALSE;
    zone->Info.Bias = current.Bias;
    zone->Info.StandardBias = current.StandardBias;
    zone->Info.DaylightBias = current.DaylightBias;
    zone->Info.StandardDate = current.StandardDate;
    zone->Info.DaylightDate = current.DaylightDate;
    StringCchCopyW(zone->Info.StandardName, ARRAYSIZE(zone->Info.StandardName), current.StandardName);
    StringCchCopyW(zone->Info.DaylightName, ARRAYSIZE(zone->Info.DaylightName), current.DaylightName);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation",
        0, KEY_QUERY_VALUE, &settings) == ERROR_SUCCESS)
    {
        TdReadString(settings, L"TimeZoneKeyName", zone->Info.TimeZoneKeyName,
                     ARRAYSIZE(zone->Info.TimeZoneKeyName));
        if (RegQueryValueExW(settings, L"DynamicDaylightTimeDisabled", NULL, &type,
                             (BYTE *)&disabled, &size) != ERROR_SUCCESS ||
            type != REG_DWORD || size != sizeof(disabled))
            disabled = FALSE;
        RegCloseKey(settings);
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ZonesPath, 0, KEY_READ, &root) == ERROR_SUCCESS)
    {
        found = zone->Info.TimeZoneKeyName[0] &&
                ReadZone(root, zone->Info.TimeZoneKeyName, &entry);
        if (!found)
        {
            for (index = 0; ; ++index)
            {
                WCHAR name[256];
                DWORD chars = ARRAYSIZE(name);
                LONG rc = RegEnumKeyExW(root, index, name, &chars, NULL, NULL, NULL, NULL);
                if (rc == ERROR_MORE_DATA) continue;
                if (rc != ERROR_SUCCESS) break;
                if (ReadZone(root, name, &entry) && entry.Info.Bias == current.Bias &&
                    !_wcsicmp(entry.Info.StandardName, current.StandardName))
                {
                    found = TRUE;
                    break;
                }
            }
        }
        if (found)
            *zone = entry;
        RegCloseKey(root);
    }
    zone->Info.DynamicDaylightTimeDisabled = disabled != 0;
    if (!zone->Display[0])
        StringCchCopyW(zone->Display, ARRAYSIZE(zone->Display), current.StandardName);
    return TRUE;
}

/* Order by UTC offset (UTC = local time + Bias), then by display name. */
static LRESULT TdZoneInsertIndex(HWND combo, const TD_ZONE *zone)
{
    LRESULT count = SendMessageW(combo, CB_GETCOUNT, 0, 0), i;
    for (i = 0; i < count; ++i)
    {
        LRESULT data = SendMessageW(combo, CB_GETITEMDATA, i, 0);
        const TD_ZONE *other = (const TD_ZONE *)data;
        if (!data || data == CB_ERR)
            continue;
        /* A larger Bias is further west, so it comes first. */
        if (zone->Info.Bias > other->Info.Bias ||
            (zone->Info.Bias == other->Info.Bias &&
             lstrcmpiW(zone->Display, other->Display) < 0))
        {
            break;
        }
    }
    return i;
}

VOID TdFreeZones(HWND combo)
{
    LRESULT count = SendMessageW(combo, CB_GETCOUNT, 0, 0), i;
    for (i = 0; i < count; ++i)
    {
        LRESULT item = SendMessageW(combo, CB_GETITEMDATA, i, 0);
        if (item && item != CB_ERR) HeapFree(GetProcessHeap(), 0, (PVOID)item);
    }
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
}

BOOL TdFillZones(HWND combo, LPCWSTR selected)
{
    HKEY root;
    DWORD index;
    LRESULT i, count;
    TdFreeZones(combo);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ZonesPath, 0, KEY_READ, &root) != ERROR_SUCCESS)
        return FALSE;
    for (index = 0; ; ++index)
    {
        WCHAR name[256];
        DWORD chars = ARRAYSIZE(name);
        TD_ZONE *entry;
        LONG rc = RegEnumKeyExW(root, index, name, &chars, NULL, NULL, NULL, NULL);
        if (rc == ERROR_MORE_DATA) continue;
        if (rc != ERROR_SUCCESS) break;
        entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*entry));
        if (!entry) break;
        if (!ReadZone(root, name, entry))
        {
            HeapFree(GetProcessHeap(), 0, entry);
            continue;
        }
        /* Unlike CB_ADDSTRING, CB_INSERTSTRING is not re-sorted by CBS_SORT. */
        i = SendMessageW(combo, CB_INSERTSTRING, TdZoneInsertIndex(combo, entry),
                         (LPARAM)entry->Display);
        if (i < 0 || SendMessageW(combo, CB_SETITEMDATA, i, (LPARAM)entry) == CB_ERR)
        {
            if (i >= 0) SendMessageW(combo, CB_DELETESTRING, i, 0);
            HeapFree(GetProcessHeap(), 0, entry);
        }
    }
    RegCloseKey(root);
    count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
    for (i = 0; i < count; ++i)
    {
        const TD_ZONE *entry = (const TD_ZONE *)SendMessageW(combo, CB_GETITEMDATA, i, 0);
        if (selected && entry && (LRESULT)entry != CB_ERR &&
            !_wcsicmp(selected, entry->Info.TimeZoneKeyName))
        {
            SendMessageW(combo, CB_SETCURSEL, i, 0);
            return TRUE;
        }
    }
    // A missing saved key must not silently select an unrelated zone.
    if (count > 0 && (!selected || !*selected))
        return SendMessageW(combo, CB_SETCURSEL, 0, 0) != CB_ERR;
    return FALSE;
}

const TD_ZONE *TdSelectedZone(HWND combo)
{
    LRESULT i = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    LRESULT data;
    if (i == CB_ERR) return NULL;
    data = SendMessageW(combo, CB_GETITEMDATA, i, 0);
    return data == CB_ERR ? NULL : (const TD_ZONE *)data;
}

static VOID SetDstControl(HWND hwnd, BOOL automatic)
{
    const TD_ZONE *zone = TdSelectedZone(GetDlgItem(hwnd, IDC_ZONE_LIST));
    BOOL available = zone && zone->Info.DaylightDate.wMonth && zone->Info.StandardDate.wMonth;
    EnableWindow(GetDlgItem(hwnd, IDC_AUTO_DST), available);
    CheckDlgButton(hwnd, IDC_AUTO_DST, available && automatic ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hwnd, IDOK), zone != NULL);
}

static INT_PTR CALLBACK ZoneProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    TD_ZONE *zone = (TD_ZONE *)GetWindowLongPtrW(hwnd, DWLP_USER);
    HWND combo = GetDlgItem(hwnd, IDC_ZONE_LIST);
    switch (msg)
    {
        case WM_INITDIALOG:
            zone = (TD_ZONE *)lp;
            SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)zone);
            TdFillZones(combo, zone->Info.TimeZoneKeyName);
            SetDstControl(hwnd, !zone->Info.DynamicDaylightTimeDisabled);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_ZONE_LIST && HIWORD(wp) == CBN_SELCHANGE)
            {
                SetDstControl(hwnd, TRUE);
                return TRUE;
            }
            if (LOWORD(wp) == IDCANCEL)
            {
                EndDialog(hwnd, IDCANCEL);
                return TRUE;
            }
            if (LOWORD(wp) == IDOK && zone)
            {
                const TD_ZONE *selected = TdSelectedZone(combo);
                if (!selected) return TRUE;
                *zone = *selected;
                zone->Info.DynamicDaylightTimeDisabled =
                    IsDlgButtonChecked(hwnd, IDC_AUTO_DST) != BST_CHECKED;
                EndDialog(hwnd, IDOK);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            TdFreeZones(combo);
            break;
    }
    return FALSE;
}

BOOL TdEditZone(HWND owner, TD_ZONE *zone)
{
    INT_PTR result = DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_ZONE_EDIT),
                                    owner, ZoneProc, (LPARAM)zone);
    if (result == -1) TdError(owner, GetLastError());
    return result == IDOK;
}

BOOL TdApplyZone(const TD_ZONE *zone)
{
    DYNAMIC_TIME_ZONE_INFORMATION info = zone->Info;
    HANDLE token;
    TOKEN_PRIVILEGES previous;
    BOOL ok;
    /* On NT versions with the time-zone privilege, enable it for this operation. */
    if (TdEnablePrivilege(L"SeTimeZonePrivilege", &token, &previous))
    {
        ok = SetDynamicTimeZoneInformation(&info);
        TdRestorePrivilege(token, &previous);
    }
    else
        ok = SetDynamicTimeZoneInformation(&info);
    return ok;
}

/* Resolve the same per-year registry rules used by the Explorer flyout. */
static VOID TdZoneRuleForYear(const TD_ZONE *zone, WORD year, TIME_ZONE_INFORMATION *info)
{
    HKEY key;
    WCHAR path[384], name[16];
    DWORD first = 0, last = 0, firstType = 0, lastType = 0;
    DWORD firstSize = sizeof(first), lastSize = sizeof(last);
    DWORD size, type = 0;
    REG_TZI_FORMAT rule;
    typedef BOOL (WINAPI *GET_ZONE_YEAR)(USHORT, PDYNAMIC_TIME_ZONE_INFORMATION, LPTIME_ZONE_INFORMATION);
    GET_ZONE_YEAR getYear = (GET_ZONE_YEAR)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                         "GetTimeZoneInformationForYear");
    DYNAMIC_TIME_ZONE_INFORMATION dynamic = zone->Info;
    TIME_ZONE_INFORMATION annual;
    dynamic.DynamicDaylightTimeDisabled = FALSE;
    if (getYear && dynamic.TimeZoneKeyName[0] && getYear(year, &dynamic, &annual))
    {
        *info = annual;
        return;
    }

    if (!zone->Info.TimeZoneKeyName[0] ||
        wcschr(zone->Info.TimeZoneKeyName, L'\\') || wcschr(zone->Info.TimeZoneKeyName, L'/') ||
        FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s\\Dynamic DST",
                               ZonesPath, zone->Info.TimeZoneKeyName)) ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return;

    if (RegQueryValueExW(key, L"FirstEntry", NULL, &firstType,
                        (BYTE *)&first, &firstSize) == ERROR_SUCCESS &&
        RegQueryValueExW(key, L"LastEntry", NULL, &lastType,
                        (BYTE *)&last, &lastSize) == ERROR_SUCCESS &&
        firstType == REG_DWORD && lastType == REG_DWORD &&
        firstSize == sizeof(first) && lastSize == sizeof(last) &&
        first > 0 && first <= last && last <= 65535)
    {
        DWORD ruleYear = min(max((DWORD)year, first), last);
        StringCchPrintfW(name, ARRAYSIZE(name), L"%lu", ruleYear);
        size = sizeof(rule);
        if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)&rule, &size) == ERROR_SUCCESS &&
            type == REG_BINARY && size == sizeof(rule))
        {
            info->Bias = rule.Bias;
            info->StandardBias = rule.StandardBias;
            info->DaylightBias = rule.DaylightBias;
            info->StandardDate = rule.StandardDate;
            info->DaylightDate = rule.DaylightDate;
        }
    }
    RegCloseKey(key);
}

static BOOL TdZoneInfoForYear(const TD_ZONE *zone, WORD year, TIME_ZONE_INFORMATION *info)
{
    ZeroMemory(info, sizeof(*info));
    info->Bias = zone->Info.Bias;
    info->StandardBias = zone->Info.StandardBias;
    info->DaylightBias = zone->Info.DaylightBias;
    info->StandardDate = zone->Info.StandardDate;
    info->DaylightDate = zone->Info.DaylightDate;
    TdZoneRuleForYear(zone, year, info);
    if (zone->Info.DynamicDaylightTimeDisabled)
    {
        LONGLONG bias = (LONGLONG)info->Bias + info->StandardBias;
        if (bias < -(LONGLONG)MAXLONG - 1 || bias > MAXLONG)
            return FALSE;
        ZeroMemory(&info->StandardDate, sizeof(info->StandardDate));
        ZeroMemory(&info->DaylightDate, sizeof(info->DaylightDate));
        info->Bias = (LONG)bias;
        info->StandardBias = info->DaylightBias = 0;
    }
    return TRUE;
}

BOOL TdZoneLocalTime(const TD_ZONE *zone, const SYSTEMTIME *utc, SYSTEMTIME *local)
{
    TIME_ZONE_INFORMATION info;
    if (!TdZoneInfoForYear(zone, utc->wYear, &info) ||
        !SystemTimeToTzSpecificLocalTime(&info, utc, local))
        return FALSE;
    if (local->wYear != utc->wYear)
    {
        SYSTEMTIME adjusted;
        // Reload from the base rule, not the previously resolved year.
        if (TdZoneInfoForYear(zone, local->wYear, &info) &&
            SystemTimeToTzSpecificLocalTime(&info, utc, &adjusted))
            *local = adjusted;
    }
    return TRUE;
}

BOOL TdZoneUtcTime(const TD_ZONE *zone, const SYSTEMTIME *local, SYSTEMTIME *utc)
{
    TIME_ZONE_INFORMATION info;
    return TdZoneInfoForYear(zone, local->wYear, &info) &&
           TzSpecificLocalTimeToSystemTime(&info, local, utc);
}
