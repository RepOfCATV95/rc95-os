/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Localized compact clock readout
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

VOID TdSetClockText(HWND hwnd, INT id, const SYSTEMTIME *time)
{
    WCHAR text[128] = L"";
    if (!GetTimeFormatW(LOCALE_USER_DEFAULT, 0, time, NULL, text, ARRAYSIZE(text)))
        StringCchPrintfW(text, ARRAYSIZE(text), L"%02u:%02u:%02u",
                         time->wHour, time->wMinute, time->wSecond);
    SetDlgItemTextW(hwnd, id, text);
}
