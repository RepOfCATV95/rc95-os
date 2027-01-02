/*
 * PROJECT:    RC95-OS Winlogon
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Secure desktop LogonUI lifecycle and credential verification
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include "winlogon.h"
#include <userenv.h>
#include <ndk/setypes.h>
#include <lm.h>
#include <wtsapi32.h>
#include <reactos/session/sessioncontrol.h>

#define WL_UI_TIMER 2
#define WL_UI_TIMEOUT (120u * 1000u)
#define WL_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"

static BOOL
WlUiPath(PWSTR Directory, PWSTR Path)
{
    UINT Length = GetSystemDirectoryW(Directory, MAX_PATH);
    return Length && Length < MAX_PATH &&
           SUCCEEDED(StringCchPrintfW(Path, MAX_PATH, L"%s\\logonui.exe", Directory));
}

static BOOL
WlLaunchUI(PCWSTR Arguments, HANDLE Pipe, PHANDLE Process)
{
    WCHAR Directory[MAX_PATH], Path[MAX_PATH], Command[2 * MAX_PATH];
    STARTUPINFOW Startup = {0};
    PROCESS_INFORMATION Info = {0};

    if (!WlUiPath(Directory, Path) ||
        FAILED(StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" %s", Path, Arguments)))
        return FALSE;
    Startup.cb = sizeof(Startup);
    Startup.lpDesktop = L"WinSta0\\Winlogon";
    if (Pipe)
    {
        Startup.dwFlags = STARTF_USESTDHANDLES;
        Startup.hStdInput = INVALID_HANDLE_VALUE;
        Startup.hStdOutput = Pipe;
        Startup.hStdError = INVALID_HANDLE_VALUE;
    }
    if (!CreateProcessW(Path, Command, NULL, NULL, Pipe != NULL, 0,
                        NULL, Directory, &Startup, &Info))
        return FALSE;
    CloseHandle(Info.hThread);
    *Process = Info.hProcess;
    return TRUE;
}

static VOID
WlStopProcess(PHANDLE Process)
{
    if (*Process)
    {
        if (WaitForSingleObject(*Process, 0) == WAIT_TIMEOUT)
        {
            TerminateProcess(*Process, 1);
            WaitForSingleObject(*Process, 5000);
        }
        CloseHandle(*Process);
        *Process = NULL;
    }
}

BOOL
WlInitializeLogonUI(PWLSESSION Session)
{
    WCHAR Directory[MAX_PATH], Path[MAX_PATH];
    HKEY Key;
    DWORD Disable = 0, Type, Size = sizeof(Disable), Attributes;
    Session->RequireCAD = TRUE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WL_KEY, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Key, L"DisableCAD", NULL, &Type, (PBYTE)&Disable, &Size) == ERROR_SUCCESS &&
            Type == REG_DWORD && Size == sizeof(Disable))
            Session->RequireCAD = !Disable;
        RegCloseKey(Key);
    }
    if (!WlUiPath(Directory, Path))
        return FALSE;
    Attributes = GetFileAttributesW(Path);
    return Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL
WlHideStatus(PWLSESSION Session)
{
    WlStopProcess(&Session->StatusUiProcess);
    return TRUE;
}

BOOL
WlShowStatus(PWLSESSION Session, PCWSTR Text)
{
    WCHAR Arguments[MAX_PATH + 32], Safe[MAX_PATH];
    UINT i;
    WlHideStatus(Session);
    if (!WlIsConsoleAttached()) return FALSE;
    if (FAILED(StringCchCopyW(Safe, ARRAYSIZE(Safe), Text)))
        return FALSE;
    for (i = 0; Safe[i]; ++i)
        if (Safe[i] == L'"' || Safe[i] == L'\\')
            Safe[i] = L' ';
    if (FAILED(StringCchPrintfW(Arguments, ARRAYSIZE(Arguments), L"/status \"%s\"", Safe)))
        return FALSE;
    return WlLaunchUI(Arguments, NULL, &Session->StatusUiProcess);
}

VOID
WlCancelLogonUI(PWLSESSION Session)
{
    if (Session->SASWindow)
        KillTimer(Session->SASWindow, WL_UI_TIMER);
    WlStopProcess(&Session->LogonUiProcess);
    if (Session->LogonUiPipe)
        CloseHandle(Session->LogonUiPipe);
    Session->LogonUiPipe = NULL;
    Session->LogonUiScenario = 0;
}

BOOL
WlIsConsoleAttached(VOID)
{
    DWORD Id;
    return ProcessIdToSessionId(GetCurrentProcessId(), &Id) &&
           Id != 0 && WTSGetActiveConsoleSessionId() == Id;
}

BOOL
WlStartLogonUI(PWLSESSION Session, DWORD Scenario, DWORD Presentation)
{
    SECURITY_ATTRIBUTES Security = {sizeof(Security), NULL, TRUE};
    HANDLE Read = NULL, Write = NULL;
    WCHAR Arguments[64];
    BOOL Result = FALSE;

    WlCancelLogonUI(Session);
    WlHideStatus(Session);
    if (Scenario < Rc95CpLogon || Scenario > Rc95CpExpiredPassword ||
        !WlIsConsoleAttached() ||
        !SwitchDesktop(Session->WinlogonDesktop) ||
        !CreatePipe(&Read, &Write, &Security, 4096))
        return FALSE;
    if (!SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0) ||
        FAILED(StringCchPrintfW(Arguments, ARRAYSIZE(Arguments), L"/provider %lu%s",
                               Scenario, Presentation == WL_UI_PASSWORD_CHANGED ? L" /changed" :
                               Presentation == WL_UI_RETRY ? L" /retry" : L"")) ||
        !WlLaunchUI(Arguments, Write, &Session->LogonUiProcess))
        goto Cleanup;
    Session->LogonUiPipe = Read;
    Read = NULL;
    Session->LogonUiScenario = Scenario;
    Session->LogonUiStarted = GetTickCount();
    Result = SetTimer(Session->SASWindow, WL_UI_TIMER, 100, NULL) != 0;
    if (!Result)
        WlCancelLogonUI(Session);
Cleanup:
    if (Read)
        CloseHandle(Read);
    CloseHandle(Write);
    return Result;
}

BOOL
WlPollLogonUI(PWLSESSION Session, RC95_CP_PACKET *Packet)
{
    DWORD Wait, ExitCode, Available, Read, Scenario = Session->LogonUiScenario;
    if (!Session->LogonUiProcess)
        return FALSE;
    Wait = WaitForSingleObject(Session->LogonUiProcess, 0);
    if (Wait == WAIT_TIMEOUT && GetTickCount() - Session->LogonUiStarted < WL_UI_TIMEOUT)
        return FALSE;

    ZeroMemory(Packet, sizeof(*Packet));
    if (Wait != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(Session->LogonUiProcess, &ExitCode) || ExitCode != 0 ||
        !PeekNamedPipe(Session->LogonUiPipe, NULL, 0, NULL, &Available, NULL) ||
        Available != sizeof(*Packet) ||
        !ReadFile(Session->LogonUiPipe, Packet, sizeof(*Packet), &Read, NULL) ||
        Read != sizeof(*Packet) || !Rc95CpValidate(Packet, Scenario))
    {
        SecureZeroMemory(Packet, sizeof(*Packet));
        Packet->Scenario = Scenario;
        Packet->Action = Rc95CpCancel;
    }
    WlCancelLogonUI(Session);
    return TRUE;
}

static PTOKEN_USER
WlTokenUser(HANDLE Token)
{
    DWORD Size = 0;
    PTOKEN_USER User;
    GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
    if (!Size)
        return NULL;
    User = HeapAlloc(GetProcessHeap(), 0, Size);
    if (User && !GetTokenInformation(Token, TokenUser, User, Size, &Size))
    {
        HeapFree(GetProcessHeap(), 0, User);
        User = NULL;
    }
    return User;
}

DWORD
WlAuthenticate(PWLSESSION Session, RC95_CP_PACKET *Packet, BOOL Unlock)
{
    HANDLE Token = NULL;
    PTOKEN_USER Old = NULL, New = NULL;
    TOKEN_STATISTICS Statistics;
    DWORD Size;
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    PWSTR Domain = (PWSTR)Packet->Domain;
    PWSTR User = NULL, DomainCopy = NULL;
    DWORD Result = ERROR_LOGON_FAILURE;
    BOOLEAN OldTcb;
    BOOL Authenticated;

    if (!WlIsConsoleAttached() ||
        !Rc95CpValidate(Packet, Unlock ? Rc95CpUnlock : Rc95CpLogon) ||
        Packet->Action != Rc95CpSubmit || Packet->Provider != RC95_CP_PASSWORD ||
        (!!Session->UserToken != !!Unlock))
        goto Cleanup;
    if (!*Domain || !wcscmp(Domain, L"."))
    {
        Size = ARRAYSIZE(Computer);
        if (!GetComputerNameW(Computer, &Size))
            goto Cleanup;
        Domain = Computer;
    }
    if (!NT_SUCCESS(RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, FALSE, &OldTcb)))
        goto Cleanup;
    Authenticated = LogonUserW((PWSTR)Packet->User, Domain, (PWSTR)Packet->Password,
                               LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token);
    if (!Authenticated)
    {
        Result = GetLastError();
        if (Result == ERROR_SUCCESS)
            Result = ERROR_LOGON_FAILURE;
    }
    RtlAdjustPrivilege(SE_TCB_PRIVILEGE, OldTcb, FALSE, &OldTcb);
    if (!WlIsConsoleAttached())
    {
        Result = ERROR_NOT_READY;
        goto Cleanup;
    }
    if (!Authenticated)
    {
        if (Result == ERROR_PASSWORD_EXPIRED || Result == ERROR_PASSWORD_MUST_CHANGE)
        {
            /* Bind the subsequent old/new password request to the account
             * selected by this authentication attempt. For unlock, never
             * permit a change for an unrelated account. */
            if (Unlock && (!Session->UserName || !Session->Domain ||
                           lstrcmpiW(Session->UserName, (PWSTR)Packet->User) ||
                           lstrcmpiW(Session->Domain, Domain)))
                Result = ERROR_LOGON_FAILURE;
            else
            {
                WlClearPasswordChange(Session);
                if (FAILED(StringCchCopyW(Session->PasswordChangeUser,
                                         ARRAYSIZE(Session->PasswordChangeUser),
                                         (PWSTR)Packet->User)) ||
                    FAILED(StringCchCopyW(Session->PasswordChangeDomain,
                                         ARRAYSIZE(Session->PasswordChangeDomain), Domain)))
                {
                    WlClearPasswordChange(Session);
                    Result = ERROR_LOGON_FAILURE;
                }
                else
                    Session->PasswordChangeOrigin = Unlock ? Rc95CpUnlock : Rc95CpLogon;
            }
        }
        goto Cleanup;
    }
    if (Unlock)
    {
        Old = WlTokenUser(Session->UserToken);
        New = WlTokenUser(Token);
        Result = Old && New && EqualSid(Old->User.Sid, New->User.Sid) ? ERROR_SUCCESS : ERROR_LOGON_FAILURE;
        goto Cleanup;
    }
    if (!GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Size))
        goto Cleanup;
    User = WlStrDup((PWSTR)Packet->User);
    DomainCopy = WlStrDup(Domain);
    if (!User || !DomainCopy)
        goto Cleanup;
    Session->UserName = User;
    Session->Domain = DomainCopy;
    User = DomainCopy = NULL;
    Session->LogonId = Statistics.AuthenticationId;
    Session->UserToken = Token;
    Token = NULL;
    Result = ERROR_SUCCESS;
Cleanup:
    SecureZeroMemory(Packet, sizeof(*Packet));
    if (Token) CloseHandle(Token);
    if (Old) HeapFree(GetProcessHeap(), 0, Old);
    if (New) HeapFree(GetProcessHeap(), 0, New);
    if (User) RtlFreeHeap(RtlGetProcessHeap(), 0, User);
    if (DomainCopy) RtlFreeHeap(RtlGetProcessHeap(), 0, DomainCopy);
    return Result;
}

VOID
WlClearPasswordChange(PWLSESSION Session)
{
    Session->PasswordChangeOrigin = 0;
    SecureZeroMemory(Session->PasswordChangeUser, sizeof(Session->PasswordChangeUser));
    SecureZeroMemory(Session->PasswordChangeDomain, sizeof(Session->PasswordChangeDomain));
}

BOOL
WlPreparePasswordChange(PWLSESSION Session)
{
    WlClearPasswordChange(Session);
    if (!Session->UserToken || !Session->UserName || !Session->Domain ||
        FAILED(StringCchCopyW(Session->PasswordChangeUser,
                             ARRAYSIZE(Session->PasswordChangeUser), Session->UserName)) ||
        FAILED(StringCchCopyW(Session->PasswordChangeDomain,
                             ARRAYSIZE(Session->PasswordChangeDomain), Session->Domain)))
    {
        WlClearPasswordChange(Session);
        return FALSE;
    }
    Session->PasswordChangeOrigin = Rc95CpSecurity;
    return TRUE;
}

DWORD
WlChangePassword(PWLSESSION Session, RC95_CP_PACKET *Packet)
{
    DWORD Origin = Session->PasswordChangeOrigin;
    DWORD Scenario = Origin == Rc95CpSecurity ? Rc95CpChangePassword : Rc95CpExpiredPassword;
    DWORD Result = ERROR_INVALID_PARAMETER;
    RC95_CP_PACKET Logon = {0};

    if (!WlIsConsoleAttached() ||
        (Origin != Rc95CpLogon && Origin != Rc95CpUnlock && Origin != Rc95CpSecurity) ||
        !Session->PasswordChangeUser[0] || !Session->PasswordChangeDomain[0] ||
        !Rc95CpValidate(Packet, Scenario) || Packet->Action != Rc95CpChangeSubmit)
        goto Cleanup;

    /* Use the old-password change API, never an administrator password reset. */
    Result = NetUserChangePassword(Session->PasswordChangeDomain,
                                   Session->PasswordChangeUser,
                                   (PCWSTR)Packet->Password,
                                   (PCWSTR)Packet->NewPassword);
    if (Result == NERR_Success && Origin != Rc95CpSecurity)
    {
        Logon.Size = sizeof(Logon);
        Logon.Version = RC95_CP_VERSION;
        Logon.Scenario = Origin;
        Logon.Provider = RC95_CP_PASSWORD;
        Logon.Action = Rc95CpSubmit;
        StringCchCopyW((PWSTR)Logon.User, RC95_CP_TEXT_MAX, Session->PasswordChangeUser);
        StringCchCopyW((PWSTR)Logon.Domain, RC95_CP_TEXT_MAX, Session->PasswordChangeDomain);
        StringCchCopyW((PWSTR)Logon.Password, RC95_CP_TEXT_MAX, (PCWSTR)Packet->NewPassword);
        Result = WlAuthenticate(Session, &Logon, Origin == Rc95CpUnlock);
        /* Do not prompt for the old password again after a committed change.
         * The caller restarts sign-in if the fresh authentication fails. */
        if (Result != ERROR_SUCCESS)
            Result = ERROR_RETRY;
    }
Cleanup:
    SecureZeroMemory(&Logon, sizeof(Logon));
    SecureZeroMemory(Packet, sizeof(*Packet));
    return Result;
}

BOOL
WlSwitchUser(PWLSESSION Session, const RC95_CP_PACKET *Selection)
{
    DWORD Id = 0, Count = 0, i;
    PWTS_SESSION_INFOW Sessions = NULL;
    BOOL Available = FALSE;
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
    if (Hide)
        return FALSE;

    if ((!Session->UserToken && !Selection) ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &Id) ||
        Id != WTSGetActiveConsoleSessionId())
        return FALSE;
    if (Selection)
    {
        RC95_SESSION_SNAPSHOT Snapshot;
        RC95_SESSION_CONTROL Request = {0};
        ULONG Returned = 0;
        if (!NT_SUCCESS(NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)RC95_SYSTEM_SESSION_SNAPSHOT,
                                                 &Snapshot, sizeof(Snapshot), &Returned)) ||
            Returned != sizeof(Snapshot) || Snapshot.Size != sizeof(Snapshot) ||
            Snapshot.Version != RC95_SESSION_VERSION ||
            Snapshot.Count > RC95_SESSION_LIMIT || Snapshot.ActiveSession != Id)
            return FALSE;

        for (i = 0; i < Snapshot.Count; ++i)
            if (Rc95SessionMatchesSelection(&Snapshot.Entries[i],
                                            Selection->TargetSession,
                                            Selection->TargetEndpointLow,
                                            Selection->TargetEndpointHigh, Id))
                Available = TRUE;
        if (!Available || !SwitchDesktop(Session->WinlogonDesktop))
            return FALSE;

        Request.Size = sizeof(Request);
        Request.Version = RC95_SESSION_VERSION;
        Request.Operation = RC95_SESSION_CONNECT_SELECTED;
        Request.Source = Id;
        Request.Target = Selection->TargetSession;
        Request.EndpointLow = Selection->TargetEndpointLow;
        Request.EndpointHigh = Selection->TargetEndpointHigh;
        /* Kernel pins and revalidates the incarnation after the snapshot;
         * it activates only the target's secure desktop, never its token. */
        return NT_SUCCESS(NtSetSystemInformation(
            (SYSTEM_INFORMATION_CLASS)RC95_SYSTEM_SESSION_CONTROL, &Request, sizeof(Request)));
    }

    /* Never infer actual session-switch support from a successful stub.
     * The transport must enumerate the active console session. */
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &Sessions, &Count))
    {
        for (i = 0; Sessions && i < Count; ++i)
            if (Sessions[i].SessionId == Id && Sessions[i].State == WTSActive)
                Available = TRUE;
    }
    if (Sessions)
        WTSFreeMemory(Sessions);
    if (!Available)
        return FALSE;

    /* Reassert the secure desktop before asking the broker to transfer devices. */
    if (!SwitchDesktop(Session->WinlogonDesktop))
        return FALSE;
    return WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, Id, TRUE);
}

BOOL
WlStartUserProcess(PWLSESSION Session, PWSTR Command, PVOID Environment)
{
    STARTUPINFOW Startup = {0};
    PROCESS_INFORMATION Info = {0};
    WCHAR Directory[MAX_PATH];
    UINT Length = GetSystemDirectoryW(Directory, ARRAYSIZE(Directory));
    if (!Session->UserToken || !Length || Length >= ARRAYSIZE(Directory))
        return FALSE;
    Startup.cb = sizeof(Startup);
    Startup.lpDesktop = L"WinSta0\\Default";
    if (!CreateProcessAsUserW(Session->UserToken, NULL, Command, NULL, NULL,
                             FALSE, CREATE_UNICODE_ENVIRONMENT, Environment,
                             Directory, &Startup, &Info))
        return FALSE;
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    return TRUE;
}

/* A backslash escapes a quote only when preceded by an even number of
 * other backslashes, matching the Windows command-line convention. */
static PWSTR
WlScanUserinitCommand(PWSTR Command, BOOL Split, BOOL *Quoted)
{
    ULONG Backslashes = 0;
    for (; *Command; ++Command)
    {
        if (*Command == L'\\')
        {
            ++Backslashes;
            continue;
        }
        if (*Command == L'"' && !(Backslashes & 1))
            *Quoted = !*Quoted;
        else if (*Command == L',' && Split && !*Quoted)
            break;
        Backslashes = 0;
    }
    return Command;
}

static BOOL
WlRunUserinitCommands(PWLSESSION Session, PWSTR Expanded, PVOID Environment)
{
    PWSTR Start, End, Tail;
    BOOL Success = FALSE, Quoted = FALSE;

    /* Validate the entire list before launching the first command. */
    WlScanUserinitCommand(Expanded, FALSE, &Quoted);
    if (Quoted) return FALSE;

    Start = Expanded;
    while (*Start)
    {
        Quoted = FALSE;
        End = WlScanUserinitCommand(Start, TRUE, &Quoted);
        Tail = End;
        if (*End) *End++ = UNICODE_NULL;
        else End = NULL;
        while (*Start == L' ' || *Start == L'\t') ++Start;
        while (Tail > Start && (Tail[-1] == L' ' || Tail[-1] == L'\t'))
            *--Tail = UNICODE_NULL;
        if (*Start)
        {
            if (!WlStartUserProcess(Session, Start, Environment))
                return FALSE;
            Success = TRUE;
        }
        if (!End) break;
        Start = End;
    }
    return Success;
}

BOOL
WlStartUserinit(PWLSESSION Session, PVOID Environment)
{
    WCHAR Command[1024], Expanded[1024];
    HKEY Key;
    DWORD Type, Size = sizeof(Command);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WL_KEY, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    ZeroMemory(Command, sizeof(Command));
    if (RegQueryValueExW(Key, L"Userinit", NULL, &Type, (PBYTE)Command, &Size) != ERROR_SUCCESS ||
        (Type != REG_SZ && Type != REG_EXPAND_SZ) || Size < sizeof(WCHAR) ||
        Size > sizeof(Command) || Size % sizeof(WCHAR) || Command[Size / sizeof(WCHAR) - 1])
    {
        RegCloseKey(Key);
        return FALSE;
    }
    RegCloseKey(Key);
    Size = ExpandEnvironmentStringsW(Command, Expanded, ARRAYSIZE(Expanded));
    if (!Size || Size > ARRAYSIZE(Expanded))
        return FALSE;
    return WlRunUserinitCommands(Session, Expanded, Environment);
}

BOOL
WlSecureScreenSaver(PWLSESSION Session)
{
    BOOL Secure = TRUE;
    if (Session->UserToken && ImpersonateLoggedOnUser(Session->UserToken))
    {
        if (!SystemParametersInfoW(SPI_GETSCREENSAVESECURE, 0, &Secure, 0))
            Secure = TRUE;
        RevertToSelf();
    }
    return Secure;
}

VOID
WlShowNotice(PWLSESSION Session, BOOL Locked)
{
    WlCancelLogonUI(Session);
    if (Session->RequireCAD)
        WlShowStatus(Session, Locked ? L"Locked. Press Ctrl+Alt+Delete to unlock."
                                    : L"Press Ctrl+Alt+Delete to sign in.");
    else if (!WlStartLogonUI(Session, Locked ? Rc95CpUnlock : Rc95CpLogon, FALSE))
        WlShowStatus(Session, L"Unable to start sign-in. Press Ctrl+Alt+Delete to retry.");
    else
        Session->LogonState = Locked ? STATE_LOCKED_SAS : STATE_LOGGED_OFF_SAS;
}
