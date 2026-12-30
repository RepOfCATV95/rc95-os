/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    RC95 power manager producer and wake-source interfaces
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95_POWER_H_
#define _RC95_POWER_H_

/*
 * RC95-specific producer interface (not a Windows export).
 * Supported values:
 *   GUID_LIDSWITCH_STATE_CHANGE: 0 closed, 1 open.
 *   GUID_MONITOR_POWER_ON: 0 off, 1 on.
 *   GUID_CONSOLE_DISPLAY_STATE: 0 off, 1 on, 2 dimmed.
 * MAXULONG invalidates the observation. Only a producer that owns the
 * physical console/device may report its actual state.
 * Call at IRQL <= DISPATCH_LEVEL.
 */
typedef NTSTATUS (NTAPI *PRC95_PO_REPORT_POWER_SETTING)(LPCGUID Guid, ULONG Value);

NTKERNELAPI NTSTATUS NTAPI
Rc95PoReportPowerSetting(_In_ LPCGUID Guid, _In_ ULONG Value);

/*
 * Returns a referenced last-reported wake device, or NULL.
 * The caller must ObDereferenceObject the result.
 * Call at IRQL <= DISPATCH_LEVEL.
 */
NTKERNELAPI PDEVICE_OBJECT NTAPI
Rc95PoReferenceWakeDevice(VOID);

/* Global event subscription. Event must be an executive event object.
 * The caller unregisters with PoUnregisterPowerSettingCallback (or the
 * RC95-specific unregister export for downlevel kernel builds).
 * Query returns STATUS_DEVICE_NOT_READY until a real observation exists.
 */
NTKERNELAPI NTSTATUS NTAPI
Rc95PoRegisterPowerSettingEvent(_In_ LPCGUID Guid, _In_ PKEVENT Event, _Out_ PVOID *Handle);

NTKERNELAPI NTSTATUS NTAPI
Rc95PoUnregisterPowerSettingEvent(_In_ PVOID Handle);

NTKERNELAPI NTSTATUS NTAPI
Rc95PoQueryPowerSetting(_In_ LPCGUID Guid, _Out_ PULONG Value, _Out_ PULONGLONG Generation);

/* Typed RC95 replacement for private, ABI-unknown device-notify exports.
 * The callback runs at PASSIVE_LEVEL and is drained by cancellation or
 * IoDeleteDevice. A valid current state is delivered once after registration.
 */
typedef VOID (NTAPI *PRC95_PO_DEVICE_POWER_CALLBACK)(
    PDEVICE_OBJECT Device, POWER_STATE_TYPE Type, POWER_STATE State, PVOID Context);

NTKERNELAPI NTSTATUS NTAPI
Rc95PoRegisterDevicePowerNotify(_In_ PDEVICE_OBJECT Device, _In_ POWER_STATE_TYPE Type,
                                _In_ PRC95_PO_DEVICE_POWER_CALLBACK Callback,
                                _In_opt_ PVOID Context, _Out_ PVOID *Handle);

NTKERNELAPI NTSTATUS NTAPI
Rc95PoCancelDevicePowerNotify(_In_ PVOID Handle);

#endif
