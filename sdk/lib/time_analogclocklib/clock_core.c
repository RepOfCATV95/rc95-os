/*
 * PROJECT:    RC95-OS Analog Clock Library
 * LICENSE:    LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:    Shared GDI analog clock rendering and object lifecycle
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "clock_core.h"
#include <math.h>

#define CLOCK_TAU 6.28318530717958647692

static int AtLeast(int Value, int Minimum)
{
    return Value < Minimum ? Minimum : Value;
}

static int RoundCoordinate(double Value)
{
    return (int)(Value < 0.0 ? Value - 0.5 : Value + 0.5);
}

static POINT RadialPoint(POINT Center, double Radius, double Turns)
{
    POINT Point;
    double Angle = CLOCK_TAU * Turns;
    Point.x = Center.x + RoundCoordinate(sin(Angle) * Radius);
    Point.y = Center.y - RoundCoordinate(cos(Angle) * Radius);
    return Point;
}

BOOL ClockCoreGetHandPoints(const SYSTEMTIME *Time, POINT Center, int Radius,
                            CLOCK_HAND_POINTS *Points)
{
    double Second, Minute, Hour;

    if (!Time || !Points || Radius <= 0 || Time->wHour >= 24 ||
        Time->wMinute >= 60 || Time->wSecond >= 60 ||
        Time->wMilliseconds >= 1000)
        return FALSE;

    Second = Time->wSecond + Time->wMilliseconds / 1000.0;
    Minute = Time->wMinute + Second / 60.0;
    Hour = Time->wHour % 12 + Minute / 60.0;
    Points->Hour = RadialPoint(Center, Radius * 0.48, Hour / 12.0);
    Points->Minute = RadialPoint(Center, Radius * 0.72, Minute / 60.0);
    Points->Second = RadialPoint(Center, Radius * 0.82, Second / 60.0);
    return TRUE;
}

static BOOL GetDialGeometry(const RECT *Bounds, POINT *Center, int *Radius)
{
    int Width, Height;

    if (!Bounds || Bounds->right <= Bounds->left || Bounds->bottom <= Bounds->top)
        return FALSE;
    Width = Bounds->right - Bounds->left;
    Height = Bounds->bottom - Bounds->top;
    Center->x = Bounds->left + Width / 2;
    Center->y = Bounds->top + Height / 2;
    *Radius = ((Width < Height ? Width : Height) - 1) / 2;
    return *Radius >= 8;
}

static int Scaled(UINT Dpi, int Logical, int Relative)
{
    return AtLeast(Dpi ? MulDiv(Logical, Dpi, 96) : Relative, 1);
}

static BOOL SelectGdiObject(HDC Dc, HGDIOBJ Object)
{
    HGDIOBJ Previous;

    if (!Object)
        return FALSE;
    Previous = SelectObject(Dc, Object);
    return Previous && Previous != HGDI_ERROR;
}

static void PaintLine(HDC Dc, POINT Start, POINT End)
{
    MoveToEx(Dc, Start.x, Start.y, NULL);
    LineTo(Dc, End.x, End.y);
}

static BOOL PaintDial(HDC Dc, POINT Center, int Radius, UINT Flags, UINT Dpi,
                      HPEN Rim, HPEN Thin, HPEN Thick, HBRUSH Face)
{
    int Index, Count, Outer, Inner, Length;
    BOOL Major;
    POINT Start, End;

    if (!SelectGdiObject(Dc, Rim) || !SelectGdiObject(Dc, Face))
        return FALSE;
    Ellipse(Dc, Center.x - Radius, Center.y - Radius,
            Center.x + Radius + 1, Center.y + Radius + 1);

    Count = Flags & CLOCK_RENDER_MINUTE_TICKS ? 60 : 12;
    Outer = AtLeast(Radius - Scaled(Dpi, 3, 3), 1);
    for (Index = 0; Index < Count; ++Index)
    {
        Major = !(Index % (Count == 60 ? 5 : 3));
        if (Count == 60)
            Length = Scaled(0, 0, Radius / (Major ? 6 : 14));
        else
            Length = Scaled(Dpi, Major ? 8 : 4, Radius / (Major ? 6 : 10));
        Inner = AtLeast(Outer - Length, 0);
        Start = RadialPoint(Center, Inner, (double)Index / Count);
        End = RadialPoint(Center, Outer, (double)Index / Count);
        if (!SelectGdiObject(Dc, Major ? Thick : Thin))
            return FALSE;
        PaintLine(Dc, Start, End);
    }
    return TRUE;
}

BOOL ClockCoreDraw(HDC Dc, const RECT *Bounds, const SYSTEMTIME *Time,
                   UINT Flags, UINT Dpi)
{
    POINT Center;
    CLOCK_HAND_POINTS Points;
    int Radius, Saved, Hub;
    COLORREF Text, SecondColor;
    HPEN Rim = NULL, Thin = NULL, Thick = NULL;
    HPEN Hour = NULL, Minute = NULL, Second = NULL;
    HBRUSH SecondBrush = NULL;
    BOOL Success = FALSE;

    if (!Dc || !GetDialGeometry(Bounds, &Center, &Radius) ||
        !ClockCoreGetHandPoints(Time, Center, Radius, &Points))
        return FALSE;

    Saved = SaveDC(Dc);
    if (!Saved)
        return FALSE;

    if (IntersectClipRect(Dc, Bounds->left, Bounds->top,
                         Bounds->right, Bounds->bottom) == ERROR)
        goto Cleanup;

    Text = GetSysColor(COLOR_WINDOWTEXT);
    SecondColor = Flags & CLOCK_RENDER_SYSTEM_SECOND
                  ? GetSysColor(COLOR_HIGHLIGHT) : RGB(180, 0, 0);
    Rim = CreatePen(PS_SOLID, Scaled(Dpi, 2, Radius / 28), Text);
    Thin = CreatePen(PS_SOLID, 1, Text);
    Thick = CreatePen(PS_SOLID, Scaled(Dpi, 2, Radius / 28), Text);
    Hour = CreatePen(PS_SOLID, AtLeast(Scaled(Dpi, 4, Radius / 10), 2), Text);
    Minute = CreatePen(PS_SOLID, Scaled(Dpi, 2, Radius / 18), Text);
    if (Flags & CLOCK_RENDER_SECONDS)
    {
        Second = CreatePen(PS_SOLID, Scaled(Dpi, 1, 1), SecondColor);
        SecondBrush = CreateSolidBrush(SecondColor);
    }
    if (!Rim || !Thin || !Thick || !Hour || !Minute ||
        ((Flags & CLOCK_RENDER_SECONDS) && (!Second || !SecondBrush)))
        goto Cleanup;

    if (!PaintDial(Dc, Center, Radius, Flags, Dpi, Rim, Thin, Thick,
                   GetSysColorBrush(COLOR_WINDOW)) ||
        !SelectGdiObject(Dc, Hour))
        goto Cleanup;
    PaintLine(Dc, Center, Points.Hour);
    if (!SelectGdiObject(Dc, Minute))
        goto Cleanup;
    PaintLine(Dc, Center, Points.Minute);
    if (Second)
    {
        if (!SelectGdiObject(Dc, Second))
            goto Cleanup;
        PaintLine(Dc, Center, Points.Second);
    }

    Hub = AtLeast(Scaled(Dpi, 3, 2), 2);
    if (SelectGdiObject(Dc, Rim) &&
        SelectGdiObject(Dc, GetSysColorBrush(COLOR_WINDOWTEXT)))
        Ellipse(Dc, Center.x-Hub, Center.y-Hub, Center.x+Hub+1, Center.y+Hub+1);

    if (Dpi && Second && SelectGdiObject(Dc, Second) &&
        SelectGdiObject(Dc, SecondBrush))
    {
        Hub = Scaled(Dpi, 2, 1);
        Ellipse(Dc, Center.x-Hub, Center.y-Hub, Center.x+Hub+1, Center.y+Hub+1);
    }
    Success = TRUE;

Cleanup:
    RestoreDC(Dc, Saved);
    if (Rim) DeleteObject(Rim);
    if (Thin) DeleteObject(Thin);
    if (Thick) DeleteObject(Thick);
    if (Hour) DeleteObject(Hour);
    if (Minute) DeleteObject(Minute);
    if (Second) DeleteObject(Second);
    if (SecondBrush) DeleteObject(SecondBrush);
    return Success;
}

void CreateClockObject(PTDDATAOBJ Clock)
{
    if (!Clock)
        return;

    RemoveClockObject(Clock);
    Clock->hDarkHandColor = CreateSolidBrush(HOUR_HAND_DARK_COLOR_CLOCK);
    Clock->hLightHandColor = CreateSolidBrush(HOUR_HAND_LIGHT_COLOR_CLOCK);
    Clock->hSecondPenColor = CreatePen(PS_SOLID, 1, SECOND_HAND_COLOR_CLOCK);
    Clock->hDarkBorderColor = CreateSolidBrush(GetSysColor(COLOR_WINDOWTEXT));
    Clock->hLightBorderColor = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
}

void RemoveClockObject(PTDDATAOBJ Clock)
{
    if (!Clock)
        return;
    if (Clock->hDarkHandColor) DeleteObject(Clock->hDarkHandColor);
    if (Clock->hLightHandColor) DeleteObject(Clock->hLightHandColor);
    if (Clock->hSecondPenColor) DeleteObject(Clock->hSecondPenColor);
    if (Clock->hDarkBorderColor) DeleteObject(Clock->hDarkBorderColor);
    if (Clock->hLightBorderColor) DeleteObject(Clock->hLightBorderColor);
    Clock->hDarkHandColor = NULL;
    Clock->hLightHandColor = NULL;
    Clock->hSecondPenColor = NULL;
    Clock->hDarkBorderColor = NULL;
    Clock->hLightBorderColor = NULL;
}

void ResizeClock(PTDDATAOBJ Clock, int Width, int Height)
{
    if (!Clock)
        return;
    Clock->ccWidth = AtLeast(Width, 0);
    Clock->ccHeight = AtLeast(Height, 0);
    SetRect(&Clock->ccRect, 0, 0, Clock->ccWidth, Clock->ccHeight);
    Clock->ccLocX = Clock->ccWidth / 2;
    Clock->ccLocY = Clock->ccHeight / 2;
}

void DrawClockFace(HDC Dc, PTDDATAOBJ Clock)
{
    POINT Center;
    int Radius, Saved;
    HPEN Rim;
    LOGBRUSH Brush;
    COLORREF Color = GetSysColor(COLOR_WINDOWTEXT);

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    if (Clock->hDarkBorderColor &&
        GetObject(Clock->hDarkBorderColor, sizeof(Brush), &Brush) == sizeof(Brush))
        Color = Brush.lbColor;
    Rim = CreatePen(PS_SOLID, AtLeast(Radius / 28, 1), Color);
    if (!Rim)
        return;

    Saved = SaveDC(Dc);
    if (Saved)
    {
        if (IntersectClipRect(Dc, Clock->ccRect.left, Clock->ccRect.top,
                             Clock->ccRect.right, Clock->ccRect.bottom) != ERROR)
            PaintDial(Dc, Center, Radius, CLOCK_RENDER_MINUTE_TICKS, 0,
                      Rim, Rim, Rim, Clock->hLightBorderColor ?
                      Clock->hLightBorderColor : GetSysColorBrush(COLOR_WINDOW));
        RestoreDC(Dc, Saved);
    }
    DeleteObject(Rim);
}

void DrawFatHand(HDC Dc, PTDDATAOBJ Clock, HBRUSH TargetBrush,
                 int X, int Y, BOOL IsHourHand)
{
    POINT Center, Shape[3];
    int Radius, HalfWidth, Saved;
    double Dx, Dy, Length;

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    Dx = (double)X - Center.x;
    Dy = (double)Y - Center.y;
    Length = sqrt(Dx * Dx + Dy * Dy);
    if (Length == 0.0)
        return;
    HalfWidth = AtLeast(Radius / (IsHourHand ? 12 : 18), 1);
    Shape[0].x = X;
    Shape[0].y = Y;
    Shape[1].x = Center.x + RoundCoordinate(-Dy * HalfWidth / Length);
    Shape[1].y = Center.y + RoundCoordinate(Dx * HalfWidth / Length);
    Shape[2].x = Center.x - RoundCoordinate(-Dy * HalfWidth / Length);
    Shape[2].y = Center.y - RoundCoordinate(Dx * HalfWidth / Length);

    Saved = SaveDC(Dc);
    if (!Saved)
        return;
    if (SelectGdiObject(Dc, GetStockObject(NULL_PEN)) &&
        SelectGdiObject(Dc, TargetBrush ? TargetBrush : GetSysColorBrush(COLOR_WINDOWTEXT)))
        Polygon(Dc, Shape, 3);
    RestoreDC(Dc, Saved);
}

void DrawSecondHand(HDC Dc, PTDDATAOBJ Clock, int X, int Y)
{
    POINT Center, End;
    int Radius, Saved;
    HPEN Pen;

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    Pen = Clock->hSecondPenColor;
    Saved = SaveDC(Dc);
    if (!Saved)
        return;
    End.x = X;
    End.y = Y;
    if (SelectGdiObject(Dc, Pen ? (HGDIOBJ)Pen : GetStockObject(BLACK_PEN)))
        PaintLine(Dc, Center, End);
    RestoreDC(Dc, Saved);
}

void DrawHands(HDC Dc, PTDDATAOBJ Clock, BOOL Repainting)
{
    SYSTEMTIME Time = {0};
    POINT Center;
    CLOCK_HAND_POINTS Points;
    int Radius;

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    if (Clock->curClockTime.handHour < 0 || Clock->curClockTime.handHour >= 24 ||
        Clock->curClockTime.handMin < 0 || Clock->curClockTime.handMin >= 60 ||
        Clock->curClockTime.handSec < 0 || Clock->curClockTime.handSec >= 60)
        return;
    Time.wHour = (WORD)Clock->curClockTime.handHour;
    Time.wMinute = (WORD)Clock->curClockTime.handMin;
    Time.wSecond = (WORD)Clock->curClockTime.handSec;
    if (!ClockCoreGetHandPoints(&Time, Center, Radius, &Points))
        return;

    /* Restore the dial, including tick marks covered by the previous hands. */
    if (!Repainting)
        DrawClockFace(Dc, Clock);
    DrawFatHand(Dc, Clock, Clock->hDarkHandColor, Points.Hour.x, Points.Hour.y, TRUE);
    DrawFatHand(Dc, Clock, Clock->hLightHandColor, Points.Minute.x, Points.Minute.y, FALSE);
    DrawSecondHand(Dc, Clock, Points.Second.x, Points.Second.y);
    Clock->oldClockTime = Clock->curClockTime;
}
