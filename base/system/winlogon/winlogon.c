/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/winlogon.c
 * PURPOSE:         Logon
 * PROGRAMMERS:     Thomas Weidenmueller (w3seek@users.sourceforge.net)
 *                  Filip Navara
 *                  Hervé Poussineau (hpoussin@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <ndk/cmfuncs.h>

/* GLOBALS ******************************************************************/

HINSTANCE hAppInstance;
PWLSESSION WLSession = NULL;

/* FUNCTIONS *****************************************************************/

/**
 * @brief
 * Duplicates the given string, allocating a buffer on the heap.
 **/
PWSTR
WlStrDup(
    _In_opt_ PCWSTR String)
{
    PWSTR ptr;

    if (!String)
        return NULL;

    ptr = RtlAllocateHeap(RtlGetProcessHeap(), 0,
                          (wcslen(String) + 1) * sizeof(WCHAR));
    if (ptr)
        wcscpy(ptr, String);
    return ptr;
}


#define WL_LSA_READY_TIMEOUT 120000u

/* Only launch the trusted copy in the system directory. Keep the process
 * handle for boot supervision, closing only the initial thread. */
static BOOL
StartSystemProcess(PCWSTR ImageName, PHANDLE Process)
{
    STARTUPINFOW StartupInfo = {0};
    PROCESS_INFORMATION ProcessInformation;
    WCHAR Directory[MAX_PATH], ImagePath[MAX_PATH];
    UINT Length;

    *Process = NULL;
    Length = GetSystemDirectoryW(Directory, ARRAYSIZE(Directory));
    if (!Length || Length >= ARRAYSIZE(Directory) ||
        FAILED(StringCchPrintfW(ImagePath, ARRAYSIZE(ImagePath),
                                L"%s\\%s", Directory, ImageName)))
        return FALSE;

    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(ImagePath, NULL, NULL, NULL, FALSE, DETACHED_PROCESS,
                        NULL, Directory, &StartupInfo, &ProcessInformation))
    {
        ERR("WL: Failed to execute %S (error %lu)\n", ImagePath, GetLastError());
        return FALSE;
    }

    CloseHandle(ProcessInformation.hThread);
    *Process = ProcessInformation.hProcess;
    return TRUE;
}

/* Wait for both the SCM and LSA to stay alive while LSA signals readiness.
 * Check process handles even when the event is already signaled. */
static BOOL
WaitForSystemServices(HANDLE ReadyEvent, HANDLE ServiceProcess, HANDLE LsaProcess)
{
    HANDLE Handles[3] = {ServiceProcess, LsaProcess, ReadyEvent};
    DWORD Result = WaitForMultipleObjects(ARRAYSIZE(Handles), Handles,
                                          FALSE, WL_LSA_READY_TIMEOUT);
    if (Result != WAIT_OBJECT_0 + 2)
    {
        ERR("WL: System service startup failed (wait result %lu)\n", Result);
        return FALSE;
    }
    return WaitForSingleObject(ServiceProcess, 0) == WAIT_TIMEOUT &&
           WaitForSingleObject(LsaProcess, 0) == WAIT_TIMEOUT;
}

static BOOL
WaitForLsass(VOID)
{
    HANDLE Event;
    DWORD Result, Elapsed, Started = GetTickCount();

    /* Secondary sessions never create their own readiness event. The
     * event is global and the retry plus wait share one deadline. */
    for (;;)
    {
        Event = OpenEventW(SYNCHRONIZE, FALSE, L"Global\\LSA_RPC_SERVER_ACTIVE");
        if (Event) break;
        if (GetLastError() != ERROR_FILE_NOT_FOUND)
            return FALSE;
        Elapsed = GetTickCount() - Started;
        if (Elapsed >= WL_LSA_READY_TIMEOUT)
            return FALSE;
        Sleep(min(250u, WL_LSA_READY_TIMEOUT - Elapsed));
    }

    Elapsed = GetTickCount() - Started;
    Result = WaitForSingleObject(Event, Elapsed >= WL_LSA_READY_TIMEOUT ?
                                       0 : WL_LSA_READY_TIMEOUT - Elapsed);
    CloseHandle(Event);
    return Result == WAIT_OBJECT_0;
}

/* Registry lengths are byte counts and each query may return a different
 * length. Validate both reads and never pass an unterminated string to Win32. */
static VOID
WlCopyTcpIpString(HKEY Key, PCWSTR Source, PCWSTR Destination)
{
    DWORD Type, Size = 0, Capacity;
    LONG Error;
    PWSTR Buffer;

    Error = RegQueryValueExW(Key, Source, NULL, &Type, NULL, &Size);
    if (Error != ERROR_SUCCESS || Type != REG_SZ ||
        Size > MAXUSHORT || Size % sizeof(WCHAR) != 0)
        return;

    Capacity = Size;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Capacity + sizeof(WCHAR));
    if (!Buffer) return;

    Error = RegQueryValueExW(Key, Source, NULL, &Type, (LPBYTE)Buffer, &Size);
    if (Error == ERROR_SUCCESS && Type == REG_SZ &&
        Size <= Capacity && Size % sizeof(WCHAR) == 0)
    {
        if (!Size || Buffer[Size / sizeof(WCHAR) - 1] != UNICODE_NULL)
        {
            Buffer[Size / sizeof(WCHAR)] = UNICODE_NULL;
            Size += sizeof(WCHAR);
        }
        Error = RegSetValueExW(Key, Destination, 0, REG_SZ, (LPBYTE)Buffer, Size);
        if (Error != ERROR_SUCCESS)
            ERR("WL: Cannot update %S (error %ld)\n", Destination, Error);
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
}

static VOID
UpdateTcpIpInformation(VOID)
{
    HKEY Key;
    LONG Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                               L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",
                               0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
    {
        ERR("WL: Cannot open TCP/IP parameters (error %ld)\n", Error);
        return;
    }

    WlCopyTcpIpString(Key, L"NV Hostname", L"Hostname");
    WlCopyTcpIpString(Key, L"NV Domain", L"Domain");
    RegCloseKey(Key);
}


static
BOOL
InitKeyboardLayouts(VOID)
{
    WCHAR wszKeyName[12], wszKLID[10];
    DWORD dwSize = sizeof(wszKLID), dwType, i = 1;
    HKEY hKey;
    UINT Flags;
    BOOL bRet = FALSE;

    /* Open registry key with preloaded layouts */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Keyboard Layout\\Preload", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        while (TRUE)
        {
            /* Read values with integer names only */
            _swprintf(wszKeyName, L"%d", i++);
            dwSize = sizeof(wszKLID);
            if (RegQueryValueExW(hKey, wszKeyName, NULL, &dwType, (LPBYTE)wszKLID, &dwSize) != ERROR_SUCCESS)
            {
                /* There is no more entries */
                break;
            }

            /* Only REG_SZ values are valid */
            if (dwType != REG_SZ || dwSize != 9 * sizeof(WCHAR) ||
                wszKLID[8] != UNICODE_NULL)
            {
                ERR("Invalid preloaded keyboard layout value\n");
                continue;
            }

            /* Load keyboard layout with given locale id */
            Flags = KLF_SUBSTITUTE_OK;
            if (i > 1)
                Flags |= KLF_NOTELLSHELL|KLF_REPLACELANG;
            else // First layout
                Flags |= KLF_ACTIVATE; // |0x40000000
            if (!LoadKeyboardLayoutW(wszKLID, Flags))
            {
                ERR("LoadKeyboardLayoutW(%ws) failed!\n", wszKLID);
                continue;
            }
            else
            {
                /* We loaded at least one layout - success */
                bRet = TRUE;
            }
        }

        /* Close the key now */
        RegCloseKey(hKey);
    }
    else
        WARN("RegOpenKeyExW(Keyboard Layout\\Preload) failed!\n");

    if (!bRet)
    {
        /* If we failed, load US keyboard layout */
        if (LoadKeyboardLayoutW(L"00000409", KLF_ACTIVATE | KLF_SUBSTITUTE_OK | KLF_REPLACELANG | KLF_SETFORPROCESS))
            bRet = TRUE;
    }

    return bRet;
}


BOOL
DisplayStatusMessage(
     IN PWLSESSION Session,
     IN HDESK hDesktop,
     IN UINT ResourceId)
{
    WCHAR StatusMsg[MAX_PATH];
    INT Length;

    if (Session->SuppressStatus)
        return TRUE;

    Length = LoadStringW(hAppInstance, ResourceId, StatusMsg, MAX_PATH);
    if (!Length)
        return FALSE;
    while (Length && StatusMsg[Length - 1] == L' ') --Length;
    if (Length && StatusMsg[Length - 1] == 0x2026) --Length;
    else if (Length >= 3 && StatusMsg[Length - 3] == L'.' &&
             StatusMsg[Length - 2] == L'.' && StatusMsg[Length - 1] == L'.')
        Length -= 3;
    while (Length && StatusMsg[Length - 1] == L' ') --Length;
    StatusMsg[Length] = L'\0';

    UNREFERENCED_PARAMETER(hDesktop);
    return WlShowStatus(Session, StatusMsg);
}


BOOL
RemoveStatusMessage(
    IN PWLSESSION Session)
{
    return WlHideStatus(Session);
}


/* Only the console session accepts the active control set. Keep this
 * native status independent of the disabled LSA registration path. */
static VOID
WlAcceptBoot(VOID)
{
    HKEY SelectKey;
    DWORD Current = 0, Type = 0, Size = sizeof(Current);
    LONG Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Select",
                                0, KEY_QUERY_VALUE, &SelectKey);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegQueryValueExW(SelectKey, L"Current", NULL, &Type,
                                 (LPBYTE)&Current, &Size);
        RegCloseKey(SelectKey);
    }
    if (Error == ERROR_SUCCESS && Type == REG_DWORD &&
        Size == sizeof(Current) && Current != 0 &&
        Current <= CM_BOOT_FLAG_MAX - CM_BOOT_FLAG_ACCEPTED)
    {
        NTSTATUS BootStatus = NtInitializeRegistry(CM_BOOT_FLAG_ACCEPTED + Current);
        if (!NT_SUCCESS(BootStatus))
            ERR("WL: Boot acceptance failed (status 0x%08lx)\n", BootStatus);
    }
    else
        ERR("WL: Invalid or unavailable SYSTEM Select Current (error %ld)\n", Error);
}


int
WINAPI
WinMain(
    IN HINSTANCE hInstance,
    IN HINSTANCE hPrevInstance,
    IN LPSTR lpCmdLine,
    IN int nShowCmd)
{
#if 0
    LSA_STRING ProcessName, PackageName;
    HANDLE LsaHandle;
    LSA_OPERATIONAL_MODE Mode;
    BOOLEAN Old;
    ULONG AuthenticationPackage;
    NTSTATUS Status;
#endif
    ULONG HardErrorResponse;
    DWORD SessionId;
    MSG Msg;
    BOOL MessageResult;

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nShowCmd);

    hAppInstance = hInstance;

    if (!ProcessIdToSessionId(GetCurrentProcessId(), &SessionId))
        return 1;

    /* The legacy boot session owns system initialization. A secondary
     * Winlogon exiting must not bugcheck the machine. */
    if (SessionId == 0)
    {
        HANDLE ServiceHandles[2] = {NULL, NULL};
        HANDLE ReadyEvent;
        BOOL Ready = FALSE;

        RtlSetProcessIsCritical(TRUE, NULL, FALSE);
        RtlSetThreadIsCritical(TRUE, NULL, FALSE);
        UpdateTcpIpInformation();
        /* Create readiness before either service starts, retaining both
         * process handles until startup has succeeded or failed. */
        ReadyEvent = CreateEventW(NULL, TRUE, FALSE, L"Global\\LSA_RPC_SERVER_ACTIVE");
        if (ReadyEvent && ResetEvent(ReadyEvent) && StartRpcServer() &&
            StartSystemProcess(L"services.exe", &ServiceHandles[0]) &&
            StartSystemProcess(L"lsass.exe", &ServiceHandles[1]))
        {
            Ready = WaitForSystemServices(ReadyEvent, ServiceHandles[0], ServiceHandles[1]);
        }
        if (ReadyEvent) CloseHandle(ReadyEvent);

        if (ServiceHandles[0]) CloseHandle(ServiceHandles[0]);
        if (ServiceHandles[1]) CloseHandle(ServiceHandles[1]);

        /* Preserve the established session-zero idle behavior after boot.
         * A service exiting during normal system shutdown is not a boot failure. */
        if (Ready)
            for (;;) SleepEx(INFINITE, FALSE);

        NtRaiseHardError(STATUS_SYSTEM_PROCESS_TERMINATED, 0, 0, NULL,
                         OptionOk, &HardErrorResponse);
        return 1;
    }

    if (!RegisterLogonProcess(GetCurrentProcessId(), TRUE))
    {
        ERR("WL: Could not register logon process\n");
        ExitProcess(1);
    }

    WLSession = (PWLSESSION)HeapAlloc(GetProcessHeap(), 0, sizeof(WLSESSION));
    if (!WLSession)
    {
        ERR("WL: Could not allocate memory for winlogon instance\n");
        ExitProcess(1);
    }

    ZeroMemory(WLSession, sizeof(WLSESSION));

    /* Initialize the dialog tracking list */

    if (!CreateWindowStationAndDesktops(WLSession))
    {
        ERR("WL: Could not create window station and desktops\n");
        ExitProcess(1);
    }

    LockWorkstation(WLSession);

    /* Load default keyboard layouts */
    if (!InitKeyboardLayouts())
    {
        ERR("WL: Could not preload keyboard layouts\n");
        ExitProcess(1);
    }

    if (!WaitForLsass())
    {
        ERR("WL: LSA readiness wait failed\n");
        return 1;
    }

    /* Init Notifications */
    InitNotifications();

    if (!WlInitializeLogonUI(WLSession))
    {
        ERR("WL: LogonUI is unavailable\n");
        ExitProcess(1);
    }

    if (WlIsConsoleAttached())
        DisplayStatusMessage(WLSession, WLSession->WinlogonDesktop, IDS_REACTOSISSTARTINGUP);

#if 0
    /* Connect to NetLogon service (lsass.exe) */
    /* Real winlogon uses "Winlogon" */
    RtlInitUnicodeString((PUNICODE_STRING)&ProcessName, L"Winlogon");
    Status = LsaRegisterLogonProcess(&ProcessName, &LsaHandle, &Mode);
    if (Status == STATUS_PORT_CONNECTION_REFUSED)
    {
        /* Add the 'SeTcbPrivilege' privilege and try again */
        Status = RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, TRUE, &Old);
        if (!NT_SUCCESS(Status))
        {
            ERR("RtlAdjustPrivilege() failed with error %lu\n", LsaNtStatusToWinError(Status));
            return 1;
        }

        Status = LsaRegisterLogonProcess(&ProcessName, &LsaHandle, &Mode);
    }

    if (!NT_SUCCESS(Status))
    {
        ERR("LsaRegisterLogonProcess() failed with error %lu\n", LsaNtStatusToWinError(Status));
        return 1;
    }

    RtlInitUnicodeString((PUNICODE_STRING)&PackageName, MICROSOFT_KERBEROS_NAME_W);
    Status = LsaLookupAuthenticationPackage(LsaHandle, &PackageName, &AuthenticationPackage);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsaLookupAuthenticationPackage() failed with error %lu\n", LsaNtStatusToWinError(Status));
        LsaDeregisterLogonProcess(LsaHandle);
        return 1;
    }
#endif

    CallNotificationDlls(WLSession, StartupHandler);

    /* Create a hidden window to get SAS notifications */
    if (!InitializeSAS(WLSession))
    {
        ERR("WL: Failed to initialize SAS\n");
        ExitProcess(2);
    }

    // DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_PREPARENETWORKCONNECTIONS);
    // DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_APPLYINGCOMPUTERSETTINGS);

    /* Display logged out screen */
    WLSession->LogonState = STATE_INIT;
    RemoveStatusMessage(WLSession);

    /* Check for pending setup */
    if (WlIsConsoleAttached() && GetSetupType() != 0)
    {
        /* Run setup and reboot when done */
        TRACE("WL: Setup mode detected\n");
        if (!RunSetup())
        {
            ERR("WL: Could not start the setup worker (error %lu)\n", GetLastError());
            MessageResult = -1;
            goto Cleanup;
        }
    }
    else if (WlIsConsoleAttached())
    {
        if (!PostMessageW(WLSession->SASWindow, WLX_WM_SAS, WLX_SAS_TYPE_CTRL_ALT_DEL, 0))
        {
            ERR("WL: Could not queue initial SAS (error %lu)\n", GetLastError());
            MessageResult = -1;
            goto Cleanup;
        }
    }
    else
    {
        WLSession->ConsoleDetached = TRUE;
        WLSession->LogonState = STATE_LOGGED_OFF;
    }

    /* Accept the control set only after successfully scheduling the initial
     * setup or logon action for the attached console. */
    if (WlIsConsoleAttached())
        WlAcceptBoot();

    /* GetMessage returns -1 on failure; never dispatch an invalid MSG.
     * A secondary Winlogon must be allowed to leave when its SAS loop ends. */
    while ((MessageResult = GetMessageW(&Msg, NULL, 0, 0)) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }

    if (MessageResult == -1)
        ERR("WL: SAS message loop failed (error %lu)\n", GetLastError());

Cleanup:
    WlCancelLogonUI(WLSession);
    WlHideStatus(WLSession);
    WlClearPasswordChange(WLSession);
    UninitializeSAS(WLSession);
    CleanupNotifications();
    RegisterLogonProcess(GetCurrentProcessId(), FALSE);

    /* Worker threads may still hold the session object, so let process
     * termination reclaim it rather than releasing it under them. */
    return (MessageResult == -1) ? 1 : (int)Msg.wParam;
}
