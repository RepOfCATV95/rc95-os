/*
 * PROJECT:     CATV 95 Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Native Win32 SetupAPI loose-file queue adapters
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *              Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#include "rc95sup_header.h"

/*
 * Keep device paths in the Win32 GLOBALROOT namespace, rather than using
 * drive letter aliases. In particular, the upgrade filter and rollback
 * snapshots must see the same destination as the native WIM extractor.
 */
static BOOL
QueuePathToWin32(PCWSTR Path, PWSTR Buffer, SIZE_T Capacity)
{
    if (!Path || !*Path)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!_wcsnicmp(Path, L"\\Device\\", 8))
    {
        if (FAILED(StringCchPrintfW(Buffer, Capacity, L"\\\\?\\GLOBALROOT%s", Path)))
        {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
        return TRUE;
    }

    if (!ConvertNtPathToWin32Path(&SetupData.MappingList, Buffer, (DWORD)Capacity, Path))
    {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return FALSE;
    }

    return TRUE;
}

/* SETUP* API COMPATIBILITY FUNCTIONS ****************************************/

/* The callback ABI retains SourceCabinet, but installation archives are WIM-only. */
BOOL
WINAPI
SpFileQueueCopy_NtToWin32(
    IN HSPFILEQ QueueHandle,
    IN PCWSTR SourceRootPath,
    IN PCWSTR SourcePath OPTIONAL,
    IN PCWSTR SourceFileName,
    IN PCWSTR SourceDescription OPTIONAL,
    IN PCWSTR SourceCabinet OPTIONAL,
    IN PCWSTR SourceTagFile OPTIONAL,
    IN PCWSTR TargetDirectory,
    IN PCWSTR TargetFileName OPTIONAL,
    IN ULONG CopyStyle)
{
    WCHAR Win32SourceRootPath[MAX_PATH];
    WCHAR Win32TargetDirectory[MAX_PATH];

    if (SourceCabinet && *SourceCabinet)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!QueuePathToWin32(SourceRootPath, Win32SourceRootPath, _countof(Win32SourceRootPath)) ||
        !QueuePathToWin32(TargetDirectory, Win32TargetDirectory, _countof(Win32TargetDirectory)))
        return FALSE;

    /* Copy loose files without any compressed-file or cabinet fallback. */
    return SetupQueueCopyW(QueueHandle,
                           Win32SourceRootPath,
                           SourcePath,
                           SourceFileName,
                           SourceDescription,
                           SourceTagFile,
                           Win32TargetDirectory,
                           TargetFileName,
                           CopyStyle | SP_COPY_NODECOMP);
}

BOOL
WINAPI
SpFileQueueDelete_NtToWin32(
    IN HSPFILEQ QueueHandle,
    IN PCWSTR PathPart1,
    IN PCWSTR PathPart2 OPTIONAL)
{
    WCHAR Win32PathPart1[MAX_PATH];

    /*
     * SpFileQueueDelete is called within setuplib with NT paths, however
     * the Win32 SetupQueueDeleteW API only takes Win32 paths. We therefore
     * map the NT path to Win32 path and then call the Win32 API.
     */
    if (!QueuePathToWin32(PathPart1, Win32PathPart1, _countof(Win32PathPart1)))
    {
        return FALSE;
    }
    /* PathPart2 is appended to PathPart1 by the SetupApi function */

    return SetupQueueDeleteW(QueueHandle, Win32PathPart1, PathPart2);
}

BOOL
WINAPI
SpFileQueueRename_NtToWin32(
    IN HSPFILEQ QueueHandle,
    IN PCWSTR SourcePath,
    IN PCWSTR SourceFileName OPTIONAL,
    IN PCWSTR TargetPath OPTIONAL,
    IN PCWSTR TargetFileName)
{
    WCHAR Win32SourcePath[MAX_PATH];
    WCHAR Win32TargetPath[MAX_PATH];

    /*
     * SpFileQueueRename is called within setuplib with NT paths, however
     * the Win32 SetupQueueRenameW API only takes Win32 paths. We therefore
     * map the NT path to Win32 path and then call the Win32 API.
     */
    if (!QueuePathToWin32(SourcePath, Win32SourcePath, _countof(Win32SourcePath)))
    {
        return FALSE;
    }
    /* SourceFileName is appended to SourcePath by the SetupApi function */

    if (TargetPath)
    {
        if (!QueuePathToWin32(TargetPath, Win32TargetPath, _countof(Win32TargetPath)))
        {
            return FALSE;
        }
    }
    /* TargetFileName is appended to TargetPath by the SetupApi function */

    return SetupQueueRenameW(QueueHandle,
                             Win32SourcePath,
                             SourceFileName,
                             TargetPath ? Win32TargetPath : NULL,
                             TargetFileName);
}


/* GLOBALS *******************************************************************/

SPFILE_EXPORTS SpFileExports =
{
    SetupOpenFileQueue,
    SetupCloseFileQueue,
    SpFileQueueCopy_NtToWin32,
    SpFileQueueDelete_NtToWin32,
    SpFileQueueRename_NtToWin32,
    SetupCommitFileQueueW
};

/* EOF */
