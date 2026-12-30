/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Verify shared analog clock tick and hand alignment
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <apitest.h>
#include <clock_core.h>

static void TestHandPoints(void)
{
    static const POINT Offsets[] =
    {
        {0, -81}, {81, 0}, {0, 81}, {-81, 0}
    };
    const POINT Center = {110, 120};
    CLOCK_HAND_POINTS Points, Later;
    SYSTEMTIME Time = {0};
    unsigned int Index;

    for (Index = 0; Index < ARRAYSIZE(Offsets); ++Index)
    {
        Time.wSecond = (WORD)(Index * 15);
        Time.wMilliseconds = 0;
        ok(ClockCoreGetHandPoints(&Time, Center, 100, &Points),
           "Could not calculate hand positions\n");
        ok_int(Points.Second.x, Center.x + Offsets[Index].x);
        ok_int(Points.Second.y, Center.y + Offsets[Index].y);

        Time.wMilliseconds = 999;
        ok(ClockCoreGetHandPoints(&Time, Center, 100, &Later),
           "Could not calculate fractional time\n");
        ok_int(Later.Second.x, Points.Second.x);
        ok_int(Later.Second.y, Points.Second.y);
    }

    /* End-of-minute rollover and the smaller additional-clock radius. */
    Time.wSecond = 59;
    ok(ClockCoreGetHandPoints(&Time, Center, 35, &Points), "Invalid hand points\n");
    ok_int(Points.Second.x, Center.x - 3);
    ok_int(Points.Second.y, Center.y - 27);
    Time.wSecond = 0;
    Time.wMilliseconds = 0;
    Time.wMinute = 1;
    ok(ClockCoreGetHandPoints(&Time, Center, 35, &Points), "Invalid rollover\n");
    ok_int(Points.Second.x, Center.x);
    ok_int(Points.Second.y, Center.y - 27);
}

static BOOL RegionHasColor(HDC Dc, int X, int Y, COLORREF Color)
{
    int Dx, Dy;
    for (Dy = -1; Dy <= 1; ++Dy)
        for (Dx = -1; Dx <= 1; ++Dx)
            if (GetPixel(Dc, X + Dx, Y + Dy) == Color)
                return TRUE;
    return FALSE;
}

static void TestRenderedClock(void)
{
    BITMAPINFO Info = {0};
    const RECT Bounds = {10, 20, 211, 221};
    SYSTEMTIME Time = {0};
    COLORREF Text = GetSysColor(COLOR_WINDOWTEXT);
    COLORREF Face = GetSysColor(COLOR_WINDOW);
    HDC Dc;
    HBITMAP Bitmap;
    HGDIOBJ Old;
    PVOID Bits;

    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = 240;
    Info.bmiHeader.biHeight = -240;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Info.bmiHeader.biCompression = BI_RGB;
    Dc = CreateCompatibleDC(NULL);
    ok(Dc != NULL, "CreateCompatibleDC failed\n");
    if (!Dc)
        return;
    Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    ok(Bitmap != NULL, "CreateDIBSection failed\n");
    if (!Bitmap)
    {
        DeleteDC(Dc);
        return;
    }
    Old = SelectObject(Dc, Bitmap);
    ok(Old && Old != HGDI_ERROR, "Could not select bitmap\n");
    if (!Old || Old == HGDI_ERROR)
    {
        DeleteObject(Bitmap);
        DeleteDC(Dc);
        return;
    }

    /* One minute past twelve is a minor tick, not an hour tick. */
    ok(ClockCoreDraw(Dc, &Bounds, &Time, CLOCK_RENDER_SECONDS, 96),
       "Could not draw twelve-mark clock\n");
    if (Text != Face)
        ok(!RegionHasColor(Dc, 120, 28, Text), "Unexpected minor tick\n");

    Time.wSecond = 15;
    Time.wMilliseconds = 999;
    ok(ClockCoreDraw(Dc, &Bounds, &Time,
                    CLOCK_RENDER_MINUTE_TICKS | CLOCK_RENDER_SECONDS, 96),
       "Could not draw sixty-mark clock\n");
    if (Text != Face)
        ok(RegionHasColor(Dc, 120, 28, Text), "Missing minor tick\n");
    ok(GetPixel(Dc, 191, 120) == SECOND_HAND_COLOR_CLOCK,
       "Second hand tip is not on the three-o'clock axis\n");
    ok(GetPixel(Dc, 192, 120) == Face, "Second hand extends beyond its tip\n");
    ok(GetPixel(Dc, 110, 120) == PIVOT_COLOR_CLOCK, "Pivot is not centered\n");

    SelectObject(Dc, Old);
    DeleteObject(Bitmap);
    DeleteDC(Dc);
}

START_TEST(ClockCore)
{
    TestHandPoints();
    TestRenderedClock();
}
