/*
 * PROJECT:     PCI IDE bus driver extension
 * LICENSE:     See COPYING in the top level directory
 * PURPOSE:     Power support functions
 * COPYRIGHT:   Copyright 2023 Dmitry Borisov <di.sean@protonmail.com>
 */

#include "pciidex.h"

static
NTSTATUS
PciIdeXPdoDispatchPower(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;
    POWER_STATE PowerState;

    IoStack = IoGetCurrentIrpStackLocation(Irp);
    Status = Irp->IoStatus.Status;

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_QUERY_POWER:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SET_POWER:
            PowerState = IoStack->Parameters.Power.State;
            switch (IoStack->Parameters.Power.Type)
            {
                case DevicePowerState:
                    if (PowerState.DeviceState < PowerDeviceD0 ||
                        PowerState.DeviceState > PowerDeviceD3)
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        break;
                    }

                    PdoExtension->Common.DevicePowerState = PowerState.DeviceState;
                    PoSetPowerState(PdoExtension->Common.Self,
                                    DevicePowerState,
                                    PowerState);
                    Status = STATUS_SUCCESS;
                    break;

                case SystemPowerState:
                    if (PowerState.SystemState < PowerSystemWorking ||
                        PowerState.SystemState > PowerSystemShutdown)
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        break;
                    }

                    PdoExtension->Common.SystemPowerState = PowerState.SystemState;
                    PoSetPowerState(PdoExtension->Common.Self,
                                    SystemPowerState,
                                    PowerState);
                    Status = STATUS_SUCCESS;
                    break;

                default:
                    Status = STATUS_NOT_SUPPORTED;
                    break;
            }
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    PoStartNextPowerIrp(Irp);
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/*
 * The FDO's lower stack may complete a power IRP asynchronously. Keep the
 * remove lock until that completion, otherwise device removal can tear down
 * the extension while the forwarded IRP is still in flight.
 */
static
NTSTATUS
NTAPI
PciIdeXPowerCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PCOMMON_DEVICE_EXTENSION CommonExt = Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    IoReleaseRemoveLock(&CommonExt->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static
NTSTATUS
PciIdeXFdoDispatchPower(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp)
{
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp,
                           PciIdeXPowerCompletion,
                           &FdoExtension->Common,
                           TRUE,
                           TRUE,
                           TRUE);
    PoStartNextPowerIrp(Irp);
    return PoCallDriver(FdoExtension->Common.LowerDeviceObject, Irp);
}

NTSTATUS
NTAPI
PciIdeXDispatchPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PCOMMON_DEVICE_EXTENSION CommonExt = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&CommonExt->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        /* Every power IRP must release its power-manager sequencing slot. */
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);

        return Status;
    }

    if (IS_FDO(CommonExt))
    {
        /*
         * The completion routine owns the remove-lock release for this
         * forwarded request, including synchronous lower-driver completion.
         */
        return PciIdeXFdoDispatchPower((PVOID)CommonExt, Irp);
    }

    Status = PciIdeXPdoDispatchPower((PVOID)CommonExt, Irp);
    IoReleaseRemoveLock(&CommonExt->RemoveLock, Irp);
    return Status;
}
