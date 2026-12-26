/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WIM installation and loose-file queue preparation
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *              Hervé Poussineau (hpoussin@reactos.org)
 *              Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include "filesup.h"
#include "infsupp.h"

#include "setuplib.h" // HACK for USETUP_DATA

#include "install.h"
#include "utils/wimoperator.h"

#define NDEBUG
#include <debug.h>


/* FUNCTIONS ****************************************************************/

static BOOL
LookupDirectoryById(
    IN HINF InfHandle,
    IN OUT PINFCONTEXT InfContext,
    IN PCWSTR DirId,
    OUT PCWSTR* pDirectory)
{
    BOOL Success;

    // ReactOS-specific
    Success = SpInfFindFirstLine(InfHandle, L"Directories", DirId, InfContext);
    if (!Success)
    {
        // Windows-compatible
        Success = SpInfFindFirstLine(InfHandle, L"WinntDirectories", DirId, InfContext);
        if (!Success)
            DPRINT1("SpInfFindFirstLine() failed\n");
    }
    if (Success)
    {
        Success = INF_GetData(InfContext, NULL, pDirectory);
        if (!Success)
            DPRINT1("INF_GetData() failed\n");
    }

    if (!Success)
        DPRINT1("LookupDirectoryById(%S) - directory not found!\n", DirId);

    return Success;
}

/*
 * Note: Modeled after SetupGetSourceFileLocation(), SetupGetSourceInfo()
 * and SetupGetTargetPath() APIs.
 * Technically the target path is the same for a given file section,
 * but here we try to remove this constraint.
 *
 * TXTSETUP.SIF entries syntax explained at:
 * https://msfn.org/board/topic/125480-txtsetupsif-syntax/
 */
static NTSTATUS
GetSourceFileAndTargetLocation(
    IN HINF InfHandle,
    IN PINFCONTEXT InfContext OPTIONAL,
    IN PCWSTR SourceFileName OPTIONAL,
    OUT PCWSTR* pSourceRootPath,
    OUT PCWSTR* pSourcePath,
    OUT PCWSTR* pTargetDirectory,
    OUT PCWSTR* pTargetFileName)
{
    BOOL Success;
    INFCONTEXT FileContext;
    INFCONTEXT DirContext;
    PCWSTR SourceRootDirId;
    PCWSTR SourceRootDir;
    PCWSTR SourceRelativePath;
    PCWSTR TargetDirId;
    PCWSTR TargetDir;
    PCWSTR TargetFileName;

    /* Either InfContext or SourceFileName must be specified */
    if (!InfContext && !SourceFileName)
        return STATUS_INVALID_PARAMETER;

    /* InfContext to a file was not given, retrieve one corresponding to SourceFileName */
    if (!InfContext)
    {
        /* Search for the SourceDisksFiles section */

        /* Search in the optional platform-specific first (currently hardcoded; make it runtime-dependent?) */
        Success = SpInfFindFirstLine(InfHandle, L"SourceDisksFiles." INF_ARCH, SourceFileName, &FileContext);
        if (!Success)
        {
            /* Search in the global section */
            Success = SpInfFindFirstLine(InfHandle, L"SourceDisksFiles", SourceFileName, &FileContext);
        }
        if (!Success)
        {
            // pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
            // if (pSetupData->ErrorRoutine)
                // pSetupData->ErrorRoutine(pSetupData, SectionName);
            return STATUS_NOT_FOUND;
        }
        InfContext = &FileContext;
    }
    // else, InfContext != NULL and ignore SourceFileName (that may or may not be == NULL).

    /*
     * Getting Source File Location -- SetupGetSourceFileLocation()
     */

    /* Get source root directory id */
    if (!INF_GetDataField(InfContext, 1, &SourceRootDirId))
    {
        /* FIXME: Handle error! */
        DPRINT1("INF_GetData() failed\n");
        return STATUS_NOT_FOUND;
    }

    /* Lookup source root directory -- SetupGetSourceInfo() */
    /* Search in the optional platform-specific first (currently hardcoded; make it runtime-dependent?) */
    Success = SpInfFindFirstLine(InfHandle, L"SourceDisksNames." INF_ARCH, SourceRootDirId, &DirContext);
    if (!Success)
    {
        /* Search in the global section */
        Success = SpInfFindFirstLine(InfHandle, L"SourceDisksNames", SourceRootDirId, &DirContext);
        if (!Success)
            DPRINT1("SpInfFindFirstLine(\"SourceDisksNames\", \"%S\") failed\n", SourceRootDirId);
    }
    INF_FreeData(SourceRootDirId);
    if (!Success)
    {
        /* FIXME: Handle error! */
        // pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
        // if (pSetupData->ErrorRoutine)
            // pSetupData->ErrorRoutine(pSetupData, SectionName);
        return STATUS_NOT_FOUND;
    }
    if (!INF_GetDataField(&DirContext, 4, &SourceRootDir))
    {
        /* FIXME: Handle error! */
        DPRINT1("INF_GetData() failed\n");
        return STATUS_NOT_FOUND;
    }

    /* Get optional source relative directory */
    if (!INF_GetDataField(InfContext, 2, &SourceRelativePath))
    {
        SourceRelativePath = NULL;
    }
    else if (!*SourceRelativePath)
    {
        INF_FreeData(SourceRelativePath);
        SourceRelativePath = NULL;
    }
    if (!SourceRelativePath)
    {
        /* Use WinPE directory instead */
        if (INF_GetDataField(InfContext, 13, &TargetDirId))
        {
            /* Lookup directory */
            Success = LookupDirectoryById(InfHandle, &DirContext, TargetDirId, &SourceRelativePath);
            INF_FreeData(TargetDirId);
            if (!Success)
            {
                SourceRelativePath = NULL;
            }
            else if (!*SourceRelativePath)
            {
                INF_FreeData(SourceRelativePath);
                SourceRelativePath = NULL;
            }
        }
    }

    /*
     * Getting Target File Location -- SetupGetTargetPath()
     */

    /* Get target directory id */
    if (!INF_GetDataField(InfContext, 8, &TargetDirId))
    {
        /* FIXME: Handle error! */
        DPRINT1("INF_GetData() failed\n");
        INF_FreeData(SourceRelativePath);
        INF_FreeData(SourceRootDir);
        return STATUS_NOT_FOUND;
    }

    /* Lookup target directory */
    Success = LookupDirectoryById(InfHandle, &DirContext, TargetDirId, &TargetDir);
    INF_FreeData(TargetDirId);
    if (!Success)
    {
        /* FIXME: Handle error! */
        INF_FreeData(SourceRelativePath);
        INF_FreeData(SourceRootDir);
        return STATUS_NOT_FOUND;
    }

    /* Get optional target file name */
    if (!INF_GetDataField(InfContext, 11, &TargetFileName))
        TargetFileName = NULL;
    else if (!*TargetFileName)
        TargetFileName = NULL;

    DPRINT("GetSourceFileAndTargetLocation(%S) = "
           "SrcRootDir: '%S', SrcRelPath: '%S' --> TargetDir: '%S', TargetFileName: '%S'\n",
           SourceFileName, SourceRootDir, SourceRelativePath, TargetDir, TargetFileName);

#if 0
    INF_FreeData(TargetDir);
    INF_FreeData(TargetFileName);
    INF_FreeData(SourceRelativePath);
    INF_FreeData(SourceRootDir);
#endif

    *pSourceRootPath  = SourceRootDir;
    *pSourcePath      = SourceRelativePath;
    *pTargetDirectory = TargetDir;
    *pTargetFileName  = TargetFileName;

    return STATUS_SUCCESS;
}

// Note: Modeled after the SetupQueueCopySection() API
/*
BOOL SetupQueueCopySection(
  _In_ HSPFILEQ QueueHandle,
  _In_ PCTSTR   SourceRootPath,
  _In_ HINF     InfHandle,
  _In_ HINF     ListInfHandle,
  _In_ PCTSTR   Section,
  _In_ DWORD    CopyStyle
);
*/
static BOOLEAN
AddSectionToCopyQueue(
    IN PUSETUP_DATA pSetupData,
    IN HINF InfFile,
    IN PCWSTR SectionName,
    IN PCUNICODE_STRING DestinationPath)
{
    NTSTATUS Status;
    INFCONTEXT FilesContext;
    PCWSTR SourceFileName;
    PCWSTR SourceRootPath;
    PCWSTR SourcePath;
    PCWSTR TargetDirectory;
    PCWSTR TargetFileName;
    WCHAR FileSrcRootPath[MAX_PATH];
    WCHAR FileDstPath[MAX_PATH];

    /*
     * This code enumerates the loose files listed in the Setup catalog
     * that need to be installed in their respective directories.
     */

    /* Search for the SectionName section */
    if (!SpInfFindFirstLine(InfFile, SectionName, NULL, &FilesContext))
    {
        DPRINT1("AddSectionToCopyQueue(): Unable to find section '%S' in setupdata.inf\n", SectionName);
        pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
        return FALSE;
    }

    /*
     * Enumerate the files in the section and add them to the file queue.
     */
    do
    {
        /* Get source file name */
        if (!INF_GetDataField(&FilesContext, 0, &SourceFileName))
        {
            DPRINT1("INF_GetData() failed\n");
            pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
            return FALSE;
        }

        Status = GetSourceFileAndTargetLocation(InfFile,
                                                &FilesContext,
                                                SourceFileName,
                                                &SourceRootPath, // SourceRootDir
                                                &SourcePath,
                                                &TargetDirectory,
                                                &TargetFileName);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Could not find source and target location for file '%S'\n", SourceFileName);
            INF_FreeData(SourceFileName);

            // FIXME: Another error?
            pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
            if (pSetupData->ErrorRoutine)
                pSetupData->ErrorRoutine(pSetupData, SectionName);
            return FALSE;
            // break;
        }
        /*
         * SourcePath: '\Device\CdRom0\I386'
         * SourceRootPath: '\Device\CdRom0'
         * SourceRootDir: '\I386'
         */

        Status = CombinePaths(FileSrcRootPath, ARRAYSIZE(FileSrcRootPath), 2,
                              pSetupData->SourceRootPath.Buffer, SourceRootPath);
        if (NT_SUCCESS(Status))
            Status = CombinePaths(FileDstPath, ARRAYSIZE(FileDstPath), 2,
                                  DestinationPath->Buffer, TargetDirectory);

        INF_FreeData(SourceRootPath);
        INF_FreeData(TargetDirectory);

        if (NT_SUCCESS(Status) &&
            !SpFileQueueCopy((HSPFILEQ)pSetupData->SetupFileQueue,
                             FileSrcRootPath, SourcePath, SourceFileName,
                             NULL, NULL, NULL, FileDstPath, TargetFileName, 0))
            Status = STATUS_UNSUCCESSFUL;

        INF_FreeData(TargetFileName);
        INF_FreeData(SourcePath);
        INF_FreeData(SourceFileName);

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to queue loose file in '%S': 0x%08lx\n", SectionName, Status);
            pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
            return FALSE;
        }

    } while (SpInfFindNextLine(&FilesContext, &FilesContext));

    return TRUE;
}

/* WIM deployment provides OS files and directories. Only explicit loose
 * overrides and the selected computer files belong in the SetupAPI queue. */
static BOOLEAN
PrepareCopyInfFile(PUSETUP_DATA pSetupData, HINF InfFile)
{
    INFCONTEXT Overrides;
    PWCHAR AdditionalSectionName = NULL;
    PGENERIC_LIST_ENTRY Entry;

    if (SpInfFindFirstLine(InfFile, L"WimLooseFiles", NULL, &Overrides) &&
        !AddSectionToCopyQueue(pSetupData, InfFile, L"WimLooseFiles",
                               &pSetupData->DestinationPath))
        return FALSE;

    Entry = GetCurrentListEntry(pSetupData->ComputerList);
    if (!Entry)
    {
        pSetupData->LastErrorNumber = ERROR_LOAD_COMPUTER;
        return FALSE;
    }

    pSetupData->ComputerType = ((PGENENTRY)GetListEntryData(Entry))->Id;
    if (!ProcessComputerFiles(InfFile, pSetupData->ComputerType, &AdditionalSectionName))
    {
        pSetupData->LastErrorNumber = ERROR_LOAD_COMPUTER;
        return FALSE;
    }

    if (AdditionalSectionName &&
        !AddSectionToCopyQueue(pSetupData, InfFile, AdditionalSectionName,
                               &pSetupData->DestinationPath))
    {
        pSetupData->LastErrorNumber = ERROR_TXTSETUP_SECTION;
        if (pSetupData->ErrorRoutine)
            pSetupData->ErrorRoutine(pSetupData, AdditionalSectionName);
        return FALSE;
    }

    return TRUE;
}

BOOLEAN
NTAPI
PrepareFileCopy(
    IN OUT PUSETUP_DATA pSetupData,
    IN PFILE_COPY_STATUS_ROUTINE StatusRoutine OPTIONAL)
{
    NTSTATUS WimStatus;

    UNREFERENCED_PARAMETER(StatusRoutine);
    pSetupData->UseInstallWim = FALSE;
    pSetupData->SetupFileQueue = NULL;
    pSetupData->FileCopyStatus = STATUS_UNSUCCESSFUL;
    pSetupData->FileCopyWin32Error = 0;

    WimStatus = QueryWimInstallImageAtSource(pSetupData->SourceRootPath.Buffer,
                                            pSetupData->InstallPath.Buffer,
                                            pSetupData->Answer.Enabled ? pSetupData->Answer.ImageIndex : 1);
    if (!NT_SUCCESS(WimStatus))
    {
        pSetupData->FileCopyStatus = WimStatus;
        DPRINT1("Required installation WIM validation failed: 0x%08lx\n", WimStatus);
        pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
        return FALSE;
    }

    RtlSetLastWin32Error(0);
    pSetupData->SetupFileQueue = SpFileQueueOpen();
    if (!pSetupData->SetupFileQueue || pSetupData->SetupFileQueue == INVALID_HANDLE_VALUE)
    {
        pSetupData->FileCopyWin32Error = RtlGetLastWin32Error();
        pSetupData->SetupFileQueue = NULL;
        pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
        if (pSetupData->ErrorRoutine)
            pSetupData->ErrorRoutine(pSetupData);
        return FALSE;
    }

    RtlSetLastWin32Error(0);
    if (!PrepareCopyInfFile(pSetupData, pSetupData->SetupInf))
    {
        pSetupData->FileCopyWin32Error = RtlGetLastWin32Error();
        SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
        pSetupData->SetupFileQueue = NULL;
        return FALSE;
    }

    pSetupData->UseInstallWim = TRUE;
    pSetupData->FileCopyStatus = STATUS_SUCCESS;
    DPRINT1("Setup deployment mode: installation WIM with loose-file overrides\n");
    return TRUE;
}

BOOLEAN
NTAPI
DoFileCopyTransactional(
    IN OUT PUSETUP_DATA pSetupData,
    IN PSP_FILE_CALLBACK_W MsgHandler,
    IN PVOID Context OPTIONAL,
    PFILE_WIM_PROGRESS Progress, PVOID *Transaction)
{
    BOOLEAN Success;

    if (Transaction) *Transaction = NULL;
    pSetupData->FileCopyStatus = STATUS_INVALID_DEVICE_STATE;
    pSetupData->FileCopyWin32Error = 0;
    if (!pSetupData->UseInstallWim || !pSetupData->SetupFileQueue ||
        pSetupData->SetupFileQueue == INVALID_HANDLE_VALUE)
    {
        pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
        return FALSE;
    }

    {
        NTSTATUS Status = ExtractStagedWimInstallImageTransactionalEx(
            pSetupData->SourceRootPath.Buffer,
            pSetupData->DestinationRootPath.Buffer,
            pSetupData->InstallPath.Buffer, Progress, Context, Transaction,
            pSetupData->UpgradeWimBackup,
            pSetupData->Answer.Enabled ? pSetupData->Answer.ImageIndex : 1);
        if (!NT_SUCCESS(Status))
        {
            pSetupData->FileCopyStatus = Status;
            DPRINT1("Installation WIM deployment failed: 0x%08lx\n", Status);
            pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
            SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
            pSetupData->SetupFileQueue = NULL;
            return FALSE;
        }
    }

    /* Apply loose files last, including the selected HAL and kernel. */
    pSetupData->FileCopyStatus = STATUS_UNSUCCESSFUL;
    RtlSetLastWin32Error(0);
    Success = SpFileQueueCommit(NULL,
                                (HSPFILEQ)pSetupData->SetupFileQueue,
                                MsgHandler,
                                Context);
    if (!Success) pSetupData->FileCopyWin32Error = RtlGetLastWin32Error();

    SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
    pSetupData->SetupFileQueue = NULL;

    if (Success) pSetupData->FileCopyStatus = STATUS_SUCCESS;
    else pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
    return Success;
}

BOOLEAN NTAPI
DoFileCopyEx(PUSETUP_DATA Data, PSP_FILE_CALLBACK_W Handler, PVOID Context, PFILE_WIM_PROGRESS Progress)
{
    return DoFileCopyTransactional(Data, Handler, Context, Progress, NULL);
}

NTSTATUS NTAPI FinishSetupWimTransaction(PVOID Transaction, BOOLEAN Rollback)
{
    return FinishWimTransaction(Transaction, Rollback);
}

BOOLEAN NTAPI
DoFileCopy(PUSETUP_DATA pSetupData, PSP_FILE_CALLBACK_W MsgHandler, PVOID Context)
{
    return DoFileCopyEx(pSetupData, MsgHandler, Context, NULL);
}

/* EOF */
