/*
 * PROJECT:    RC95-OS NT APM Support Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PnP and power handling, and the battery child device
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <initguid.h>
#include "ntapm.h"

/* Interface lifetime follows PnP removal order: the child is removed before us */
static
VOID
NTAPI
ApmInterfaceReference(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static
VOID
NTAPI
ApmGetStatus(
    _In_ PVOID Context,
    _Out_ PNTAPM_POWER_STATUS Status)
{
    PNTAPM_PDO Pdo = Context;
    KIRQL Irql;

    KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
    *Status = Pdo->Status;
    KeReleaseSpinLock(&Pdo->StatusLock, Irql);
}

static
NTSTATUS
NTAPI
ApmSetCallback(
    _In_ PVOID Context,
    _In_opt_ PNTAPM_STATUS_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext)
{
    PNTAPM_PDO Pdo = Context;
    NTSTATUS Status = STATUS_SUCCESS;

    KeWaitForSingleObject(&Pdo->CallbackMutex, Executive, KernelMode, FALSE, NULL);
    if (Callback && Pdo->Callback)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        Pdo->Callback = Callback;
        Pdo->CallbackContext = CallbackContext;
    }
    KeReleaseMutex(&Pdo->CallbackMutex, FALSE);

    return Status;
}

static
NTSTATUS
ApmComplete(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
ApmCopyString(
    _Inout_ PIRP Irp,
    _In_reads_bytes_(Size) PCWSTR String,
    _In_ SIZE_T Size)
{
    PWCHAR Copy = ExAllocatePoolWithTag(PagedPool, Size, NTAPM_TAG);

    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, String, Size);
    Irp->IoStatus.Information = (ULONG_PTR)Copy;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ApmPdoQueryId(
    _Inout_ PIRP Irp,
    _In_ BUS_QUERY_ID_TYPE IdType)
{
    static const WCHAR DeviceId[] = L"NTAPM\\APMBATT";
    static const WCHAR HardwareIds[] = L"NTAPM\\APMBATT\0"; /* double terminated */
    static const WCHAR InstanceId[] = L"0";

    switch (IdType)
    {
        case BusQueryDeviceID:
            return ApmCopyString(Irp, DeviceId, sizeof(DeviceId));
        case BusQueryHardwareIDs:
            return ApmCopyString(Irp, HardwareIds, sizeof(HardwareIds));
        case BusQueryInstanceID:
            return ApmCopyString(Irp, InstanceId, sizeof(InstanceId));
        default:
            return Irp->IoStatus.Status;
    }
}

static
NTSTATUS
ApmPdoPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_PDO Pdo = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = Irp->IoStatus.Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            /* Still reported by the bus: the FDO deletes it when it is removed */
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_ID:
            Status = ApmPdoQueryId(Irp, Stack->Parameters.QueryId.IdType);
            break;

        case IRP_MN_QUERY_CAPABILITIES:
        {
            PDEVICE_CAPABILITIES Caps = Stack->Parameters.DeviceCapabilities.Capabilities;
            ULONG State;

            Caps->UniqueID = TRUE;
            Caps->SilentInstall = TRUE;
            Caps->DeviceState[PowerSystemWorking] = PowerDeviceD0;
            for (State = PowerSystemSleeping1; State < PowerSystemMaximum; State++)
                Caps->DeviceState[State] = PowerDeviceD3;
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation)
            {
                PDEVICE_RELATIONS Relations;

                Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), NTAPM_TAG);
                if (!Relations)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }
                ObReferenceObject(DeviceObject);
                Relations->Count = 1;
                Relations->Objects[0] = DeviceObject;
                Irp->IoStatus.Information = (ULONG_PTR)Relations;
                Status = STATUS_SUCCESS;
            }
            break;

        case IRP_MN_QUERY_INTERFACE:
        {
            PNTAPM_INTERFACE Interface;

            if (!RtlEqualMemory(Stack->Parameters.QueryInterface.InterfaceType,
                                &GUID_NTAPM_INTERFACE, sizeof(GUID)))
                break;

            if (Stack->Parameters.QueryInterface.Size < sizeof(*Interface) ||
                Stack->Parameters.QueryInterface.Version != NTAPM_INTERFACE_VERSION)
            {
                Status = STATUS_NOT_SUPPORTED;
                break;
            }

            Interface = (PNTAPM_INTERFACE)Stack->Parameters.QueryInterface.Interface;
            Interface->Header.Size = sizeof(*Interface);
            Interface->Header.Version = NTAPM_INTERFACE_VERSION;
            Interface->Header.Context = Pdo;
            Interface->Header.InterfaceReference = ApmInterfaceReference;
            Interface->Header.InterfaceDereference = ApmInterfaceReference;
            Interface->GetStatus = ApmGetStatus;
            Interface->SetCallback = ApmSetCallback;
            Status = STATUS_SUCCESS;
            break;
        }
    }

    return ApmComplete(Irp, Status);
}

static
NTSTATUS
ApmCreateChild(
    _In_ PNTAPM_FDO Fdo)
{
    PDEVICE_OBJECT DeviceObject;
    PNTAPM_PDO Pdo;
    NTSTATUS Status;

    if (Fdo->ChildPdo)
        return STATUS_SUCCESS;

    Status = IoCreateDevice(Fdo->Self->DriverObject, sizeof(*Pdo), NULL, FILE_DEVICE_BATTERY,
                            FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Pdo = DeviceObject->DeviceExtension;
    RtlZeroMemory(Pdo, sizeof(*Pdo));
    KeInitializeSpinLock(&Pdo->StatusLock);
    KeInitializeMutex(&Pdo->CallbackMutex, 0);

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    Fdo->ChildPdo = DeviceObject;

    return STATUS_SUCCESS;
}

static
NTSTATUS
ApmFdoQueryRelations(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ PIRP Irp)
{
    PDEVICE_RELATIONS Relations;

    /* We are the function driver of a root device, so there is no earlier list to merge */
    Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), NTAPM_TAG);
    if (!Relations)
        return STATUS_INSUFFICIENT_RESOURCES;

    Relations->Count = 0;
    if (Fdo->ChildPdo)
    {
        ObReferenceObject(Fdo->ChildPdo);
        Relations->Objects[0] = Fdo->ChildPdo;
        Relations->Count = 1;
    }

    Irp->IoStatus.Information = (ULONG_PTR)Relations;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtApmPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_COMMON Common = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNTAPM_FDO Fdo = (PNTAPM_FDO)Common;
    PDEVICE_OBJECT Lower;
    NTSTATUS Status;

    if (!Common->IsFdo)
        return ApmPdoPnp(DeviceObject, Irp);

    /* The PnP manager serializes these requests for one device */
    Lower = Fdo->LowerDevice;
    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            if (!IoForwardIrpSynchronously(Lower, Irp))
                return ApmComplete(Irp, STATUS_UNSUCCESSFUL);

            Status = Irp->IoStatus.Status;
            if (NT_SUCCESS(Status))
                Status = ApmCreateChild(Fdo);
            if (NT_SUCCESS(Status))
                Status = ApmStart(Fdo);
            if (!NT_SUCCESS(Status))
                ApmLogError(DeviceObject, Status, 1);
            return ApmComplete(Irp, Status);

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type != BusRelations)
                break;
            Status = ApmFdoQueryRelations(Fdo, Irp);
            if (!NT_SUCCESS(Status))
                return ApmComplete(Irp, Status);
            Irp->IoStatus.Status = Status;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            ApmStop(Fdo);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            ApmStop(Fdo);

            /* PnP removes children before their parent, so the child can go now */
            if (Fdo->ChildPdo)
            {
                IoDeleteDevice(Fdo->ChildPdo);
                Fdo->ChildPdo = NULL;
            }

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Lower, Irp);
            IoDetachDevice(Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Lower, Irp);
}

NTSTATUS
NTAPI
NtApmPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_COMMON Common = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = Irp->IoStatus.Status;

    PoStartNextPowerIrp(Irp);

    if (Common->IsFdo)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(((PNTAPM_FDO)Common)->LowerDevice, Irp);
    }

    if (Stack->MinorFunction == IRP_MN_SET_POWER || Stack->MinorFunction == IRP_MN_QUERY_POWER)
        Status = STATUS_SUCCESS;

    return ApmComplete(Irp, Status);
}

NTSTATUS
NTAPI
NtApmSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_COMMON Common = DeviceObject->DeviceExtension;

    /* No WMI data */
    if (!Common->IsFdo)
        return ApmComplete(Irp, Irp->IoStatus.Status);

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(((PNTAPM_FDO)Common)->LowerDevice, Irp);
}

NTSTATUS
NTAPI
NtApmAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT DeviceObject;
    PNTAPM_FDO Fdo;
    NTSTATUS Status;

    /* There is one APM BIOS */
    if (DriverObject->DeviceObject)
        return STATUS_DEVICE_ALREADY_ATTACHED;

    Status = IoCreateDevice(DriverObject, sizeof(*Fdo), NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Fdo = DeviceObject->DeviceExtension;
    RtlZeroMemory(Fdo, sizeof(*Fdo));
    Fdo->Common.IsFdo = TRUE;
    Fdo->Self = DeviceObject;
    Fdo->Pdo = PhysicalDeviceObject;
    KeInitializeEvent(&Fdo->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Fdo->StartedEvent, NotificationEvent, FALSE);

    Fdo->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Fdo->LowerDevice)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
NtApmUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverExtension->AddDevice = NtApmAddDevice;
    DriverObject->DriverUnload = NtApmUnload;
    DriverObject->MajorFunction[IRP_MJ_PNP] = NtApmPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = NtApmPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = NtApmSystemControl;

    return STATUS_SUCCESS;
}
