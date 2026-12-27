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
#include <apm/ntapmstatus.h>

#define NTAPM_TAG 'mpAN'
#define NTAPM_MAX_BATTERIES 8

typedef struct _NTAPM_COMMON
{
    BOOLEAN IsFdo;
} NTAPM_COMMON, *PNTAPM_COMMON;

typedef struct _NTAPM_PDO
{
    NTAPM_COMMON Common;
    PDEVICE_OBJECT Self;
    ULONG BatterySlot; /* zero = aggregate; 1..N = APM 1.2 battery device */
    KSPIN_LOCK StatusLock;
    NTAPM_POWER_STATUS Status;

    /* Held while the callback runs. Never taken by GetStatus. */
    KMUTEX CallbackMutex;
    BOOLEAN Removed;
    PNTAPM_STATUS_CALLBACK Callback;
    PVOID CallbackContext;
} NTAPM_PDO, *PNTAPM_PDO;

typedef struct _NTAPM_FDO
{
    NTAPM_COMMON Common;
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;      /* physical device object we are attached to */
    IO_REMOVE_LOCK DiagnosticsRemoveLock;
    KSPIN_LOCK PlatformLock;
    UNICODE_STRING DiagnosticsLink;
    BOOLEAN DiagnosticsEnabled;
    NTAPM_PLATFORM_STATUS PlatformStatus;
    ULONG ChildCount;
    PDEVICE_OBJECT ChildPdos[NTAPM_MAX_BATTERIES];

    PKTHREAD Thread;
    KEVENT StopEvent;
    KEVENT StartedEvent;
    NTSTATUS StartStatus;

    KEVENT PowerOffEvent;
    KEVENT PowerOffComplete;
    NTSTATUS PowerOffStatus;
    ULONG RequestedPowerState; /* NT state or private provider operation */
    ULONG SleepCapabilities; /* Firmware worker only */
    ULONG ResumeAlarmSeconds; /* Fixed before StartedEvent */
    ULONG Policy[NtApmPolicyCount]; /* One start-time registry snapshot */
    /* Protected by the I/O cancel spin lock. One platform wait-wake IRP. */
    PIRP WakeIrp;
    ULONG WakeGeneration;
    ULONG WakeMask;
    BOOLEAN WakeStopping;
    BOOLEAN ManagementReady; /* Firmware worker only */
    BOOLEAN EventPollingHealthy; /* Firmware worker only */
    BOOLEAN HibernationPolicyEnabled; /* Fixed before StartedEvent is signaled */
    BOOLEAN SleepPolicyEnabled; /* Fixed before StartedEvent is signaled */
    BOOLEAN PowerOffRegistered;
} NTAPM_FDO, *PNTAPM_FDO;

/* ntapm.c */
NTSTATUS
ApmStart(
    _In_ PNTAPM_FDO Fdo);

VOID
ApmStop(
    _In_ PNTAPM_FDO Fdo);

/* Platform timer wait-wake; no device-specific wake attribution. */
NTSTATUS
ApmQueueWaitWake(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ PIRP Irp);

/* ntapmpnp.c */
NTSTATUS
ApmCreateBatteryChildren(
    _In_ PNTAPM_FDO Fdo,
    _In_ ULONG Count,
    _In_ BOOLEAN Individual);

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
