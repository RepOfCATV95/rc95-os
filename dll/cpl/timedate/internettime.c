/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Internet time settings and asynchronous synchronization
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "timedate.h"

DWORD WINAPI W32TimeSyncNow(LPCWSTR, UINT, UINT);

static const WCHAR ServersPath[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\DateTime\\Servers";
static const WCHAR ParametersPath[] = L"SYSTEM\\CurrentControlSet\\Services\\W32Time\\Parameters";
typedef struct
{
    WCHAR Server[256];
    BOOL Enabled;
} INET_CONFIG;
typedef struct
{
    INET_CONFIG Config, Saved;
} INET_STATE;
typedef struct
{
    INET_STATE *Page;
    HANDLE Worker;
} INET_DIALOG;

static VOID ReadConfig(INET_CONFIG *config)
{
    HKEY key;
    WCHAR name[256], type[32];
    ZeroMemory(config, sizeof(*config));
    StringCchCopyW(config->Server, ARRAYSIZE(config->Server), L"time.windows.com");
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ServersPath, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        WCHAR value[256];
        if (TdReadString(key, NULL, name, ARRAYSIZE(name)) && name[0] &&
            TdReadString(key, name, value, ARRAYSIZE(value)) && value[0])
            StringCchCopyW(config->Server, ARRAYSIZE(config->Server), value);
        RegCloseKey(key);
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ParametersPath, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        if (TdReadString(key, L"Type", type, ARRAYSIZE(type)))
            config->Enabled = !_wcsicmp(type, L"NTP") || !_wcsicmp(type, L"AllSync") ||
                              !_wcsicmp(type, L"NT5DS");
        RegCloseKey(key);
    }
}

static BOOL SameConfig(const INET_CONFIG *a, const INET_CONFIG *b)
{
    return a->Enabled == b->Enabled && !_wcsicmp(a->Server, b->Server);
}

static LONG WriteString(HKEY key, LPCWSTR name, LPCWSTR value)
{
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value,
                          (DWORD)((wcslen(value)+1)*sizeof(WCHAR)));
}

static LONG SaveConfig(const INET_CONFIG *config, const INET_CONFIG *saved)
{
    HKEY servers, parameters;
    LONG rc;
    WCHAR oldDefault[256], oldCustom[256];
    BOOL hadDefault, hadCustom, changeServer;
    WCHAR currentServer[256];
    rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, ServersPath, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &servers);
    if (rc != ERROR_SUCCESS) return rc;
    rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, ParametersPath, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &parameters);
    if (rc != ERROR_SUCCESS)
    {
        RegCloseKey(servers);
        return rc;
    }
    hadDefault = TdReadString(servers, NULL, oldDefault, ARRAYSIZE(oldDefault));
    hadCustom = TdReadString(servers, L"0", oldCustom, ARRAYSIZE(oldCustom));
    changeServer = !hadDefault || !oldDefault[0] ||
                   !TdReadString(servers, oldDefault, currentServer, ARRAYSIZE(currentServer)) ||
                   _wcsicmp(currentServer, config->Server) != 0;
    if (changeServer)
    {
        rc = WriteString(servers, L"0", config->Server);
        if (rc == ERROR_SUCCESS) rc = WriteString(servers, NULL, L"0");
    }
    if (rc == ERROR_SUCCESS && config->Enabled != saved->Enabled)
        rc = WriteString(parameters, L"Type", config->Enabled ? L"NTP" : L"NoSync");
    if (rc != ERROR_SUCCESS && changeServer)
    {
        if (hadCustom) WriteString(servers, L"0", oldCustom);
        else RegDeleteValueW(servers, L"0");
        if (hadDefault) WriteString(servers, NULL, oldDefault);
        else RegDeleteValueW(servers, NULL);
    }
    RegCloseKey(parameters);
    RegCloseKey(servers);
    return rc;
}

/* Accept DNS hostnames (including an optional root dot) or numeric IPv4. */
static BOOL ValidServerName(LPCWSTR server)
{
    UINT i, label = 0;
    WCHAR previous = 0;
    for (i = 0; server[i]; ++i)
    {
        WCHAR c = server[i];
        if (i >= 254)
            return FALSE;
        if (c == L'.')
        {
            if (!label || previous == L'-')
                return FALSE;
            label = 0;
        }
        else
        {
            if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
                  (c >= L'0' && c <= L'9') || (c == L'-' && label)) ||
                ++label > 63)
                return FALSE;
        }
        previous = c;
    }
    return i && previous != L'-' && (i <= 253 || previous == L'.');
}

static BOOL ReadDialog(HWND hwnd, INET_CONFIG *config)
{
    GetDlgItemTextW(hwnd, IDC_SERVER, config->Server, ARRAYSIZE(config->Server));
    config->Enabled = IsDlgButtonChecked(hwnd, IDC_AUTO_SYNC) == BST_CHECKED;
    if (ValidServerName(config->Server))
        return TRUE;
    TdMessage(hwnd, IDS_INVALID_SERVER, MB_OK | MB_ICONERROR);
    SetFocus(GetDlgItem(hwnd, IDC_SERVER));
    return FALSE;
}

static VOID Refresh(HWND hwnd, const INET_STATE *state)
{
    WCHAR format[256] = L"", text[512] = L"";
    if (state->Config.Enabled)
    {
        LoadStringW(hApplet, IDS_INET_ENABLED, format, ARRAYSIZE(format));
        StringCchPrintfW(text, ARRAYSIZE(text), format, state->Config.Server);
        SetDlgItemTextW(hwnd, IDC_INET_SUMMARY, text);
    }
    else TdSetString(hwnd, IDC_INET_SUMMARY, IDS_INET_DISABLED);
    TdSetString(hwnd, IDC_INET_SCHEDULE, state->Config.Enabled ?
                IDS_INET_SCHEDULED : IDS_INET_NOT_SCHEDULED);
}

static VOID EnableControls(HWND hwnd, BOOL busy)
{
    BOOL enabled = IsDlgButtonChecked(hwnd, IDC_AUTO_SYNC) == BST_CHECKED;
    EnableWindow(GetDlgItem(hwnd, IDC_AUTO_SYNC), !busy);
    EnableWindow(GetDlgItem(hwnd, IDC_SERVER), !busy);
    EnableWindow(GetDlgItem(hwnd, IDC_UPDATE_NOW), !busy && enabled);
    EnableWindow(GetDlgItem(hwnd, IDOK), !busy);
    EnableWindow(GetDlgItem(hwnd, IDCANCEL), !busy);
}

static DWORD WINAPI SyncWorker(LPVOID unused)
{
    UNREFERENCED_PARAMETER(unused);
    return W32TimeSyncNow(NULL, 1, 0);
}

static INT_PTR CALLBACK InternetEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    INET_DIALOG *dialog = (INET_DIALOG *)GetWindowLongPtrW(hwnd, DWLP_USER);
    INET_CONFIG config;
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            HKEY key;
            DWORD index;
            dialog = (INET_DIALOG *)lp;
            SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)dialog);
            CheckDlgButton(hwnd, IDC_AUTO_SYNC, dialog->Page->Config.Enabled ? BST_CHECKED : BST_UNCHECKED);
            SendDlgItemMessageW(hwnd, IDC_SERVER, CB_LIMITTEXT, ARRAYSIZE(config.Server)-1, 0);
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ServersPath, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
            {
                for (index = 0; ; ++index)
                {
                    WCHAR name[256], value[256];
                    DWORD chars = ARRAYSIZE(name);
                    LONG rc = RegEnumValueW(key, index, name, &chars, NULL, NULL, NULL, NULL);
                    if (rc == ERROR_MORE_DATA) continue;
                    if (rc != ERROR_SUCCESS) break;
                    if (name[0] && TdReadString(key, name, value, ARRAYSIZE(value)) && value[0])
                        SendDlgItemMessageW(hwnd, IDC_SERVER, CB_ADDSTRING, 0, (LPARAM)value);
                }
                RegCloseKey(key);
            }
            SetDlgItemTextW(hwnd, IDC_SERVER, dialog->Page->Config.Server);
            TdSetString(hwnd, IDC_SYNC_STATUS, IDS_SYNC_READY);
            EnableControls(hwnd, FALSE);
            return TRUE;
        }
        case WM_CLOSE:
            if (dialog && dialog->Worker) return TRUE;
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        case WM_COMMAND:
            if (!dialog || dialog->Worker) return TRUE;
            if (LOWORD(wp) == IDC_AUTO_SYNC)
            {
                EnableControls(hwnd, FALSE);
                return TRUE;
            }
            if (LOWORD(wp) == IDCANCEL)
            {
                EndDialog(hwnd, IDCANCEL);
                return TRUE;
            }
            if (LOWORD(wp) == IDOK && ReadDialog(hwnd, &config))
            {
                dialog->Page->Config = config;
                EndDialog(hwnd, IDOK);
                return TRUE;
            }
            if (LOWORD(wp) == IDC_UPDATE_NOW && ReadDialog(hwnd, &config) && config.Enabled)
            {
                LONG error;
                WCHAR title[80] = L"", prompt[512] = L"";
                LoadStringW(hApplet, IDS_CPLNAME, title, ARRAYSIZE(title));
                LoadStringW(hApplet, IDS_SYNC_CONFIRM, prompt, ARRAYSIZE(prompt));
                if (MessageBoxW(hwnd, prompt, title, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
                    return TRUE;
                error = SaveConfig(&config, &dialog->Page->Saved);
                if (error != ERROR_SUCCESS) { TdError(hwnd, error); return TRUE; }
                dialog->Page->Config = dialog->Page->Saved = config;
                if (!SetTimer(hwnd, TD_TIMER, 200, NULL))
                {
                    TdError(hwnd, GetLastError());
                    return TRUE;
                }
                dialog->Worker = CreateThread(NULL, 0, SyncWorker, NULL, 0, NULL);
                if (!dialog->Worker)
                {
                    DWORD error = GetLastError();
                    KillTimer(hwnd, TD_TIMER);
                    TdError(hwnd, error);
                    return TRUE;
                }
                EnableControls(hwnd, TRUE);
                TdSetString(hwnd, IDC_SYNC_STATUS, IDS_SYNC_BUSY);
                return TRUE;
            }
            break;
        case WM_TIMER:
            if (dialog && wp == TD_TIMER && dialog->Worker &&
                WaitForSingleObject(dialog->Worker, 0) == WAIT_OBJECT_0)
            {
                DWORD result = ERROR_GEN_FAILURE;
                GetExitCodeThread(dialog->Worker, &result);
                CloseHandle(dialog->Worker);
                dialog->Worker = NULL;
                KillTimer(hwnd, TD_TIMER);
                TdSetString(hwnd, IDC_SYNC_STATUS, result == ERROR_SUCCESS ?
                            IDS_SYNC_SUCCESS : IDS_SYNC_FAILED);
                EnableControls(hwnd, FALSE);
                if (result != ERROR_SUCCESS) TdError(hwnd, result);
                else SendNotifyMessageW(HWND_BROADCAST, WM_TIMECHANGE, 0, 0);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            if (dialog && dialog->Worker)
            {
                /* Normally unreachable because the modal dialog cannot close while busy. */
                WaitForSingleObject(dialog->Worker, INFINITE);
                CloseHandle(dialog->Worker);
                dialog->Worker = NULL;
            }
            KillTimer(hwnd, TD_TIMER);
            break;
    }
    return FALSE;
}

INT_PTR CALLBACK InternetTimePageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    INET_STATE *state = (INET_STATE *)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (msg == WM_INITDIALOG)
    {
        state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*state));
        if (!state)
        {
            TdError(hwnd, ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)state);
        ReadConfig(&state->Config);
        state->Saved = state->Config;
        Refresh(hwnd, state);
        return TRUE;
    }
    if (!state)
    {
        if (msg == WM_NOTIFY && ((NMHDR *)lp)->code == PSN_APPLY)
        {
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
            return TRUE;
        }
        return FALSE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDC_CHANGE_INET)
    {
        INET_DIALOG dialog = {state, NULL};
        DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_INET_EDIT), hwnd,
                        InternetEditProc, (LPARAM)&dialog);
        Refresh(hwnd, state);
        if (!SameConfig(&state->Config, &state->Saved))
            PropSheet_Changed(GetParent(hwnd), hwnd);
        else PropSheet_UnChanged(GetParent(hwnd), hwnd);
        return TRUE;
    }
    if (msg == WM_NOTIFY && ((NMHDR *)lp)->code == PSN_APPLY)
    {
        LONG error = SameConfig(&state->Config, &state->Saved) ? ERROR_SUCCESS :
                     SaveConfig(&state->Config, &state->Saved);
        if (error == ERROR_SUCCESS) state->Saved = state->Config;
        else TdError(hwnd, error);
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, error == ERROR_SUCCESS ?
                          PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
        return TRUE;
    }
    if (msg == WM_DESTROY)
    {
        SetWindowLongPtrW(hwnd, DWLP_USER, 0);
        HeapFree(GetProcessHeap(), 0, state);
    }
    return FALSE;
}
