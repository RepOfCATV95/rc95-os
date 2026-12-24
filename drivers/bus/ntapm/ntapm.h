/*
 * PROJECT:    RC95-OS NT APM Support Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Shared declarations
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include <ntifs.h>
#include <ntstrsafe.h>
#include <pseh/pseh2.h>
#include <batclass.h>
#include <debug.h>
#include <apm/ntapmif.h>

#define NTAPM_TAG 'mpAN'

typedef struct _NTAPM_COMMON
{
    BOOLEAN IsFdo;
} NTAPM_COMMON, *PNTAPM_COMMON;

typedef struct _NTAPM_PDO
{
    NTAPM_COMMON Common;
    KSPIN_LOCK StatusLock;
    NTAPM_POWER_STATUS Status;

    /* Held while the callback runs. Never taken by GetStatus. */
    KMUTEX CallbackMutex;
    PNTAPM_STATUS_CALLBACK Callback;
    PVOID CallbackContext;
} NTAPM_PDO, *PNTAPM_PDO;

typedef struct _NTAPM_FDO
{
    NTAPM_COMMON Common;
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;      /* physical device object we are attached to */
    PDEVICE_OBJECT ChildPdo; /* the APM battery */

    PKTHREAD Thread;
    KEVENT StopEvent;
    KEVENT StartedEvent;
    NTSTATUS StartStatus;
} NTAPM_FDO, *PNTAPM_FDO;

/* ntapm.c */
NTSTATUS
ApmStart(
    _In_ PNTAPM_FDO Fdo);

VOID
ApmStop(
    _In_ PNTAPM_FDO Fdo);

/* ntapmpnp.c */
DRIVER_ADD_DEVICE NtApmAddDevice;
DRIVER_DISPATCH NtApmPnp;
DRIVER_DISPATCH NtApmPower;
DRIVER_DISPATCH NtApmSystemControl;

/* ntapmlog.c */
VOID
ApmLogError(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ NTSTATUS FinalStatus,
    _In_ ULONG UniqueValue);
