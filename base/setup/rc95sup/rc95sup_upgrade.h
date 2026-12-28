/*
 * PROJECT:     CATV 95 1st Stage GUI Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Header for upgrade install portion of CATV 95 Setup
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once

/* The coordinator is owned by the installation worker, not the wizard UI. */
typedef enum _RC95_UPGRADE_PHASE
{
    Rc95UpgradeIdle,
    Rc95UpgradeValidated,
    Rc95UpgradeFilesDeployed,
    Rc95UpgradeRegistryMigrated,
    Rc95UpgradeComplete,
    Rc95UpgradeFailed
} RC95_UPGRADE_PHASE;

/* Stored relative to the installed system root, not to the setup medium. */
#define RC95_HARDWARE_RECORD L"system32\\rc95hardware.dat"

DWORD Rc95QueryUpgradeHardware(PSETUPDATA Data,
                               PGENERIC_LIST_ENTRY *Computer,
                               PGENERIC_LIST_ENTRY *Keyboard);
DWORD Rc95SaveHardwareSelection(PSETUPDATA Data);

typedef struct _RC95_UPGRADE_CONTEXT
{
    RC95_UPGRADE_PHASE Phase;
    DWORD OldVersionMS, OldVersionLS;
    DWORD NewVersionMS, NewVersionLS;
    PNTOS_INSTALLATION Installation;
    PPARTENTRY Partition;
    PGENERIC_LIST_ENTRY Computer, Keyboard;
} RC95_UPGRADE_CONTEXT;

DWORD Rc95UpgradePrepare(PSETUPDATA Data, PPARTENTRY Partition,
                         RC95_UPGRADE_CONTEXT *Context);
DWORD Rc95UpgradeMarkFilesDeployed(PSETUPDATA Data, RC95_UPGRADE_CONTEXT *Context);
ERROR_NUMBER Rc95UpgradeMigrateRegistry(PSETUPDATA Data,
                                        RC95_UPGRADE_CONTEXT *Context,
                                        WCHAR DriveLetter,
                                        PREGISTRY_STATUS_ROUTINE StatusRoutine, PNTSTATUS FailureStatus);
VOID Rc95UpgradeFinish(RC95_UPGRADE_CONTEXT *Context, BOOL Success);
