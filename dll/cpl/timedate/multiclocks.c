/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Configure two optional per-user time-zone clocks
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

static const INT EnableIds[] = {IDC_CLOCK1_ENABLE, IDC_CLOCK2_ENABLE};
static const INT ZoneIds[] = {IDC_CLOCK1_ZONE, IDC_CLOCK2_ZONE};
static const INT NameIds[] = {IDC_CLOCK1_NAME, IDC_CLOCK2_NAME};
static const INT TimeIds[] = {IDC_CLOCK1_TIME, IDC_CLOCK2_TIME};
static const WCHAR ClockPaths[][96] = {
    L"Control Panel\\TimeDate\\AdditionalClocks\\1",
    L"Control Panel\\TimeDate\\AdditionalClocks\\2"
};

static VOID RefreshClocks(HWND hwnd)
{
    UINT i;
    SYSTEMTIME utc, local;
    GetSystemTime(&utc);
    for (i = 0; i < ARRAYSIZE(EnableIds); ++i)
    {
        BOOL enabled = IsDlgButtonChecked(hwnd, EnableIds[i]) == BST_CHECKED;
        const TD_ZONE *zone = TdSelectedZone(GetDlgItem(hwnd, ZoneIds[i]));
        EnableWindow(GetDlgItem(hwnd, ZoneIds[i]), enabled);
        EnableWindow(GetDlgItem(hwnd, NameIds[i]), enabled);
        if (enabled && zone && TdZoneLocalTime(zone, &utc, &local))
            TdSetClockText(hwnd, TimeIds[i], &local);
        else
            SetDlgItemTextW(hwnd, TimeIds[i], L"");
    }
}

static VOID LoadClocks(HWND hwnd)
{
    UINT i;
    TD_ZONE current;
    BOOL valid = TdCurrentZone(&current);
    for (i = 0; i < ARRAYSIZE(EnableIds); ++i)
    {
        WCHAR zone[128] = L"", name[64] = L"";
        DWORD enabled = 0, size = sizeof(enabled), type = 0;
        HKEY key;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, ClockPaths[i], 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
        {
            if (RegQueryValueExW(key, L"Enable", NULL, &type, (BYTE *)&enabled, &size) != ERROR_SUCCESS ||
                type != REG_DWORD || size != sizeof(enabled)) enabled = 0;
            TdReadString(key, L"TzRegKeyName", zone, ARRAYSIZE(zone));
            TdReadString(key, L"DisplayName", name, ARRAYSIZE(name));
            RegCloseKey(key);
        }
        if (!name[0]) LoadStringW(hApplet, IDS_CLOCK_NAME, name, ARRAYSIZE(name));
        CheckDlgButton(hwnd, EnableIds[i], enabled ? BST_CHECKED : BST_UNCHECKED);
        TdFillZones(GetDlgItem(hwnd, ZoneIds[i]), zone[0] ? zone :
                    valid ? current.Info.TimeZoneKeyName : NULL);
        SendDlgItemMessageW(hwnd, NameIds[i], EM_LIMITTEXT, ARRAYSIZE(name)-1, 0);
        SetDlgItemTextW(hwnd, NameIds[i], name);
    }
}

static LONG SaveClocks(HWND hwnd)
{
    UINT i;
    const TD_ZONE *zones[2];
    DWORD enabled[2];
    WCHAR names[2][64];
    HKEY keys[2] = {NULL, NULL};
    LONG rc = ERROR_SUCCESS;
    for (i = 0; i < ARRAYSIZE(EnableIds); ++i)
    {
        enabled[i] = IsDlgButtonChecked(hwnd, EnableIds[i]) == BST_CHECKED;
        zones[i] = TdSelectedZone(GetDlgItem(hwnd, ZoneIds[i]));
        GetDlgItemTextW(hwnd, NameIds[i], names[i], ARRAYSIZE(names[i]));
        if (enabled[i] && !zones[i]) return ERROR_INVALID_DATA;
    }
    for (i = 0; i < ARRAYSIZE(keys); ++i)
    {
        rc = RegCreateKeyExW(HKEY_CURRENT_USER, ClockPaths[i], 0, NULL, 0,
                             KEY_SET_VALUE, NULL, &keys[i], NULL);
        if (rc != ERROR_SUCCESS) goto Done;
    }
    for (i = 0; i < ARRAYSIZE(keys); ++i)
    {
        if (zones[i])
        {
            LPCWSTR zone = zones[i]->Info.TimeZoneKeyName;
            rc = RegSetValueExW(keys[i], L"TzRegKeyName", 0, REG_SZ,
                                (const BYTE *)zone, (DWORD)((wcslen(zone)+1)*sizeof(WCHAR)));
            if (rc != ERROR_SUCCESS) break;
        }
        rc = RegSetValueExW(keys[i], L"DisplayName", 0, REG_SZ, (const BYTE *)names[i],
                            (DWORD)((wcslen(names[i])+1)*sizeof(WCHAR)));
        if (rc != ERROR_SUCCESS) break;
        rc = RegSetValueExW(keys[i], L"Enable", 0, REG_DWORD, (const BYTE *)&enabled[i], sizeof(DWORD));
        if (rc != ERROR_SUCCESS) break;
    }
Done:
    for (i = 0; i < ARRAYSIZE(keys); ++i)
        if (keys[i]) RegCloseKey(keys[i]);
    return rc;
}

INT_PTR CALLBACK MultiClocksPageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_INITDIALOG:
            SetWindowLongPtrW(hwnd, DWLP_USER, 2);
            LoadClocks(hwnd);
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            RefreshClocks(hwnd);
            SetTimer(hwnd, TD_TIMER, 1000, NULL);
            return TRUE;
        case WM_TIMER:
            if (wp == TD_TIMER && IsWindowVisible(hwnd)) RefreshClocks(hwnd);
            return TRUE;
        case WM_COMMAND:
            if (((LOWORD(wp) == IDC_CLOCK1_ENABLE || LOWORD(wp) == IDC_CLOCK2_ENABLE) &&
                 HIWORD(wp) == BN_CLICKED) ||
                ((LOWORD(wp) == IDC_CLOCK1_ZONE || LOWORD(wp) == IDC_CLOCK2_ZONE) &&
                 HIWORD(wp) == CBN_SELCHANGE) ||
                ((LOWORD(wp) == IDC_CLOCK1_NAME || LOWORD(wp) == IDC_CLOCK2_NAME) &&
                 HIWORD(wp) == EN_CHANGE))
            {
                if (GetWindowLongPtrW(hwnd, DWLP_USER) != 2)
                {
                    SetWindowLongPtrW(hwnd, DWLP_USER, 1);
                    PropSheet_Changed(GetParent(hwnd), hwnd);
                }
                RefreshClocks(hwnd);
                return TRUE;
            }
            break;
        case WM_NOTIFY:
            if (((NMHDR *)lp)->code == PSN_APPLY)
            {
                LONG error = GetWindowLongPtrW(hwnd, DWLP_USER) == 1 ?
                             SaveClocks(hwnd) : ERROR_SUCCESS;
                if (error != ERROR_SUCCESS) TdError(hwnd, error);
                else
                {
                    if (GetWindowLongPtrW(hwnd, DWLP_USER) == 1)
                        SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, 0);
                    SetWindowLongPtrW(hwnd, DWLP_USER, 0);
                }
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, error == ERROR_SUCCESS ?
                                  PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            KillTimer(hwnd, TD_TIMER);
            TdFreeZones(GetDlgItem(hwnd, IDC_CLOCK1_ZONE));
            TdFreeZones(GetDlgItem(hwnd, IDC_CLOCK2_ZONE));
            break;
    }
    return FALSE;
}
