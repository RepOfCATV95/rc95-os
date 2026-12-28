/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WIM-extracting Mechanism for CATV 95 Setup
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

NTSTATUS
ExtractWimInstallIntoDir(
    _In_ PCWSTR TargetPartition,
    _In_ PCWSTR CompressionType); // \WINNT or \Windows

NTSTATUS
QueryWimInstallFromSources(
    _In_ PCWSTR CompressionType);

/* Hardware selections name flat files in the selected image's system32.
 * They are applied while writing the canonical kernel/HAL nodes, not by a
 * second copy from the optical medium. */
typedef struct _WIM_HARDWARE_SELECTION
{
    WCHAR Kernel[64];
    WCHAR Hal[64];
    BOOLEAN RequireVfat;
} WIM_HARDWARE_SELECTION;

NTSTATUS QueryWimInstallSelectedImageAtSource(PCWSTR SourceRootPath, PCWSTR Directory,
    ULONG ImageIndex, const WIM_HARDWARE_SELECTION *Selection);

/* Open the exact installation archive selected by the WIM reader. */
NTSTATUS OpenSetupWimSource(PCWSTR Root, PHANDLE File);
NTSTATUS QueryWimInstallImageAtSource(PCWSTR SourceRootPath, PCWSTR CompressionType, ULONG ImageIndex);
NTSTATUS QueryWimInstallAtSource(PCWSTR SourceRootPath, PCWSTR CompressionType);
NTSTATUS ExtractWimInstallAtSource(PCWSTR SourceRootPath, PCWSTR TargetPartition, PCWSTR CompressionType);

/* Reports written bytes as a percentage; return FALSE to cancel. */
typedef BOOLEAN (NTAPI *PSETUP_WIM_PROGRESS)(ULONG Percent, PVOID Context);
NTSTATUS ExtractWimInstallAtSourceEx(PCWSTR SourceRootPath, PCWSTR TargetPartition,
    PCWSTR CompressionType, PSETUP_WIM_PROGRESS Progress, PVOID Context);

NTSTATUS ExtractWimInstallTransactional(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction);
NTSTATUS PrepareWimTransaction(PVOID Transaction);
NTSTATUS FinishWimTransaction(PVOID Transaction, BOOLEAN Rollback);

NTSTATUS ValidateWimRecoveryJournal(PCWSTR Path);

typedef BOOLEAN (NTAPI *PSETUP_WIM_BACKUP)(PCWSTR Path, PVOID Context);
NTSTATUS ExtractWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup, ULONG ImageIndex);
/* GUI deployment stages the archive on the installation volume first. */
NTSTATUS ExtractStagedWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup, ULONG ImageIndex,
    PWSTR FailureOperation, SIZE_T OperationChars, PWSTR FailurePath, SIZE_T PathChars);
NTSTATUS ExtractSelectedStagedWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup, ULONG ImageIndex,
    const WIM_HARDWARE_SELECTION *Selection,
    PWSTR FailureOperation, SIZE_T OperationChars, PWSTR FailurePath, SIZE_T PathChars);
NTSTATUS ExtractWimInstallTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup);

#define SETUP_WIM_RECOVERY_JOURNAL L"rc95wim.recovery"
#define SETUP_WIM_STAGE_JOURNAL    L"rc95wim.stage.recovery"

NTSTATUS RecoverWimReplacementJournal(PCWSTR Path);
NTSTATUS RecoverWimStagingJournal(PCWSTR Path);
/* Remove is permitted only after explicit operator confirmation. */
NTSTATUS NTAPI CheckLegacySetupWimStage(PCWSTR Target, BOOLEAN Remove, PBOOLEAN Present);

NTSTATUS DiscoverWimOrphans(PCWSTR Volume, PULONG Count);

BOOLEAN NTAPI WimUpgradePreserve(PCWSTR Relative, PCWSTR SystemDirectory);
