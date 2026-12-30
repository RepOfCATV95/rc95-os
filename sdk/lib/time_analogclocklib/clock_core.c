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

/* Keep tick lengths and hand clearance proportional to the actual dial size,
 * including the smaller additional clocks and high-DPI flyouts. */
static int TickOuterRadius(int Radius)
{
    return AtLeast(Radius - AtLeast(MulDiv(Radius, 5, 100), 1), 1);
}

static int TickInnerRadius(int Radius, BOOL Major)
{
    int Length = AtLeast(MulDiv(Radius, 1, Major ? 9 : 18), 1);
    return AtLeast(TickOuterRadius(Radius) - Length, 0);
}

static int SecondHandRadius(int Radius)
{
    int Gap = AtLeast(MulDiv(Radius, 1, 40), Radius >= 20 ? 2 : 1);
    return AtLeast(TickInnerRadius(Radius, TRUE) - Gap, 1);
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
    /* Both callers repaint once per second. Point at the matching tick,
     * not partway toward the next tick because of the paint timestamp. */
    Points->Second = RadialPoint(Center, SecondHandRadius(Radius),
                                 Time->wSecond / 60.0);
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

/* Hand outlines, in thousandths of the pivot-to-tip length. */
typedef struct _HAND_VERTEX
{
    short Forward; /* towards the tip; negative values form the tail */
    short Side;
} HAND_VERTEX;

static const HAND_VERTEX HourShape[] =
{
    {1000, 0}, {0, 198}, {-261, 0}, {0, -198}
};

static const HAND_VERTEX MinuteShape[] =
{
    {1000, 0}, {18, 140}, {-24, 171}, {-213, 0}, {-24, -171}, {18, -140}
};

static const HAND_VERTEX SecondTailShape[] =
{
    {72, 0}, {0, 72}, {-72, 0}, {0, -72}
};

static BOOL PaintShape(HDC Dc, POINT Center, POINT Tip,
                       const HAND_VERTEX *Shape, int Count)
{
    POINT Vertices[ARRAYSIZE(MinuteShape)];
    int Index;
    int Dx = Tip.x - Center.x;
    int Dy = Tip.y - Center.y;

    for (Index = 0; Index < Count; ++Index)
    {
        Vertices[Index].x = Center.x +
            MulDiv(Shape[Index].Forward * Dx - Shape[Index].Side * Dy, 1, 1000);
        Vertices[Index].y = Center.y +
            MulDiv(Shape[Index].Forward * Dy + Shape[Index].Side * Dx, 1, 1000);
    }
    return Polygon(Dc, Vertices, Count);
}

/* Grey pivot at the middle of the second hand's diamond. */
static void PaintPivot(HDC Dc, POINT Center, int Radius)
{
    int Size = AtLeast(MulDiv(Radius, 3, 100), 1);
    HBRUSH Brush = CreateSolidBrush(PIVOT_COLOR_CLOCK);

    if (Brush && SelectGdiObject(Dc, GetStockObject(NULL_PEN)) &&
        SelectGdiObject(Dc, Brush))
    {
        /* Exclusive right/bottom bounds of an odd-diameter, centered pivot. */
        Ellipse(Dc, Center.x - Size, Center.y - Size,
                Center.x + Size + 1, Center.y + Size + 1);
        SelectObject(Dc, GetStockObject(NULL_BRUSH));
    }
    if (Brush) DeleteObject(Brush);
}

static BOOL PaintSecondHand(HDC Dc, POINT Center, POINT Tip)
{
    /* LineTo excludes its final pixel. Draw toward the pivot so the tip
     * lands on the calculated point; the diamond and pivot cover the center. */
    PaintLine(Dc, Tip, Center);
    return PaintShape(Dc, Center, Tip, SecondTailShape, ARRAYSIZE(SecondTailShape));
}

static BOOL PaintDial(HDC Dc, POINT Center, int Radius, UINT Flags,
                      HPEN Rim, HPEN Thin, HPEN Thick, HBRUSH Face)
{
    int Index, Count, Outer, Inner;
    BOOL Major;
    POINT Start, End;

    if (!SelectGdiObject(Dc, Rim) || !SelectGdiObject(Dc, Face))
        return FALSE;
    Ellipse(Dc, Center.x - Radius, Center.y - Radius,
            Center.x + Radius + 1, Center.y + Radius + 1);

    Count = Flags & CLOCK_RENDER_MINUTE_TICKS ? 60 : 12;
    Outer = TickOuterRadius(Radius);
    for (Index = 0; Index < Count; ++Index)
    {
        Major = !(Index % (Count == 60 ? 5 : 3));
        Inner = TickInnerRadius(Radius, Major);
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
    int Radius, Saved;
    COLORREF Text, SecondColor;
    HPEN Rim = NULL, Thin = NULL, Thick = NULL;
    HPEN HandPen = NULL, Separator = NULL, Second = NULL;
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
                  ? GetSysColor(COLOR_HIGHLIGHT) : SECOND_HAND_COLOR_CLOCK;
    Rim = CreatePen(PS_SOLID, Scaled(Dpi, 2, Radius / 28), Text);
    Thin = CreatePen(PS_SOLID, 1, Text);
    Thick = CreatePen(PS_SOLID, Scaled(Dpi, 2, Radius / 28), Text);
    HandPen = CreatePen(PS_SOLID, 1, Text);
    Separator = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_WINDOW));
    if (Flags & CLOCK_RENDER_SECONDS)
    {
        Second = CreatePen(PS_SOLID, Scaled(Dpi, 1, Radius / 60), SecondColor);
        SecondBrush = CreateSolidBrush(SecondColor);
    }
    if (!Rim || !Thin || !Thick || !HandPen || !Separator ||
        ((Flags & CLOCK_RENDER_SECONDS) && (!Second || !SecondBrush)))
        goto Cleanup;

    if (!PaintDial(Dc, Center, Radius, Flags, Rim, Thin, Thick,
                   GetSysColorBrush(COLOR_WINDOW)))
        goto Cleanup;

    /* The hour hand goes on top: the wider minute hand would hide it. */
    if (!SelectGdiObject(Dc, HandPen) ||
        !SelectGdiObject(Dc, GetSysColorBrush(COLOR_WINDOWTEXT)) ||
        !PaintShape(Dc, Center, Points.Minute, MinuteShape, ARRAYSIZE(MinuteShape)) ||
        !SelectGdiObject(Dc, Separator) ||
        !PaintShape(Dc, Center, Points.Hour, HourShape, ARRAYSIZE(HourShape)))
        goto Cleanup;

    if (Second)
    {
        if (!SelectGdiObject(Dc, Second) || !SelectGdiObject(Dc, SecondBrush))
            goto Cleanup;
        if (!PaintSecondHand(Dc, Center, Points.Second))
            goto Cleanup;
    }
    PaintPivot(Dc, Center, Radius);
    Success = TRUE;

Cleanup:
    RestoreDC(Dc, Saved);
    if (Rim) DeleteObject(Rim);
    if (Thin) DeleteObject(Thin);
    if (Thick) DeleteObject(Thick);
    if (HandPen) DeleteObject(HandPen);
    if (Separator) DeleteObject(Separator);
    if (Second) DeleteObject(Second);
    if (SecondBrush) DeleteObject(SecondBrush);
    return Success;
}

void CreateClockObject(PTDDATAOBJ Clock)
{
    if (!Clock)
        return;

    RemoveClockObject(Clock);
    Clock->hDarkHandColor = CreateSolidBrush(GetSysColor(COLOR_WINDOWTEXT));
    Clock->hLightHandColor = CreateSolidBrush(GetSysColor(COLOR_WINDOWTEXT));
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
    HPEN Rim, Thin;
    LOGBRUSH Brush;
    COLORREF Color = GetSysColor(COLOR_WINDOWTEXT);

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    if (Clock->hDarkBorderColor &&
        GetObject(Clock->hDarkBorderColor, sizeof(Brush), &Brush) == sizeof(Brush))
        Color = Brush.lbColor;
    Rim = CreatePen(PS_SOLID, AtLeast(Radius / 28, 1), Color);
    Thin = CreatePen(PS_SOLID, 1, Color);
    if (!Rim || !Thin)
    {
        if (Rim) DeleteObject(Rim);
        if (Thin) DeleteObject(Thin);
        return;
    }

    Saved = SaveDC(Dc);
    if (Saved)
    {
        if (IntersectClipRect(Dc, Clock->ccRect.left, Clock->ccRect.top,
                             Clock->ccRect.right, Clock->ccRect.bottom) != ERROR)
            PaintDial(Dc, Center, Radius, CLOCK_RENDER_MINUTE_TICKS,
                      Rim, Thin, Rim, Clock->hLightBorderColor ?
                      Clock->hLightBorderColor : GetSysColorBrush(COLOR_WINDOW));
        RestoreDC(Dc, Saved);
    }
    DeleteObject(Thin);
    DeleteObject(Rim);
}

void DrawFatHand(HDC Dc, PTDDATAOBJ Clock, HBRUSH TargetBrush,
                 int X, int Y, BOOL IsHourHand)
{
    POINT Center, Tip;
    int Radius, Saved;

    if (!Dc || !Clock || !GetDialGeometry(&Clock->ccRect, &Center, &Radius))
        return;
    Tip.x = X;
    Tip.y = Y;

    Saved = SaveDC(Dc);
    if (!Saved)
        return;
    /* DC_PEN draws the separating edge around the hour hand. */
    if (SelectGdiObject(Dc, GetStockObject(IsHourHand ? DC_PEN : NULL_PEN)) &&
        SelectGdiObject(Dc, TargetBrush ? TargetBrush : GetSysColorBrush(COLOR_WINDOWTEXT)))
    {
        SetDCPenColor(Dc, GetSysColor(COLOR_WINDOW));
        PaintShape(Dc, Center, Tip,
                   IsHourHand ? HourShape : MinuteShape,
                   IsHourHand ? ARRAYSIZE(HourShape) : ARRAYSIZE(MinuteShape));
    }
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
    if (SelectGdiObject(Dc, Pen ? (HGDIOBJ)Pen : GetStockObject(BLACK_PEN)) &&
        SelectGdiObject(Dc, GetStockObject(DC_BRUSH)))
    {
        SetDCBrushColor(Dc, SECOND_HAND_COLOR_CLOCK);
        PaintSecondHand(Dc, Center, End);
        PaintPivot(Dc, Center, Radius);
    }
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
    DrawFatHand(Dc, Clock, Clock->hLightHandColor, Points.Minute.x, Points.Minute.y, FALSE);
    DrawFatHand(Dc, Clock, Clock->hDarkHandColor, Points.Hour.x, Points.Hour.y, TRUE);
    DrawSecondHand(Dc, Clock, Points.Second.x, Points.Second.y);
    Clock->oldClockTime = Clock->curClockTime;
}
