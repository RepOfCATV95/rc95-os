/*
 * PROJECT:     ReactOS Storage Stack / SCSIPORT storage port library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PnP power handlers
 * COPYRIGHT:   Copyright 2016 Thomas Faber <thomas.faber@reactos.org>
 */

#include "scsiport.h"

#define TAG_POWER_CONTROL 'pScS'

typedef struct _SCSI_PORT_POWER_CONTEXT
{
    PSCSI_PORT_DEVICE_EXTENSION DeviceExtension;
    DEVICE_POWER_STATE NewDeviceState;
    BOOLEAN StoppedByThisIrp;
} SCSI_PORT_POWER_CONTEXT, *PSCSI_PORT_POWER_CONTEXT;

typedef struct _SCSI_PORT_ADAPTER_CONTROL_CONTEXT
{
    PSCSI_PORT_DEVICE_EXTENSION DeviceExtension;
    SCSI_ADAPTER_CONTROL_TYPE ControlType;
    SCSI_ADAPTER_CONTROL_STATUS Status;
} SCSI_PORT_ADAPTER_CONTROL_CONTEXT, *PSCSI_PORT_ADAPTER_CONTROL_CONTEXT;

static
BOOLEAN
NTAPI
ScsiPortAdapterControlSynchronize(
    _In_ PVOID Context)
{
    PSCSI_PORT_ADAPTER_CONTROL_CONTEXT Control = Context;
    PSCSI_PORT_DEVICE_EXTENSION DeviceExtension = Control->DeviceExtension;

    Control->Status = DeviceExtension->HwAdapterControl(
        DeviceExtension->MiniPortDeviceExtension,
        Control->ControlType,
        NULL);
    return TRUE;
}

static
SCSI_ADAPTER_CONTROL_STATUS
ScsiPortCallAdapterControl(
    _In_ PSCSI_PORT_DEVICE_EXTENSION DeviceExtension,
    _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType)
{
    SCSI_PORT_ADAPTER_CONTROL_CONTEXT Context;

    if (ControlType >= ScsiAdapterControlMax ||
        !(DeviceExtension->AdapterControlSupportedBitmap & (1UL << ControlType)))
    {
        return ScsiAdapterControlUnsuccessful;
    }

    if (!DeviceExtension->HwAdapterControl || !DeviceExtension->Interrupt[0])
        return ScsiAdapterControlUnsuccessful;

    Context.DeviceExtension = DeviceExtension;
    Context.ControlType = ControlType;
    Context.Status = ScsiAdapterControlUnsuccessful;

    KeSynchronizeExecution(DeviceExtension->Interrupt[0],
                           ScsiPortAdapterControlSynchronize,
                           &Context);
    return Context.Status;
}

VOID
ScsiPortQueryAdapterControl(
    _In_ PSCSI_PORT_DEVICE_EXTENSION DeviceExtension)
{
    PSCSI_SUPPORTED_CONTROL_TYPE_LIST List;
    ULONG Length, Index;

    DeviceExtension->AdapterControlSupportedBitmap = 0;
    DeviceExtension->AdapterStopped = FALSE;

    if (!DeviceExtension->HwAdapterControl)
        return;

    Length = FIELD_OFFSET(SCSI_SUPPORTED_CONTROL_TYPE_LIST, SupportedTypeList) +
             ScsiAdapterControlMax * sizeof(BOOLEAN);
    List = ExAllocatePoolZero(NonPagedPool, Length, TAG_POWER_CONTROL);
    if (!List)
        return;

    List->MaxControlType = ScsiAdapterControlMax;
    if (DeviceExtension->HwAdapterControl(
            DeviceExtension->MiniPortDeviceExtension,
            ScsiQuerySupportedControlTypes,
            List) == ScsiAdapterControlSuccess)
    {
        C_ASSERT(ScsiAdapterControlMax <= RTL_BITS_OF(ULONG));
        for (Index = 0; Index < ScsiAdapterControlMax; ++Index)
        {
            if (List->SupportedTypeList[Index])
                DeviceExtension->AdapterControlSupportedBitmap |= (1UL << Index);
        }
    }

    ExFreePoolWithTag(List, TAG_POWER_CONTROL);
}

static
NTSTATUS
NTAPI
ScsiPortPowerCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PSCSI_PORT_POWER_CONTEXT PowerContext = Context;
    PSCSI_PORT_DEVICE_EXTENSION DeviceExtension = PowerContext->DeviceExtension;
    NTSTATUS Status = Irp->IoStatus.Status;
    BOOLEAN RestartAdapter = FALSE;
    SCSI_ADAPTER_CONTROL_STATUS ControlStatus;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (NT_SUCCESS(Status))
    {
        RestartAdapter = (PowerContext->NewDeviceState == PowerDeviceD0 &&
                          InterlockedCompareExchange(&DeviceExtension->AdapterStopped,
                                                     FALSE,
                                                     FALSE));
    }
    else
    {
        /* Roll back a stop if the lower stack rejected the power transition. */
        RestartAdapter = PowerContext->StoppedByThisIrp;
    }

    if (RestartAdapter)
    {
        ControlStatus = ScsiPortCallAdapterControl(DeviceExtension,
                                                   ScsiRestartAdapter);
        if (ControlStatus == ScsiAdapterControlSuccess)
        {
            InterlockedExchange(&DeviceExtension->AdapterStopped, FALSE);
            ScsiPortEndRequestDrain(DeviceExtension);
        }
        else
            Irp->IoStatus.Status = STATUS_DEVICE_HARDWARE_ERROR;
    }

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    ExFreePoolWithTag(PowerContext, TAG_POWER_CONTROL);
    return STATUS_CONTINUE_COMPLETION;
}

NTSTATUS
NTAPI
ScsiPortDispatchPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PSCSI_PORT_COMMON_EXTENSION CommonExtension = DeviceObject->DeviceExtension;

    if (CommonExtension->IsFDO)
    {
        PSCSI_PORT_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
        PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
        PSCSI_PORT_POWER_CONTEXT PowerContext = NULL;
        DEVICE_POWER_STATE NewDeviceState = PowerDeviceUnspecified;
        NTSTATUS Status;

        if (IoStack->MinorFunction == IRP_MN_SET_POWER &&
            IoStack->Parameters.Power.Type == DevicePowerState)
        {
            NewDeviceState = IoStack->Parameters.Power.State.DeviceState;
            if (NewDeviceState < PowerDeviceD0 || NewDeviceState > PowerDeviceD3)
            {
                PoStartNextPowerIrp(Irp);
                Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_INVALID_PARAMETER;
            }

            if ((DeviceExtension->AdapterControlSupportedBitmap &
                 ((1UL << ScsiStopAdapter) | (1UL << ScsiRestartAdapter))) ==
                ((1UL << ScsiStopAdapter) | (1UL << ScsiRestartAdapter)) &&
                ((NewDeviceState == PowerDeviceD0 &&
                  InterlockedCompareExchange(&DeviceExtension->AdapterStopped, FALSE, FALSE)) ||
                 (NewDeviceState != PowerDeviceD0 &&
                  !InterlockedCompareExchange(&DeviceExtension->AdapterStopped, FALSE, FALSE))))
            {
                PowerContext = ExAllocatePoolWithTag(NonPagedPool,
                                                      sizeof(*PowerContext),
                                                      TAG_POWER_CONTROL);
                if (!PowerContext)
                {
                    PoStartNextPowerIrp(Irp);
                    Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_INSUFFICIENT_RESOURCES;
                }

                PowerContext->DeviceExtension = DeviceExtension;
                PowerContext->NewDeviceState = NewDeviceState;
                PowerContext->StoppedByThisIrp = FALSE;

                if (NewDeviceState != PowerDeviceD0 &&
                    !InterlockedCompareExchange(&DeviceExtension->AdapterStopped, FALSE, FALSE))
                {
                    /*
                     * Close admission and drain all accepted requests,
                     * including IRPs still waiting in per-LUN queues.
                     */
                    Status = ScsiPortBeginRequestDrain(DeviceExtension);
                    if (NT_SUCCESS(Status))
                    {
                        /*
                         * Submit flushes through the PDO/SRB path before stopping
                         * the HBA. This reaches the miniport's HwStartIo routine.
                         */
                        Status = FdoFlushAdapter(DeviceExtension);
                    }
                    if (NT_SUCCESS(Status))
                    {
                        Status = (ScsiPortCallAdapterControl(DeviceExtension,
                                                             ScsiStopAdapter) ==
                                  ScsiAdapterControlSuccess) ? STATUS_SUCCESS :
                                                               STATUS_DEVICE_HARDWARE_ERROR;
                    }
                    if (!NT_SUCCESS(Status))
                    {
                        ScsiPortEndRequestDrain(DeviceExtension);
                        ExFreePoolWithTag(PowerContext, TAG_POWER_CONTROL);
                        PoStartNextPowerIrp(Irp);
                        Irp->IoStatus.Status = Status;
                        IoCompleteRequest(Irp, IO_NO_INCREMENT);
                        return Status;
                    }

                    InterlockedExchange(&DeviceExtension->AdapterStopped, TRUE);
                    PowerContext->StoppedByThisIrp = TRUE;
                }

                IoCopyCurrentIrpStackLocationToNext(Irp);
                IoSetCompletionRoutine(Irp,
                                       ScsiPortPowerCompletion,
                                       PowerContext,
                                       TRUE,
                                       TRUE,
                                       TRUE);
                PoStartNextPowerIrp(Irp);
                return PoCallDriver(CommonExtension->LowerDevice, Irp);
            }
        }

        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(CommonExtension->LowerDevice, Irp);
    }
    else
    {
        PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

        switch (IoStack->MinorFunction)
        {
            case IRP_MN_SET_POWER:
            case IRP_MN_QUERY_POWER:
                Irp->IoStatus.Status = STATUS_SUCCESS;
                break;
        }

        NTSTATUS Status = Irp->IoStatus.Status;
        PoStartNextPowerIrp(Irp);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
}
