/*
 * PROJECT:    RC95-OS Analog Clock Library
 * LICENSE:    LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:    Shared GDI analog clock interface
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hour and minute hands follow the system text colour (black by default). */
#define SECOND_HAND_COLOR_CLOCK       RGB(255,0,0)
#define PIVOT_COLOR_CLOCK             RGB(128,128,128)

typedef struct
{
    int handSec;
    int handMin;
    int handHour;
} ClockHandTime;

typedef struct _TDDATAOBJ
{
    /* Struct handling of two ClockHandTime variables */
    ClockHandTime curClockTime;
    ClockHandTime oldClockTime;

   /* Size of an analog clock itself */
    int ccWidth;
    int ccHeight;

    /* Base of RECT */
    RECT ccRect;

    /* Location of clock hands */
    int ccLocX;
    int ccLocY;

    /* Hour (dark) and minute (light) hand colors and second hand's color */
    HBRUSH hDarkHandColor;
    HBRUSH hLightHandColor;
    HPEN hSecondPenColor;

    /* Clock Face colors */
    HBRUSH hDarkBorderColor;
    HBRUSH hLightBorderColor;
} TDDATAOBJ, *PTDDATAOBJ;

/* Optional presentation flags for the stateless renderer. */
#define CLOCK_RENDER_MINUTE_TICKS  0x0001
#define CLOCK_RENDER_SECONDS       0x0002
#define CLOCK_RENDER_SYSTEM_SECOND 0x0004

typedef struct _CLOCK_HAND_POINTS
{
    POINT Hour;
    POINT Minute;
    POINT Second;
} CLOCK_HAND_POINTS;

/* Compute endpoints from a caller-supplied local or converted time.
 * The second hand indicates the whole second; hour and minute hands
 * include the fractional second. */
BOOL ClockCoreGetHandPoints(const SYSTEMTIME *Time, POINT Center, int Radius,
                            CLOCK_HAND_POINTS *Points);

/* Bounds are exclusive on the right and bottom. Dpi == 0 selects
 * size-relative styling. The caller owns the background and the DC. */
BOOL ClockCoreDraw(HDC Dc, const RECT *Bounds, const SYSTEMTIME *Time,
                   UINT Flags, UINT Dpi);

/* Initialize the object to zero before first use. Create/Remove own only
 * the GDI handles in the object; the caller owns its storage and time. */
void CreateClockObject(PTDDATAOBJ PTDate);
void RemoveClockObject(PTDDATAOBJ PTDate);
void ResizeClock(PTDDATAOBJ PTDate, int newWidth, int newHeight);
void DrawClockFace(HDC hDC, PTDDATAOBJ PTDate);
/* X and Y are absolute endpoint coordinates in the supplied DC. */
void DrawFatHand(HDC hDC, PTDDATAOBJ PTDate, HBRUSH TargBrush, int X, int Y, BOOL IsHourHand);
void DrawSecondHand(HDC hDC, PTDDATAOBJ PTDate, int X, int Y);
/* bRepainting means the caller has already drawn a fresh face. */
void DrawHands(HDC hDC, PTDDATAOBJ PTDate, BOOL bRepainting);

#ifdef __cplusplus
}
#endif
