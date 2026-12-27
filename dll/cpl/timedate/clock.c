/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Draw an analog clock using native GDI
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"
#include "clock.h"

VOID TdDrawClock(HDC dc, const RECT *rect, const SYSTEMTIME *time)
{
    RECT bounds;

    if (!dc || !rect || !time)
        return;
    FillRect(dc, rect, GetSysColorBrush(COLOR_3DFACE));
    bounds = *rect;
    InflateRect(&bounds, -4, -4);
    ClockCoreDraw(dc, &bounds, time,
                  CLOCK_RENDER_MINUTE_TICKS | CLOCK_RENDER_SECONDS |
                  CLOCK_RENDER_SYSTEM_SECOND, 0);
}
