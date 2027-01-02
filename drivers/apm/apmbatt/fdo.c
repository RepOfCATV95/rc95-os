/*
 * PROJECT:    RC95-OS APM Battery Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PnP, power and I/O dispatch
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "apmbatt.h"

static
NTSTATUS
ApmBattComplete(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
ApmBattPassDown(
    _In_ PAPMBATT_DEVICE Device,
    _Inout_ PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->LowerDevice, Irp);
}

/* Hold the remove lock until a forwarded request actually completes. */
static
NTSTATUS
NTAPI
ApmBattReleaseLockCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PAPMBATT_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    IoReleaseRemoveLock(&Device->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
ApmBattForwardLocked(
    _In_ PAPMBATT_DEVICE Device,
    _Inout_ PIRP Irp,
    _In_ BOOLEAN Power)
{
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, ApmBattReleaseLockCompletion, Device,
                           TRUE, TRUE, TRUE);
    if (Power)
        return PoCallDriver(Device->LowerDevice, Irp);

    return IoCallDriver(Device->LowerDevice, Irp);
}

NTSTATUS
NTAPI
ApmBattCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PAPMBATT_DEVICE Device = DeviceObject->DeviceExtension;
    NTSTATUS Status = STATUS_SUCCESS;

    Irp->IoStatus.Information = 0;
    if (IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_CREATE)
    {
        Status = IoAcquireRemoveLock(&Device->RemoveLock, Irp);
        if (NT_SUCCESS(Status))
        {
            Status = ApmBattCheckAvailable(Device);
            IoReleaseRemoveLock(&Device->RemoveLock, Irp);
        }
    }
    return ApmBattComplete(Irp, Status);
}

NTSTATUS
NTAPI
ApmBattDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PAPMBATT_DEVICE Device = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Device->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return ApmBattComplete(Irp, Status);

    Status = ApmBattCheckAvailable(Device);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = 0;
        IoReleaseRemoveLock(&Device->RemoveLock, Irp);
        return ApmBattComplete(Irp, Status);
    }

    /*
     * BatteryClassIoctl completes recognized requests, even when the
     * miniport returns STATUS_NOT_SUPPORTED. Never forward such an IRP.
     */
    switch (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_BATTERY_QUERY_TAG:
        case IOCTL_BATTERY_QUERY_INFORMATION:
        case IOCTL_BATTERY_QUERY_STATUS:
        case IOCTL_BATTERY_SET_INFORMATION:
            Status = BatteryClassIoctl(Device->ClassData, Irp);
            IoReleaseRemoveLock(&Device->RemoveLock, Irp);
            return Status;

        default:
            return ApmBattForwardLocked(Device, Irp, FALSE);
    }
}

NTSTATUS
NTAPI
ApmBattSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PAPMBATT_DEVICE Device = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Device->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return ApmBattComplete(Irp, Status);

    /* No WMI data */
    return ApmBattForwardLocked(Device, Irp, FALSE);
}

NTSTATUS
NTAPI
ApmBattPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PAPMBATT_DEVICE Device = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Device->RemoveLock, Irp);
    PoStartNextPowerIrp(Irp);
    if (!NT_SUCCESS(Status))
        return ApmBattComplete(Irp, Status);

    return ApmBattForwardLocked(Device, Irp, TRUE);
}

NTSTATUS
NTAPI
ApmBattPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PAPMBATT_DEVICE Device = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Device->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return ApmBattComplete(Irp, Status);

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            if (!IoForwardIrpSynchronously(Device->LowerDevice, Irp))
            {
                Status = STATUS_UNSUCCESSFUL;
            }
            else
            {
                Status = Irp->IoStatus.Status;
                /* Restart re-arms the existing class registration. */
                if (NT_SUCCESS(Status))
                    Status = ApmBattStart(Device);
            }
            IoReleaseRemoveLock(&Device->RemoveLock, Irp);
            return ApmBattComplete(Irp, Status);

        case IRP_MN_REMOVE_DEVICE:
            InterlockedExchange(&Device->Removing, 1);
            ApmBattStop(Device);
            IoReleaseRemoveLockAndWait(&Device->RemoveLock, Irp);

            if (Device->ClassData)
            {
                BatteryClassUnload(Device->ClassData);
                Device->Apm.Header.InterfaceDereference(Device->Apm.Header.Context);
            }

            Irp->IoStatus.Status = STATUS_SUCCESS;
            Status = ApmBattPassDown(Device, Irp);
            IoDetachDevice(Device->LowerDevice);
            IoDeleteDevice(DeviceObject);
            return Status;

        case IRP_MN_SURPRISE_REMOVAL:
            InterlockedExchange(&Device->Removing, 1);
            ApmBattStop(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            return ApmBattForwardLocked(Device, Irp, FALSE);

        case IRP_MN_STOP_DEVICE:
            ApmBattStop(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            return ApmBattForwardLocked(Device, Irp, FALSE);

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            return ApmBattForwardLocked(Device, Irp, FALSE);

        default:
            return ApmBattForwardLocked(Device, Irp, FALSE);
    }
}

NTSTATUS
NTAPI
ApmBattAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT DeviceObject;
    PAPMBATT_DEVICE Device;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(*Device), NULL, FILE_DEVICE_BATTERY,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Device = DeviceObject->DeviceExtension;
    RtlZeroMemory(Device, sizeof(*Device));
    Device->Self = DeviceObject;
    Device->Pdo = PhysicalDeviceObject;
    IoInitializeRemoveLock(&Device->RemoveLock, 'BmpA', 0, 0);

    Device->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Device->LowerDevice)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_BUFFERED_IO |
                           (Device->LowerDevice->Flags & DO_POWER_PAGABLE);
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
