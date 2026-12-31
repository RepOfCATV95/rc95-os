/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Date and time overview and staged settings
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

typedef struct
{
    TD_ZONE Zone;
    SYSTEMTIME EditedTime;
    BOOL ZoneValid, ZoneDirty, TimeDirty;
} DATE_STATE;

static VOID DisplayTime(const DATE_STATE *state, SYSTEMTIME *time)
{
    SYSTEMTIME utc;
    if (state->TimeDirty)
    {
        *time = state->EditedTime;
        return;
    }
    GetSystemTime(&utc);
    if (!state->ZoneDirty || !TdZoneLocalTime(&state->Zone, &utc, time))
        GetLocalTime(time);
}

static VOID RefreshPage(HWND hwnd, DATE_STATE *state)
{
    SYSTEMTIME time;
    WCHAR text[256] = L"";
    UINT dst = IDS_DST_NONE;
    DisplayTime(state, &time);
    if (!GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &time, NULL, text, ARRAYSIZE(text)))
        StringCchPrintfW(text, ARRAYSIZE(text), L"%04u-%02u-%02u", time.wYear, time.wMonth, time.wDay);
    SetDlgItemTextW(hwnd, IDC_DATE_TEXT, text);
    TdSetClockText(hwnd, IDC_TIME_TEXT, &time);
    if (state->ZoneValid)
    {
        SetDlgItemTextW(hwnd, IDC_ZONE_TEXT, state->Zone.Display);
        if (state->Zone.Info.DaylightDate.wMonth && state->Zone.Info.StandardDate.wMonth)
            dst = state->Zone.Info.DynamicDaylightTimeDisabled ? IDS_DST_OFF : IDS_DST_AUTO;
        TdSetString(hwnd, IDC_DST_TEXT, dst);
    }
    else
    {
        TdSetString(hwnd, IDC_ZONE_TEXT, IDS_ZONE_UNKNOWN);
        SetDlgItemTextW(hwnd, IDC_DST_TEXT, L"");
    }
    InvalidateRect(GetDlgItem(hwnd, IDC_CLOCK), NULL, FALSE);
}

static BOOL ConvertEditedTime(HWND hwnd, const TD_ZONE *zone,
                              const SYSTEMTIME *time, SYSTEMTIME *utc)
{
    SYSTEMTIME check;
    if (!(zone ? TdZoneUtcTime(zone, time, utc) :
                 TzSpecificLocalTimeToSystemTime(NULL, time, utc)) ||
        !(zone ? TdZoneLocalTime(zone, utc, &check) :
                 SystemTimeToTzSpecificLocalTime(NULL, utc, &check)) ||
        check.wYear != time->wYear || check.wMonth != time->wMonth ||
        check.wDay != time->wDay || check.wHour != time->wHour ||
        check.wMinute != time->wMinute || check.wSecond != time->wSecond ||
        check.wMilliseconds != time->wMilliseconds)
    {
        TdMessage(hwnd, IDS_INVALID_DATE, MB_OK | MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

static BOOL ApplyTime(HWND hwnd, const SYSTEMTIME *utc)
{
    HANDLE token;
    TOKEN_PRIVILEGES previous;
    BOOL ok;
    if (!TdEnablePrivilege(SE_SYSTEMTIME_NAME, &token, &previous))
    {
        TdError(hwnd, GetLastError());
        return FALSE;
    }
    ok = SetSystemTime(utc);
    TdRestorePrivilege(token, &previous);
    if (!ok) TdError(hwnd, GetLastError());
    return ok;
}

INT_PTR CALLBACK DateTimePageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    DATE_STATE *state = (DATE_STATE *)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (msg == WM_INITDIALOG)
    {
        state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*state));
        if (!state)
        {
            TdError(hwnd, ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)state);
        state->ZoneValid = TdCurrentZone(&state->Zone);
        RefreshPage(hwnd, state);
        SetTimer(hwnd, TD_TIMER, 1000, NULL);
        return TRUE;
    }
    if (!state)
    {
        if (msg == WM_NOTIFY && ((NMHDR *)lp)->code == PSN_APPLY)
        {
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
            return TRUE;
        }
        return FALSE;
    }
    switch (msg)
    {
        case WM_TIMECHANGE:
        case WM_SETTINGCHANGE:
            if (!state->ZoneDirty) state->ZoneValid = TdCurrentZone(&state->Zone);
            RefreshPage(hwnd, state);
            break;
        case WM_TIMER:
            if (wp == TD_TIMER && IsWindowVisible(hwnd)) RefreshPage(hwnd, state);
            return TRUE;
        case WM_DRAWITEM:
            if (wp == IDC_CLOCK)
            {
                DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lp;
                SYSTEMTIME time;
                DisplayTime(state, &time);
                TdDrawClock(draw->hDC, &draw->rcItem, &time);
                return TRUE;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_CHANGE_DATE)
            {
                SYSTEMTIME time;
                DisplayTime(state, &time);
                if (TdEditDateTime(hwnd, &time))
                {
                    state->EditedTime = time;
                    state->TimeDirty = TRUE;
                    PropSheet_Changed(GetParent(hwnd), hwnd);
                    RefreshPage(hwnd, state);
                }
                return TRUE;
            }
            if (LOWORD(wp) == IDC_CHANGE_ZONE)
            {
                if (TdEditZone(hwnd, &state->Zone))
                {
                    state->ZoneValid = state->ZoneDirty = TRUE;
                    PropSheet_Changed(GetParent(hwnd), hwnd);
                    RefreshPage(hwnd, state);
                }
                return TRUE;
            }
            break;
        case WM_NOTIFY:
            if (((NMHDR *)lp)->code == PSN_APPLY)
            {
                SYSTEMTIME utc;
                BOOL changed = FALSE;
                // Reject nonexistent local times (e.g. spring DST gaps)
                // before modifying the machine time zone.
                BOOL ok = !state->TimeDirty ||
                    ConvertEditedTime(hwnd, state->ZoneDirty ? &state->Zone : NULL,
                                      &state->EditedTime, &utc);
                if (ok && state->ZoneDirty)
                {
                    ok = TdApplyZone(&state->Zone);
                    if (ok)
                    {
                        state->ZoneDirty = FALSE;
                        changed = TRUE;
                    }
                    else TdError(hwnd, GetLastError());
                }
                if (ok && state->TimeDirty)
                {
                    ok = ApplyTime(hwnd, &utc);
                    if (ok)
                    {
                        state->TimeDirty = FALSE;
                        changed = TRUE;
                    }
                }
                if (ok)
                {
                    state->ZoneValid = TdCurrentZone(&state->Zone);
                    RefreshPage(hwnd, state);
                }
                if (changed)
                    SendNotifyMessageW(HWND_BROADCAST, WM_TIMECHANGE, 0, 0);
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, ok ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            KillTimer(hwnd, TD_TIMER);
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            HeapFree(GetProcessHeap(), 0, state);
            break;
    }
    return FALSE;
}
