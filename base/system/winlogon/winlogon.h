/*
 *  ReactOS kernel
 *  Copyright (C) 2003 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/* COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS winlogon
 * FILE:            base/system/winlogon/winlogon.h
 * PURPOSE:         Winlogon
 * PROGRAMMER:
 */

#ifndef __WINLOGON_MAIN_H__
#define __WINLOGON_MAIN_H__

#define USE_GETLASTINPUTINFO


#include <stdarg.h>

/* PSDK/NDK Headers */
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winwlx.h> /* Existing SAS and notification constants only. */
#include <reactos/logon/credentialprovider.h>
#include <ndk/rtlfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/kefuncs.h>
#include <strsafe.h>

/* PSEH for SEH Support */
#include <pseh/pseh2.h>

#include <undocuser.h>
#include <undocmpr.h>

BOOL
WINAPI
SetWindowStationUser(
    IN HWINSTA hWindowStation,
    IN PLUID pluid,
    IN PSID psid OPTIONAL,
    IN DWORD size);

#include <wine/debug.h>
WINE_DEFAULT_DEBUG_CHANNEL(winlogon);

#include "resource.h"

/*
 * The picture Microsoft is trying to paint here
 * (https://learn.microsoft.com/en-us/windows/win32/secauthn/winlogon-states)
 * about the Winlogon states is a little too simple.
 *
 * The real picture should look more like this:
 *
 * STATE_INIT
 *    Initial state. Required for session initialization. After initialization,
 *    the state will automatically change to STATE_LOGGED_OFF.
 *
 * STATE_LOGGED_OFF
 *    User is logged off. Winlogon shows the "Press Ctrl-Alt-Del for logon"
 *    dialog. The state changes to STATE_LOGGED_OFF_SAS when the user presses
 *    "Ctrl-Alt-Del". If DisableCAD is true, the state will automatically
 *    change to STATE_LOGGED_OFF_SAS without showing the dialog.
 *
 * STATE_LOGGED_OFF_SAS
 *    State shows the logon dialog. Entering the right credentials and pressing
 *    "OK" changes the state to STATE_LOGGED_ON. Pressing "Cancel" or a timeout
 *    changes the state back to STATE_LOGGED_OFF.
 *
 * STATE_LOGGED_ON
 *    User is logged on. Winlogon does not show any dialog. Pressing
 *    "Ctrl-Alt-Del" changes the state to STATE_LOGGED_ON_SAS and user
 *    inactivity changes the state to STATE_SCREENSAVER.
 *
 * STATE_LOGGED_ON_SAS
 *    Winlogon shows the security dialog. Pressing "Cancel" or "Task Manager"
 *    or a timeout change the state back to STATE_LOGGED_ON. Pressing "Change
 *    Password" does not change the state, because the security dialog is still
 *    visible behind the change password dialog. Pressing "Log off" changes the
 *    state to STATE_LOGGING_OFF. Pressing "Lock Computer" changes the state to
 *    STATE_LOCKED. Pressing "Shutdown" changes the state to
 *    STATE_SHUTTING_DOWN.
 *
 * STATE_LOCKED
 *    Winlogon shows the locked message dialog. When the user presses "Ctrl-
 *    Alt-Del" the state changes to STATE_LOCKED_SAS. If DisableCAD is true,
 *    the state will automatically change to STATE_LOCKED_SAS without showing
 *    the dialog.
 *
 * STATE_LOCKED_SAS
 *    Winlogon shows the unlock dialog. Pressing "Cancel" or a timeout will
 *    change the state back to STATE_LOCKED. Entering the right credentials and
 *    pressing "OK" unlocks the computer and changes the state to
 *    STATE_LOGGED_ON.
 *
 * STATE_LOGGING_OFF
 *    Winlogon shows the logoff dialog. Pressing "Cancel" or a timeout changes
 *    the state back to STATE_LOGGED_ON_SAS. Pressing "OK" logs off the user
 *    and changes the state to STATE_LOGGED_OFF.
 *
 * STATE_SHUTTING_DOWN
 *    Winlogon shows the shutdown dialog. Pressing "Cancel" or a timeout will
 *    change the state back to STATE_LOGGED_ON_SAS. Pressing "OK" will change
 *    the state to STATE_SHUT_DOWN.
 *
 * STATE_SHUT_DOWN
 *    Terminates Winlogon and initiates shut-down.
 *
 * STATE_SCREENSAVER
 *    Winlogon runs the screen saver. Upon user activity, the screensaver
 *    terminates and the state changes back to STATE_LOGGED_ON if the secure
 *    screen saver option is off. Otherwise, the state changes to STATE_LOCKED.
 */
typedef enum _LOGON_STATE
{
    STATE_INIT,
    STATE_LOGGED_OFF,
    STATE_LOGGED_OFF_SAS,
    STATE_LOGGED_ON,
    STATE_LOGGED_ON_SAS,
    STATE_LOCKED,
    STATE_LOCKED_SAS,
    STATE_LOGGING_OFF,     // not used yet
    STATE_SHUTTING_DOWN,   // not used yet
    STATE_SHUT_DOWN,       // not used yet
    STATE_SCREENSAVER      // not used yet
} LOGON_STATE, *PLOGON_STATE;

#define LockWorkstation(Session)
#define UnlockWorkstation(Session)

typedef struct _WLSESSION
{
    HANDLE LogonUiProcess;
    HANDLE LogonUiPipe;
    HANDLE StatusUiProcess;
    DWORD LogonUiScenario;
    DWORD LogonUiStarted;
    DWORD PasswordChangeOrigin;
    WCHAR PasswordChangeUser[RC95_CP_TEXT_MAX];
    WCHAR PasswordChangeDomain[RC95_CP_TEXT_MAX];
    BOOL ConsoleDetached;
    BOOL RequireCAD;
    BOOL SuppressStatus;
    BOOL TaskManHotkey;
    BOOL LockWkStaHotkey;
    BOOL UtilManHotkey;
    HWND SASWindow;
    HWINSTA InteractiveWindowStation;
    PWSTR InteractiveWindowStationName;
    PWSTR UserName;
    PWSTR Domain;
    HDESK ApplicationDesktop;
    HDESK WinlogonDesktop;
    HDESK ScreenSaverDesktop;
    LUID LogonId;
    HANDLE UserToken;
    HANDLE hProfileInfo;
    LOGON_STATE LogonState;
    LARGE_INTEGER LastLogon;

    /* Screen-saver informations */
#ifndef USE_GETLASTINPUTINFO
    HHOOK KeyboardHook;
    HHOOK MouseHook;
#endif
    HANDLE hEndOfScreenSaverThread;
    HANDLE hScreenSaverParametersChanged;
    HANDLE hUserActivity;
    HANDLE hEndOfScreenSaver;
#ifndef USE_GETLASTINPUTINFO
    DWORD LastActivity;
#endif

} WLSESSION, *PWLSESSION;

typedef enum _NOTIFICATION_TYPE
{
    LogonHandler,
    LogoffHandler,
    LockHandler,
    UnlockHandler,
    StartupHandler,
    ShutdownHandler,
    StartScreenSaverHandler,
    StopScreenSaverHandler,
    DisconnectHandler,
    ReconnectHandler,
    StartShellHandler,
    PostShellHandler,
    LastHandler
} NOTIFICATION_TYPE, *PNOTIFICATION_TYPE;

extern HINSTANCE hAppInstance;
extern PWLSESSION WLSession;

#define WLX_LOGGINGOFF(wlxAction) \
  (((wlxAction) == WLX_SAS_ACTION_LOGOFF) || \
   ((wlxAction) == WLX_SAS_ACTION_FORCE_LOGOFF))

#define WLX_SHUTTINGDOWN(wlxAction) \
  (((wlxAction) == WLX_SAS_ACTION_SHUTDOWN) || \
   ((wlxAction) == WLX_SAS_ACTION_SHUTDOWN_POWER_OFF) || \
   ((wlxAction) == WLX_SAS_ACTION_SHUTDOWN_REBOOT))

#define WLX_SUSPENDING(wlxAction) \
  (((wlxAction) == WLX_SAS_ACTION_SHUTDOWN_SLEEP)  || \
   ((wlxAction) == WLX_SAS_ACTION_SHUTDOWN_SLEEP2) || \
   ((wlxAction) == WLX_SAS_ACTION_SHUTDOWN_HIBERNATE))

FORCEINLINE
VOID
SetLogonTimestamp(
    _Inout_ PWLSESSION Session)
{
    NtQuerySystemTime(&Session->LastLogon);
}

FORCEINLINE
BOOL
IsFirstLogon(
    _In_ PWLSESSION Session)
{
    /* The WLSESSION::LastLogon is initialized to 0 so this is OK */
    return (Session->LastLogon.QuadPart == 0);
}

/* environment.c */
BOOL
CreateUserEnvironment(IN PWLSESSION Session);

/* notify.c */
BOOL
InitNotifications(VOID);

VOID
CleanupNotifications(VOID);

VOID
CallNotificationDlls(
    PWLSESSION pSession,
    NOTIFICATION_TYPE Type);

/* rpcserver.c */
BOOL
StartRpcServer(VOID);

/* sas.c */
extern LUID LuidNone;

BOOL
SetDefaultLanguage(IN PWLSESSION Session);

NTSTATUS
HandleShutdown(IN OUT PWLSESSION Session,
               IN DWORD wlxAction);

BOOL
InitializeSAS(IN OUT PWLSESSION Session);

VOID
UninitializeSAS(IN OUT PWLSESSION Session);

/* screensaver.c */
BOOL
InitializeScreenSaver(IN OUT PWLSESSION Session);

VOID
StartScreenSaver(IN PWLSESSION Session);

/* security.c */
PSECURITY_DESCRIPTOR
ConvertToSelfRelative(
    _In_ PSECURITY_DESCRIPTOR AbsoluteSd);

BOOL
CreateWinstaSecurity(
    _Out_ PSECURITY_DESCRIPTOR *WinstaSd);

BOOL
CreateApplicationDesktopSecurity(
    _Out_ PSECURITY_DESCRIPTOR *ApplicationDesktopSd);

BOOL
CreateWinlogonDesktopSecurity(
    _Out_ PSECURITY_DESCRIPTOR *WinlogonDesktopSd);

BOOL
CreateScreenSaverSecurity(
    _Out_ PSECURITY_DESCRIPTOR *ScreenSaverDesktopSd);

BOOL
AllowWinstaAccessToUser(
    _In_ HWINSTA WinSta,
    _In_ PSID LogonSid);

BOOL
AllowDesktopAccessToUser(
    _In_ HDESK Desktop,
    _In_ PSID LogonSid);

BOOL
AllowAccessOnSession(
    _In_ PWLSESSION Session);

/* setup.c */
DWORD
GetSetupType(VOID);

BOOL
RunSetup(VOID);

/* shutdown.h */
DWORD
TerminateSystemShutdown(VOID);

DWORD
StartSystemShutdown(
    IN PUNICODE_STRING pMessage,
    IN ULONG dwTimeout,
    IN BOOLEAN bForceAppsClosed,
    IN BOOLEAN bRebootAfterShutdown,
    IN ULONG dwReason);

/* winlogon.c */
PWSTR
WlStrDup(
    _In_opt_ PCWSTR String);

BOOL
PlaySoundRoutine(IN LPCWSTR FileName,
                 IN UINT Logon,
                 IN UINT Flags);

BOOL
DisplayStatusMessage(IN PWLSESSION Session,
                     IN HDESK hDesktop,
                     IN UINT ResourceId);

BOOL
RemoveStatusMessage(IN PWLSESSION Session);

/* desktop.c */
BOOL CreateWindowStationAndDesktops(PWLSESSION Session);

/* credential.c */
BOOL WlInitializeLogonUI(PWLSESSION Session);
#define WL_UI_DEFAULT 0
#define WL_UI_RETRY 1
#define WL_UI_PASSWORD_CHANGED 2
BOOL WlIsConsoleAttached(VOID);
BOOL WlStartLogonUI(PWLSESSION Session, DWORD Scenario, DWORD Presentation);
BOOL WlPollLogonUI(PWLSESSION Session, RC95_CP_PACKET *Packet);
VOID WlCancelLogonUI(PWLSESSION Session);
BOOL WlShowStatus(PWLSESSION Session, PCWSTR Text);
BOOL WlHideStatus(PWLSESSION Session);
DWORD WlAuthenticate(PWLSESSION Session, RC95_CP_PACKET *Packet, BOOL Unlock);
BOOL WlPreparePasswordChange(PWLSESSION Session);
VOID WlClearPasswordChange(PWLSESSION Session);
DWORD WlChangePassword(PWLSESSION Session, RC95_CP_PACKET *Packet);
BOOL WlSwitchUser(PWLSESSION Session, const RC95_CP_PACKET *Selection);
BOOL WlStartUserProcess(PWLSESSION Session, PWSTR Command, PVOID Environment);
BOOL WlStartUserinit(PWLSESSION Session, PVOID Environment);
BOOL WlSecureScreenSaver(PWLSESSION Session);
VOID WlShowNotice(PWLSESSION Session, BOOL Locked);

#endif /* __WINLOGON_MAIN_H__ */
