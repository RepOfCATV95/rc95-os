/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Shared applet interfaces
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <cpl.h>
#include <strsafe.h>
#include <wchar.h>
#include <prsht.h>

#include "resource.h"
#include "clock.h"
#include "monthcal.h"
#include "timezone.h"

#define TD_TIMER 1
extern HINSTANCE hApplet;
VOID TdError(HWND hwnd, DWORD error);
VOID TdMessage(HWND hwnd, UINT id, UINT flags);
VOID TdSetString(HWND hwnd, INT control, UINT id);
BOOL TdReadString(HKEY key, LPCWSTR name, LPWSTR buffer, DWORD chars);
BOOL TdEnablePrivilege(LPCWSTR name, PHANDLE token, PTOKEN_PRIVILEGES previous);
VOID TdRestorePrivilege(HANDLE token, PTOKEN_PRIVILEGES previous);
INT_PTR CALLBACK DateTimePageProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK InternetTimePageProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK MultiClocksPageProc(HWND, UINT, WPARAM, LPARAM);
VOID TdSetClockText(HWND hwnd, INT id, const SYSTEMTIME *time);
