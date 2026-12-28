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
         * SourcePath: '\Device\CdRom0\sources'
         * SourceRootPath: '\Device\CdRom0'
         * SourceRootDir: '\sources'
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

/* The setup catalog is the authority for the selected kernel and HAL.
 * Validate plain filenames, require both canonical destinations, and
 * refuse unknown rename operations instead of silently skipping them. */
static BOOLEAN
ValidHardwareLeaf(PCWSTR Name)
{
    SIZE_T i;
    if (!Name || !*Name || !wcscmp(Name, L".") || !wcscmp(Name, L"..")) return FALSE;
    for (i = 0; Name[i]; ++i)
    {
        WCHAR Ch = Name[i];
        if (i >= 63 || !((Ch >= L'a' && Ch <= L'z') || (Ch >= L'A' && Ch <= L'Z') ||
                         (Ch >= L'0' && Ch <= L'9') || Ch == L'.' || Ch == L'_' || Ch == L'-'))
            return FALSE;
    }
    return Name[i - 1] != L'.';
}

static NTSTATUS
ReadHardwareSelection(PUSETUP_DATA Data, HINF InfFile, WIM_HARDWARE_SELECTION *Selection)
{
    PGENERIC_LIST_ENTRY Entry;
    PWCHAR Section = NULL;
    INFCONTEXT Context;
    RtlZeroMemory(Selection, sizeof(*Selection));
    if (!Data->ComputerList) return STATUS_INVALID_PARAMETER;
    Entry = GetCurrentListEntry(Data->ComputerList);
    if (!Entry) return STATUS_INVALID_PARAMETER;
    Data->ComputerType = ((PGENENTRY)GetListEntryData(Entry))->Id;
    if (!ProcessComputerFiles(InfFile, Data->ComputerType, &Section) || !Section ||
        !SpInfFindFirstLine(InfFile, Section, NULL, &Context)) return STATUS_INVALID_IMAGE_FORMAT;
    do
    {
        PCWSTR Source = NULL, Target = NULL, Directory = NULL, Effective;
        PWSTR Slot = NULL;
        NTSTATUS Status = STATUS_INVALID_IMAGE_FORMAT;
        if (!INF_GetDataField(&Context, 0, &Source) ||
            !INF_GetDataField(&Context, 8, &Directory)) goto Next;
        INF_GetDataField(&Context, 11, &Target);
        Effective = Target && *Target ? Target : Source;
        if (!ValidHardwareLeaf(Source) || !ValidHardwareLeaf(Effective)) goto Next;
        if (!wcscmp(Directory, L"2") && !_wcsicmp(Effective, L"ntoskrnl.exe")) Slot = Selection->Kernel;
        else if (!wcscmp(Directory, L"2") && !_wcsicmp(Effective, L"hal.dll")) Slot = Selection->Hal;
        else if (!wcscmp(Directory, L"4") && !_wcsicmp(Source, L"vfatfs.sys") &&
                 !_wcsicmp(Effective, Source) && !Selection->RequireVfat)
        {
            Selection->RequireVfat = TRUE;
            Status = STATUS_SUCCESS;
            goto Next;
        }
        if (Slot && !*Slot)
        {
            SIZE_T Length = wcslen(Source);
            PCWSTR Extension = Slot == Selection->Kernel ? L".exe" : L".dll";
            if (Length > 4 && !_wcsicmp(Source + Length - 4, Extension))
                Status = RtlStringCchCopyW(Slot, ARRAYSIZE(Selection->Kernel), Source);
        }
Next:
        INF_FreeData(Source);
        INF_FreeData(Target);
        INF_FreeData(Directory);
        if (!NT_SUCCESS(Status)) return Status;
    } while (SpInfFindNextLine(&Context, &Context));
    return Selection->Kernel[0] && Selection->Hal[0] ? STATUS_SUCCESS : STATUS_INVALID_IMAGE_FORMAT;
}

NTSTATUS NTAPI
ValidateSetupWimSelection(PUSETUP_DATA Data, PCWSTR Directory)
{
    WIM_HARDWARE_SELECTION Selection;
    NTSTATUS Status = ReadHardwareSelection(Data, Data->SetupInf, &Selection);
    if (!NT_SUCCESS(Status)) return Status;
    return QueryWimInstallSelectedImageAtSource(Data->SourceRootPath.Buffer, Directory,
                Data->Answer.Enabled ? Data->Answer.ImageIndex : 1, &Selection);
}

/* Only optional, explicitly registered loose custom additions still use
 * SetupAPI. Every standard hardware file is selected inside install.wim. */
static BOOLEAN
PrepareCopyInfFile(PUSETUP_DATA pSetupData, HINF InfFile)
{
    INFCONTEXT Overrides;
    WIM_HARDWARE_SELECTION Selection;
    if (!NT_SUCCESS(ReadHardwareSelection(pSetupData, InfFile, &Selection)))
    {
        pSetupData->LastErrorNumber = ERROR_LOAD_COMPUTER;
        return FALSE;
    }
    if (SpInfFindFirstLine(InfFile, L"WimLooseFiles", NULL, &Overrides) &&
        !AddSectionToCopyQueue(pSetupData, InfFile, L"WimLooseFiles",
                               &pSetupData->DestinationPath))
        return FALSE;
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

    WimStatus = ValidateSetupWimSelection(pSetupData, pSetupData->InstallPath.Buffer);
    if (!NT_SUCCESS(WimStatus))
    {
        pSetupData->FileCopyStatus = WimStatus;
        pSetupData->FileCopyWin32Error = RtlNtStatusToDosError(WimStatus);
        DPRINT1("Required installation WIM validation failed: 0x%08lx\n", WimStatus);
        pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
        return FALSE;
    }

    RtlSetLastWin32Error(0);
    pSetupData->SetupFileQueue = SpFileQueueOpen();
    if (!pSetupData->SetupFileQueue || pSetupData->SetupFileQueue == INVALID_HANDLE_VALUE)
    {
        pSetupData->FileCopyWin32Error = RtlGetLastWin32Error();
        if (!pSetupData->FileCopyWin32Error)
            pSetupData->FileCopyWin32Error = ERROR_GEN_FAILURE;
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
        if (!pSetupData->FileCopyWin32Error)
            pSetupData->FileCopyWin32Error = ERROR_GEN_FAILURE;
        SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
        pSetupData->SetupFileQueue = NULL;
        return FALSE;
    }

    pSetupData->UseInstallWim = TRUE;
    pSetupData->FileCopyStatus = STATUS_SUCCESS;
    DPRINT1("Setup deployment mode: native installation WIM with selected hardware binaries\n");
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
    PVOID LocalTransaction = NULL;
    PVOID *ActiveTransaction = Transaction ? Transaction : &LocalTransaction;

    if (Transaction) *Transaction = NULL;
    pSetupData->FileCopyStatus = STATUS_INVALID_DEVICE_STATE;
    pSetupData->FileCopyWin32Error = RtlNtStatusToDosError(STATUS_INVALID_DEVICE_STATE);
    if (!pSetupData->UseInstallWim || !pSetupData->SetupFileQueue ||
        pSetupData->SetupFileQueue == INVALID_HANDLE_VALUE)
    {
        pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
        return FALSE;
    }

    pSetupData->FileCopyWin32Error = 0;
    pSetupData->FileCopyOperation[0] = UNICODE_NULL;
    pSetupData->FileCopyPath[0] = UNICODE_NULL;
    {
        WIM_HARDWARE_SELECTION Selection;
        NTSTATUS Status = ReadHardwareSelection(pSetupData, pSetupData->SetupInf, &Selection);
        if (NT_SUCCESS(Status))
            Status = ExtractSelectedStagedWimInstallImageTransactionalEx(
                pSetupData->SourceRootPath.Buffer,
                pSetupData->DestinationRootPath.Buffer,
                pSetupData->InstallPath.Buffer, Progress, Context, ActiveTransaction,
                pSetupData->UpgradeWimBackup,
                pSetupData->Answer.Enabled ? pSetupData->Answer.ImageIndex : 1,
                &Selection, pSetupData->FileCopyOperation, ARRAYSIZE(pSetupData->FileCopyOperation),
                pSetupData->FileCopyPath, ARRAYSIZE(pSetupData->FileCopyPath));
        if (!NT_SUCCESS(Status))
        {
            pSetupData->FileCopyStatus = Status;
            pSetupData->FileCopyWin32Error = RtlNtStatusToDosError(Status);
            DPRINT1("Installation WIM deployment failed: 0x%08lx\n", Status);
            pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
            SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
            pSetupData->SetupFileQueue = NULL;
            return FALSE;
        }
    }

    /* Standard installations have no loose file-copy operations. */
    pSetupData->FileCopyStatus = STATUS_UNSUCCESSFUL;
    RtlSetLastWin32Error(0);
    {
        INFCONTEXT Overrides;
        Success = TRUE;
        if (SpInfFindFirstLine(pSetupData->SetupInf, L"WimLooseFiles", NULL, &Overrides))
            Success = SpFileQueueCommit(NULL, (HSPFILEQ)pSetupData->SetupFileQueue,
                                        MsgHandler, Context);
    }
    if (!Success)
    {
        pSetupData->FileCopyWin32Error = RtlGetLastWin32Error();
        if (!pSetupData->FileCopyWin32Error)
            pSetupData->FileCopyWin32Error = ERROR_GEN_FAILURE;
        if (pSetupData->FileCopyWin32Error == ERROR_CANCELLED)
            pSetupData->FileCopyStatus = STATUS_CANCELLED;
        DPRINT1("Loose-file queue deployment failed: %lu\n", pSetupData->FileCopyWin32Error);
    }

    SpFileQueueClose((HSPFILEQ)pSetupData->SetupFileQueue);
    pSetupData->SetupFileQueue = NULL;

    if (!Transaction)
    {
        NTSTATUS FinalStatus = FinishWimTransaction(LocalTransaction, !Success);
        if (!NT_SUCCESS(FinalStatus))
        {
            pSetupData->FileCopyStatus = FinalStatus;
            pSetupData->FileCopyWin32Error = RtlNtStatusToDosError(FinalStatus);
            Success = FALSE;
        }
    }
    if (Success) pSetupData->FileCopyStatus = STATUS_SUCCESS;
    else pSetupData->LastErrorNumber = ERROR_COPY_QUEUE;
    return Success;
}

BOOLEAN NTAPI
DoFileCopyEx(PUSETUP_DATA Data, PSP_FILE_CALLBACK_W Handler, PVOID Context, PFILE_WIM_PROGRESS Progress)
{
    return DoFileCopyTransactional(Data, Handler, Context, Progress, NULL);
}

NTSTATUS NTAPI PrepareSetupWimCommit(PVOID Transaction)
{
    return PrepareWimTransaction(Transaction);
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
