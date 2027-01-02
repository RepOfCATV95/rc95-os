/*
 * PROJECT:    RC95-OS Logon User Interface Host
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Secure-desktop credential collection and session status UI
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */

#define COBJMACROS
#include "logonui.h"
#include <shellapi.h>
#include <reactos/logon/credentialprovidercom.h>
#include <credentialprovider.h>
#include <ndk/exfuncs.h>
#include <reactos/session/sessioncontrol.h>

LUI_CONTEXT g_LuiContext = {0};
static const WCHAR g_LuiWindowClass[] = L"RC95LogonUIWindow";
static DWORD Scenario;
static BOOL Retry, PasswordChanged;
static BOOL Submitted;
static IRc95CredentialProvider *Provider;
static ICredentialProvider *PublicProvider;
static ICredentialProviderCredential *Credential;
static HMODULE ProviderModule;
static HWND UserEdit, DomainEdit, PasswordEdit, NewPasswordEdit, ConfirmPasswordEdit;
static HANDLE ResultPipe;
static HWND SessionPicker;
static RC95_SESSION_SNAPSHOT SessionSnapshot;

#define IDC_CP_USER 101
#define IDC_CP_DOMAIN 102
#define IDC_CP_PASSWORD 103
#define IDC_CP_SUBMIT 200
#define IDC_CP_CANCEL 201
#define IDC_CP_LOCK 202
#define IDC_CP_LOGOFF 203
#define IDC_CP_TASK 204
#define IDC_CP_SHUTDOWN 205
#define IDC_CP_RESTART 206
#define IDC_CP_CHANGE 207
#define IDC_CP_SWITCH 208
#define IDC_CP_SESSION_PICKER 209
#define IDC_CP_CONNECT_SESSION 210
#define IDC_CP_NEW 104
#define IDC_CP_CONFIRM 105

static VOID
LuiSetStatusText(LPCWSTR Text)
{
    StringCchCopyW(g_LuiContext.StatusText,
                   ARRAYSIZE(g_LuiContext.StatusText), Text);
    {
        SIZE_T Length = wcslen(g_LuiContext.StatusText);
        while (Length && g_LuiContext.StatusText[Length - 1] == L' ') --Length;
        if (Length && g_LuiContext.StatusText[Length - 1] == 0x2026) --Length;
        else if (Length >= 3 && g_LuiContext.StatusText[Length - 3] == L'.' &&
             g_LuiContext.StatusText[Length - 2] == L'.' && g_LuiContext.StatusText[Length - 1] == L'.')
            Length -= 3;
        while (Length && g_LuiContext.StatusText[Length - 1] == L' ') --Length;
        g_LuiContext.StatusText[Length] = L'\0';
    }
}

static BOOL
LuiIsSecureHost(VOID)
{
    HANDLE Token;
    union { TOKEN_USER User; BYTE Bytes[256]; } Buffer;
    DWORD Size;
    WCHAR Desktop[64];
    BOOL Trusted = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (GetTokenInformation(Token, TokenUser, &Buffer, sizeof(Buffer), &Size))
        Trusted = IsWellKnownSid(Buffer.User.User.Sid, WinLocalSystemSid);
    CloseHandle(Token);
    return Trusted &&
           GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                                     Desktop, sizeof(Desktop), &Size) &&
           !lstrcmpiW(Desktop, L"Winlogon");
}

static BOOL
LuiParseCommandLine(VOID)
{
    INT argc, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL Valid = TRUE;
    if (!argv)
        return FALSE;
    LuiSetStatusText(L"Please wait...");
    for (i = 1; i < argc; ++i)
    {
        if (!lstrcmpiW(argv[i], L"/provider") && i + 1 < argc && !Scenario)
        {
            ++i;
            if (!lstrcmpW(argv[i], L"1")) Scenario = Rc95CpLogon;
            else if (!lstrcmpW(argv[i], L"2")) Scenario = Rc95CpUnlock;
            else if (!lstrcmpW(argv[i], L"3")) Scenario = Rc95CpSecurity;
            else if (!lstrcmpW(argv[i], L"4")) Scenario = Rc95CpChangePassword;
            else if (!lstrcmpW(argv[i], L"5")) Scenario = Rc95CpExpiredPassword;
            else Valid = FALSE;
        }
        else if (!lstrcmpiW(argv[i], L"/retry"))
            Retry = TRUE;
        else if (!lstrcmpiW(argv[i], L"/changed"))
            PasswordChanged = TRUE;
        else if (!lstrcmpiW(argv[i], L"/status") && i + 1 < argc)
            LuiSetStatusText(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"/logoff"))
            LuiSetStatusText(L"Logging off...");
        else if (!lstrcmpiW(argv[i], L"/shutdown"))
            LuiSetStatusText(L"Shutting down...");
        else if (!lstrcmpiW(argv[i], L"/welcome"))
            LuiSetStatusText(L"Welcome");
        else
            Valid = FALSE;
    }
    LocalFree(argv);
    if (Scenario)
    {
        if (!LuiIsSecureHost())
            return FALSE;
        ResultPipe = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!ResultPipe || ResultPipe == INVALID_HANDLE_VALUE ||
            GetFileType(ResultPipe) != FILE_TYPE_PIPE ||
            !SetHandleInformation(ResultPipe, HANDLE_FLAG_INHERIT, 0))
            Valid = FALSE;
        LuiSetStatusText(Scenario == Rc95CpSecurity ?
                         (PasswordChanged ? L"Password changed successfully." :
                          Retry ? L"Fast User Switching is unavailable." : L"Security options") :
                         Rc95CpPasswordChange(Scenario) ?
                         (Retry ? L"Password change failed. Check your password and policy." :
                          Scenario == Rc95CpExpiredPassword ? L"Your password must be changed." : L"Change your password") :
                         Retry ? L"Sign-in failed. Please try again." :
                         Scenario == Rc95CpUnlock ? L"Unlock your session" : L"Sign in");
    }
    return Valid;
}

static HWND
LuiControl(HWND Parent, LPCWSTR Class, LPCWSTR Text, DWORD Style,
           INT X, INT Y, INT Width, INT Height, INT Id)
{
    HWND Control = CreateWindowExW(!lstrcmpW(Class, L"EDIT") ? WS_EX_CLIENTEDGE : 0,
                                   Class, Text, WS_CHILD | WS_VISIBLE | Style,
                                   X, Y, Width, Height, Parent, (HMENU)(INT_PTR)Id,
                                   g_LuiContext.hInstance, NULL);
    if (Control)
        SendMessageW(Control, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return Control;
}

static BOOL
LuiButton(HWND Parent, LPCWSTR Text, INT X, INT Y, INT Width, INT Id)
{
    return LuiControl(Parent, L"BUTTON", Text, WS_TABSTOP | BS_PUSHBUTTON,
                      X, Y, Width, 30, Id) != NULL;
}

/* The secure host deliberately bypasses HKCR/HKCU COM overrides. Discovery
 * is restricted to the machine-registered, in-box password provider. */
static VOID
LuiReleaseProvider(VOID)
{
    if (Credential)
    {
        ICredentialProviderCredential_SetDeselected(Credential);
        ICredentialProviderCredential_UnAdvise(Credential);
        ICredentialProviderCredential_Release(Credential);
    }
    Credential = NULL;
    if (PublicProvider)
        ICredentialProvider_Release(PublicProvider);
    PublicProvider = NULL;
    if (Provider)
        Provider->lpVtbl->Release(Provider);
    Provider = NULL;
    if (ProviderModule)
        FreeLibrary(ProviderModule);
    ProviderModule = NULL;
}

static BOOL
LuiDiscoverProvider(VOID)
{
    typedef HRESULT (WINAPI *GETCLASS)(REFCLSID, REFIID, void **);
    GETCLASS GetClass;
    IClassFactory *Factory = NULL;
    HKEY Key;
    DWORD Enabled = 1, Type, Size = sizeof(Enabled);
    LONG Status;
    WCHAR Path[MAX_PATH];
    UINT Length;
    HRESULT Result;
    ICredentialProviderFilter *Filter = NULL;
    GUID Class = CLSID_Rc95PasswordProvider;
    BOOL Allow = TRUE, AutoLogon = FALSE;
    DWORD Count, DefaultIndex;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO Usage =
        Scenario == Rc95CpLogon ? CPUS_LOGON :
        Scenario == Rc95CpUnlock ? CPUS_UNLOCK_WORKSTATION : CPUS_CHANGE_PASSWORD;

    /* Respect an explicit disable in the standard machine catalogue as
     * well as the RC95 policy key. Missing keys preserve upgrade logon. */
    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\" RC95_CP_CLSID_TEXT,
                          0, KEY_QUERY_VALUE, &Key);
    if (Status == ERROR_SUCCESS)
    {
        DWORD Disabled = 0;
        Size = sizeof(Disabled);
        Status = RegQueryValueExW(Key, L"Disabled", NULL, &Type, (BYTE *)&Disabled, &Size);
        RegCloseKey(Key);
        if (Status != ERROR_FILE_NOT_FOUND &&
            (Status != ERROR_SUCCESS || Type != REG_DWORD || Size != sizeof(Disabled) || Disabled))
            return FALSE;
    }
    else if (Status != ERROR_FILE_NOT_FOUND && Status != ERROR_PATH_NOT_FOUND)
        return FALSE;
    Size = sizeof(Enabled);
    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, RC95_CP_REG_KEY, 0, KEY_QUERY_VALUE, &Key);
    if (Status == ERROR_SUCCESS)
    {
        Status = RegQueryValueExW(Key, L"Enabled", NULL, &Type, (BYTE *)&Enabled, &Size);
        RegCloseKey(Key);
        if (Status != ERROR_SUCCESS || Type != REG_DWORD || Size != sizeof(Enabled) || Enabled != 1)
            return FALSE;
    }
    else if (Status != ERROR_FILE_NOT_FOUND && Status != ERROR_PATH_NOT_FOUND)
        return FALSE;
    /* Existing installations without the new registry key retain access to
     * the same trusted built-in provider. Explicit disable is respected. */
    Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path) ||
        FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\rc95credprov.dll")))
        return FALSE;

    ProviderModule = LoadLibraryExW(Path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!ProviderModule)
        return FALSE;
    GetClass = (GETCLASS)GetProcAddress(ProviderModule, "DllGetClassObject");
    if (!GetClass)
        goto Failed;
    Result = GetClass(&CLSID_Rc95PasswordProvider, &IID_IClassFactory, (void **)&Factory);
    if (FAILED(Result) || !Factory)
        goto Failed;
    Result = IClassFactory_CreateInstance(Factory, NULL, &IID_ICredentialProvider, (void **)&PublicProvider);
    IClassFactory_Release(Factory);
    if (FAILED(Result) || !PublicProvider ||
        FAILED(ICredentialProvider_QueryInterface(PublicProvider, &IID_ICredentialProviderFilter, (void **)&Filter)) ||
        !Filter)
        goto Failed;
    Result = ICredentialProviderFilter_Filter(Filter, Usage, 0, &Class, &Allow, 1);
    ICredentialProviderFilter_Release(Filter);
    if (FAILED(Result) || !Allow ||
        FAILED(ICredentialProvider_QueryInterface(PublicProvider, &IID_IRc95CredentialProvider, (void **)&Provider)) ||
        !Provider || FAILED(ICredentialProvider_SetUsageScenario(PublicProvider, Usage, 0)) ||
        (Scenario == Rc95CpExpiredPassword && FAILED(Provider->lpVtbl->SetUsageScenario(Provider, Scenario))) ||
        FAILED(ICredentialProvider_GetCredentialCount(PublicProvider, &Count, &DefaultIndex, &AutoLogon)) ||
        Count != 1 || DefaultIndex != 0 || AutoLogon ||
        FAILED(ICredentialProvider_GetCredentialAt(PublicProvider, 0, &Credential)) || !Credential ||
        FAILED(ICredentialProviderCredential_SetSelected(Credential, &AutoLogon)) || AutoLogon)
        goto Failed;
    return TRUE;

Failed:
    LuiReleaseProvider();
    return FALSE;
}

/* The secure host displays only endpoints that the kernel has registered.
 * Session identifiers are deliberately used rather than disclosing another
 * account's identity before authentication. */
static BOOL
LuiCreateSessionPicker(HWND Parent, INT X, INT Y)
{
    DWORD Source, Returned = 0, Index;
    WCHAR Label[64];
    LRESULT Item;
    BOOL SourceReady = FALSE;
    HKEY Key;
    DWORD Hide = 0, Type, Size = sizeof(Hide);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                      0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Key, L"HideFastUserSwitching", NULL, &Type,
                             (PBYTE)&Hide, &Size) != ERROR_SUCCESS ||
            Type != REG_DWORD || Size != sizeof(Hide))
            Hide = 0;
        RegCloseKey(Key);
    }

    if (Hide || !ProcessIdToSessionId(GetCurrentProcessId(), &Source) || !Source ||
        !NT_SUCCESS(NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)RC95_SYSTEM_SESSION_SNAPSHOT,
                                            &SessionSnapshot, sizeof(SessionSnapshot), &Returned)) ||
        Returned != sizeof(SessionSnapshot) || SessionSnapshot.Size != sizeof(SessionSnapshot) ||
        SessionSnapshot.Version != RC95_SESSION_VERSION ||
        SessionSnapshot.Count > RC95_SESSION_LIMIT || SessionSnapshot.ActiveSession != Source)
        return TRUE;

    for (Index = 0; Index < SessionSnapshot.Count; ++Index)
    {
        const RC95_SESSION_ENTRY *Entry = &SessionSnapshot.Entries[Index];
        if (Entry->SessionId == Source && Entry->State == RC95_SESSION_ACTIVE &&
            (Entry->EndpointLow || Entry->EndpointHigh))
            SourceReady = TRUE;
    }
    if (!SourceReady)
        return TRUE;

    for (Index = 0; Index < SessionSnapshot.Count; ++Index)
    {
        if (!Rc95SessionSelectable(&SessionSnapshot.Entries[Index], Source))
            continue;
        if (!SessionPicker)
        {
            SessionPicker = LuiControl(Parent, L"COMBOBOX", L"",
                CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, X, Y, 150, 160, IDC_CP_SESSION_PICKER);
            if (!SessionPicker)
                return FALSE;
        }
        if (FAILED(StringCchPrintfW(Label, ARRAYSIZE(Label), L"Session %lu",
                                   (DWORD)SessionSnapshot.Entries[Index].SessionId)))
            return FALSE;
        Item = SendMessageW(SessionPicker, CB_ADDSTRING, 0, (LPARAM)Label);
        if (Item == CB_ERR || Item == CB_ERRSPACE ||
            SendMessageW(SessionPicker, CB_SETITEMDATA, Item, Index) == CB_ERR)
            return FALSE;
    }
    if (!SessionPicker)
        return TRUE;
    SendMessageW(SessionPicker, CB_SETCURSEL, 0, 0);
    return LuiButton(Parent, L"Switch user", X + 160, Y, 150, IDC_CP_CONNECT_SESSION);
}

static BOOL
LuiCreateControls(HWND Parent)
{
    INT X = (g_LuiContext.Width - 310) / 2;
    INT Y = (g_LuiContext.Height - 240) / 2;
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Size = ARRAYSIZE(Computer);
    DWORD Count, i;
    CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *Field;
    CREDENTIAL_PROVIDER_FIELD_STATE FieldState;
    CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE Interactive;
    BOOL Secret;
    HWND *Edit;
    INT ControlId;
    if (X < 0) X = 0;
    if (Y < 0) Y = 0;

    if (Scenario == Rc95CpSecurity)
        return LuiButton(Parent, L"Lock", X, Y, 310, IDC_CP_LOCK) &&
               LuiButton(Parent, L"Sign out", X, Y + 36, 310, IDC_CP_LOGOFF) &&
               LuiButton(Parent, L"Task Manager", X, Y + 72, 310, IDC_CP_TASK) &&
               LuiButton(Parent, L"Shut down", X, Y + 108, 150, IDC_CP_SHUTDOWN) &&
               LuiButton(Parent, L"Restart", X + 160, Y + 108, 150, IDC_CP_RESTART) &&
               LuiButton(Parent, L"Change password", X, Y + 144, 310, IDC_CP_CHANGE) &&
               LuiCreateSessionPicker(Parent, X, Y + 180) &&
               LuiButton(Parent, L"Cancel", X, Y + 216, 310, IDC_CP_CANCEL);

    if (!LuiDiscoverProvider() ||
        FAILED(ICredentialProvider_GetFieldDescriptorCount(PublicProvider, &Count)) || Count != 4)
        return FALSE;

    for (i = 0; i < Count; ++i)
    {
        Field = NULL;
        if (FAILED(ICredentialProvider_GetFieldDescriptorAt(PublicProvider, i, &Field)) || !Field)
            return FALSE;
        if (Field->cpft == CPFT_SUBMIT_BUTTON)
        {
            CoTaskMemFree(Field->pszLabel);
            CoTaskMemFree(Field);
            if (i != Count - 1) return FALSE;
            continue;
        }
        switch (Field->dwFieldID)
        {
            case Rc95FieldUser: Edit = &UserEdit; ControlId = IDC_CP_USER; break;
            case Rc95FieldDomain: Edit = &DomainEdit; ControlId = IDC_CP_DOMAIN; break;
            case Rc95FieldPassword: Edit = &PasswordEdit; ControlId = IDC_CP_PASSWORD; break;
            case Rc95FieldNewPassword: Edit = &NewPasswordEdit; ControlId = IDC_CP_NEW; break;
            case Rc95FieldConfirmPassword: Edit = &ConfirmPasswordEdit; ControlId = IDC_CP_CONFIRM; break;
            default: Edit = NULL; ControlId = 0; break;
        }
        Secret = Field->cpft == CPFT_PASSWORD_TEXT;
        if (!Edit || *Edit || !Field->pszLabel ||
            (Field->cpft != CPFT_EDIT_TEXT && !Secret) ||
            Secret != (Field->dwFieldID >= Rc95FieldPassword) ||
            FAILED(ICredentialProviderCredential_GetFieldState(Credential, Field->dwFieldID,
                                                               &FieldState, &Interactive)) ||
            FieldState != CPFS_DISPLAY_IN_SELECTED_TILE ||
            !LuiControl(Parent, L"STATIC", Field->pszLabel, 0, X, Y + i * 56, 310, 20, -1))
        {
            CoTaskMemFree(Field->pszLabel);
            CoTaskMemFree(Field);
            return FALSE;
        }
        CoTaskMemFree(Field->pszLabel);
        CoTaskMemFree(Field);
        *Edit = LuiControl(Parent, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP |
                           (Secret ? ES_PASSWORD : 0),
                           X, Y + i * 56 + 20, 310, 26, ControlId);
        if (!*Edit)
            return FALSE;
        SendMessageW(*Edit, EM_SETLIMITTEXT, RC95_CP_TEXT_MAX - 1, 0);
    }
    if (!PasswordEdit ||
        (Rc95CpPasswordChange(Scenario) ? (!NewPasswordEdit || !ConfirmPasswordEdit ||
                                          UserEdit || DomainEdit) :
                                         (!UserEdit || !DomainEdit ||
                                          NewPasswordEdit || ConfirmPasswordEdit)))
        return FALSE;
    if (DomainEdit && GetComputerNameW(Computer, &Size))
        SetWindowTextW(DomainEdit, Computer);
    if (!LuiButton(Parent, Rc95CpPasswordChange(Scenario) ? L"Change password" :
                   Scenario == Rc95CpUnlock ? L"Unlock" : L"Sign in",
                   X, Y + 174, 150, IDC_CP_SUBMIT) ||
        !LuiButton(Parent, L"Cancel", X + 160, Y + 174, 150, IDC_CP_CANCEL))
        return FALSE;
    if (!Rc95CpPasswordChange(Scenario) && !LuiCreateSessionPicker(Parent, X, Y + 210))
        return FALSE;
    SetFocus(UserEdit ? UserEdit : PasswordEdit);
    return TRUE;
}

static VOID
LuiClearPasswords(VOID)
{
    if (PasswordEdit) SetWindowTextW(PasswordEdit, L"");
    if (NewPasswordEdit) SetWindowTextW(NewPasswordEdit, L"");
    if (ConfirmPasswordEdit) SetWindowTextW(ConfirmPasswordEdit, L"");
}

static BOOL
LuiReadCredentialField(HWND Edit, DWORD Id, uint16_t *Value)
{
    WCHAR Input[RC95_CP_TEXT_MAX] = {0};
    LPWSTR Copy = NULL;
    BOOL Result = FALSE;
    GetWindowTextW(Edit, Input, ARRAYSIZE(Input));
    if (Credential &&
        SUCCEEDED(ICredentialProviderCredential_SetStringValue(Credential, Id, Input)) &&
        SUCCEEDED(ICredentialProviderCredential_GetStringValue(Credential, Id, &Copy)) &&
        Copy && SUCCEEDED(StringCchCopyW((PWSTR)Value, RC95_CP_TEXT_MAX, Copy)))
        Result = TRUE;
    if (Copy)
    {
        SecureZeroMemory(Copy, (lstrlenW(Copy) + 1) * sizeof(WCHAR));
        CoTaskMemFree(Copy);
    }
    SecureZeroMemory(Input, sizeof(Input));
    return Result;
}

static VOID
LuiSubmit(HWND Window, DWORD Action)
{
    RC95_CP_PACKET Packet = {0};
    DWORD Written;
    BOOL FieldsValid = TRUE;
    if (!Scenario || Submitted)
        return;

    Packet.Size = sizeof(Packet);
    Packet.Version = RC95_CP_VERSION;
    Packet.Scenario = Scenario;
    if (Action == Rc95CpSubmit && Rc95CpPasswordChange(Scenario))
        Action = Rc95CpChangeSubmit;
    Packet.Action = Action;
    if (Action == Rc95CpConnectSession)
    {
        LRESULT Item, Index;
        Item = SessionPicker ? SendMessageW(SessionPicker, CB_GETCURSEL, 0, 0) : CB_ERR;
        Index = Item == CB_ERR ? CB_ERR : SendMessageW(SessionPicker, CB_GETITEMDATA, Item, 0);
        if (Index < 0 || (ULONG_PTR)Index >= SessionSnapshot.Count)
            return;
        Packet.TargetSession = SessionSnapshot.Entries[Index].SessionId;
        Packet.TargetEndpointLow = SessionSnapshot.Entries[Index].EndpointLow;
        Packet.TargetEndpointHigh = SessionSnapshot.Entries[Index].EndpointHigh;
    }
    else if (Action == Rc95CpChangeSubmit)
    {
        FieldsValid = LuiReadCredentialField(PasswordEdit, Rc95FieldPassword, Packet.Password) &&
                      LuiReadCredentialField(NewPasswordEdit, Rc95FieldNewPassword, Packet.NewPassword) &&
                      LuiReadCredentialField(ConfirmPasswordEdit, Rc95FieldConfirmPassword, Packet.ConfirmPassword);
    }
    else if (Action == Rc95CpSubmit)
    {
        FieldsValid = LuiReadCredentialField(UserEdit, Rc95FieldUser, Packet.User) &&
                      LuiReadCredentialField(DomainEdit, Rc95FieldDomain, Packet.Domain) &&
                      LuiReadCredentialField(PasswordEdit, Rc95FieldPassword, Packet.Password);
    }
    if (Credential) ICredentialProviderCredential_SetDeselected(Credential);
    if (!FieldsValid || ((Action == Rc95CpSubmit || Action == Rc95CpChangeSubmit) &&
         (!Provider || FAILED(Provider->lpVtbl->GetSerialization(Provider, &Packet)))) ||
        !Rc95CpValidate(&Packet, Scenario))
    {
        if (Action == Rc95CpChangeSubmit)
        {
            LuiSetStatusText(L"New passwords must match. Please try again.");
            InvalidateRect(Window, NULL, FALSE);
        }
        SecureZeroMemory(&Packet, sizeof(Packet));
        LuiClearPasswords();
        MessageBeep(MB_ICONWARNING);
        return;
    }

    Submitted = WriteFile(ResultPipe, &Packet, sizeof(Packet), &Written, NULL) &&
                Written == sizeof(Packet);
    SecureZeroMemory(&Packet, sizeof(Packet));
    LuiClearPasswords();
    DestroyWindow(Window);
}

static LRESULT CALLBACK
LuiWndProc(HWND Window, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC Dc = BeginPaint(Window, &ps);
            if (Dc)
            {
                if (Scenario)
                {
                    RECT Rect;
                    HBRUSH Brush = CreateSolidBrush(RGB(32, 54, 78));
                    GetClientRect(Window, &Rect);
                    FillRect(Dc, &Rect, Brush);
                    DeleteObject(Brush);
                    SetBkMode(Dc, TRANSPARENT);
                    SetTextColor(Dc, RGB(255, 255, 255));
                    Rect.top = (g_LuiContext.Height - 240) / 2 - 42;
                    Rect.bottom = Rect.top + 36;
                    DrawTextW(Dc, g_LuiContext.StatusText, -1, &Rect,
                              DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                }
                else
                    LuiDrawScreen(Dc);
                EndPaint(Window, &ps);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)wParam, RGB(255, 255, 255));
            SetBkMode((HDC)wParam, TRANSPARENT);
            return (LRESULT)GetStockObject(NULL_BRUSH);
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED)
            {
                switch (LOWORD(wParam))
                {
                    case IDC_CP_SUBMIT: LuiSubmit(Window, Rc95CpSubmit); return 0;
                    case IDC_CP_CANCEL: LuiSubmit(Window, Rc95CpCancel); return 0;
                    case IDC_CP_LOCK: LuiSubmit(Window, Rc95CpLock); return 0;
                    case IDC_CP_LOGOFF: LuiSubmit(Window, Rc95CpLogoff); return 0;
                    case IDC_CP_TASK: LuiSubmit(Window, Rc95CpTaskManager); return 0;
                    case IDC_CP_SHUTDOWN: LuiSubmit(Window, Rc95CpShutdown); return 0;
                    case IDC_CP_RESTART: LuiSubmit(Window, Rc95CpRestart); return 0;
                    case IDC_CP_CHANGE: LuiSubmit(Window, Rc95CpRequestPasswordChange); return 0;
                    case IDC_CP_SWITCH: LuiSubmit(Window, Rc95CpSwitchUser); return 0;
                    case IDC_CP_CONNECT_SESSION: LuiSubmit(Window, Rc95CpConnectSession); return 0;
                }
            }
            break;
        case WM_CLOSE:
            if (Scenario)
                LuiSubmit(Window, Rc95CpCancel);
            return 0;
        case WM_DESTROY:
            LuiClearPasswords();
            LuiReleaseProvider();
            LuiDestroyBackdrop();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(Window, Msg, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE Instance, HINSTANCE Previous, LPWSTR Command, int Show)
{
    WNDCLASSW wc = {0};
    MSG Msg;
    HDC Dc;
    INT Result;
    UNREFERENCED_PARAMETER(Previous);
    UNREFERENCED_PARAMETER(Command);
    UNREFERENCED_PARAMETER(Show);

    g_LuiContext.hInstance = Instance;
    g_LuiContext.Width = GetSystemMetrics(SM_CXSCREEN);
    g_LuiContext.Height = GetSystemMetrics(SM_CYSCREEN);
    if (g_LuiContext.Width <= 0 || g_LuiContext.Height <= 0 || !LuiParseCommandLine())
        return 1;

    if (!Scenario)
    {
        Dc = GetDC(NULL);
        if (!Dc) return 1;
        LuiInitializeBackdrop(Dc);
        ReleaseDC(NULL, Dc);
    }
    wc.lpfnWndProc = LuiWndProc;
    wc.hInstance = Instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = g_LuiWindowClass;
    if (!RegisterClassW(&wc))
        return 1;
    g_LuiContext.hWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT,
                           g_LuiWindowClass, L"RC95-OS LogonUI",
                           WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
                           0, 0, g_LuiContext.Width, g_LuiContext.Height,
                           NULL, NULL, Instance, NULL);
    if (!g_LuiContext.hWindow)
        return 1;
    if (Scenario && !LuiCreateControls(g_LuiContext.hWindow))
    {
        DestroyWindow(g_LuiContext.hWindow);
        return 1;
    }
    SetForegroundWindow(g_LuiContext.hWindow);
    if (UserEdit) SetFocus(UserEdit);
    else if (PasswordEdit) SetFocus(PasswordEdit);

    while ((Result = GetMessageW(&Msg, NULL, 0, 0)) > 0)
    {
        if (Scenario && Msg.message == WM_KEYDOWN &&
            (Msg.wParam == VK_RETURN || Msg.wParam == VK_ESCAPE))
        {
            if (Msg.wParam == VK_ESCAPE)
                LuiSubmit(g_LuiContext.hWindow, Rc95CpCancel);
            else if (Scenario != Rc95CpSecurity &&
                     (Msg.hwnd == UserEdit || Msg.hwnd == DomainEdit || Msg.hwnd == PasswordEdit ||
                      Msg.hwnd == NewPasswordEdit || Msg.hwnd == ConfirmPasswordEdit))
                LuiSubmit(g_LuiContext.hWindow, Rc95CpSubmit);
            else if (!IsDialogMessageW(g_LuiContext.hWindow, &Msg))
                DispatchMessageW(&Msg);
            continue;
        }
        if (!Scenario || !IsDialogMessageW(g_LuiContext.hWindow, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    if (Scenario) CloseHandle(ResultPipe);
    return Result < 0 || (Scenario && !Submitted) ? 1 : 0;
}
