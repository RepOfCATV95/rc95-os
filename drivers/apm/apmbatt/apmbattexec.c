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
ApmBattQueryInterface(
    _In_ PAPMBATT_DEVICE Device)
{
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION Stack;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, Device->LowerDevice, NULL, 0, NULL,
                                       &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_NTAPM_INTERFACE;
    Stack->Parameters.QueryInterface.Size = sizeof(Device->Apm);
    Stack->Parameters.QueryInterface.Version = NTAPM_INTERFACE_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Device->Apm;
    Stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    Status = IoCallDriver(Device->LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    return Status;
}

NTSTATUS
ApmBattStart(
    _In_ PAPMBATT_DEVICE Device)
{
    NTSTATUS Status;

    Status = ApmBattQueryInterface(Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ApmBattRegisterClass(Device);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = Device->Apm.SetCallback(Device->Apm.Header.Context, ApmBattStatusChanged, Device);
    if (!NT_SUCCESS(Status))
    {
        BatteryClassUnload(Device->ClassData);
        Device->ClassData = NULL;
        goto Fail;
    }

    return STATUS_SUCCESS;

Fail:
    Device->Apm.Header.InterfaceDereference(Device->Apm.Header.Context);
    return Status;
}

/* The caller has set Removing and, on return, may wait for outstanding requests */
VOID
ApmBattStop(
    _In_ PAPMBATT_DEVICE Device)
{
    if (!Device->ClassData)
        return;

    Device->Apm.SetCallback(Device->Apm.Header.Context, NULL, NULL);

    /* Wake a waiter inside the class driver */
    BatteryClassStatusNotify(Device->ClassData);
}
