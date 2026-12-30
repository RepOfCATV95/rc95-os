/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/environment.c
 * PURPOSE:         User environment routines
 * PROGRAMMERS:     Thomas Weidenmueller (w3seek@users.sourceforge.net)
 *                  Hervé Poussineau (hpoussin@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

/* GLOBALS ******************************************************************/

static const struct
{
    PCWSTR pszVariable;
    PCWSTR pszShellFolder;
} AppDataVariables[] =
{
    {L"APPDATA",      L"AppData"},
    {L"LOCALAPPDATA", L"Local AppData"},
};


/* FUNCTIONS ****************************************************************/

static
VOID
BuildVolatileEnvironment(
    IN PWLSESSION Session,
    IN HKEY hKeyCurrentUser)
{
    WCHAR szPath[MAX_PATH + 1];
    WCHAR szEnvValue[1024];
    DWORD dwDisp;
    LONG lError;
    HKEY hKeyVolatileEnv;
    HKEY hKeyShellFolders;
    DWORD dwType;
    DWORD dwSize;

    /* Create the 'Volatile Environment' key */
    lError = RegCreateKeyExW(hKeyCurrentUser,
                             L"Volatile Environment",
                             0,
                             NULL,
                             REG_OPTION_VOLATILE,
                             KEY_WRITE,
                             NULL,
                             &hKeyVolatileEnv,
                             &dwDisp);
    if (lError != ERROR_SUCCESS)
    {
        WARN("WL: RegCreateKeyExW() failed to create the volatile environment key (Error: %ld)\n", lError);
        return;
    }

    /* The authenticated domain is the local logon server for the built-in provider. */
    if (Session->Domain &&
        SUCCEEDED(StringCchPrintfW(szEnvValue, ARRAYSIZE(szEnvValue), L"\\\\%s", Session->Domain)))
        RegSetValueExW(hKeyVolatileEnv, L"LOGONSERVER", 0, REG_SZ,
                       (LPBYTE)szEnvValue, (wcslen(szEnvValue) + 1) * sizeof(WCHAR));

    /* Set the 'APPDATA' and 'LOCALAPPDATA' environment variables */
    lError = RegOpenKeyExW(hKeyCurrentUser,
                           L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                           0,
                           KEY_READ,
                           &hKeyShellFolders);
    if (lError == ERROR_SUCCESS)
    {
        ULONG i;

        for (i = 0; i < ARRAYSIZE(AppDataVariables); i++)
        {
            dwSize = (MAX_PATH + 1) * sizeof(WCHAR);
            lError = RegQueryValueExW(hKeyShellFolders,
                                      AppDataVariables[i].pszShellFolder,
                                      NULL,
                                      &dwType,
                                      (LPBYTE)szPath,
                                      &dwSize);
            if (lError != ERROR_SUCCESS)
            {
                WARN("WL: No '%S' shell folder (Error: %ld)\n",
                     AppDataVariables[i].pszShellFolder, lError);
                continue;
            }

            TRACE("%S path: %S\n", AppDataVariables[i].pszVariable, szPath);
            RegSetValueExW(hKeyVolatileEnv,
                           AppDataVariables[i].pszVariable,
                           0,
                           REG_SZ,
                           (LPBYTE)szPath,
                           (wcslen(szPath) + 1) * sizeof(WCHAR));
        }

        RegCloseKey(hKeyShellFolders);
    }

    RegCloseKey(hKeyVolatileEnv);
}


BOOL
CreateUserEnvironment(
    IN PWLSESSION Session)
{
    HKEY hKeyCurrentUser;
    LONG lError;

    TRACE("WL: CreateUserEnvironment called\n");

    /* Impersonate the new user */
    if (!ImpersonateLoggedOnUser(Session->UserToken))
    {
        ERR("ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return FALSE;
    }

    /* Open the new user HKCU key */
    lError = RegOpenCurrentUser(KEY_CREATE_SUB_KEY,
                                &hKeyCurrentUser);
    if (lError == ERROR_SUCCESS)
    {
        BuildVolatileEnvironment(Session,
                                 hKeyCurrentUser);
        RegCloseKey(hKeyCurrentUser);
    }

    /* Revert the impersonation */
    RevertToSelf();

    TRACE("WL: CreateUserEnvironment done\n");

    return TRUE;
}
