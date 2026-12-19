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
NTSTATUS FinishWimTransaction(PVOID Transaction, BOOLEAN Rollback);

NTSTATUS ValidateWimRecoveryJournal(PCWSTR Path);

typedef BOOLEAN (NTAPI *PSETUP_WIM_BACKUP)(PCWSTR Path, PVOID Context);
NTSTATUS ExtractWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup, ULONG ImageIndex);
NTSTATUS ExtractWimInstallTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup);

NTSTATUS RecoverWimReplacementJournal(PCWSTR Path);

NTSTATUS DiscoverWimOrphans(PCWSTR Volume, PULONG Count);

BOOLEAN NTAPI WimUpgradePreserve(PCWSTR Relative, PCWSTR SystemDirectory);
