/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS GUI/console setup
 * FILE:            base/setup/setup/setup.c
 * PURPOSE:         Second stage setup
 * PROGRAMMER:      Eric Kohl
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wchar.h>

#define NDEBUG
#include <debug.h>

typedef INT (WINAPI *PINSTALL_REACTOS)(INT argc, WCHAR** argv);

/* FUNCTIONS ****************************************************************/

static
INT
RunInstallReactOS(INT argc, WCHAR* argv[])
{
    INT RetVal;
    HMODULE hDll;
    PINSTALL_REACTOS InstallReactOS;

    hDll = LoadLibraryW(L"syssetup.dll");
    if (hDll == NULL)
    {
        RetVal = GetLastError();
        DPRINT1("Failed to load 'syssetup.dll' (error %ld)!\n", RetVal);
        return RetVal ? RetVal : ERROR_MOD_NOT_FOUND;
    }

    /* Call the standard Windows-compatible export */
    InstallReactOS = (PINSTALL_REACTOS)GetProcAddress(hDll, "InstallWindowsNt");
    if (InstallReactOS == NULL)
    {
        RetVal = GetLastError();
        DPRINT1("Failed to resolve 'InstallWindowsNt' (error %ld)!\n", RetVal);
        if (!RetVal)
            RetVal = ERROR_PROC_NOT_FOUND;
    }
    else
    {
        RetVal = InstallReactOS(argc, argv);
    }

    FreeLibrary(hDll);
    return RetVal;
}

/* Called from wmainCRTStartup */
INT wmain(INT argc, WCHAR* argv[])
{
    INT i;

    if (argc <= 1 || argv == NULL)
        return ERROR_INVALID_PARAMETER;

    /* Parse argv rather than looking for a dash in the raw command line:
     * the executable's own path may contain dashes or quoted arguments. */
    for (i = 1; i < argc; ++i)
    {
        PCWSTR Option = argv[i];
        if (Option == NULL || Option[0] == L'\0')
            continue;

        if (Option[0] == L'-' || Option[0] == L'/')
            ++Option;

        if (_wcsicmp(Option, L"newsetup") == 0 ||
            _wcsicmp(Option, L"mini") == 0)
        {
            return RunInstallReactOS(argc, argv);
        }
    }

    DPRINT1("No supported setup option specified\n");
    return ERROR_INVALID_PARAMETER;
}

/* EOF */
