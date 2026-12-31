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

static
VOID
UpdateTcpIpInformation(VOID)
{
    LONG lError;
    HKEY hKey = NULL;
    DWORD dwType, dwSize;
    PWSTR pszBuffer;
    WCHAR szBuffer[128] = L"";

    lError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                           L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",
                           0,
                           KEY_QUERY_VALUE | KEY_SET_VALUE,
                           &hKey);
    if (lError != ERROR_SUCCESS)
    {
        ERR("WL: RegOpenKeyExW(\"HKLM\\System\\CurrentControlSet\\Services\\Tcpip\\Parameters\") failed (error %lu)\n", lError);
        return;
    }

    /*
     * Read the "NV Hostname" value and copy it into the "Hostname" value.
     */

    pszBuffer = szBuffer;
    dwSize = ARRAYSIZE(szBuffer);

    lError = RegQueryValueExW(hKey,
                              L"NV Hostname",
                              NULL,
                              &dwType,
                              (LPBYTE)pszBuffer,
                              &dwSize);
    if (((lError == ERROR_INSUFFICIENT_BUFFER) || (lError == ERROR_MORE_DATA)) && (dwType == REG_SZ))
    {
        pszBuffer = HeapAlloc(GetProcessHeap(), 0, dwSize);
        if (pszBuffer)
        {
            lError = RegQueryValueExW(hKey,
                                      L"NV Hostname",
                                      NULL,
                                      &dwType,
                                      (LPBYTE)pszBuffer,
                                      &dwSize);
        }
        else
        {
            ERR("WL: Could not reallocate memory for pszBuffer\n");
            goto Quit;
        }
    }
    if ((lError == ERROR_SUCCESS) && (dwType == REG_SZ))
    {
        TRACE("NV Hostname is '%S'.\n", pszBuffer);

        lError = RegSetValueExW(hKey,
                                L"Hostname",
                                0,
                                REG_SZ,
                                (LPBYTE)pszBuffer,
                                dwSize);
        if (lError != ERROR_SUCCESS)
            ERR("WL: RegSetValueExW(\"Hostname\") failed (error %lu)\n", lError);
    }

    /*
     * Read the "NV Domain" value and copy it into the "Domain" value.
     */

    // pszBuffer = szBuffer;
    // dwSize = ARRAYSIZE(szBuffer);

    lError = RegQueryValueExW(hKey,
                              L"NV Domain",
                              NULL,
                              &dwType,
                              (LPBYTE)pszBuffer,
                              &dwSize);
    if (((lError == ERROR_INSUFFICIENT_BUFFER) || (lError == ERROR_MORE_DATA)) && (dwType == REG_SZ))
    {
        if (pszBuffer != szBuffer)
        {
            PWSTR pszNewBuffer;
            pszNewBuffer = HeapReAlloc(GetProcessHeap(), 0, pszBuffer, dwSize);
            if (pszNewBuffer)
            {
                pszBuffer = pszNewBuffer;
            }
            else
            {
                HeapFree(GetProcessHeap(), 0, pszBuffer);
                pszBuffer = NULL;
            }
        }
        else
        {
            pszBuffer = HeapAlloc(GetProcessHeap(), 0, dwSize);
        }
        if (pszBuffer)
        {
            lError = RegQueryValueExW(hKey,
                                      L"NV Domain",
                                      NULL,
                                      &dwType,
                                      (LPBYTE)pszBuffer,
                                      &dwSize);
        }
        else
        {
            ERR("WL: Could not reallocate memory for pszBuffer\n");
            goto Quit;
        }
    }
    if ((lError == ERROR_SUCCESS) && (dwType == REG_SZ))
    {
        TRACE("NV Domain is '%S'.\n", pszBuffer);

        lError = RegSetValueExW(hKey,
                                L"Domain",
                                0,
                                REG_SZ,
                                (LPBYTE)pszBuffer,
                                dwSize);
        if (lError != ERROR_SUCCESS)
            ERR("WL: RegSetValueExW(\"Domain\") failed (error %lu)\n", lError);
    }

    if (pszBuffer != szBuffer)
        HeapFree(GetProcessHeap(), 0, pszBuffer);

Quit:
    RegCloseKey(hKey);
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
            if (RegQueryValueExW(hKey, wszKeyName, NULL, &dwType, (LPBYTE)wszKLID, &dwSize) != ERROR_SUCCESS)
            {
                /* There is no more entries */
                break;
            }

            /* Only REG_SZ values are valid */
            if (dwType != REG_SZ)
            {
                ERR("Wrong type: %ws!\n", wszKLID);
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

    if (Session->SuppressStatus)
        return TRUE;

    if (LoadStringW(hAppInstance, ResourceId, StatusMsg, MAX_PATH) == 0)
        return FALSE;

    UNREFERENCED_PARAMETER(hDesktop);
    return WlShowStatus(Session, StatusMsg);
}


BOOL
RemoveStatusMessage(
    IN PWLSESSION Session)
{
    return WlHideStatus(Session);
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
        if (ReadyEvent && StartRpcServer() &&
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

    if (WlIsConsoleAttached())
        NtInitializeRegistry(CM_BOOT_FLAG_ACCEPTED | 1);

    /* Check for pending setup */
    if (WlIsConsoleAttached() && GetSetupType() != 0)
    {
        /* Run setup and reboot when done */
        TRACE("WL: Setup mode detected\n");
        if (!RunSetup())
            ERR("WL: Could not start the setup worker (error %lu)\n", GetLastError());
    }
    else if (WlIsConsoleAttached())
    {
        PostMessageW(WLSession->SASWindow, WLX_WM_SAS, WLX_SAS_TYPE_CTRL_ALT_DEL, 0);
    }
    else
    {
        WLSession->ConsoleDetached = TRUE;
        WLSession->LogonState = STATE_LOGGED_OFF;
    }

    /* GetMessage returns -1 on failure; never dispatch an invalid MSG.
     * A secondary Winlogon must be allowed to leave when its SAS loop ends. */
    while ((MessageResult = GetMessageW(&Msg, NULL, 0, 0)) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }

    if (MessageResult == -1)
        ERR("WL: SAS message loop failed (error %lu)\n", GetLastError());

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
