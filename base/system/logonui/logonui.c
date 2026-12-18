/*
 * PROJECT:     RC95-OS Logon User Interface Host
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     LogonUI application entry and window procedure
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */

#include "logonui.h"
#include <shellapi.h>

LUI_CONTEXT g_LuiContext = {0};

static const WCHAR g_LuiWindowClass[] = L"RC95LogonUIWindow";

static VOID
LuiSetStatusText(LPCWSTR lpText)
{
    if (lpText == NULL || lpText[0] == L'\0')
    {
        StringCchCopyW(g_LuiContext.StatusText,
                       _countof(g_LuiContext.StatusText),
                       L"Please wait...");
        return;
    }

    StringCchCopyW(g_LuiContext.StatusText,
                   _countof(g_LuiContext.StatusText),
                   lpText);
}

static BOOL
LuiParseCommandLine(VOID)
{
    INT argc = 0;
    LPWSTR *argv;
    INT i;
    BOOL hasStatus = FALSE;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == NULL)
        return FALSE;

    for (i = 1; i < argc; ++i)
    {
        if ((lstrcmpiW(argv[i], L"/status") == 0 ||
             lstrcmpiW(argv[i], L"-status") == 0) &&
            (i + 1) < argc)
        {
            LuiSetStatusText(argv[i + 1]);
            hasStatus = TRUE;
            ++i;
            continue;
        }

        if (lstrcmpiW(argv[i], L"/logoff") == 0 ||
            lstrcmpiW(argv[i], L"-logoff") == 0)
        {
            LuiSetStatusText(L"Logging off...");
            hasStatus = TRUE;
            continue;
        }

        if (lstrcmpiW(argv[i], L"/shutdown") == 0 ||
            lstrcmpiW(argv[i], L"-shutdown") == 0)
        {
            LuiSetStatusText(L"Shutting down...");
            hasStatus = TRUE;
            continue;
        }
    }

    LocalFree((HLOCAL)argv);

    if (!hasStatus)
        LuiSetStatusText(L"Please wait...");

    return TRUE;
}

static LRESULT CALLBACK
LuiWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            if (hdc != NULL)
            {
                LuiDrawScreen(hdc);
                EndPaint(hWnd, &ps);
            }
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_SETCURSOR:
            SetCursor(LoadCursorW(NULL, IDC_WAIT));
            return TRUE;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                DestroyWindow(hWnd);
                return 0;
            }
            break;

        case WM_DESTROY:
            LuiDestroyBackdrop();
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static BOOL
LuiCreateMainWindow(VOID)
{
    WNDCLASSW wc;
    HWND hWnd;
    DWORD Style;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = LuiWndProc;
    wc.hInstance = g_LuiContext.hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_WAIT);
    wc.lpszClassName = g_LuiWindowClass;

    if (!RegisterClassW(&wc))
    {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return FALSE;
    }

    Style = WS_POPUP | WS_VISIBLE;
    hWnd = CreateWindowExW(WS_EX_TOOLWINDOW,
                           g_LuiWindowClass,
                           L"RC95-OS LogonUI",
                           Style,
                           0,
                           0,
                           g_LuiContext.Width,
                           g_LuiContext.Height,
                           NULL,
                           NULL,
                           g_LuiContext.hInstance,
                           NULL);
    if (hWnd == NULL)
        return FALSE;

    g_LuiContext.hWindow = hWnd;
    SetForegroundWindow(hWnd);
    return TRUE;
}

static VOID
LuiPumpMessages(VOID)
{
    MSG msg;

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

int WINAPI
wWinMain(HINSTANCE hInstance,
         HINSTANCE hPrevInstance,
         LPWSTR lpCmdLine,
         int nShowCmd)
{
    HDC hdcScreen;

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nShowCmd);

    ZeroMemory(&g_LuiContext, sizeof(g_LuiContext));
    g_LuiContext.hInstance = hInstance;
    g_LuiContext.Width = GetSystemMetrics(SM_CXSCREEN);
    g_LuiContext.Height = GetSystemMetrics(SM_CYSCREEN);

    if (g_LuiContext.Width <= 0 || g_LuiContext.Height <= 0)
        return 1;

    LuiParseCommandLine();

    hdcScreen = GetDC(NULL);
    if (hdcScreen == NULL)
        return 1;

    if (!LuiInitializeBackdrop(hdcScreen))
    {
        ReleaseDC(NULL, hdcScreen);
        return 1;
    }

    ReleaseDC(NULL, hdcScreen);

    if (!LuiCreateMainWindow())
    {
        LuiDestroyBackdrop();
        return 1;
    }

    LuiPumpMessages();
    return 0;
}


