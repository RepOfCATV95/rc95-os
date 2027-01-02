/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    CPL entry point and property sheet
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

HINSTANCE hApplet;

VOID TdSetString(HWND hwnd, INT control, UINT id)
{
    WCHAR text[512] = L"";
    LoadStringW(hApplet, id, text, ARRAYSIZE(text));
    SetDlgItemTextW(hwnd, control, text);
}

VOID TdMessage(HWND hwnd, UINT id, UINT flags)
{
    WCHAR text[512] = L"", title[80] = L"";
    LoadStringW(hApplet, id, text, ARRAYSIZE(text));
    LoadStringW(hApplet, IDS_CPLNAME, title, ARRAYSIZE(title));
    MessageBoxW(hwnd, text, title, flags);
}

VOID TdError(HWND hwnd, DWORD error)
{
    WCHAR text[512] = L"", title[80] = L"";
    LoadStringW(hApplet, IDS_CPLNAME, title, ARRAYSIZE(title));
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, error, 0, text, ARRAYSIZE(text), NULL))
    {
        WCHAR format[128] = L"";
        LoadStringW(hApplet, IDS_ERROR, format, ARRAYSIZE(format));
        StringCchPrintfW(text, ARRAYSIZE(text), format, error);
    }
    MessageBoxW(hwnd, text, title, MB_OK | MB_ICONERROR);
}

BOOL TdReadString(HKEY key, LPCWSTR name, LPWSTR buffer, DWORD chars)
{
    DWORD type = 0, size;
    LONG rc;
    if (!buffer || !chars || chars > MAXDWORD / sizeof(WCHAR)) return FALSE;
    buffer[0] = 0;
    size = chars * sizeof(WCHAR);
    rc = RegQueryValueExW(key, name, NULL, &type, (BYTE *)buffer, &size);
    if (rc != ERROR_SUCCESS || type != REG_SZ || size < sizeof(WCHAR) ||
        size % sizeof(WCHAR) || size > chars * sizeof(WCHAR))
    {
        buffer[0] = 0;
        return FALSE;
    }
    /* Registry strings need not include a terminator. Accept a missing one
     * only when there is room to append it. */
    if (buffer[size / sizeof(WCHAR) - 1] != 0)
    {
        if (size / sizeof(WCHAR) == chars)
        {
            buffer[0] = 0;
            return FALSE;
        }
        buffer[size / sizeof(WCHAR)] = 0;
    }
    return TRUE;
}

BOOL TdEnablePrivilege(LPCWSTR name, PHANDLE token, PTOKEN_PRIVILEGES previous)
{
    TOKEN_PRIVILEGES request;
    DWORD size, error;
    *token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, token))
        return FALSE;
    request.PrivilegeCount = 1;
    request.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &request.Privileges[0].Luid))
    {
        SetLastError(ERROR_SUCCESS);
        if (AdjustTokenPrivileges(*token, FALSE, &request, sizeof(*previous), previous, &size) &&
            GetLastError() == ERROR_SUCCESS)
            return TRUE;
    }
    error = GetLastError();
    CloseHandle(*token);
    *token = NULL;
    SetLastError(error);
    return FALSE;
}

VOID TdRestorePrivilege(HANDLE token, PTOKEN_PRIVILEGES previous)
{
    DWORD error = GetLastError();
    AdjustTokenPrivileges(token, FALSE, previous, 0, NULL, NULL);
    CloseHandle(token);
    SetLastError(error);
}

static VOID OpenApplet(HWND owner, UINT start)
{
    static const UINT templates[] = {IDD_DATE_PAGE, IDD_CLOCKS_PAGE, IDD_INET_PAGE};
    static const DLGPROC procedures[] = {DateTimePageProc, MultiClocksPageProc, InternetTimePageProc};
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_DATE_CLASSES | ICC_WIN95_CLASSES};
    PROPSHEETPAGEW pages[ARRAYSIZE(templates)];
    PROPSHEETHEADERW sheet;
    UINT i;
    InitCommonControlsEx(&icc);
    ZeroMemory(pages, sizeof(pages));
    for (i = 0; i < ARRAYSIZE(pages); ++i)
    {
        pages[i].dwSize = sizeof(pages[i]);
        pages[i].hInstance = hApplet;
        pages[i].pszTemplate = MAKEINTRESOURCEW(templates[i]);
        pages[i].pfnDlgProc = procedures[i];
    }
    ZeroMemory(&sheet, sizeof(sheet));
    sheet.dwSize = sizeof(sheet);
    sheet.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID;
    sheet.hwndParent = owner;
    sheet.hInstance = hApplet;
    sheet.pszIcon = MAKEINTRESOURCEW(IDC_CPLICON);
    sheet.pszCaption = MAKEINTRESOURCEW(IDS_CPLNAME);
    sheet.nPages = ARRAYSIZE(pages);
    sheet.nStartPage = start < sheet.nPages ? start : 0;
    sheet.ppsp = pages;
    if (PropertySheetW(&sheet) == -1)
        TdError(owner, GetLastError());
}

LONG CALLBACK CPlApplet(HWND hwnd, UINT message, LPARAM first, LPARAM second)
{
    switch (message)
    {
        case CPL_INIT: return TRUE;
        case CPL_GETCOUNT: return 1;
        case CPL_INQUIRE:
            if (first == 0 && second)
            {
                LPCPLINFO info = (LPCPLINFO)second;
                info->idIcon = IDC_CPLICON;
                info->idName = IDS_CPLNAME;
                info->idInfo = IDS_CPLDESCRIPTION;
                info->lData = 0;
            }
            return 0;
        case CPL_DBLCLK:
            if (first == 0) OpenApplet(hwnd, 0);
            return 0;
        case CPL_STARTWPARMSA:
            if (first != 0) return FALSE;
            OpenApplet(hwnd, second && lstrcmpA((LPCSTR)second, "2") == 0 ? 2 : 0);
            return TRUE;
        case CPL_STARTWPARMSW:
            if (first != 0) return FALSE;
            /* The original page indices were Date/Time, Time Zone, Internet Time. */
            OpenApplet(hwnd, second && wcscmp((LPCWSTR)second, L"2") == 0 ? 2 : 0);
            return TRUE;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    UNREFERENCED_PARAMETER(reserved);
    if (reason == DLL_PROCESS_ATTACH)
    {
        hApplet = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
