/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Native month calendar and time edit dialog
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

static INT_PTR CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    SYSTEMTIME *value = (SYSTEMTIME *)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (msg == WM_INITDIALOG)
    {
        RECT rc;
        HWND cal = GetDlgItem(hwnd, IDC_CALENDAR);
        value = (SYSTEMTIME *)lp;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)value);
        MonthCal_SetCurSel(cal, value);
        if (MonthCal_GetMinReqRect(cal, &rc))
            SetWindowPos(cal, NULL, 0, 0, rc.right-rc.left, rc.bottom-rc.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        DateTime_SetSystemtime(GetDlgItem(hwnd, IDC_TIME_PICKER), GDT_VALID, value);
        return TRUE;
    }
    if (msg == WM_DRAWITEM && wp == IDC_CLOCK)
    {
        DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lp;
        SYSTEMTIME time;
        /* The clock previews the picker, including changes not yet accepted. */
        if (DateTime_GetSystemtime(GetDlgItem(hwnd, IDC_TIME_PICKER), &time) == GDT_VALID)
            TdDrawClock(draw->hDC, &draw->rcItem, &time);
        return TRUE;
    }
    if (msg == WM_NOTIFY)
    {
        const NMHDR *header = (const NMHDR *)lp;
        if (header->idFrom == IDC_TIME_PICKER && header->code == DTN_DATETIMECHANGE)
        {
            InvalidateRect(GetDlgItem(hwnd, IDC_CLOCK), NULL, FALSE);
            return TRUE;
        }
    }
    if (msg == WM_COMMAND)
    {
        if (LOWORD(wp) == IDCANCEL) { EndDialog(hwnd, IDCANCEL); return TRUE; }
        if (LOWORD(wp) == IDOK && value)
        {
            SYSTEMTIME date, time;
            FILETIME check;
            if (!MonthCal_GetCurSel(GetDlgItem(hwnd, IDC_CALENDAR), &date) ||
                DateTime_GetSystemtime(GetDlgItem(hwnd, IDC_TIME_PICKER), &time) != GDT_VALID)
                goto Invalid;
            date.wHour = time.wHour;
            date.wMinute = time.wMinute;
            date.wSecond = time.wSecond;
            date.wMilliseconds = 0;
            if (!SystemTimeToFileTime(&date, &check)) goto Invalid;
            *value = date;
            EndDialog(hwnd, IDOK);
            return TRUE;
Invalid:
            TdMessage(hwnd, IDS_INVALID_DATE, MB_OK | MB_ICONERROR);
            return TRUE;
        }
    }
    return FALSE;
}

BOOL TdEditDateTime(HWND owner, SYSTEMTIME *time)
{
    INT_PTR result = DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_DATE_EDIT),
                                    owner, EditProc, (LPARAM)time);
    if (result == -1) TdError(owner, GetLastError());
    return result == IDOK;
}
