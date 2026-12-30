/*
 * PROJECT:     RC95-OS Logon User Interface Host
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     LogonUI internal definitions
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <strsafe.h>

#include "resource.h"

typedef struct _LUI_CONTEXT
{
    HINSTANCE hInstance;
    HWND      hWindow;
    LONG      Width;
    LONG      Height;
    HDC       hBackdropDC;
    HBITMAP   hBackdropBitmap;
    HGDIOBJ   hBackdropOldBitmap;
    WCHAR     StatusText[128];
} LUI_CONTEXT, *PLUI_CONTEXT;

extern LUI_CONTEXT g_LuiContext;

BOOL LuiInitializeBackdrop(HDC hdcScreen);
VOID LuiDestroyBackdrop(VOID);
VOID LuiDrawScreen(HDC hdcTarget);


