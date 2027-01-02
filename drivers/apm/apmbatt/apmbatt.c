/*
 * PROJECT:    RC95-OS APM Battery Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Driver entry and battery class miniport callbacks
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "apmbatt.h"

static
NTSTATUS
NTAPI
ApmBattQueryTag(
    _In_ PVOID Context,
    _Out_ PULONG BatteryTag)
{
    PAPMBATT_DEVICE Device = Context;
    NTAPM_POWER_STATUS Status;
    NTSTATUS Result;

    *BatteryTag = BATTERY_TAG_INVALID;
    Result = ApmBattCheckAvailable(Device);
    if (!NT_SUCCESS(Result))
        return Result;

    Device->Apm.GetStatus(Device->Apm.Header.Context, &Status);
    if (!Status.Valid)
    {
        *BatteryTag = BATTERY_TAG_INVALID;
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    if (!Status.BatteryPresent || Status.BatteryTag == BATTERY_TAG_INVALID)
    {
        *BatteryTag = BATTERY_TAG_INVALID;
        return STATUS_NO_SUCH_DEVICE;
    }

    *BatteryTag = Status.BatteryTag;
    return STATUS_SUCCESS;
}

/* Reads the status and checks that the caller's tag still names this battery */
static
NTSTATUS
ApmBattGetStatus(
    _In_ PAPMBATT_DEVICE Device,
    _In_ ULONG BatteryTag,
    _Out_ PNTAPM_POWER_STATUS Status)
{
    NTSTATUS Result = ApmBattCheckAvailable(Device);

    if (!NT_SUCCESS(Result))
        return Result;

    Device->Apm.GetStatus(Device->Apm.Header.Context, Status);
    if (!Status->Valid)
        return STATUS_DEVICE_NOT_CONNECTED;

    if (BatteryTag == BATTERY_TAG_INVALID || Status->BatteryTag != BatteryTag)
        return STATUS_NO_SUCH_DEVICE;

    return Status->BatteryPresent ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static
NTSTATUS
NTAPI
ApmBattQueryInformation(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_ LONG AtRate,
    _Out_ PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength)
{
    static const WCHAR DeviceName[] = L"APM Battery";
    static const WCHAR Manufacturer[] = L"APM BIOS";
    NTAPM_POWER_STATUS Status;
    BATTERY_INFORMATION Information;
    BATTERY_REPORTING_SCALE Scale;
    const VOID *Data;
    ULONG Length;
    NTSTATUS Result;

    *ReturnedLength = 0;

    Result = ApmBattGetStatus(Context, BatteryTag, &Status);
    if (!NT_SUCCESS(Result))
        return Result;

    switch (Level)
    {
        case BatteryInformation:
            /* APM reports a percentage only, so capacities are relative */
            RtlZeroMemory(&Information, sizeof(Information));
            Information.Capabilities = BATTERY_SYSTEM_BATTERY | BATTERY_CAPACITY_RELATIVE;
            Information.Technology = 1; /* rechargeable */
            Information.DesignedCapacity = 100;
            Information.FullChargedCapacity = 100;
            /* Relative software alert defaults, not measured BIOS thresholds. */
            Information.DefaultAlert1 = 15;
            Information.DefaultAlert2 = 5;
            Data = &Information;
            Length = sizeof(Information);
            break;

        case BatteryGranularityInformation:
            Scale.Granularity = 1;
            Scale.Capacity = 100;
            Data = &Scale;
            Length = sizeof(Scale);
            break;

        case BatteryEstimatedTime:
            /* The BIOS only estimates for the present load */
            Data = &Status.SecondsRemaining;
            if (!Status.Discharging || AtRate != 0)
                Status.SecondsRemaining = BATTERY_UNKNOWN_TIME;
            Length = sizeof(ULONG);
            break;

        case BatteryDeviceName:
            Data = DeviceName;
            Length = sizeof(DeviceName);
            break;

        case BatteryManufactureName:
            Data = Manufacturer;
            Length = sizeof(Manufacturer);
            break;

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }

    *ReturnedLength = Length;
    if (BufferLength < Length)
        return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(Buffer, Data, Length);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
ApmBattQueryStatus(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _Out_ PBATTERY_STATUS BatteryStatus)
{
    PAPMBATT_DEVICE Device = Context;
    NTAPM_POWER_STATUS Status;
    NTSTATUS Result;

    RtlZeroMemory(BatteryStatus, sizeof(*BatteryStatus));
    Result = ApmBattGetStatus(Device, BatteryTag, &Status);
    if (!NT_SUCCESS(Result))
        return Result;

    if (Status.AcOnline)
        BatteryStatus->PowerState |= BATTERY_POWER_ON_LINE;
    if (Status.Discharging)
        BatteryStatus->PowerState |= BATTERY_DISCHARGING;
    if (Status.Charging)
        BatteryStatus->PowerState |= BATTERY_CHARGING;
    if (Status.Critical)
        BatteryStatus->PowerState |= BATTERY_CRITICAL;

    BatteryStatus->Capacity = Status.Percent;
    BatteryStatus->Voltage = BATTERY_UNKNOWN_VOLTAGE;
    BatteryStatus->Rate = (LONG)BATTERY_UNKNOWN_RATE;
    return STATUS_SUCCESS;
}

/*
 * The class driver is notified of every change, which covers any thresholds it asks for,
 * so there is nothing to arm or disarm.
 */
static
NTSTATUS
NTAPI
ApmBattSetStatusNotify(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ PBATTERY_NOTIFY BatteryNotify)
{
    NTAPM_POWER_STATUS Status;

    UNREFERENCED_PARAMETER(BatteryNotify);
    return ApmBattGetStatus(Context, BatteryTag, &Status);
}

static
NTSTATUS
NTAPI
ApmBattDisableStatusNotify(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
ApmBattSetInformation(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_SET_INFORMATION_LEVEL Level,
    _In_opt_ PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Buffer);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
ApmBattRegisterClass(
    _In_ PAPMBATT_DEVICE Device)
{
    BATTERY_MINIPORT_INFO Info;

    RtlZeroMemory(&Info, sizeof(Info));
    Info.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Info.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    Info.Context = Device;
    Info.QueryTag = ApmBattQueryTag;
    Info.QueryInformation = ApmBattQueryInformation;
    Info.SetInformation = ApmBattSetInformation;
    Info.QueryStatus = ApmBattQueryStatus;
    Info.SetStatusNotify = ApmBattSetStatusNotify;
    Info.DisableStatusNotify = ApmBattDisableStatusNotify;
    Info.Pdo = Device->Pdo;

    return BatteryClassInitializeDevice(&Info, &Device->ClassData);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverExtension->AddDevice = ApmBattAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApmBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApmBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ApmBattDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = ApmBattSystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = ApmBattPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = ApmBattPower;

    return STATUS_SUCCESS;
}
