/*
 * PROJECT:     ReactOS Universal Serial Bus Human Interface Device Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/hid/hidclass/fdo.c
 * PURPOSE:     HID Class Driver
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
HidClassFDO_QueryCapabilitiesCompletionRoutine(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    //
    // set event
    //
    KeSetEvent(Context, 0, FALSE);

    //
    // completion is done in the HidClassFDO_QueryCapabilities routine
    //
    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS
HidClassFDO_QueryCapabilities(
    IN PDEVICE_OBJECT DeviceObject,
    IN OUT PDEVICE_CAPABILITIES Capabilities)
{
    PIRP Irp;
    KEVENT Event;
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    //
    // init event
    //
    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    //
    // now allocate the irp
    //
    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (!Irp)
    {
        //
        // no memory
        //
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    //
    // get next stack location
    //
    IoStack = IoGetNextIrpStackLocation(Irp);

    //
    // init stack location
    //
    IoStack->MajorFunction = IRP_MJ_PNP;
    IoStack->MinorFunction = IRP_MN_QUERY_CAPABILITIES;
    IoStack->Parameters.DeviceCapabilities.Capabilities = Capabilities;

    //
    // set completion routine
    //
    IoSetCompletionRoutine(Irp, HidClassFDO_QueryCapabilitiesCompletionRoutine, &Event, TRUE, TRUE, TRUE);

    //
    // init capabilities
    //
    RtlZeroMemory(Capabilities, sizeof(DEVICE_CAPABILITIES));
    Capabilities->Size = sizeof(DEVICE_CAPABILITIES);
    Capabilities->Version = 1; // FIXME hardcoded constant
    Capabilities->Address = MAXULONG;
    Capabilities->UINumber = MAXULONG;

    //
    // pnp irps have default completion code
    //
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;

    //
    // call lower  device
    //
    Status = IoCallDriver(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        //
        // wait for completion
        //
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }

    //
    // get status
    //
    Status = Irp->IoStatus.Status;

    //
    // complete request
    //
    IoFreeIrp(Irp);

    //
    // done
    //
    return Status;
}

NTSTATUS
NTAPI
HidClassFDO_DispatchRequestSynchronousCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    //
    // signal event
    //
    KeSetEvent(Context, 0, FALSE);

    //
    // done
    //
    return STATUS_MORE_PROCESSING_REQUIRED;
}


NTSTATUS
HidClassFDO_DispatchRequestSynchronous(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    KEVENT Event;
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;

    //
    // init event
    //
    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    //
    // get device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    //
    // set completion routine
    //
    IoSetCompletionRoutine(Irp, HidClassFDO_DispatchRequestSynchronousCompletion, &Event, TRUE, TRUE, TRUE);

    ASSERT(Irp->CurrentLocation > 0);
    //
    // create stack location
    //
    IoSetNextIrpStackLocation(Irp);

    //
    // get next stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    //
    // store device object
    //
    IoStack->DeviceObject = DeviceObject;

    //
    // sanity check
    //
    ASSERT(CommonDeviceExtension->DriverExtension->MajorFunction[IoStack->MajorFunction] != NULL);

    //
    // call minidriver (hidusb)
    //
    Status = CommonDeviceExtension->DriverExtension->MajorFunction[IoStack->MajorFunction](DeviceObject, Irp);

    //
    // wait for the request to finish
    //
    if (Status == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    /* Completion status is authoritative for both immediate and pending
     * requests. The completion routine keeps the IRP owned by our caller. */
    return Irp->IoStatus.Status;
}

NTSTATUS
HidClassFDO_DispatchRequest(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;

    //
    // get device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    ASSERT(Irp->CurrentLocation > 0);

    //
    // create stack location
    //
    IoSetNextIrpStackLocation(Irp);

    //
    // get next stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    //
    // store device object
    //
    IoStack->DeviceObject = DeviceObject;

    //
    // sanity check
    //
    ASSERT(CommonDeviceExtension->DriverExtension->MajorFunction[IoStack->MajorFunction] != NULL);

    //
    // call driver
    //
    Status = CommonDeviceExtension->DriverExtension->MajorFunction[IoStack->MajorFunction](DeviceObject, Irp);

    //
    // done
    //
    return Status;
}

static NTSTATUS
HidClassFDO_QueryDescriptor(
    PDEVICE_OBJECT DeviceObject,
    ULONG ControlCode,
    PVOID Buffer,
    ULONG BufferLength,
    PULONG_PTR BytesReturned)
{
    PIRP Irp;
    PIO_STACK_LOCATION IoStack;
    NTSTATUS Status;

    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    IoStack->Parameters.DeviceIoControl.IoControlCode = ControlCode;
    IoStack->Parameters.DeviceIoControl.OutputBufferLength = BufferLength;
    IoStack->Parameters.DeviceIoControl.InputBufferLength = 0;
    IoStack->Parameters.DeviceIoControl.Type3InputBuffer = NULL;
    Irp->UserBuffer = Buffer;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp->IoStatus.Information = 0;
    Status = HidClassFDO_DispatchRequestSynchronous(DeviceObject, Irp);
    *BytesReturned = Irp->IoStatus.Information;
    IoFreeIrp(Irp);
    return Status;
}

NTSTATUS
HidClassFDO_GetDescriptors(
    IN PDEVICE_OBJECT DeviceObject)
{
    PHIDCLASS_FDO_EXTENSION Extension = DeviceObject->DeviceExtension;
    NTSTATUS Status;
    ULONG_PTR Returned;
    ULONG ReportLength;

    RtlZeroMemory(&Extension->HidDescriptor, sizeof(Extension->HidDescriptor));
    Status = HidClassFDO_QueryDescriptor(DeviceObject, IOCTL_HID_GET_DEVICE_DESCRIPTOR,
                                        &Extension->HidDescriptor,
                                        sizeof(Extension->HidDescriptor), &Returned);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Returned < sizeof(HID_DESCRIPTOR) ||
        Extension->HidDescriptor.bLength < sizeof(HID_DESCRIPTOR) ||
        !Extension->HidDescriptor.bNumDescriptors ||
        Extension->HidDescriptor.DescriptorList[0].bReportType != HID_REPORT_DESCRIPTOR_TYPE ||
        !Extension->HidDescriptor.DescriptorList[0].wReportLength)
        return STATUS_DEVICE_DATA_ERROR;

    RtlZeroMemory(&Extension->Common.Attributes, sizeof(Extension->Common.Attributes));
    Status = HidClassFDO_QueryDescriptor(DeviceObject, IOCTL_HID_GET_DEVICE_ATTRIBUTES,
                                        &Extension->Common.Attributes,
                                        sizeof(Extension->Common.Attributes), &Returned);
    if (!NT_SUCCESS(Status))
        return Status;
    /* Some minidrivers return an incorrect byte count for attributes.
     * The structure's Size field is required by the HID contract. */
    if (Extension->Common.Attributes.Size != sizeof(HID_DEVICE_ATTRIBUTES))
        return STATUS_DEVICE_DATA_ERROR;

    ReportLength = Extension->HidDescriptor.DescriptorList[0].wReportLength;
    Extension->ReportDescriptor = ExAllocatePoolWithTag(NonPagedPool, ReportLength, HIDCLASS_TAG);
    if (!Extension->ReportDescriptor)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Extension->ReportDescriptor, ReportLength);
    Status = HidClassFDO_QueryDescriptor(DeviceObject, IOCTL_HID_GET_REPORT_DESCRIPTOR,
                                        Extension->ReportDescriptor, ReportLength, &Returned);
    if (NT_SUCCESS(Status) && Returned != ReportLength)
        Status = STATUS_DEVICE_DATA_ERROR;
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Extension->ReportDescriptor, HIDCLASS_TAG);
        Extension->ReportDescriptor = NULL;
    }
    return Status;
}

NTSTATUS
HidClassFDO_StartDevice(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    NTSTATUS Status;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    //
    // query capabilities
    //
    Status = HidClassFDO_QueryCapabilities(DeviceObject, &FDODeviceExtension->Capabilities);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("[HIDCLASS] Failed to retrieve capabilities %x\n", Status);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    //
    // let's start the lower device too
    //
    IoCopyCurrentIrpStackLocationToNext(Irp);
    Status = HidClassFDO_DispatchRequestSynchronous(DeviceObject, Irp);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("[HIDCLASS] Failed to start lower device with %x\n", Status);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    /* Existing collection PDOs share the parsed descriptor. Keep it
     * alive across a stop/start instead of replacing their pointers. */
    if (FDODeviceExtension->ReportDescriptor)
    {
        Status = HidClassStartReads(DeviceObject);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Status = HidClassFDO_GetDescriptors(DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("[HIDCLASS] Failed to retrieve the descriptors %x\n", Status);
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    //
    // now get the the collection description
    //
    Status = HidP_GetCollectionDescription(FDODeviceExtension->ReportDescriptor, FDODeviceExtension->HidDescriptor.DescriptorList[0].wReportLength, NonPagedPool, &FDODeviceExtension->Common.DeviceDescription);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("[HIDCLASS] Failed to retrieve the collection description %x\n", Status);
        ExFreePoolWithTag(FDODeviceExtension->ReportDescriptor, HIDCLASS_TAG);
        FDODeviceExtension->ReportDescriptor = NULL;
        RtlZeroMemory(&FDODeviceExtension->Common.DeviceDescription,
                      sizeof(FDODeviceExtension->Common.DeviceDescription));
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (!FDODeviceExtension->Common.DeviceDescription.CollectionDescLength)
    {
        HidP_FreeCollectionDescription(&FDODeviceExtension->Common.DeviceDescription);
        RtlZeroMemory(&FDODeviceExtension->Common.DeviceDescription,
                      sizeof(FDODeviceExtension->Common.DeviceDescription));
        ExFreePoolWithTag(FDODeviceExtension->ReportDescriptor, HIDCLASS_TAG);
        FDODeviceExtension->ReportDescriptor = NULL;
        Status = STATUS_DEVICE_DATA_ERROR;
    }

    if (NT_SUCCESS(Status))
        Status = HidClassStartReads(DeviceObject);
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
HidClassFDO_RemoveDevice(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    NTSTATUS Status;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    KIRQL OldIrql;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    /* Close admission before draining the report worker. The parent
     * reference survives detach until all collections/files have gone. */
    IoAcquireCancelSpinLock(&OldIrql);
    FDODeviceExtension->Removed = TRUE;
    IoReleaseCancelSpinLock(OldIrql);
    HidClassStopReads(DeviceObject);

    Status = IoAcquireRemoveLock(&FDODeviceExtension->RemoveLock, Irp);
    if (NT_SUCCESS(Status))
        IoReleaseRemoveLockAndWait(&FDODeviceExtension->RemoveLock, Irp);

    //
    // dispatch to minidriver
    //
    IoCopyCurrentIrpStackLocationToNext(Irp);
    Status = HidClassFDO_DispatchRequestSynchronous(DeviceObject, Irp);

    //
    // complete request
    //
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    //
    // detach and delete device
    //
    IoDetachDevice(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);
    IoDeleteDevice(DeviceObject);
    HidClassReleaseParent(DeviceObject);

    return Status;
}

NTSTATUS
HidClassFDO_CopyDeviceRelations(
    IN PDEVICE_OBJECT DeviceObject,
    OUT PDEVICE_RELATIONS *OutRelations)
{
    PDEVICE_RELATIONS DeviceRelations;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    ULONG Index;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    //
    // allocate result
    //
    DeviceRelations = ExAllocatePoolWithTag(NonPagedPool,
                                            FIELD_OFFSET(DEVICE_RELATIONS, Objects) +
                                            (SIZE_T)FDODeviceExtension->DeviceRelations->Count * sizeof(PDEVICE_OBJECT),
                                            HIDCLASS_TAG);
    if (!DeviceRelations)
    {
        //
        // no memory
        //
        *OutRelations = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    //
    // copy device objects
    //
    DeviceRelations->Count = 0;
    for (Index = 0; Index < FDODeviceExtension->DeviceRelations->Count; Index++)
    {
        if (!FDODeviceExtension->DeviceRelations->Objects[Index])
            continue;
        //
        // reference pdo
        //
        ObReferenceObject(FDODeviceExtension->DeviceRelations->Objects[Index]);

        //
        // store object
        //
        DeviceRelations->Objects[DeviceRelations->Count++] = FDODeviceExtension->DeviceRelations->Objects[Index];
    }

    //
    // store result
    //
    *OutRelations = DeviceRelations;
    return STATUS_SUCCESS;
}

NTSTATUS
HidClassFDO_DeviceRelations(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    PIO_STACK_LOCATION IoStack;
    NTSTATUS Status;
    PDEVICE_RELATIONS DeviceRelations;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    //
    // get current irp stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    //
    // check relations type
    //
    if (IoStack->Parameters.QueryDeviceRelations.Type != BusRelations)
    {
        //
        // only bus relations are handled
        //
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject, Irp);
    }

    KeWaitForSingleObject(&FDODeviceExtension->RelationsMutex, Executive, KernelMode, FALSE, NULL);
    if (FDODeviceExtension->Removed || !FDODeviceExtension->ReportDescriptor)
    {
        /* PnP can query before the first successful start. Do not cache
         * an empty relation that would hide all collections permanently. */
        DeviceRelations = ExAllocatePoolWithTag(NonPagedPool,
                                               FIELD_OFFSET(DEVICE_RELATIONS, Objects),
                                               HIDCLASS_TAG);
        Status = DeviceRelations ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
        if (DeviceRelations)
            DeviceRelations->Count = 0;
        Irp->IoStatus.Information = (ULONG_PTR)DeviceRelations;
        Irp->IoStatus.Status = Status;
        KeReleaseMutex(&FDODeviceExtension->RelationsMutex, FALSE);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (FDODeviceExtension->DeviceRelations == NULL)
    {
        //
        // time to create the pdos
        //
        Status = HidClassPDO_CreatePDO(DeviceObject, &FDODeviceExtension->DeviceRelations);
        if (!NT_SUCCESS(Status))
        {
            //
            // failed
            //
            DPRINT1("[HIDCLASS] HidClassPDO_CreatePDO failed with %x\n", Status);
            Irp->IoStatus.Status = Status;
            KeReleaseMutex(&FDODeviceExtension->RelationsMutex, FALSE);
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
    }

    else
    {
        Status = HidClassPDO_RefreshPDOs(DeviceObject);
        if (!NT_SUCCESS(Status))
        {
            KeReleaseMutex(&FDODeviceExtension->RelationsMutex, FALSE);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
    }

    //
    // now copy device relations
    //
    Status = HidClassFDO_CopyDeviceRelations(DeviceObject, &DeviceRelations);
    KeReleaseMutex(&FDODeviceExtension->RelationsMutex, FALSE);
    //
    // store result
    //
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = (ULONG_PTR)DeviceRelations;

    //
    // complete request
    //
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
HidClassFDO_PnP(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    NTSTATUS Status;

    //
    // get device extension
    //
    FDODeviceExtension = DeviceObject->DeviceExtension;
    ASSERT(FDODeviceExtension->Common.IsFDO);

    //
    // get current irp stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    switch (IoStack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        {
             return HidClassFDO_StartDevice(DeviceObject, Irp);
        }
        case IRP_MN_REMOVE_DEVICE:
        {
             return HidClassFDO_RemoveDevice(DeviceObject, Irp);
        }
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        {
            if (IoStack->MinorFunction == IRP_MN_SURPRISE_REMOVAL)
            {
                KIRQL OldIrql;
                IoAcquireCancelSpinLock(&OldIrql);
                FDODeviceExtension->Removed = TRUE;
                IoReleaseCancelSpinLock(OldIrql);
            }
            HidClassStopReads(DeviceObject);
            KeWaitForSingleObject(&FDODeviceExtension->ControlMutex, Executive, KernelMode, FALSE, NULL);
            IoCopyCurrentIrpStackLocationToNext(Irp);
            Status = HidClassFDO_DispatchRequestSynchronous(DeviceObject, Irp);
            KeReleaseMutex(&FDODeviceExtension->ControlMutex, FALSE);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
        case IRP_MN_QUERY_DEVICE_RELATIONS:
        {
             return HidClassFDO_DeviceRelations(DeviceObject, Irp);
        }
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        {
            //
            // set status to success and fall through
            //
            Irp->IoStatus.Status = STATUS_SUCCESS;
        }
        default:
        {
            //
            // dispatch to mini driver
            //
           IoCopyCurrentIrpStackLocationToNext(Irp);
           Status = HidClassFDO_DispatchRequest(DeviceObject, Irp);
           return Status;
        }
    }
}
