/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Draw an analog clock using native GDI
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"
#include "clock.h"

VOID TdDrawClock(HDC dc, const RECT *rect, const SYSTEMTIME *time)
{
    RECT bounds;
    DWORD layout;

    if (!dc || !rect || !time)
        return;
    /* A clock face must not be mirrored in right-to-left dialogs. */
    layout = SetLayout(dc, 0);
    FillRect(dc, rect, GetSysColorBrush(COLOR_3DFACE));
    bounds = *rect;
    InflateRect(&bounds, -4, -4);
    ClockCoreDraw(dc, &bounds, time,
                  CLOCK_RENDER_MINUTE_TICKS | CLOCK_RENDER_SECONDS, 0);
    if (layout != GDI_ERROR)
        SetLayout(dc, layout);
}
