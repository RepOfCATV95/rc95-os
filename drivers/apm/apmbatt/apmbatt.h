/*
 * PROJECT:    RC95-OS APM Battery Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Shared declarations
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include <ntddk.h>
#include <batclass.h>
#include <apm/ntapmif.h>

typedef struct _APMBATT_DEVICE
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT LowerDevice;
    IO_REMOVE_LOCK RemoveLock;

    NTAPM_INTERFACE Apm;
    PVOID ClassData;
    volatile LONG Started;
    volatile LONG Removing;
} APMBATT_DEVICE, *PAPMBATT_DEVICE;

/* Class data and the provider reference remain owned until remove-lock drain. */
static __inline NTSTATUS
ApmBattCheckAvailable(_In_ PAPMBATT_DEVICE Device)
{
    if (InterlockedCompareExchange(&Device->Removing, 0, 0))
        return STATUS_DEVICE_REMOVED;
    if (!InterlockedCompareExchange(&Device->Started, 0, 0))
        return STATUS_DEVICE_NOT_READY;
    return STATUS_SUCCESS;
}

/* apmbatt.c */
NTSTATUS
ApmBattRegisterClass(
    _In_ PAPMBATT_DEVICE Device);

/* apmbattexec.c */
NTSTATUS
ApmBattStart(
    _In_ PAPMBATT_DEVICE Device);

VOID
ApmBattStop(
    _In_ PAPMBATT_DEVICE Device);

/* fdo.c */
DRIVER_ADD_DEVICE ApmBattAddDevice;
DRIVER_DISPATCH ApmBattPnp;
DRIVER_DISPATCH ApmBattPower;
DRIVER_DISPATCH ApmBattDeviceControl;
DRIVER_DISPATCH ApmBattCreateClose;
DRIVER_DISPATCH ApmBattSystemControl;
