/*
 * PROJECT:    RC95-OS APM Drivers
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Private APM battery and legacy shutdown interfaces
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

/* {6E2B6C4A-9D1F-4F0B-8E57-3A1C5D7B9E24} */
DEFINE_GUID(GUID_NTAPM_INTERFACE,
            0x6e2b6c4a, 0x9d1f, 0x4f0b, 0x8e, 0x57, 0x3a, 0x1c, 0x5d, 0x7b, 0x9e, 0x24);

#define NTAPM_INTERFACE_VERSION 1

typedef struct _NTAPM_POWER_STATUS
{
    BOOLEAN Valid;          /* The last BIOS query succeeded */
    BOOLEAN BatteryPresent;
    BOOLEAN AcOnline;
    BOOLEAN Discharging;
    BOOLEAN Charging;
    BOOLEAN Critical;
    ULONG BatteryTag;       /* Changes each time a battery appears */
    ULONG Percent;          /* 0-100, or 0xFFFFFFFF if unknown */
    ULONG SecondsRemaining; /* 0xFFFFFFFF if unknown */
} NTAPM_POWER_STATUS, *PNTAPM_POWER_STATUS;

typedef VOID
(NTAPI *PNTAPM_STATUS_CALLBACK)(
    _In_ PVOID Context);

typedef VOID
(NTAPI *PNTAPM_GET_STATUS)(
    _In_ PVOID Context,
    _Out_ PNTAPM_POWER_STATUS Status);

/* A NULL callback unregisters. No callback is running once this returns. PASSIVE_LEVEL. */
typedef NTSTATUS
(NTAPI *PNTAPM_SET_CALLBACK)(
    _In_ PVOID Context,
    _In_opt_ PNTAPM_STATUS_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext);

typedef struct _NTAPM_INTERFACE
{
    INTERFACE Header;
    PNTAPM_GET_STATUS GetStatus;
    PNTAPM_SET_CALLBACK SetCallback;
} NTAPM_INTERFACE, *PNTAPM_INTERFACE;

/*
 * RC95-OS private IA-32 power-off provider contract (not a Windows DDI).
 * The power manager calls the routine at PASSIVE_LEVEL only at final shutdown.
 * Unregistration waits for any callback to return; the provider must unregister
 * before stopping its firmware worker or deleting its device.
 */
#if defined(_M_IX86)
typedef NTSTATUS
(NTAPI *PNTAPM_POWER_OFF_ROUTINE)(
    _In_ PDEVICE_OBJECT DeviceObject);

NTSTATUS
NTAPI
PoRegisterLegacyPowerOff(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PNTAPM_POWER_OFF_ROUTINE Routine);

VOID
NTAPI
PoUnregisterLegacyPowerOff(
    _In_ PDEVICE_OBJECT DeviceObject);

/* APM sleep depth is not an ACPI S-state; these are NT policy mappings. */
#define NTAPM_CAP_STANDBY   0x00000001
#define NTAPM_CAP_SUSPEND   0x00000002
#define NTAPM_CAP_POWER_OFF 0x00000004
#define NTAPM_CAP_HIBERNATE 0x00000008 /* OS image plus BIOS power-off */
#define NTAPM_CAP_RTC_STANDBY 0x00000010
#define NTAPM_CAP_RTC_SUSPEND 0x00000020
#define NTAPM_OP_NO_WAKE     0x80000000UL /* suppress OS-programmed timer */

/* Private provider operations, not SYSTEM_POWER_STATE values or public DDIs. */
#define NTAPM_OP_HIBER_PREPARE ((ULONG)PowerSystemMaximum + 1)
#define NTAPM_OP_HIBER_RESUME  ((ULONG)PowerSystemMaximum + 2)

typedef NTSTATUS
(NTAPI *PNTAPM_SLEEP_ROUTINE)(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Operation);

/*
 * The power-off provider may add optional sleep capabilities, including an
 * initial zero mask while firmware capabilities are unavailable. Unregistering
 * power-off also retires sleep. PowerSystemUnspecified pauses polling before
 * lowering devices; PowerSystemWorking releases the hold after restoration.
 * HIBER_PREPARE holds polling across image writing, PowerSystemHibernate
 * powers off only after image commit, and HIBER_RESUME reacquires the BIOS
 * connection after a cold boot restored the saved kernel.
 */
NTSTATUS
NTAPI
PoRegisterLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Capabilities,
    _In_ PNTAPM_SLEEP_ROUTINE Routine);

/* Update the registered provider's mask, including zero. Never waits for
 * the provider mutex, so the firmware worker may publish during a callback.
 */
NTSTATUS
NTAPI
PoUpdateLegacySleepCapabilities(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Capabilities);

/*
 * Firmware-originated sleep requests use the same system power policy as
 * user requests. Queue never waits for the BIOS worker; Poll consumes a
 * completed request. There may be only one request per registered provider.
 * STATUS_PENDING from Poll means that the worker is still processing it.
 */
NTSTATUS
NTAPI
PoQueueLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ SYSTEM_POWER_STATE SystemState);

NTSTATUS
NTAPI
PoPollLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject);

/* Queue an advisory RTC resync without waiting for the provider mutex.
 * STATUS_DEVICE_BUSY means retry after the current system power action.
 */
NTSTATUS
NTAPI
PoQueueLegacyTimeUpdate(
    _In_ PDEVICE_OBJECT DeviceObject);
#endif
