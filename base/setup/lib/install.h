/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WIM installation and file queue interfaces
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *              Hervé Poussineau (hpoussin@reactos.org)
 *              Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

typedef enum _FILE_COPY_STATUS
{
    None = 0,
    // Success = 0,
} FILE_COPY_STATUS;

typedef VOID
(__cdecl *PFILE_COPY_STATUS_ROUTINE)(IN FILE_COPY_STATUS, ...);

BOOLEAN // ERROR_NUMBER
NTAPI
PrepareFileCopy(
    IN OUT PUSETUP_DATA pSetupData,
    IN PFILE_COPY_STATUS_ROUTINE StatusRoutine OPTIONAL);

BOOLEAN
NTAPI
DoFileCopy(
    IN OUT PUSETUP_DATA pSetupData,
    IN PSP_FILE_CALLBACK_W MsgHandler,
    IN PVOID Context OPTIONAL);

typedef BOOLEAN (NTAPI *PFILE_WIM_PROGRESS)(ULONG Percent, PVOID Context);
BOOLEAN NTAPI DoFileCopyEx(PUSETUP_DATA pSetupData,
    PSP_FILE_CALLBACK_W MsgHandler, PVOID Context,
    PFILE_WIM_PROGRESS Progress);

/* EOF */

BOOLEAN NTAPI DoFileCopyTransactional(PUSETUP_DATA Data, PSP_FILE_CALLBACK_W Handler,
    PVOID Context, PFILE_WIM_PROGRESS Progress, PVOID *Transaction);
NTSTATUS NTAPI ValidateSetupWimSelection(PUSETUP_DATA Data, PCWSTR Directory);
NTSTATUS NTAPI PrepareSetupWimCommit(PVOID Transaction);
NTSTATUS NTAPI FinishSetupWimTransaction(PVOID Transaction, BOOLEAN Rollback);
