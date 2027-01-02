/*
 * PROJECT:    RC95-OS APM Battery Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Connection to ntapm.sys
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <initguid.h>
#include "apmbatt.h"

static
VOID
NTAPI
ApmBattStatusChanged(
    _In_ PVOID Context)
{
    PAPMBATT_DEVICE Device = Context;

    BatteryClassStatusNotify(Device->ClassData);
}

static
NTSTATUS
NTAPI
ApmBattInterfaceCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
ApmBattQueryInterface(
    _In_ PAPMBATT_DEVICE Device)
{
    PIO_STACK_LOCATION Stack;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    RtlZeroMemory(&Device->Apm, sizeof(Device->Apm));
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    /* Allocate a PnP IRP explicitly; the FSD helper is not for PnP. */
    Irp = IoAllocateIrp(Device->LowerDevice->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Irp->RequestorMode = KernelMode;
    Stack->MajorFunction = IRP_MJ_PNP;
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_NTAPM_INTERFACE;
    Stack->Parameters.QueryInterface.Size = sizeof(Device->Apm);
    Stack->Parameters.QueryInterface.Version = NTAPM_INTERFACE_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Device->Apm;
    Stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    IoSetCompletionRoutine(Irp, ApmBattInterfaceCompletion, &Event,
                           TRUE, TRUE, TRUE);
    Status = IoCallDriver(Device->LowerDevice, Irp);
    if (Status == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    Status = Irp->IoStatus.Status;
    IoFreeIrp(Irp);

    if (NT_SUCCESS(Status) &&
        (Device->Apm.Header.Size < sizeof(Device->Apm) ||
         Device->Apm.Header.Version != NTAPM_INTERFACE_VERSION ||
         !Device->Apm.Header.Context ||
         !Device->Apm.Header.InterfaceReference ||
         !Device->Apm.Header.InterfaceDereference ||
         !Device->Apm.GetStatus || !Device->Apm.SetCallback))
    {
        /* A successful query transfers a reference even on a bad contract. */
        if (Device->Apm.Header.InterfaceDereference)
            Device->Apm.Header.InterfaceDereference(Device->Apm.Header.Context);
        RtlZeroMemory(&Device->Apm, sizeof(Device->Apm));
        Status = STATUS_INVALID_DEVICE_STATE;
    }
    return Status;
}

NTSTATUS
ApmBattStart(
    _In_ PAPMBATT_DEVICE Device)
{
    NTSTATUS Status;
    BOOLEAN NewClass = (Device->ClassData == NULL);

    if (InterlockedCompareExchange(&Device->Removing, 0, 0))
        return STATUS_DEVICE_REMOVED;
    if (InterlockedCompareExchange(&Device->Started, 0, 0))
        return STATUS_SUCCESS;

    if (NewClass)
    {
        Status = ApmBattQueryInterface(Device);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = ApmBattRegisterClass(Device);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Status = Device->Apm.SetCallback(Device->Apm.Header.Context, ApmBattStatusChanged, Device);
    if (!NT_SUCCESS(Status))
        goto Fail;

    InterlockedExchange(&Device->Started, 1);
    BatteryClassStatusNotify(Device->ClassData);
    return STATUS_SUCCESS;

Fail:
    /* On restart, outstanding class requests still own this registration. */
    if (NewClass)
    {
        if (Device->ClassData)
        {
            BatteryClassUnload(Device->ClassData);
            Device->ClassData = NULL;
        }
        Device->Apm.Header.InterfaceDereference(Device->Apm.Header.Context);
        RtlZeroMemory(&Device->Apm, sizeof(Device->Apm));
    }
    return Status;
}

/* Retain the class and provider reference across a reversible PnP stop. */
VOID
ApmBattStop(
    _In_ PAPMBATT_DEVICE Device)
{
    if (!InterlockedExchange(&Device->Started, 0))
        return;

    Device->Apm.SetCallback(Device->Apm.Header.Context, NULL, NULL);

    /* Wake waiters so their next miniport query observes the stopped state. */
    BatteryClassStatusNotify(Device->ClassData);
}
