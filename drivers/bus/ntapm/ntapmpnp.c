/*
 * PROJECT:    RC95-OS NT APM Support Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PnP and power handling, and the battery child device
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <initguid.h>
#include "ntapm.h"

/* Each interface reference owns a reference to the battery PDO. */
static
VOID
NTAPI
ApmInterfaceReference(
    _In_ PVOID Context)
{
    PNTAPM_PDO Pdo = Context;

    ObReferenceObject(Pdo->Self);
}

static
VOID
NTAPI
ApmInterfaceDereference(
    _In_ PVOID Context)
{
    PNTAPM_PDO Pdo = Context;

    ObDereferenceObject(Pdo->Self);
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
    if (Callback && Pdo->Removed)
    {
        Status = STATUS_DEVICE_REMOVED;
    }
    else if (Callback && Pdo->Callback)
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
    _In_ PNTAPM_PDO Pdo,
    _Inout_ PIRP Irp,
    _In_ BUS_QUERY_ID_TYPE IdType)
{
    static const WCHAR DeviceId[] = L"NTAPM\\APMBATT";
    static const WCHAR HardwareIds[] = L"NTAPM\\APMBATT\0"; /* double terminated */
    WCHAR InstanceId[12];
    UNICODE_STRING Name;
    NTSTATUS Status;

    switch (IdType)
    {
        case BusQueryDeviceID:
            return ApmCopyString(Irp, DeviceId, sizeof(DeviceId));
        case BusQueryHardwareIDs:
            return ApmCopyString(Irp, HardwareIds, sizeof(HardwareIds));
        case BusQueryInstanceID:
            Status = RtlStringCbPrintfW(InstanceId, sizeof(InstanceId),
                                        L"%lu", Pdo->BatterySlot);
            if (!NT_SUCCESS(Status))
                return Status;
            RtlInitUnicodeString(&Name, InstanceId);
            return ApmCopyString(Irp, InstanceId, Name.Length + sizeof(WCHAR));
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
            Status = ApmPdoQueryId(Pdo, Irp, Stack->Parameters.QueryId.IdType);
            break;

        case IRP_MN_QUERY_CAPABILITIES:
        {
            PDEVICE_CAPABILITIES Caps = Stack->Parameters.DeviceCapabilities.Capabilities;
            ULONG State;

            if (!Caps || Caps->Size < sizeof(*Caps) || Caps->Version != 1)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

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

            if (Irp->RequestorMode != KernelMode ||
                !Stack->Parameters.QueryInterface.InterfaceType ||
                !Stack->Parameters.QueryInterface.Interface)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            if (!RtlEqualMemory(Stack->Parameters.QueryInterface.InterfaceType,
                                &GUID_NTAPM_INTERFACE, sizeof(GUID)))
                break;

            if (Stack->Parameters.QueryInterface.Size < sizeof(*Interface) ||
                Stack->Parameters.QueryInterface.Version != NTAPM_INTERFACE_VERSION)
            {
                Status = STATUS_NOT_SUPPORTED;
                break;
            }

            KeWaitForSingleObject(&Pdo->CallbackMutex, Executive, KernelMode, FALSE, NULL);
            if (Pdo->Removed)
            {
                KeReleaseMutex(&Pdo->CallbackMutex, FALSE);
                Status = STATUS_DEVICE_REMOVED;
                break;
            }

            Interface = (PNTAPM_INTERFACE)Stack->Parameters.QueryInterface.Interface;
            Interface->Header.Size = sizeof(*Interface);
            Interface->Header.Version = NTAPM_INTERFACE_VERSION;
            Interface->Header.Context = Pdo;
            Interface->Header.InterfaceReference = ApmInterfaceReference;
            Interface->Header.InterfaceDereference = ApmInterfaceDereference;
            Interface->GetStatus = ApmGetStatus;
            Interface->SetCallback = ApmSetCallback;
            ApmInterfaceReference(Pdo);
            KeReleaseMutex(&Pdo->CallbackMutex, FALSE);
            Status = STATUS_SUCCESS;
            break;
        }
    }

    return ApmComplete(Irp, Status);
}

static
NTSTATUS
ApmCreateChild(
    _In_ PNTAPM_FDO Fdo,
    _In_ ULONG BatterySlot)
{
    PDEVICE_OBJECT DeviceObject;
    PNTAPM_PDO Pdo;
    NTSTATUS Status;

    ASSERT(Fdo->ChildCount < NTAPM_MAX_BATTERIES);

    Status = IoCreateDevice(Fdo->Self->DriverObject, sizeof(*Pdo), NULL, FILE_DEVICE_BATTERY,
                            FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Pdo = DeviceObject->DeviceExtension;
    RtlZeroMemory(Pdo, sizeof(*Pdo));
    Pdo->Self = DeviceObject;
    Pdo->BatterySlot = BatterySlot;
    Pdo->Status.Percent = BATTERY_UNKNOWN_CAPACITY;
    Pdo->Status.SecondsRemaining = BATTERY_UNKNOWN_TIME;
    KeInitializeSpinLock(&Pdo->StatusLock);
    KeInitializeMutex(&Pdo->CallbackMutex, 0);

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    Fdo->ChildPdos[Fdo->ChildCount++] = DeviceObject;

    return STATUS_SUCCESS;
}

/* Stop the worker before retiring the PDO and its callback registration. */
static
VOID
ApmDeleteChild(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PNTAPM_PDO Pdo;
    KIRQL Irql;

    if (!DeviceObject)
        return;

    Pdo = DeviceObject->DeviceExtension;
    KeWaitForSingleObject(&Pdo->CallbackMutex, Executive, KernelMode, FALSE, NULL);
    Pdo->Removed = TRUE;
    KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
    Pdo->Status.Valid = FALSE;
    KeReleaseSpinLock(&Pdo->StatusLock, Irql);
    /* A referenced interface can outlive the PDO's enumeration lifetime. */
    if (Pdo->Callback)
        Pdo->Callback(Pdo->CallbackContext);
    Pdo->Callback = NULL;
    Pdo->CallbackContext = NULL;
    KeReleaseMutex(&Pdo->CallbackMutex, FALSE);

    IoDeleteDevice(DeviceObject);
}

static
VOID
ApmDeleteBatteryChildren(
    _In_ PNTAPM_FDO Fdo)
{
    while (Fdo->ChildCount)
    {
        ULONG Index = --Fdo->ChildCount;
        ApmDeleteChild(Fdo->ChildPdos[Index]);
        Fdo->ChildPdos[Index] = NULL;
    }
}

/* Called during the initial start, before the parent reports BusRelations. */
NTSTATUS
ApmCreateBatteryChildren(
    _In_ PNTAPM_FDO Fdo,
    _In_ ULONG Count,
    _In_ BOOLEAN Individual)
{
    ULONG Index;
    NTSTATUS Status;

    /* Keep the same PDO identities across a PnP stop/start. */
    if (Fdo->ChildCount)
        return STATUS_SUCCESS;

    if (!Count || Count > NTAPM_MAX_BATTERIES || (!Individual && Count != 1))
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < Count; ++Index)
    {
        Status = ApmCreateChild(Fdo, Individual ? Index + 1 : 0);
        if (!NT_SUCCESS(Status))
        {
            ApmDeleteBatteryChildren(Fdo);
            return Status;
        }
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
ApmFdoQueryRelations(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ PIRP Irp)
{
    PDEVICE_RELATIONS Relations;
    ULONG Index;
    SIZE_T Size;

    /* We are the function driver of a root device, so there is no earlier list to merge */
    Size = FIELD_OFFSET(DEVICE_RELATIONS, Objects) +
           Fdo->ChildCount * sizeof(PDEVICE_OBJECT);
    Relations = ExAllocatePoolWithTag(PagedPool, Size, NTAPM_TAG);
    if (!Relations)
        return STATUS_INSUFFICIENT_RESOURCES;

    Relations->Count = Fdo->ChildCount;
    for (Index = 0; Index < Fdo->ChildCount; ++Index)
    {
        ObReferenceObject(Fdo->ChildPdos[Index]);
        Relations->Objects[Index] = Fdo->ChildPdos[Index];
    }

    Irp->IoStatus.Information = (ULONG_PTR)Relations;
    return STATUS_SUCCESS;
}

/* Diagnostics are read-only and use a bounded, buffered snapshot. */
static
VOID
ApmSetDiagnosticsStarted(
    _In_ PNTAPM_FDO Fdo,
    _In_ BOOLEAN Started)
{
    KIRQL Irql;
    NTSTATUS Status;

    KeAcquireSpinLock(&Fdo->PlatformLock, &Irql);
    if (Started)
    {
        Fdo->PlatformStatus.Flags |= NTAPM_STATUS_STARTED;
        if (Fdo->PowerOffRegistered)
            Fdo->PlatformStatus.Flags |= NTAPM_STATUS_POWER_OFF;
        RtlCopyMemory(Fdo->PlatformStatus.Policy, Fdo->Policy, sizeof(Fdo->Policy));
        Fdo->PlatformStatus.BatteryPdoCount = Fdo->ChildCount;
    }
    else
    {
        Fdo->PlatformStatus.Flags = 0;
        Fdo->PlatformStatus.Capabilities = 0;
    }
    KeReleaseSpinLock(&Fdo->PlatformLock, Irql);

    if (!Fdo->DiagnosticsLink.Buffer || Fdo->DiagnosticsEnabled == Started)
        return;

    Status = IoSetDeviceInterfaceState(&Fdo->DiagnosticsLink, Started);
    if (NT_SUCCESS(Status))
        Fdo->DiagnosticsEnabled = Started;
    else
        DPRINT1("APM: failed to change diagnostics interface: 0x%08lx\n", Status);
}

static
NTSTATUS
NTAPI
ApmDiagnosticsDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_COMMON Common = DeviceObject->DeviceExtension;
    PNTAPM_FDO Fdo = (PNTAPM_FDO)Common;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;
    KIRQL Irql;

    Irp->IoStatus.Information = 0;
    if (!Common->IsFdo)
        return ApmComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);

    /* File handles can outlive interface removal; close does not access hardware. */
    if (Stack->MajorFunction == IRP_MJ_CLOSE || Stack->MajorFunction == IRP_MJ_CLEANUP)
        return ApmComplete(Irp, STATUS_SUCCESS);

    Status = IoAcquireRemoveLock(&Fdo->DiagnosticsRemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return ApmComplete(Irp, Status);

    KeAcquireSpinLock(&Fdo->PlatformLock, &Irql);
    if (!(Fdo->PlatformStatus.Flags & NTAPM_STATUS_STARTED))
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else if (Stack->MajorFunction == IRP_MJ_CREATE)
    {
        if (Stack->FileObject->FileName.Length)
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        else
        {
            Irp->IoStatus.Information = FILE_OPENED;
            Status = STATUS_SUCCESS;
        }
    }
    else if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_NTAPM_QUERY_STATUS)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else if (Stack->Parameters.DeviceIoControl.InputBufferLength != 0)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(NTAPM_PLATFORM_STATUS))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else if (!Irp->AssociatedIrp.SystemBuffer)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &Fdo->PlatformStatus,
                      sizeof(NTAPM_PLATFORM_STATUS));
        Irp->IoStatus.Information = sizeof(NTAPM_PLATFORM_STATUS);
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&Fdo->PlatformLock, Irql);
    IoReleaseRemoveLock(&Fdo->DiagnosticsRemoveLock, Irp);
    return ApmComplete(Irp, Status);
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
        {
            BOOLEAN HadChildren = (Fdo->ChildCount != 0);

            if (!IoForwardIrpSynchronously(Lower, Irp))
                return ApmComplete(Irp, STATUS_UNSUCCESSFUL);

            Status = Irp->IoStatus.Status;
            if (NT_SUCCESS(Status))
                Status = ApmStart(Fdo);
            if (!NT_SUCCESS(Status))
            {
                if (!HadChildren)
                    ApmDeleteBatteryChildren(Fdo);
                ApmLogError(DeviceObject, Status, 1);
            }
            if (NT_SUCCESS(Status))
                ApmSetDiagnosticsStarted(Fdo, TRUE);
            return ApmComplete(Irp, Status);
        }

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
            ApmSetDiagnosticsStarted(Fdo, FALSE);
            ApmStop(Fdo);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            ApmSetDiagnosticsStarted(Fdo, FALSE);
            /* Drain only in-flight diagnostics; no wait on user-mode handles. */
            Status = IoAcquireRemoveLock(&Fdo->DiagnosticsRemoveLock, Irp);
            ASSERT(NT_SUCCESS(Status));
            if (NT_SUCCESS(Status))
                IoReleaseRemoveLockAndWait(&Fdo->DiagnosticsRemoveLock, Irp);
            ApmStop(Fdo);
            if (Fdo->DiagnosticsLink.Buffer)
                RtlFreeUnicodeString(&Fdo->DiagnosticsLink);

            /* Outstanding interface references keep the PDO alive. */
            ApmDeleteBatteryChildren(Fdo);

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
        if (Stack->MinorFunction == IRP_MN_WAIT_WAKE)
            return ApmQueueWaitWake((PNTAPM_FDO)Common, Irp);

        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(((PNTAPM_FDO)Common)->LowerDevice, Irp);
    }

    if (Stack->MinorFunction == IRP_MN_SET_POWER || Stack->MinorFunction == IRP_MN_QUERY_POWER)
    {
        if (((PNTAPM_PDO)Common)->Removed)
            Status = STATUS_DEVICE_REMOVED;
        else if (Stack->Parameters.Power.Type == DevicePowerState &&
                 Stack->Parameters.Power.State.DeviceState >= PowerDeviceD0 &&
                 Stack->Parameters.Power.State.DeviceState <= PowerDeviceD3)
        {
            if (Stack->MinorFunction == IRP_MN_SET_POWER)
                PoSetPowerState(DeviceObject, DevicePowerState, Stack->Parameters.Power.State);
            Status = STATUS_SUCCESS;
        }
        else if (Stack->Parameters.Power.Type == SystemPowerState &&
                 Stack->Parameters.Power.State.SystemState >= PowerSystemWorking &&
                 Stack->Parameters.Power.State.SystemState < PowerSystemMaximum)
            Status = STATUS_SUCCESS;
        else
            Status = STATUS_INVALID_PARAMETER;
    }
    else if (Stack->MinorFunction == IRP_MN_WAIT_WAKE)
        Status = STATUS_NOT_SUPPORTED;

    Irp->IoStatus.Information = 0;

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
    IoInitializeRemoveLock(&Fdo->DiagnosticsRemoveLock, NTAPM_TAG, 0, 0);
    KeInitializeSpinLock(&Fdo->PlatformLock);
    Fdo->PlatformStatus.Size = sizeof(NTAPM_PLATFORM_STATUS);
    Fdo->PlatformStatus.Version = NTAPM_STATUS_VERSION;
    Fdo->WakeStopping = TRUE;
    KeInitializeEvent(&Fdo->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Fdo->StartedEvent, NotificationEvent, FALSE);

    Fdo->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Fdo->LowerDevice)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    Status = IoRegisterDeviceInterface(PhysicalDeviceObject,
                                       &GUID_DEVINTERFACE_NTAPM_STATUS, NULL,
                                       &Fdo->DiagnosticsLink);
    if (!NT_SUCCESS(Status))
        DPRINT1("APM: diagnostics interface registration failed: 0x%08lx\n", Status);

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
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApmDiagnosticsDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApmDiagnosticsDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = ApmDiagnosticsDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ApmDiagnosticsDispatch;
    DriverObject->MajorFunction[IRP_MJ_PNP] = NtApmPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = NtApmPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = NtApmSystemControl;

    return STATUS_SUCCESS;
}
