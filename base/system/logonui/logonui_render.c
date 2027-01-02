/*
 * PROJECT:     RC95-OS Logon User Interface Host
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     LogonUI classic backdrop and status rendering
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */

#include "logonui.h"

#define LUI_TOP_BAND_PX      78
#define LUI_BOTTOM_BAND_PX   94

static VOID
LuiFillSolidRect(HDC hdc, LONG Left, LONG Top, LONG Width, LONG Height, COLORREF Color)
{
    RECT Rect;
    HBRUSH Brush;

    if (Width <= 0 || Height <= 0)
        return;

    Rect.left = Left;
    Rect.top = Top;
    Rect.right = Left + Width;
    Rect.bottom = Top + Height;

    Brush = CreateSolidBrush(Color);
    if (Brush == NULL)
        return;

    FillRect(hdc, &Rect, Brush);
    DeleteObject(Brush);
}

static BOOL
LuiGetBitmapInfo(HBITMAP Bitmap, BITMAP *Info)
{
    ZeroMemory(Info, sizeof(*Info));
    return (GetObjectW(Bitmap, sizeof(*Info), Info) == sizeof(*Info));
}

static HBITMAP
LuiLoadBitmapResource(UINT ResourceId)
{
    return (HBITMAP)LoadImageW(g_LuiContext.hInstance,
                               MAKEINTRESOURCEW(ResourceId),
                               IMAGE_BITMAP,
                               0,
                               0,
                               LR_DEFAULTCOLOR);
}

static BOOL
LuiGetBitmapResourceInfo(UINT ResourceId, BITMAP *Info)
{
    HBITMAP BitmapHandle;
    BOOL Result;

    BitmapHandle = LuiLoadBitmapResource(ResourceId);
    if (BitmapHandle == NULL)
    {
        ZeroMemory(Info, sizeof(*Info));
        return FALSE;
    }

    Result = LuiGetBitmapInfo(BitmapHandle, Info);
    DeleteObject(BitmapHandle);
    return Result;
}

static BOOL
LuiDrawBitmapResource(HDC Target,
                      UINT ResourceId,
                      LONG X,
                      LONG Y,
                      LONG Width,
                      LONG Height,
                      BOOL Stretch)
{
    HBITMAP BitmapHandle;
    BITMAP BitmapInfo;
    HDC ImageDc;
    HGDIOBJ Old;
    BOOL Result = FALSE;

    BitmapHandle = LuiLoadBitmapResource(ResourceId);
    if (BitmapHandle == NULL)
        return FALSE;

    if (!LuiGetBitmapInfo(BitmapHandle, &BitmapInfo))
    {
        DeleteObject(BitmapHandle);
        return FALSE;
    }

    ImageDc = CreateCompatibleDC(Target);
    if (ImageDc != NULL)
    {
        Old = SelectObject(ImageDc, BitmapHandle);
        if (Old != NULL)
        {
            if (Stretch)
            {
                Result = StretchBlt(Target, X, Y, Width, Height,
                                    ImageDc, 0, 0,
                                    BitmapInfo.bmWidth, BitmapInfo.bmHeight,
                                    SRCCOPY) != FALSE;
            }
            else
            {
                Result = BitBlt(Target, X, Y,
                                BitmapInfo.bmWidth, BitmapInfo.bmHeight,
                                ImageDc, 0, 0, SRCCOPY) != FALSE;
            }
            SelectObject(ImageDc, Old);
        }
        DeleteDC(ImageDc);
    }

    DeleteObject(BitmapHandle);
    return Result;
}

static VOID
LuiPaintBackdrop(HDC Target)
{
    LONG MiddleTop;
    LONG MiddleHeight;
    LONG BottomTop;
    BITMAP DividerInfo;
    TRIVERTEX Vertices[2];
    GRADIENT_RECT GradientRect;

    MiddleTop = LUI_TOP_BAND_PX;
    BottomTop = g_LuiContext.Height - LUI_BOTTOM_BAND_PX;
    if (BottomTop < MiddleTop)
        BottomTop = MiddleTop;
    MiddleHeight = BottomTop - MiddleTop;

    /* Middle band */
    LuiFillSolidRect(Target, 0, MiddleTop, g_LuiContext.Width, MiddleHeight, RGB(91, 126, 220));
    LuiDrawBitmapResource(Target, IDB_LUI_PANEL_SHINE, 0, MiddleTop, 0, 0, FALSE);

    /* Top band */
    LuiFillSolidRect(Target, 0, 0, g_LuiContext.Width, LUI_TOP_BAND_PX, RGB(0, 48, 156));
    if (LuiGetBitmapResourceInfo(IDB_LUI_TOP_DIVIDER, &DividerInfo) && DividerInfo.bmHeight > 0)
    {
        LuiDrawBitmapResource(Target,
                              IDB_LUI_TOP_DIVIDER,
                              0,
                              LUI_TOP_BAND_PX - DividerInfo.bmHeight,
                              g_LuiContext.Width,
                              DividerInfo.bmHeight,
                              TRUE);
    }

    /* Bottom divider */
    if (LuiGetBitmapResourceInfo(IDB_LUI_BOTTOM_DIVIDER, &DividerInfo) && DividerInfo.bmHeight > 0)
    {
        LuiDrawBitmapResource(Target,
                              IDB_LUI_BOTTOM_DIVIDER,
                              0,
                              BottomTop,
                              g_LuiContext.Width,
                              DividerInfo.bmHeight,
                              TRUE);
    }

    /* Bottom gradient band */
    Vertices[0].x = 0;
    Vertices[0].y = BottomTop + 2;
    Vertices[0].Red   = (COLOR16)(0x39 << 8);
    Vertices[0].Green = (COLOR16)(0x34 << 8);
    Vertices[0].Blue  = (COLOR16)(0xAE << 8);
    Vertices[0].Alpha = 0;

    Vertices[1].x = g_LuiContext.Width;
    Vertices[1].y = g_LuiContext.Height;
    Vertices[1].Red   = (COLOR16)(0x00 << 8);
    Vertices[1].Green = (COLOR16)(0x30 << 8);
    Vertices[1].Blue  = (COLOR16)(0x96 << 8);
    Vertices[1].Alpha = 0;

    GradientRect.UpperLeft = 0;
    GradientRect.LowerRight = 1;
    GradientFill(Target, Vertices, 2, &GradientRect, 1, GRADIENT_FILL_RECT_H);
}

static VOID
LuiPaintBrand(HDC Target)
{
    BITMAP Info;
    LONG X;
    LONG Y;

    if (!LuiGetBitmapResourceInfo(IDB_LUI_BRAND_IMAGE, &Info))
        return;

    X = (g_LuiContext.Width / 2) + 36;
    Y = (g_LuiContext.Height / 2) - (Info.bmHeight / 2);

    LuiDrawBitmapResource(Target,
                          IDB_LUI_BRAND_IMAGE,
                          X,
                          Y,
                          Info.bmWidth,
                          Info.bmHeight,
                          FALSE);
}

static VOID
LuiPaintStatusText(HDC Target)
{
    LOGFONTW LogFont;
    HFONT Font;
    HFONT OldFont;
    RECT TextRect;
    INT OldBkMode;

    if (g_LuiContext.StatusText[0] == L'\0')
        return;

    ZeroMemory(&LogFont, sizeof(LogFont));
    LogFont.lfCharSet = DEFAULT_CHARSET;
    LogFont.lfHeight = 22;
    LogFont.lfWeight = FW_NORMAL;
    StringCchCopyW(LogFont.lfFaceName, _countof(LogFont.lfFaceName), L"Arial");

    Font = CreateFontIndirectW(&LogFont);
    if (Font == NULL)
        return;

    OldFont = (HFONT)SelectObject(Target, Font);
    if (OldFont != NULL)
    {
        OldBkMode = SetBkMode(Target, TRANSPARENT);
        SetTextColor(Target, RGB(255, 255, 255));

        TextRect.left = g_LuiContext.Width / 16;
        TextRect.top = (g_LuiContext.Height / 2) + 34;
        TextRect.right = g_LuiContext.Width - TextRect.left;
        TextRect.bottom = min(g_LuiContext.Height,
                              TextRect.top + 2 * GetDeviceCaps(Target, LOGPIXELSY));

        DrawTextW(Target,
                  g_LuiContext.StatusText,
                  -1,
                  &TextRect,
                  DT_NOPREFIX | DT_WORDBREAK | DT_CENTER);

        SetBkMode(Target, OldBkMode);
        SelectObject(Target, OldFont);
    }

    DeleteObject(Font);
}

BOOL
LuiInitializeBackdrop(HDC hdcScreen)
{
    HDC hdcMem;
    HBITMAP hBitmap;
    HGDIOBJ hOldBitmap;

    hdcMem = CreateCompatibleDC(hdcScreen);
    if (hdcMem == NULL)
        return FALSE;

    hBitmap = CreateCompatibleBitmap(hdcScreen, g_LuiContext.Width, g_LuiContext.Height);
    if (hBitmap == NULL)
    {
        DeleteDC(hdcMem);
        return FALSE;
    }

    hOldBitmap = SelectObject(hdcMem, hBitmap);
    if (hOldBitmap == NULL)
    {
        DeleteObject(hBitmap);
        DeleteDC(hdcMem);
        return FALSE;
    }

    g_LuiContext.hBackdropDC = hdcMem;
    g_LuiContext.hBackdropBitmap = hBitmap;
    g_LuiContext.hBackdropOldBitmap = hOldBitmap;

    LuiPaintBackdrop(hdcMem);
    return TRUE;
}

VOID
LuiDestroyBackdrop(VOID)
{
    if (g_LuiContext.hBackdropDC != NULL)
    {
        if (g_LuiContext.hBackdropOldBitmap != NULL)
        {
            SelectObject(g_LuiContext.hBackdropDC, g_LuiContext.hBackdropOldBitmap);
            g_LuiContext.hBackdropOldBitmap = NULL;
        }

        DeleteDC(g_LuiContext.hBackdropDC);
        g_LuiContext.hBackdropDC = NULL;
    }

    if (g_LuiContext.hBackdropBitmap != NULL)
    {
        DeleteObject(g_LuiContext.hBackdropBitmap);
        g_LuiContext.hBackdropBitmap = NULL;
    }
}

VOID
LuiDrawScreen(HDC hdcTarget)
{
    if (g_LuiContext.hBackdropDC != NULL)
    {
        BitBlt(hdcTarget,
               0,
               0,
               g_LuiContext.Width,
               g_LuiContext.Height,
               g_LuiContext.hBackdropDC,
               0,
               0,
               SRCCOPY);
    }
    else
    {
        LuiFillSolidRect(hdcTarget, 0, 0, g_LuiContext.Width, g_LuiContext.Height, RGB(91, 126, 220));
    }

    LuiPaintBrand(hdcTarget);
    LuiPaintStatusText(hdcTarget);
}
