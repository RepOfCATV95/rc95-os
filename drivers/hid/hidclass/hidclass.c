/*
 * PROJECT:     ReactOS Universal Serial Bus Human Interface Device Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/hid/hidclass/hidclass.c
 * PURPOSE:     HID Class Driver
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

static LPWSTR ClientIdentificationAddress = L"HIDCLASS";
static ULONG HidClassDeviceNumber = 0;

NTSTATUS
NTAPI
DllInitialize(
    IN PUNICODE_STRING RegistryPath)
{
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DllUnload(VOID)
{
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
HidClassAddDevice(
    IN PDRIVER_OBJECT DriverObject,
    IN PDEVICE_OBJECT PhysicalDeviceObject)
{
    WCHAR CharDeviceName[64];
    NTSTATUS Status;
    UNICODE_STRING DeviceName;
    PDEVICE_OBJECT NewDeviceObject;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    ULONG DeviceExtensionSize;
    ULONG DeviceNumber;
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    /* increment device number */
    DeviceNumber = (ULONG)InterlockedIncrement((PLONG)&HidClassDeviceNumber);

    /* construct device name */
    _swprintf(CharDeviceName, L"\\Device\\_HID%08x", DeviceNumber);

    /* initialize device name */
    RtlInitUnicodeString(&DeviceName, CharDeviceName);

    /* get driver object extension */
    DriverExtension = IoGetDriverObjectExtension(DriverObject, ClientIdentificationAddress);
    if (!PhysicalDeviceObject || !DriverExtension || !DriverExtension->AddDevice)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* calculate device extension size */
    if (DriverExtension->DeviceExtensionSize > MAXULONG - sizeof(HIDCLASS_FDO_EXTENSION))
        return STATUS_INVALID_PARAMETER;
    DeviceExtensionSize = sizeof(HIDCLASS_FDO_EXTENSION) + DriverExtension->DeviceExtensionSize;

    /* now create the device */
    Status = IoCreateDevice(DriverObject, DeviceExtensionSize, &DeviceName, FILE_DEVICE_UNKNOWN, 0, FALSE, &NewDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        /* failed to create device object */
        return Status;
    }

    /* get device extension */
    FDODeviceExtension = NewDeviceObject->DeviceExtension;

    /* zero device extension */
    RtlZeroMemory(FDODeviceExtension, DeviceExtensionSize);

    /* initialize device extension */
    FDODeviceExtension->Common.IsFDO = TRUE;
    FDODeviceExtension->Common.DriverExtension = DriverExtension;
    FDODeviceExtension->Common.HidDeviceExtension.PhysicalDeviceObject = PhysicalDeviceObject;
    FDODeviceExtension->Common.HidDeviceExtension.MiniDeviceExtension = (PVOID)((ULONG_PTR)FDODeviceExtension + sizeof(HIDCLASS_FDO_EXTENSION));
    Status = IoAttachDeviceToDeviceStackSafe(NewDeviceObject, PhysicalDeviceObject,
                                               &FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        /* no PDO */
        IoDeleteDevice(NewDeviceObject);
        DPRINT1("[HIDCLASS] failed to attach to device stack\n");
        return Status;
    }

    /* sanity check */
    ASSERT(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);

    /* increment stack size */
    NewDeviceObject->StackSize++;

    /* init device object */
    NewDeviceObject->Flags |= DO_BUFFERED_IO;
    if (FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject->Flags & DO_POWER_PAGABLE)
        NewDeviceObject->Flags |= DO_POWER_PAGABLE;

    /* now call driver provided add device routine */
    ASSERT(DriverExtension->AddDevice != 0);
    Status = DriverExtension->AddDevice(DriverObject, NewDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        /* failed */
        DPRINT1("HIDCLASS: AddDevice failed with %x\n", Status);
        IoDetachDevice(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);
        IoDeleteDevice(NewDeviceObject);
        return Status;
    }

    FDODeviceExtension->References = 1;
    ObReferenceObject(NewDeviceObject);
    IoInitializeRemoveLock(&FDODeviceExtension->RemoveLock, HIDCLASS_TAG, 0, 0);
    KeInitializeMutex(&FDODeviceExtension->RelationsMutex, 0);
    KeInitializeMutex(&FDODeviceExtension->ControlMutex, 0);
    InitializeListHead(&FDODeviceExtension->ReadQueue);
    InitializeListHead(&FDODeviceExtension->OpenFiles);
    KeInitializeEvent(&FDODeviceExtension->ReadReady, SynchronizationEvent, FALSE);
    KeInitializeEvent(&FDODeviceExtension->StopEvent, NotificationEvent, FALSE);
    FDODeviceExtension->PollInterval = 10;

    /* Publish only after the minidriver has initialized its extension. */
    NewDeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return Status;
}

VOID
NTAPI
HidClassDriverUnload(
    IN PDRIVER_OBJECT DriverObject)
{
    PHIDCLASS_DRIVER_EXTENSION Extension =
        IoGetDriverObjectExtension(DriverObject, ClientIdentificationAddress);
    if (Extension && Extension->DriverUnload)
        Extension->DriverUnload(DriverObject);
}

NTSTATUS
NTAPI
HidClass_Create(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;
    PHIDCLASS_PDO_DEVICE_EXTENSION PDODeviceExtension;
    PHIDCLASS_FILEOP_CONTEXT Context;
    PHIDCLASS_FDO_EXTENSION Parent;
    PHIDP_COLLECTION_DESC Collection;
    KIRQL OldIrql;

    //
    // get device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;
    if (CommonDeviceExtension->IsFDO)
    {
         //
         // only supported for PDO
         //
         Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
         IoCompleteRequest(Irp, IO_NO_INCREMENT);
         return STATUS_UNSUCCESSFUL;
    }

    //
    // must be a PDO
    //
    ASSERT(CommonDeviceExtension->IsFDO == FALSE);

    //
    // get device extension
    //
    PDODeviceExtension = DeviceObject->DeviceExtension;

    //
    // get stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    if (!IoStack->FileObject)
    {
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }

    DPRINT("ShareAccess %x\n", IoStack->Parameters.Create.ShareAccess);
    DPRINT("Options %x\n", IoStack->Parameters.Create.Options);


    //
    // allocate context
    //
    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(HIDCLASS_FILEOP_CONTEXT), HIDCLASS_TAG);
    if (!Context)
    {
        //
        // no memory
        //
        Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    //
    // init context
    //
    RtlZeroMemory(Context, sizeof(HIDCLASS_FILEOP_CONTEXT));
    Context->DeviceExtension = PDODeviceExtension;
    Context->ParentObject = PDODeviceExtension->FDODeviceObject;
    Context->CollectionObject = DeviceObject;
    Parent = Context->ParentObject->DeviceExtension;
    Collection = HidClassPDO_GetCollectionDescription(&PDODeviceExtension->Common.DeviceDescription,
                                                      PDODeviceExtension->CollectionNumber);
    if (Parent->Common.DriverExtension->DevicesArePolled && Collection && Collection->InputLength)
    {
        Context->ReportLength = Collection->InputLength;
        Context->ReportCapacity = 32;
        Context->ReportQueue = ExAllocatePoolWithTag(NonPagedPool,
                                                   (SIZE_T)Context->ReportLength * Context->ReportCapacity,
                                                   HIDCLASS_TAG);
        if (!Context->ReportQueue)
        {
            ExFreePoolWithTag(Context, HIDCLASS_TAG);
            Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    HidClassReferenceParent(Context->ParentObject);
    ObReferenceObject(DeviceObject);
    KeInitializeEvent(&Context->ReadsIdle, NotificationEvent, TRUE);
    InitializeListHead(&Context->FileLink);
    IoAcquireCancelSpinLock(&OldIrql);
    InsertTailList(&Parent->OpenFiles, &Context->FileLink);
    KeSetEvent(&Parent->ReadReady, IO_NO_INCREMENT, FALSE);
    IoReleaseCancelSpinLock(OldIrql);

    //
    // store context
    //
    ASSERT(IoStack->FileObject);
    IoStack->FileObject->FsContext = Context;

    //
    // done
    //
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* Every published collection and open file owns one reference to the
 * parent. The parsed descriptor is immutable until the final release. */
VOID
HidClassReferenceParent(PDEVICE_OBJECT ParentObject)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    ObReferenceObject(ParentObject);
    InterlockedIncrement(&Parent->References);
}

VOID
HidClassReleaseParent(PDEVICE_OBJECT ParentObject)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    if (InterlockedDecrement(&Parent->References) == 0)
    {
        ASSERT(Parent->Removed && !Parent->ReadThread);
        if (Parent->ReportDescriptor)
        {
            HidP_FreeCollectionDescription(&Parent->Common.DeviceDescription);
            ExFreePoolWithTag(Parent->ReportDescriptor, HIDCLASS_TAG);
        }
        if (Parent->DeviceRelations)
            ExFreePoolWithTag(Parent->DeviceRelations, HIDCLASS_TAG);
    }
    ObDereferenceObject(ParentObject);
}

static NTSTATUS
HidClassComplete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Caller owns the IRP (it is no longer on the queue). Nothing may
 * dereference File after decrementing its outstanding read count. */
static VOID
HidClassFinishRead(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    PHIDCLASS_FILEOP_CONTEXT File = Irp->Tail.Overlay.DriverContext[0];
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = File->DeviceExtension;
    KIRQL OldIrql;

    IoAcquireCancelSpinLock(&OldIrql);
    if (File->Closing || Irp->Cancel)
    {
        Status = STATUS_CANCELLED;
        Information = 0;
    }
    else if (Pdo->Removed || Pdo->FDODeviceExtension->Removed)
    {
        Status = STATUS_DEVICE_REMOVED;
        Information = 0;
    }
    else if (!Pdo->Started || !Pdo->FDODeviceExtension->Started)
    {
        Status = STATUS_DEVICE_NOT_READY;
        Information = 0;
    }
    ASSERT(File->ReadCount && Pdo->ReadCount);
    if (--Pdo->ReadCount == 0)
        KeSetEvent(&Pdo->ReadsIdle, IO_NO_INCREMENT, FALSE);
    if (--File->ReadCount == 0)
        KeSetEvent(&File->ReadsIdle, IO_NO_INCREMENT, FALSE);
    IoReleaseCancelSpinLock(OldIrql);
    HidClassComplete(Irp, Status, Information);
}

static VOID NTAPI
HidClassCancelRead(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    HidClassFinishRead(Irp, STATUS_CANCELLED, 0);
}

/* Cancel, dequeue and requeue all serialize on the I/O cancel lock. */
static PIRP
HidClassTakeRead(PHIDCLASS_FDO_EXTENSION Parent,
                 PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
                 PHIDCLASS_FILEOP_CONTEXT File)
{
    PLIST_ENTRY Entry;
    PIRP Irp;
    KIRQL OldIrql;

    IoAcquireCancelSpinLock(&OldIrql);
    for (Entry = Parent->ReadQueue.Flink; Entry != &Parent->ReadQueue; Entry = Entry->Flink)
    {
        PHIDCLASS_FILEOP_CONTEXT Owner;
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Owner = Irp->Tail.Overlay.DriverContext[0];
        if ((File && Owner != File) || (Pdo && Owner->DeviceExtension != Pdo))
            continue;
        if (!IoSetCancelRoutine(Irp, NULL))
            continue;
        RemoveEntryList(Entry);
        IoReleaseCancelSpinLock(OldIrql);
        return Irp;
    }
    IoReleaseCancelSpinLock(OldIrql);
    return NULL;
}

static NTSTATUS
HidClassReadState(PHIDCLASS_FDO_EXTENSION Parent, PIRP Irp)
{
    PHIDCLASS_FILEOP_CONTEXT File = Irp->Tail.Overlay.DriverContext[0];
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = File->DeviceExtension;
    if (Irp->Cancel || File->Closing)
        return STATUS_CANCELLED;
    if (Parent->Removed || Pdo->Removed)
        return STATUS_DEVICE_REMOVED;
    if (!Parent->Started || !Pdo->Started)
        return STATUS_DEVICE_NOT_READY;
    return STATUS_SUCCESS;
}

static BOOLEAN
HidClassRequeueRead(PHIDCLASS_FDO_EXTENSION Parent, PIRP Irp)
{
    KIRQL OldIrql;
    NTSTATUS Status;
    IoAcquireCancelSpinLock(&OldIrql);
    Status = HidClassReadState(Parent, Irp);
    if (NT_SUCCESS(Status))
    {
        IoSetCancelRoutine(Irp, HidClassCancelRead);
        InsertTailList(&Parent->ReadQueue, &Irp->Tail.Overlay.ListEntry);
        KeSetEvent(&Parent->ReadReady, IO_NO_INCREMENT, FALSE);
    }
    IoReleaseCancelSpinLock(OldIrql);
    if (!NT_SUCCESS(Status))
        HidClassFinishRead(Irp, Status, 0);
    return NT_SUCCESS(Status);
}

static VOID
HidClassDrainReads(PHIDCLASS_FDO_EXTENSION Parent,
                   PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
                   PHIDCLASS_FILEOP_CONTEXT File,
                   NTSTATUS Status)
{
    PIRP Irp;
    while ((Irp = HidClassTakeRead(Parent, Pdo, File)) != NULL)
        HidClassFinishRead(Irp, Status, 0);
}

static NTSTATUS NTAPI
HidClassReportComplete(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* With a zero interval only an outstanding read requests polling.
 * Otherwise poll while at least one started collection is open. */
static BOOLEAN
HidClassHasPollClients(PHIDCLASS_FDO_EXTENSION Parent)
{
    PLIST_ENTRY Entry;
    if (!Parent->Started || Parent->Removed)
        return FALSE;
    if (!Parent->PollInterval && IsListEmpty(&Parent->ReadQueue))
        return FALSE;
    for (Entry = Parent->OpenFiles.Flink; Entry != &Parent->OpenFiles; Entry = Entry->Flink)
    {
        PHIDCLASS_FILEOP_CONTEXT File = CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, FileLink);
        if (!File->Closing && File->ReportQueue && File->DeviceExtension->Started &&
            !File->DeviceExtension->Removed)
            return TRUE;
    }
    return FALSE;
}

/* One transport read at a time. The worker owns the lower IRP until its
 * completion event is signalled, even when cancellation is requested. */
static NTSTATUS
HidClassFetchReport(PDEVICE_OBJECT ParentObject, PIRP Request,
                    PUCHAR Buffer, ULONG Length, PULONG Received)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    PIRP LowerIrp;
    PIO_STACK_LOCATION Stack;
    KEVENT Complete;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    KIRQL OldIrql;

    *Received = 0;
    LowerIrp = IoAllocateIrp(ParentObject->StackSize, FALSE);
    if (!LowerIrp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(&Complete, NotificationEvent, FALSE);
    LowerIrp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    LowerIrp->UserBuffer = Buffer;
    Stack = IoGetNextIrpStackLocation(LowerIrp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_HID_READ_REPORT;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = Length;
    Stack->DeviceObject = ParentObject;
    IoSetCompletionRoutine(LowerIrp, HidClassReportComplete, &Complete, TRUE, TRUE, TRUE);
    Status = HidClassFDO_DispatchRequest(ParentObject, LowerIrp);
    UNREFERENCED_PARAMETER(Status);

    Timeout.QuadPart = -100000; /* check cancellation every 10 ms */
    while (KeWaitForSingleObject(&Complete, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        IoAcquireCancelSpinLock(&OldIrql);
        Status = Request ? HidClassReadState(Parent, Request) :
                 (HidClassHasPollClients(Parent) ? STATUS_SUCCESS : STATUS_CANCELLED);
        IoReleaseCancelSpinLock(OldIrql);
        if (!NT_SUCCESS(Status))
        {
            IoCancelIrp(LowerIrp);
            KeWaitForSingleObject(&Complete, Executive, KernelMode, FALSE, NULL);
            break;
        }
    }

    Status = LowerIrp->IoStatus.Status;
    if (NT_SUCCESS(Status))
    {
        if (LowerIrp->IoStatus.Information > Length)
            Status = STATUS_DEVICE_DATA_ERROR;
        else
            *Received = (ULONG)LowerIrp->IoStatus.Information;
    }
    IoFreeIrp(LowerIrp);
    return Status;
}

static PHIDP_REPORT_IDS
HidClassFindInputReport(PHIDP_DEVICE_DESC Description, UCHAR Collection,
                        PUCHAR Buffer, ULONG Received)
{
    ULONG Index;
    PHIDP_REPORT_IDS Report;
    for (Index = 0; Index < Description->ReportIDsLength; ++Index)
    {
        Report = &Description->ReportIDs[Index];
        if (Report->CollectionNumber == Collection && Report->InputLength &&
            Received >= Report->InputLength &&
            (!Report->ReportID || Buffer[0] == Report->ReportID))
            return Report;
    }
    return NULL;
}

static NTSTATUS
HidClassCopyReport(PIRP Irp, PUCHAR Buffer, ULONG Received, PULONG Copied)
{
    PHIDCLASS_FILEOP_CONTEXT File = Irp->Tail.Overlay.DriverContext[0];
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = File->DeviceExtension;
    PHIDP_COLLECTION_DESC Collection;
    PHIDP_REPORT_IDS Report;
    PUCHAR Address;
    ULONG Offset;

    *Copied = 0;
    Report = HidClassFindInputReport(&Pdo->Common.DeviceDescription,
                                    (UCHAR)Pdo->CollectionNumber, Buffer, Received);
    if (!Report)
        return STATUS_NO_DATA_DETECTED;
    Collection = HidClassPDO_GetCollectionDescription(&Pdo->Common.DeviceDescription,
                                                      Pdo->CollectionNumber);
    Received = Report->InputLength;
    if (!Collection || Collection->InputLength < Received + (Report->ReportID == 0))
        return STATUS_DEVICE_DATA_ERROR;
    if (!Irp->MdlAddress || MmGetMdlByteCount(Irp->MdlAddress) < Collection->InputLength)
        return STATUS_INVALID_USER_BUFFER;
    Address = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    if (!Address)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Zero padding and the implicit report ID for an unnumbered report.
     * Numbered reports retain their ID at offset zero. */
    Offset = !Report->ReportID && Collection->InputLength > Received ? 1 : 0;
    RtlZeroMemory(Address, Collection->InputLength);
    RtlCopyMemory(Address + Offset, Buffer, Received);
    *Copied = Collection->InputLength;
    return STATUS_SUCCESS;
}

/* Route an incoming report to another waiting collection if the request
 * that drove the transport read belongs to a different collection. */
static PIRP
HidClassTakeMatchingRead(PHIDCLASS_FDO_EXTENSION Parent, PUCHAR Buffer, ULONG Received)
{
    PLIST_ENTRY Entry;
    PIRP Irp;
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    for (Entry = Parent->ReadQueue.Flink; Entry != &Parent->ReadQueue; Entry = Entry->Flink)
    {
        PHIDCLASS_FILEOP_CONTEXT File;
        PHIDCLASS_PDO_DEVICE_EXTENSION Pdo;
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        File = Irp->Tail.Overlay.DriverContext[0];
        Pdo = File->DeviceExtension;
        if (!NT_SUCCESS(HidClassReadState(Parent, Irp)) ||
            !HidClassFindInputReport(&Pdo->Common.DeviceDescription,
                                     (UCHAR)Pdo->CollectionNumber, Buffer, Received))
            continue;
        if (!IoSetCancelRoutine(Irp, NULL))
            continue;
        RemoveEntryList(Entry);
        IoReleaseCancelSpinLock(OldIrql);
        return Irp;
    }
    IoReleaseCancelSpinLock(OldIrql);
    return NULL;
}

/* The poll worker is the sole producer. Each open file has its own
 * bounded queue; when it fills, retain the most recent reports. */
static VOID
HidClassBufferPolledReport(PHIDCLASS_FDO_EXTENSION Parent, PUCHAR Buffer, ULONG Received)
{
    PLIST_ENTRY Entry;
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    if (!Parent->Started)
    {
        IoReleaseCancelSpinLock(OldIrql);
        return;
    }
    for (Entry = Parent->OpenFiles.Flink; Entry != &Parent->OpenFiles; Entry = Entry->Flink)
    {
        PHIDCLASS_FILEOP_CONTEXT File = CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, FileLink);
        PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = File->DeviceExtension;
        PHIDP_REPORT_IDS Report;
        ULONG Offset, Slot;
        PUCHAR Destination;
        if (File->Closing || !File->ReportQueue || !Pdo->Started || Pdo->Removed)
            continue;
        Report = HidClassFindInputReport(&Pdo->Common.DeviceDescription,
                                         (UCHAR)Pdo->CollectionNumber, Buffer, Received);
        if (!Report)
            continue;
        Offset = !Report->ReportID ? 1 : 0;
        if (Offset + Report->InputLength > File->ReportLength)
            continue;
        if (File->ReportCount == File->ReportCapacity)
        {
            File->ReportHead = (File->ReportHead + 1) % File->ReportCapacity;
            --File->ReportCount;
        }
        Slot = (File->ReportHead + File->ReportCount) % File->ReportCapacity;
        Destination = File->ReportQueue + (SIZE_T)Slot * File->ReportLength;
        RtlZeroMemory(Destination, File->ReportLength);
        RtlCopyMemory(Destination + Offset, Buffer, Report->InputLength);
        ++File->ReportCount;
    }
    IoReleaseCancelSpinLock(OldIrql);
}

static PIRP
HidClassTakeBufferedRead(PHIDCLASS_FDO_EXTENSION Parent)
{
    PLIST_ENTRY Entry;
    PIRP Irp;
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    for (Entry = Parent->ReadQueue.Flink; Entry != &Parent->ReadQueue; Entry = Entry->Flink)
    {
        PHIDCLASS_FILEOP_CONTEXT File;
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        File = Irp->Tail.Overlay.DriverContext[0];
        if (!File->ReportCount || !IoSetCancelRoutine(Irp, NULL))
            continue;
        RemoveEntryList(Entry);
        IoReleaseCancelSpinLock(OldIrql);
        return Irp;
    }
    IoReleaseCancelSpinLock(OldIrql);
    return NULL;
}

static VOID
HidClassDeliverBufferedRead(PHIDCLASS_FDO_EXTENSION Parent, PIRP Irp)
{
    PHIDCLASS_FILEOP_CONTEXT File = Irp->Tail.Overlay.DriverContext[0];
    PUCHAR Address = NULL;
    ULONG Length = 0;
    NTSTATUS Status;
    KIRQL OldIrql;
    if (Irp->MdlAddress && MmGetMdlByteCount(Irp->MdlAddress) >= File->ReportLength)
        Address = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);

    IoAcquireCancelSpinLock(&OldIrql);
    Status = HidClassReadState(Parent, Irp);
    if (NT_SUCCESS(Status))
    {
        if (!Address)
            Status = STATUS_INVALID_USER_BUFFER;
        else if (File->ReportCount)
        {
            Length = File->ReportLength;
            RtlCopyMemory(Address, File->ReportQueue + (SIZE_T)File->ReportHead * Length, Length);
            File->ReportHead = (File->ReportHead + 1) % File->ReportCapacity;
            --File->ReportCount;
        }
        else
            Status = STATUS_NO_DATA_DETECTED; /* a concurrent flush */
    }
    IoReleaseCancelSpinLock(OldIrql);
    if (Status == STATUS_NO_DATA_DETECTED)
        HidClassRequeueRead(Parent, Irp);
    else
        HidClassFinishRead(Irp, Status, Length);
}

static VOID
HidClassPollLoop(PDEVICE_OBJECT ParentObject, PUCHAR Buffer, ULONG Length)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    PIRP Irp;
    ULONG Received, Interval;
    BOOLEAN Poll;
    NTSTATUS Status;
    KIRQL OldIrql;
    LARGE_INTEGER Delay;
    for (;;)
    {
        while ((Irp = HidClassTakeBufferedRead(Parent)) != NULL)
            HidClassDeliverBufferedRead(Parent, Irp);
        IoAcquireCancelSpinLock(&OldIrql);
        if (!Parent->Started)
        {
            IoReleaseCancelSpinLock(OldIrql);
            return;
        }
        Poll = HidClassHasPollClients(Parent);
        Interval = Parent->PollInterval;
        IoReleaseCancelSpinLock(OldIrql);
        if (!Poll)
        {
            KeWaitForSingleObject(&Parent->ReadReady, Executive, KernelMode, FALSE, NULL);
            continue;
        }

        Status = Buffer ? HidClassFetchReport(ParentObject, NULL, Buffer, Length, &Received) :
                          STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(Status) && Received)
            HidClassBufferPolledReport(Parent, Buffer, Received);
        else if (!NT_SUCCESS(Status) && Status != STATUS_NO_DATA_DETECTED &&
                 Status != STATUS_IO_TIMEOUT && Status != STATUS_CANCELLED)
            HidClassDrainReads(Parent, NULL, NULL, Status);

        while ((Irp = HidClassTakeBufferedRead(Parent)) != NULL)
            HidClassDeliverBufferedRead(Parent, Irp);

        /* Zero means demand polling, not a tight retry loop. */
        Delay.QuadPart = -(LONGLONG)(Interval ? Interval : 10) * 10000;
        KeWaitForSingleObject(&Parent->StopEvent, Executive, KernelMode, FALSE, &Delay);
    }
}

static VOID NTAPI
HidClassReadThread(PVOID Context)
{
    PDEVICE_OBJECT ParentObject = Context;
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    PIRP Irp, Match;
    PUCHAR Buffer;
    ULONG Length = Parent->ReadBufferLength, Received, Copied, Interval;
    NTSTATUS Status;
    KIRQL OldIrql;
    LARGE_INTEGER Delay;
    BOOLEAN Retry;

    Buffer = Parent->ReadBuffer;
    if (Parent->Common.DriverExtension->DevicesArePolled)
    {
        HidClassPollLoop(ParentObject, Buffer, Length);
        goto done;
    }

    for (;;)
    {
        KeWaitForSingleObject(&Parent->ReadReady, Executive, KernelMode, FALSE, NULL);
        for (;;)
        {
            IoAcquireCancelSpinLock(&OldIrql);
            if (!Parent->Started)
            {
                IoReleaseCancelSpinLock(OldIrql);
                goto done;
            }
            Interval = Parent->Common.DriverExtension->DevicesArePolled ? Parent->PollInterval : 0;
            IoReleaseCancelSpinLock(OldIrql);
            Irp = HidClassTakeRead(Parent, NULL, NULL);
            if (!Irp)
                break;

            IoAcquireCancelSpinLock(&OldIrql);
            Status = HidClassReadState(Parent, Irp);
            IoReleaseCancelSpinLock(OldIrql);
            Copied = 0;
            Retry = FALSE;
            if (NT_SUCCESS(Status))
            {
                if (!Buffer)
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                else
                {
                    Status = HidClassFetchReport(ParentObject, Irp, Buffer, Length, &Received);
                    if (NT_SUCCESS(Status) && Received)
                    {
                        Status = HidClassCopyReport(Irp, Buffer, Received, &Copied);
                        if (Status == STATUS_NO_DATA_DETECTED)
                        {
                            Match = HidClassTakeMatchingRead(Parent, Buffer, Received);
                            if (Match)
                            {
                                NTSTATUS MatchStatus = HidClassCopyReport(Match, Buffer, Received, &Copied);
                                HidClassFinishRead(Match, MatchStatus, Copied);
                            }
                            Retry = TRUE;
                        }
                    }
                    else if ((NT_SUCCESS(Status) && !Received) ||
                             (Parent->Common.DriverExtension->DevicesArePolled &&
                              (Status == STATUS_NO_DATA_DETECTED || Status == STATUS_IO_TIMEOUT)))
                        Retry = TRUE;
                }
            }

            if (Retry)
                HidClassRequeueRead(Parent, Irp);
            else
                HidClassFinishRead(Irp, Status, Copied);

            /* Rate limit polled devices and empty reports. Stop wakes this
             * wait immediately even with a large configured interval. */
            if (Interval || Retry)
            {
                Delay.QuadPart = -(LONGLONG)(Interval ? Interval : 10) * 10000;
                KeWaitForSingleObject(&Parent->StopEvent, Executive, KernelMode, FALSE, &Delay);
            }
        }
    }
done:
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
HidClassStartReads(PDEVICE_OBJECT ParentObject)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG Index, Length = 0;

    if (Parent->Removed)
        return STATUS_DEVICE_REMOVED;
    if (Parent->ReadThread)
        return STATUS_SUCCESS;
    for (Index = 0; Index < Parent->Common.DeviceDescription.ReportIDsLength; ++Index)
        Length = max(Length, Parent->Common.DeviceDescription.ReportIDs[Index].InputLength);
    if (Length)
    {
        Parent->ReadBuffer = ExAllocatePoolWithTag(NonPagedPool, Length, HIDCLASS_TAG);
        if (!Parent->ReadBuffer)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    Parent->ReadBufferLength = Length;
    KeClearEvent(&Parent->StopEvent);
    KeClearEvent(&Parent->ReadReady);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    IoAcquireCancelSpinLock(&OldIrql);
    Parent->Started = TRUE;
    IoReleaseCancelSpinLock(OldIrql);
    Status = PsCreateSystemThread(&Parent->ReadThread, SYNCHRONIZE, &Attributes,
                                  NULL, NULL, HidClassReadThread, ParentObject);
    if (!NT_SUCCESS(Status))
    {
        IoAcquireCancelSpinLock(&OldIrql);
        Parent->Started = FALSE;
        Parent->ReadThread = NULL;
        IoReleaseCancelSpinLock(OldIrql);
        HidClassDrainReads(Parent, NULL, NULL, STATUS_DEVICE_NOT_READY);
        if (Parent->ReadBuffer)
            ExFreePoolWithTag(Parent->ReadBuffer, HIDCLASS_TAG);
        Parent->ReadBuffer = NULL;
        Parent->ReadBufferLength = 0;
    }
    return Status;
}

VOID
HidClassStopReads(PDEVICE_OBJECT ParentObject)
{
    PHIDCLASS_FDO_EXTENSION Parent = ParentObject->DeviceExtension;
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    Parent->Started = FALSE;
    {
        PLIST_ENTRY Entry;
        for (Entry = Parent->OpenFiles.Flink; Entry != &Parent->OpenFiles; Entry = Entry->Flink)
        {
            PHIDCLASS_FILEOP_CONTEXT File = CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, FileLink);
            File->ReportHead = File->ReportCount = 0;
        }
    }
    IoReleaseCancelSpinLock(OldIrql);
    KeSetEvent(&Parent->StopEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Parent->ReadReady, IO_NO_INCREMENT, FALSE);
    HidClassDrainReads(Parent, NULL, NULL,
                       Parent->Removed ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY);
    if (Parent->ReadThread)
    {
        ZwWaitForSingleObject(Parent->ReadThread, FALSE, NULL);
        ZwClose(Parent->ReadThread);
        Parent->ReadThread = NULL;
    }
    if (Parent->ReadBuffer)
        ExFreePoolWithTag(Parent->ReadBuffer, HIDCLASS_TAG);
    Parent->ReadBuffer = NULL;
    Parent->ReadBufferLength = 0;
}

VOID
HidClassStopCollection(PHIDCLASS_PDO_DEVICE_EXTENSION Pdo, BOOLEAN Removing)
{
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    Pdo->Started = FALSE;
    if (Removing)
        Pdo->Removed = TRUE;
    {
        PLIST_ENTRY Entry;
        PHIDCLASS_FDO_EXTENSION Parent = Pdo->FDODeviceExtension;
        for (Entry = Parent->OpenFiles.Flink; Entry != &Parent->OpenFiles; Entry = Entry->Flink)
        {
            PHIDCLASS_FILEOP_CONTEXT File = CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, FileLink);
            if (File->DeviceExtension == Pdo)
                File->ReportHead = File->ReportCount = 0;
        }
    }
    IoReleaseCancelSpinLock(OldIrql);
    HidClassDrainReads(Pdo->FDODeviceExtension, Pdo, NULL,
                       Removing ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY);
    KeWaitForSingleObject(&Pdo->ReadsIdle, Executive, KernelMode, FALSE, NULL);
}

static VOID
HidClassCleanupFile(PHIDCLASS_FILEOP_CONTEXT File)
{
    PHIDCLASS_FDO_EXTENSION Parent = File->ParentObject->DeviceExtension;
    KIRQL OldIrql;
    IoAcquireCancelSpinLock(&OldIrql);
    if (!File->Closing)
    {
        File->Closing = TRUE;
        RemoveEntryList(&File->FileLink);
        File->ReportHead = File->ReportCount = 0;
    }
    IoReleaseCancelSpinLock(OldIrql);
    HidClassDrainReads(Parent, NULL, File, STATUS_CANCELLED);
    KeWaitForSingleObject(&File->ReadsIdle, Executive, KernelMode, FALSE, NULL);
}

static NTSTATUS NTAPI
HidClass_Cleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT File = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    if (!((PHIDCLASS_COMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsFDO &&
        File && File->FsContext)
        HidClassCleanupFile(File->FsContext);
    return HidClassComplete(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS NTAPI
HidClass_Close(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PFILE_OBJECT File = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PHIDCLASS_FILEOP_CONTEXT Context;
    if (!((PHIDCLASS_COMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsFDO &&
        File && File->FsContext)
    {
        Context = File->FsContext;
        HidClassCleanupFile(Context);
        File->FsContext = NULL;
        if (Context->ReportQueue)
            ExFreePoolWithTag(Context->ReportQueue, HIDCLASS_TAG);
        HidClassReleaseParent(Context->ParentObject);
        ObDereferenceObject(Context->CollectionObject);
        ExFreePoolWithTag(Context, HIDCLASS_TAG);
    }
    return HidClassComplete(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS NTAPI
HidClass_Read(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    PHIDCLASS_FILEOP_CONTEXT File;
    PHIDCLASS_FDO_EXTENSION Parent;
    PHIDP_COLLECTION_DESC Collection;
    KIRQL OldIrql;
    NTSTATUS Status;

    if (Pdo->Common.IsFDO || !Stack->FileObject || !Stack->FileObject->FsContext)
        return HidClassComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    File = Stack->FileObject->FsContext;
    Parent = File->ParentObject->DeviceExtension;
    Collection = HidClassPDO_GetCollectionDescription(&Pdo->Common.DeviceDescription, Pdo->CollectionNumber);
    if (!Collection || !Collection->InputLength)
        return HidClassComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    if (Stack->Parameters.Read.Length < Collection->InputLength)
        return HidClassComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);

    IoAcquireCancelSpinLock(&OldIrql);
    Irp->Tail.Overlay.DriverContext[0] = File;
    Status = HidClassReadState(Parent, Irp);
    if (NT_SUCCESS(Status))
    {
        if (File->ReadCount++ == 0)
            KeClearEvent(&File->ReadsIdle);
        if (Pdo->ReadCount++ == 0)
            KeClearEvent(&Pdo->ReadsIdle);
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, HidClassCancelRead);
        InsertTailList(&Parent->ReadQueue, &Irp->Tail.Overlay.ListEntry);
        KeSetEvent(&Parent->ReadReady, IO_NO_INCREMENT, FALSE);
    }
    IoReleaseCancelSpinLock(OldIrql);
    if (!NT_SUCCESS(Status))
        return HidClassComplete(Irp, Status, 0);
    return STATUS_PENDING;
}

static NTSTATUS
HidClassTransferReport(PHIDCLASS_PDO_DEVICE_EXTENSION Pdo, ULONG Code,
                       PUCHAR Buffer, ULONG Length, PULONG Transferred)
{
    PHIDP_DEVICE_DESC Desc = &Pdo->Common.DeviceDescription;
    PHIDP_REPORT_IDS Report = NULL;
    HID_XFER_PACKET Packet;
    PIRP SubIrp;
    PIO_STACK_LOCATION Stack;
    NTSTATUS Status;
    ULONG Index, Bytes, Offset;

    *Transferred = 0;
    if (!Buffer || !Length)
        return STATUS_INVALID_PARAMETER;
    for (Index = 0; Index < Desc->ReportIDsLength; ++Index)
    {
        if (Desc->ReportIDs[Index].CollectionNumber == Pdo->CollectionNumber &&
            Desc->ReportIDs[Index].ReportID == Buffer[0])
        {
            Report = &Desc->ReportIDs[Index];
            break;
        }
    }
    if (!Report)
        return STATUS_INVALID_PARAMETER;

    switch (Code)
    {
        case IOCTL_HID_GET_INPUT_REPORT:
            Bytes = Report->InputLength;
            break;
        case IOCTL_HID_SET_OUTPUT_REPORT:
        case IOCTL_HID_WRITE_REPORT:
            Bytes = Report->OutputLength;
            break;
        default:
            Bytes = Report->FeatureLength;
            break;
    }
    Offset = Report->ReportID == 0;
    if (!Bytes || Length < Bytes + Offset)
        return STATUS_INVALID_BUFFER_SIZE;

    RtlZeroMemory(&Packet, sizeof(Packet));
    Packet.reportId = Report->ReportID;
    Packet.reportBuffer = Buffer + Offset;
    Packet.reportBufferLen = Bytes;

    SubIrp = IoAllocateIrp(Pdo->FDODeviceObject->StackSize, FALSE);
    if (!SubIrp)
        return STATUS_INSUFFICIENT_RESOURCES;
    SubIrp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    SubIrp->UserBuffer = &Packet;
    Stack = IoGetNextIrpStackLocation(SubIrp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = Code;
    if (Code == IOCTL_HID_GET_INPUT_REPORT || Code == IOCTL_HID_GET_FEATURE)
        Stack->Parameters.DeviceIoControl.OutputBufferLength = Bytes;
    else
        Stack->Parameters.DeviceIoControl.InputBufferLength = Bytes;

    Status = HidClassFDO_DispatchRequestSynchronous(Pdo->FDODeviceObject, SubIrp);
    if (NT_SUCCESS(Status))
        *Transferred = Bytes + Offset;
    IoFreeIrp(SubIrp);
    return Status;
}

NTSTATUS NTAPI
HidClass_Write(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.Write.Length;
    ULONG Transferred;
    PUCHAR Buffer;
    NTSTATUS Status;

    if (!Irp->MdlAddress || MmGetMdlByteCount(Irp->MdlAddress) < Length)
        return HidClassComplete(Irp, STATUS_INVALID_USER_BUFFER, 0);
    Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    if (!Buffer)
        return HidClassComplete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    Status = HidClassTransferReport(Pdo, IOCTL_HID_WRITE_REPORT, Buffer, Length, &Transferred);
    return HidClassComplete(Irp, Status, Transferred);
}

NTSTATUS
NTAPI
HidClass_DeviceControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;
    PHID_COLLECTION_INFORMATION CollectionInformation;
    PHIDP_COLLECTION_DESC CollectionDescription;
    PHIDCLASS_PDO_DEVICE_EXTENSION PDODeviceExtension;

    //
    // get device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    //
    // only PDO are supported
    //
    if (CommonDeviceExtension->IsFDO)
    {
        //
        // invalid request
        //
        DPRINT1("[HIDCLASS] DeviceControl Irp for FDO arrived\n");
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER_1;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER_1;
    }

    ASSERT(CommonDeviceExtension->IsFDO == FALSE);

    //
    // get pdo device extension
    //
    PDODeviceExtension = DeviceObject->DeviceExtension;

    //
    // get stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    switch (IoStack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_GET_NUM_DEVICE_INPUT_BUFFERS:
        case IOCTL_SET_NUM_DEVICE_INPUT_BUFFERS:
        case IOCTL_HID_FLUSH_QUEUE:
        {
            PHIDCLASS_FILEOP_CONTEXT File = IoStack->FileObject ? IoStack->FileObject->FsContext : NULL;
            ULONG Code = IoStack->Parameters.DeviceIoControl.IoControlCode;
            PULONG Count = Irp->AssociatedIrp.SystemBuffer;
            PUCHAR NewQueue = NULL, OldQueue = NULL;
            KIRQL OldIrql;
            NTSTATUS Status = STATUS_SUCCESS;
            ULONG_PTR Information = 0;

            if (!File || !File->ReportLength)
                return HidClassComplete(Irp, STATUS_NOT_SUPPORTED, 0);

            if (Code == IOCTL_SET_NUM_DEVICE_INPUT_BUFFERS)
            {
                if (!Count || IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG))
                    return HidClassComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
                if (*Count < 2 || *Count > 512)
                    return HidClassComplete(Irp, STATUS_INVALID_PARAMETER, 0);
                NewQueue = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)*Count * File->ReportLength, HIDCLASS_TAG);
                if (!NewQueue)
                    return HidClassComplete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
            }

            IoAcquireCancelSpinLock(&OldIrql);
            if (File->Closing)
                Status = STATUS_CANCELLED;
            else if (Code == IOCTL_HID_FLUSH_QUEUE)
                File->ReportHead = File->ReportCount = 0;
            else if (Code == IOCTL_GET_NUM_DEVICE_INPUT_BUFFERS)
            {
                if (!Count || IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
                    Status = STATUS_BUFFER_TOO_SMALL;
                else
                {
                    *Count = File->ReportCapacity;
                    Information = sizeof(ULONG);
                }
            }
            else
            {
                /* Resizing flushes the old queue. Do not copy potentially
                 * megabytes while holding the global cancel spin lock. */
                OldQueue = File->ReportQueue;
                File->ReportQueue = NewQueue;
                NewQueue = NULL;
                File->ReportCapacity = *Count;
                File->ReportHead = 0;
                File->ReportCount = 0;
            }
            IoReleaseCancelSpinLock(OldIrql);
            if (OldQueue)
                ExFreePoolWithTag(OldQueue, HIDCLASS_TAG);
            if (NewQueue)
                ExFreePoolWithTag(NewQueue, HIDCLASS_TAG);
            return HidClassComplete(Irp, Status, Information);
        }
        case IOCTL_HID_GET_POLL_FREQUENCY_MSEC:
        case IOCTL_HID_SET_POLL_FREQUENCY_MSEC:
        {
            PHIDCLASS_FDO_EXTENSION Parent = PDODeviceExtension->FDODeviceExtension;
            PULONG Interval = Irp->AssociatedIrp.SystemBuffer;
            KIRQL OldIrql;
            NTSTATUS Status = STATUS_SUCCESS;
            BOOLEAN Set = IoStack->Parameters.DeviceIoControl.IoControlCode ==
                          IOCTL_HID_SET_POLL_FREQUENCY_MSEC;

            Irp->IoStatus.Information = 0;
            if (!Parent->Common.DriverExtension->DevicesArePolled)
                Status = STATUS_NOT_SUPPORTED;
            else if (!Interval || (Set ? IoStack->Parameters.DeviceIoControl.InputBufferLength :
                                        IoStack->Parameters.DeviceIoControl.OutputBufferLength) < sizeof(ULONG))
                Status = STATUS_BUFFER_TOO_SMALL;
            else
            {
                IoAcquireCancelSpinLock(&OldIrql);
                if (Set)
                {
                    if (*Interval > 10000)
                        Status = STATUS_INVALID_PARAMETER;
                    else
                    {
                        Parent->PollInterval = *Interval;
                        KeSetEvent(&Parent->ReadReady, IO_NO_INCREMENT, FALSE);
                    }
                }
                else
                {
                    *Interval = Parent->PollInterval;
                    Irp->IoStatus.Information = sizeof(ULONG);
                }
                IoReleaseCancelSpinLock(OldIrql);
            }

            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
        case IOCTL_HID_GET_COLLECTION_INFORMATION:
        {
            //
            // check if output buffer is big enough
            //
            if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(HID_COLLECTION_INFORMATION))
            {
                //
                // invalid buffer size
                //
                Irp->IoStatus.Status = STATUS_INVALID_BUFFER_SIZE;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_INVALID_BUFFER_SIZE;
            }

            //
            // get output buffer
            //
            CollectionInformation = Irp->AssociatedIrp.SystemBuffer;
            ASSERT(CollectionInformation);

            //
            // get collection description
            //
            CollectionDescription = HidClassPDO_GetCollectionDescription(&CommonDeviceExtension->DeviceDescription,
                                                                         PDODeviceExtension->CollectionNumber);
            ASSERT(CollectionDescription);

            //
            // init result buffer
            //
            CollectionInformation->DescriptorSize = CollectionDescription->PreparsedDataLength;
            CollectionInformation->Polled = CommonDeviceExtension->DriverExtension->DevicesArePolled;
            CollectionInformation->VendorID = CommonDeviceExtension->Attributes.VendorID;
            CollectionInformation->ProductID = CommonDeviceExtension->Attributes.ProductID;
            CollectionInformation->VersionNumber = CommonDeviceExtension->Attributes.VersionNumber;

            //
            // complete request
            //
            Irp->IoStatus.Information = sizeof(HID_COLLECTION_INFORMATION);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_SUCCESS;
        }
        case IOCTL_HID_GET_COLLECTION_DESCRIPTOR:
        {
            //
            // get collection description
            //
            CollectionDescription = HidClassPDO_GetCollectionDescription(&CommonDeviceExtension->DeviceDescription,
                                                                         PDODeviceExtension->CollectionNumber);
            ASSERT(CollectionDescription);

            //
            // check if output buffer is big enough
            //
            if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < CollectionDescription->PreparsedDataLength)
            {
                //
                // invalid buffer size
                //
                Irp->IoStatus.Status = STATUS_INVALID_BUFFER_SIZE;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_INVALID_BUFFER_SIZE;
            }

            //
            // copy result
            //
            ASSERT(Irp->UserBuffer);
            RtlCopyMemory(Irp->UserBuffer, CollectionDescription->PreparsedData, CollectionDescription->PreparsedDataLength);

            //
            // complete request
            //
            Irp->IoStatus.Information = CollectionDescription->PreparsedDataLength;
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_SUCCESS;
        }
        case IOCTL_HID_GET_FEATURE:
        case IOCTL_HID_GET_INPUT_REPORT:
        case IOCTL_HID_SET_FEATURE:
        case IOCTL_HID_SET_OUTPUT_REPORT:
        {
            ULONG Code = IoStack->Parameters.DeviceIoControl.IoControlCode;
            BOOLEAN Get = Code == IOCTL_HID_GET_FEATURE || Code == IOCTL_HID_GET_INPUT_REPORT;
            ULONG Length, Transferred;
            PUCHAR Buffer;
            NTSTATUS Status;
            if (Get)
            {
                Length = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
                if (!Irp->MdlAddress || MmGetMdlByteCount(Irp->MdlAddress) < Length)
                    return HidClassComplete(Irp, STATUS_INVALID_USER_BUFFER, 0);
                Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
                if (!Buffer)
                    return HidClassComplete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
                if (Length && IoStack->Parameters.DeviceIoControl.InputBufferLength &&
                    Irp->AssociatedIrp.SystemBuffer)
                    Buffer[0] = *(PUCHAR)Irp->AssociatedIrp.SystemBuffer;
            }
            else
            {
                Length = IoStack->Parameters.DeviceIoControl.InputBufferLength;
                Buffer = Irp->AssociatedIrp.SystemBuffer;
            }

            Status = HidClassTransferReport(PDODeviceExtension, Code, Buffer, Length, &Transferred);
            return HidClassComplete(Irp, Status, Get ? Transferred : 0);
        }
        default:
        {
            DPRINT1("[HIDCLASS] DeviceControl IoControlCode 0x%x not implemented\n", IoStack->Parameters.DeviceIoControl.IoControlCode);
            Irp->IoStatus.Status = STATUS_NOT_IMPLEMENTED;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_NOT_IMPLEMENTED;
        }
    }
}

NTSTATUS
NTAPI
HidClass_InternalDeviceControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    Irp->IoStatus.Status = STATUS_NOT_IMPLEMENTED;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
HidClass_Power(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo;
    NTSTATUS Status = Irp->IoStatus.Status;

    if (CommonDeviceExtension->IsFDO)
    {
        /* The transport minidriver owns the physical device power transition. */
        IoCopyCurrentIrpStackLocationToNext(Irp);
        return HidClassFDO_DispatchRequest(DeviceObject, Irp);
    }

    Pdo = DeviceObject->DeviceExtension;
    if (Pdo->Removed)
        Status = STATUS_DEVICE_REMOVED;
    else if (Stack->MinorFunction == IRP_MN_SET_POWER ||
             Stack->MinorFunction == IRP_MN_QUERY_POWER)
    {
        if (Stack->Parameters.Power.Type == DevicePowerState &&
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

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
HidClass_PnP(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;

    //
    // get common device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    //
    // check type of device object
    //
    if (CommonDeviceExtension->IsFDO)
    {
        //
        // handle request
        //
        return HidClassFDO_PnP(DeviceObject, Irp);
    }
    else
    {
        //
        // handle request
        //
        return HidClassPDO_PnP(DeviceObject, Irp);
    }
}

NTSTATUS
NTAPI
HidClass_DispatchDefault(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;

    //
    // get common device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    //
    // FIXME: support PDO
    //
    ASSERT(CommonDeviceExtension->IsFDO == TRUE);

    //
    // skip current irp stack location
    //
    IoSkipCurrentIrpStackLocation(Irp);

    //
    // dispatch to lower device object
    //
    return IoCallDriver(CommonDeviceExtension->HidDeviceExtension.NextDeviceObject, Irp);
}

NTSTATUS
NTAPI
HidClassDispatch(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_COMMON_DEVICE_EXTENSION Common = DeviceObject->DeviceExtension;
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo;
    PHIDCLASS_FDO_EXTENSION Parent;
    PDEVICE_OBJECT ParentObject;
    NTSTATUS Status;
    KIRQL OldIrql;

    switch (IoStack->MajorFunction)
    {
        case IRP_MJ_CLOSE:
            return HidClass_Close(DeviceObject, Irp);
        case IRP_MJ_CLEANUP:
            return HidClass_Cleanup(DeviceObject, Irp);
        case IRP_MJ_POWER:
            return HidClass_Power(DeviceObject, Irp);
        case IRP_MJ_PNP:
            return HidClass_PnP(DeviceObject, Irp);
    }

    if (Common->IsFDO)
        return HidClassComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    Pdo = DeviceObject->DeviceExtension;
    IoAcquireCancelSpinLock(&OldIrql);
    if (Pdo->Removed)
    {
        IoReleaseCancelSpinLock(OldIrql);
        return HidClassComplete(Irp, STATUS_DEVICE_REMOVED, 0);
    }
    Parent = Pdo->FDODeviceExtension;
    ParentObject = Pdo->FDODeviceObject;
    if (Parent->Removed || !Parent->Started || !Pdo->Started)
    {
        Status = Parent->Removed ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY;
        IoReleaseCancelSpinLock(OldIrql);
        return HidClassComplete(Irp, Status, 0);
    }
    HidClassReferenceParent(ParentObject);
    IoReleaseCancelSpinLock(OldIrql);

    Status = IoAcquireRemoveLock(&Parent->RemoveLock, &ParentObject);
    if (!NT_SUCCESS(Status))
    {
        HidClassReleaseParent(ParentObject);
        return HidClassComplete(Irp, Status, 0);
    }

    /* The read path never waits in the caller's context. Other requests
     * are synchronous, and exclude a transport stop while in flight. */
    if (IoStack->MajorFunction == IRP_MJ_READ)
        Status = HidClass_Read(DeviceObject, Irp);
    else if (KeGetCurrentIrql() > APC_LEVEL)
        Status = HidClassComplete(Irp, STATUS_INVALID_DEVICE_STATE, 0);
    else
    {
        KeWaitForSingleObject(&Parent->ControlMutex, Executive, KernelMode, FALSE, NULL);
        IoAcquireCancelSpinLock(&OldIrql);
        Status = Parent->Removed || Pdo->Removed ? STATUS_DEVICE_REMOVED :
                 (!Parent->Started || !Pdo->Started ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS);
        IoReleaseCancelSpinLock(OldIrql);
        if (!NT_SUCCESS(Status))
            Status = HidClassComplete(Irp, Status, 0);
        else switch (IoStack->MajorFunction)
        {
            case IRP_MJ_CREATE:
                Status = HidClass_Create(DeviceObject, Irp);
                break;
            case IRP_MJ_WRITE:
                Status = HidClass_Write(DeviceObject, Irp);
                break;
            case IRP_MJ_DEVICE_CONTROL:
                Status = HidClass_DeviceControl(DeviceObject, Irp);
                break;
            default:
                Status = HidClassComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
                break;
        }
        KeReleaseMutex(&Parent->ControlMutex, FALSE);
    }
    IoReleaseRemoveLock(&Parent->RemoveLock, &ParentObject);
    HidClassReleaseParent(ParentObject);
    return Status;
}

NTSTATUS
NTAPI
HidRegisterMinidriver(
    IN PHID_MINIDRIVER_REGISTRATION MinidriverRegistration)
{
    NTSTATUS Status;
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    if (!MinidriverRegistration || !MinidriverRegistration->DriverObject ||
        !MinidriverRegistration->DriverObject->DriverExtension ||
        !MinidriverRegistration->DriverObject->DriverExtension->AddDevice ||
        MinidriverRegistration->DeviceExtensionSize > MAXULONG - sizeof(HIDCLASS_FDO_EXTENSION))
        return STATUS_INVALID_PARAMETER;

    /* check if the version matches */
    if (MinidriverRegistration->Revision > HID_REVISION)
    {
        /* revision mismatch */
        return STATUS_REVISION_MISMATCH;
    }

    /* now allocate the driver object extension */
    Status = IoAllocateDriverObjectExtension(MinidriverRegistration->DriverObject,
                                             ClientIdentificationAddress,
                                             sizeof(HIDCLASS_DRIVER_EXTENSION),
                                             (PVOID *)&DriverExtension);
    if (!NT_SUCCESS(Status))
    {
        /* failed to allocate driver extension */
        return Status;
    }

    /* zero driver extension */
    RtlZeroMemory(DriverExtension, sizeof(HIDCLASS_DRIVER_EXTENSION));

    /* init driver extension */
    DriverExtension->DriverObject = MinidriverRegistration->DriverObject;
    DriverExtension->DeviceExtensionSize = MinidriverRegistration->DeviceExtensionSize;
    DriverExtension->DevicesArePolled = MinidriverRegistration->DevicesArePolled;
    DriverExtension->AddDevice = MinidriverRegistration->DriverObject->DriverExtension->AddDevice;
    DriverExtension->DriverUnload = MinidriverRegistration->DriverObject->DriverUnload;

    /* copy driver dispatch routines */
    RtlCopyMemory(DriverExtension->MajorFunction,
                  MinidriverRegistration->DriverObject->MajorFunction,
                  sizeof(PDRIVER_DISPATCH) * (IRP_MJ_MAXIMUM_FUNCTION + 1));

    /* initialize lock */
    KeInitializeSpinLock(&DriverExtension->Lock);

    /* now replace dispatch routines */
    DriverExtension->DriverObject->DriverExtension->AddDevice = HidClassAddDevice;
    if (DriverExtension->DriverUnload)
        DriverExtension->DriverObject->DriverUnload = HidClassDriverUnload;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CREATE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CLOSE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CLEANUP] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_READ] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_WRITE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_POWER] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_PNP] = HidClassDispatch;

    /* done */
    return STATUS_SUCCESS;
}
