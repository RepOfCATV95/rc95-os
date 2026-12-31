/*
 * PROJECT:         CATV 95 Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/po/events.c
 * PURPOSE:         Power Manager
 * COPYRIGHT:       Copyright 2010 Hervé Poussineau <hpoussin@reactos.org>
 *                  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

typedef struct _SYS_BUTTON_CONTEXT
{
    PDEVICE_OBJECT DeviceObject;
    PIO_WORKITEM WorkItem;
    ULONG SysButton;
} SYS_BUTTON_CONTEXT, *PSYS_BUTTON_CONTEXT;

typedef struct _SYS_CAPS_WORK_ITEM
{
    WORK_QUEUE_ITEM WorkItem;
    DEVICE_INTERFACE_CHANGE_NOTIFICATION Notification;
    UNICODE_STRING SymbolicLinkName;
    POP_POLICY_DEVICE_TYPE DeviceType;
    WCHAR SymbolicLinkBuffer[ANYSIZE_ARRAY];
} SYS_CAPS_WORK_ITEM, *PSYS_CAPS_WORK_ITEM;

static VOID
NTAPI
PopGetSysButton(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PVOID Context);

PKWIN32_POWEREVENT_CALLOUT PopEventCallout;
PKWIN32_POWERSTATE_CALLOUT PopStateCallout;
extern PCALLBACK_OBJECT SetSystemTimeCallback;

/* FUNCTIONS *****************************************************************/

VOID
NTAPI
PoNotifySystemTimeSet(VOID)
{
    KIRQL OldIrql = KeGetCurrentIrql();

    /* Check if Win32k registered a notification callback */
    if (PopEventCallout && SetSystemTimeCallback != NULL)
    {
        /* Raise to dispatch (we may already be there, or higher) */
        if (OldIrql < DISPATCH_LEVEL)
            KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);

        /* Notify the callback */
        ExNotifyCallback(SetSystemTimeCallback, NULL, NULL);

        /* Lower IRQL back */
        if (OldIrql < DISPATCH_LEVEL)
            KeLowerIrql(OldIrql);
    }
}

static WORK_QUEUE_ITEM PopPowerButtonWorkItem;
static volatile LONG PopPowerButtonWorkQueued;

static VOID
NTAPI
PopPowerButtonWorker(
    _In_ PVOID Context)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    /* FIXME: Read registry for the action we should perform here */
    DPRINT1("Initiating shutdown after power button event\n");

    Status = ZwShutdownSystem(ShutdownNoReboot);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ZwShutdownSystem() failed with status 0x%08lx\n", Status);
        InterlockedExchange(&PopPowerButtonWorkQueued, 0);
    }
}

static VOID
PopFreeSysButtonContext(
    _In_ PSYS_BUTTON_CONTEXT SysButtonContext)
{
    /* Drop the reference taken when the device was found */
    ObDereferenceObject(SysButtonContext->DeviceObject);
    ExFreePoolWithTag(SysButtonContext, 'IWOP');
}

/*
 * The request is allocated with IoAllocateIrp() and freed here, so the I/O
 * manager does no completion processing (event, IO_STATUS_BLOCK, buffer copy)
 * in the context after this routine returns, which allows to free it here.
 */
static NTSTATUS
NTAPI
PopGetSysButtonCompletion(
    _In_opt_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PSYS_BUTTON_CONTEXT SysButtonContext = Context;
    NTSTATUS Status = Irp->IoStatus.Status;
    ULONG_PTR Information = Irp->IoStatus.Information;
    ULONG SysButton = SysButtonContext->SysButton;

    /* The DeviceObject can be NULL, so use the one we stored */
    DeviceObject = SysButtonContext->DeviceObject;
    IoFreeIrp(Irp);

    /*
     * A successful completion without the complete output value is not an
     * event. In particular, do not interpret the zero-initialized buffer as
     * a wake event and immediately reissue the request.
     */
    if (NT_SUCCESS(Status) && Information != sizeof(SysButton))
        Status = STATUS_DEVICE_DATA_ERROR;

    /* Don't ask again after a failure (removal, cancel...): it would spin */
    if (!NT_SUCCESS(Status))
    {
        DPRINT("IOCTL_GET_SYS_BUTTON_EVENT failed or returned a short value: 0x%08lx\n",
               Status);
        PopFreeSysButtonContext(SysButtonContext);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    /* FIXME: What do do with the sys button event? */
    DPRINT("A device reported the event 0x%x:%s%s%s%s\n",
           SysButton,
           (SysButton & SYS_BUTTON_POWER) ? " POWER" : "",
           (SysButton & SYS_BUTTON_SLEEP) ? " SLEEP" : "",
           (SysButton & SYS_BUTTON_LID) ? " LID" : "",
           (SysButton == 0) ? " WAKE" : "");

    if ((SysButton & SYS_BUTTON_POWER) &&
        InterlockedCompareExchange(&PopPowerButtonWorkQueued, 1, 0) == 0)
    {
        /* This runs at DISPATCH_LEVEL: shut down from a worker thread */
        ExInitializeWorkItem(&PopPowerButtonWorkItem, PopPowerButtonWorker, NULL);
        ExQueueWorkItem(&PopPowerButtonWorkItem, DelayedWorkQueue);
    }

    /* Allocate a new workitem to send the next IOCTL_GET_SYS_BUTTON_EVENT */
    SysButtonContext->WorkItem = IoAllocateWorkItem(DeviceObject);
    if (!SysButtonContext->WorkItem)
    {
        DPRINT("IoAllocateWorkItem() failed\n");
        PopFreeSysButtonContext(SysButtonContext);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }
    IoQueueWorkItem(SysButtonContext->WorkItem,
                    PopGetSysButton,
                    DelayedWorkQueue,
                    SysButtonContext);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

static VOID
NTAPI
PopGetSysButton(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PVOID Context)
{
    PSYS_BUTTON_CONTEXT SysButtonContext = Context;
    PIO_WORKITEM CurrentWorkItem = SysButtonContext->WorkItem;
    PIO_STACK_LOCATION IoStack;
    PIRP Irp;

    /* Get button pressed (IOCTL_GET_SYS_BUTTON_EVENT) */
    SysButtonContext->SysButton = 0;
    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (Irp)
    {
        Irp->RequestorMode = KernelMode;
        Irp->AssociatedIrp.SystemBuffer = &SysButtonContext->SysButton;

        IoStack = IoGetNextIrpStackLocation(Irp);
        IoStack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
        IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_GET_SYS_BUTTON_EVENT;
        IoStack->Parameters.DeviceIoControl.InputBufferLength = 0;
        IoStack->Parameters.DeviceIoControl.OutputBufferLength =
            sizeof(SysButtonContext->SysButton);

        IoSetCompletionRoutine(Irp,
                               PopGetSysButtonCompletion,
                               SysButtonContext,
                               TRUE,
                               TRUE,
                               TRUE);
        IoCallDriver(DeviceObject, Irp);
    }
    else
    {
        DPRINT1("IoAllocateIrp() failed\n");
        PopFreeSysButtonContext(SysButtonContext);
    }

    IoFreeWorkItem(CurrentWorkItem);
}

static NTSTATUS
PopHandleSysCapsNotification(
    _In_ PVOID NotificationStructure,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Notification;
    PSYS_BUTTON_CONTEXT SysButtonContext;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE FileHandle;
    PDEVICE_OBJECT DeviceObject;
    PFILE_OBJECT FileObject;
    PIO_WORKITEM WorkItem;
    PIRP Irp;
    IO_STATUS_BLOCK IoStatusBlock;
    KEVENT Event;
    BOOLEAN Arrival;
    ULONG Caps = 0;
    NTSTATUS Status;
    POP_POLICY_DEVICE_TYPE DeviceType = (POP_POLICY_DEVICE_TYPE)(ULONG_PTR)Context;

    DPRINT("PopAddRemoveSysCapsCallback(%p %p)\n",
        NotificationStructure, Context);

    Notification = (PDEVICE_INTERFACE_CHANGE_NOTIFICATION)NotificationStructure;
    if (Notification->Version != 1)
        return STATUS_REVISION_MISMATCH;
    if (Notification->Size != sizeof(DEVICE_INTERFACE_CHANGE_NOTIFICATION))
        return STATUS_INVALID_PARAMETER;
    if (RtlCompareMemory(&Notification->Event, &GUID_DEVICE_INTERFACE_ARRIVAL, sizeof(GUID)) == sizeof(GUID))
        Arrival = TRUE;
    else if (RtlCompareMemory(&Notification->Event, &GUID_DEVICE_INTERFACE_REMOVAL, sizeof(GUID)) == sizeof(GUID))
        Arrival = FALSE;
    else
        return STATUS_INVALID_PARAMETER;

    if (DeviceType == PolicyDeviceBattery)
    {
        /* Enumerate the current interfaces in the policy worker, including
         * removal of the final battery. Do not trust notification order. */
        PopRequestBatteryRefresh();
        return STATUS_SUCCESS;
    }

    if (Arrival)
    {
        DPRINT("Arrival of %wZ\n", Notification->SymbolicLinkName);

        /* Open the device */
        InitializeObjectAttributes(&ObjectAttributes,
                                   Notification->SymbolicLinkName,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   NULL);
        Status = ZwOpenFile(&FileHandle,
                            FILE_READ_DATA,
                            &ObjectAttributes,
                            &IoStatusBlock,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            0);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ZwOpenFile() failed with status 0x%08lx\n", Status);
            return Status;
        }
        Status = ObReferenceObjectByHandle(FileHandle,
                                           FILE_READ_DATA,
                                           IoFileObjectType,
                                           KernelMode,
                                           (PVOID*)&FileObject,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ObReferenceObjectByHandle() failed with status 0x%08lx\n", Status);
            ZwClose(FileHandle);
            return Status;
        }

        /*
         * The handle is closed below, so keep the device object alive for
         * the sys button context, which outlives this function.
         */
        DeviceObject = IoGetRelatedDeviceObject(FileObject);
        ObReferenceObject(DeviceObject);
        ObDereferenceObject(FileObject);

        /* Get capabilities (IOCTL_GET_SYS_BUTTON_CAPS) */
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildDeviceIoControlRequest(IOCTL_GET_SYS_BUTTON_CAPS,
                                            DeviceObject,
                                            NULL,
                                            0,
                                            &Caps,
                                            sizeof(Caps),
                                            FALSE,
                                            &Event,
                                            &IoStatusBlock);
        if (!Irp)
        {
            DPRINT1("IoBuildDeviceIoControlRequest() failed\n");
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Cleanup;
        }
        Status = IoCallDriver(DeviceObject, Irp);
        if (Status == STATUS_PENDING)
        {
            DPRINT("IOCTL_GET_SYS_BUTTON_CAPS pending\n");
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatusBlock.Status;
        }
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Sending IOCTL_GET_SYS_BUTTON_CAPS failed with status 0x%08x\n", Status);
            goto Cleanup;
        }

        DPRINT("Device capabilities: 0x%x\n", Caps);
        if (Caps & SYS_BUTTON_POWER)
        {
            DPRINT("POWER button present\n");
            PopCapabilities.PowerButtonPresent = TRUE;
        }

        if (Caps & SYS_BUTTON_SLEEP)
        {
            DPRINT("SLEEP button present\n");
            PopCapabilities.SleepButtonPresent = TRUE;
        }

        if (Caps & SYS_BUTTON_LID)
        {
            DPRINT("LID present\n");
            PopCapabilities.LidPresent = TRUE;
        }

        if (Caps == SYS_BUTTON_LID)
        {
            /* The ACPI control-method producer reports _LID directly.
             * Do not consume power-button events from the shared queue. */
            Status = STATUS_SUCCESS;
            goto Cleanup;
        }

        SysButtonContext = ExAllocatePoolWithTag(NonPagedPool,
                                                 sizeof(SYS_BUTTON_CONTEXT),
                                                 'IWOP');
        if (!SysButtonContext)
        {
            DPRINT1("ExAllocatePoolWithTag() failed\n");
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Cleanup;
        }

        /* Queue a work item to get sys button event */
        WorkItem = IoAllocateWorkItem(DeviceObject);
        if (!WorkItem)
        {
            DPRINT1("IoAllocateWorkItem() failed\n");
            ExFreePoolWithTag(SysButtonContext, 'IWOP');
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Cleanup;
        }
        SysButtonContext->WorkItem = WorkItem;
        SysButtonContext->DeviceObject = DeviceObject;
        SysButtonContext->SysButton = 0;
        IoQueueWorkItem(SysButtonContext->WorkItem,
                        PopGetSysButton,
                        DelayedWorkQueue,
                        SysButtonContext);

        /* The context owns the device reference now */
        DeviceObject = NULL;
        Status = STATUS_SUCCESS;

Cleanup:
        if (DeviceObject != NULL)
            ObDereferenceObject(DeviceObject);
        ZwClose(FileHandle);
        return Status;
    }
    else
    {
        DPRINT("Removal of a power capable device not implemented\n");
        return STATUS_NOT_IMPLEMENTED;
    }
}

static VOID
NTAPI
PopProcessSysCapsWorkItem(
    _In_ PVOID Context)
{
    PSYS_CAPS_WORK_ITEM WorkItem = Context;

    PopHandleSysCapsNotification(&WorkItem->Notification,
                                 (PVOID)(ULONG_PTR)WorkItem->DeviceType);
    ExFreePoolWithTag(WorkItem, 'pSwP');
}

NTSTATUS
NTAPI
PopAddRemoveSysCapsCallback(
    _In_ PVOID NotificationStructure,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Notification;
    PSYS_CAPS_WORK_ITEM WorkItem;
    ULONG AllocationSize;
    USHORT NameLength;
    POP_POLICY_DEVICE_TYPE DeviceType =
        (POP_POLICY_DEVICE_TYPE)(ULONG_PTR)Context;

    Notification = NotificationStructure;
    if (Notification == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Notification->Version != 1)
        return STATUS_REVISION_MISMATCH;
    if (Notification->Size != sizeof(*Notification) ||
        Notification->SymbolicLinkName == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    NameLength = Notification->SymbolicLinkName->Length;
    if (NameLength > MAXUSHORT - sizeof(WCHAR) ||
        NameLength > Notification->SymbolicLinkName->MaximumLength ||
        (NameLength & (sizeof(WCHAR) - 1)) != 0 ||
        (NameLength != 0 && Notification->SymbolicLinkName->Buffer == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    AllocationSize = FIELD_OFFSET(SYS_CAPS_WORK_ITEM, SymbolicLinkBuffer) +
                     NameLength + sizeof(WCHAR);
    WorkItem = ExAllocatePoolWithTag(NonPagedPool, AllocationSize, 'pSwP');
    if (WorkItem == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    WorkItem->Notification = *Notification;
    WorkItem->DeviceType = DeviceType;
    WorkItem->SymbolicLinkName = *Notification->SymbolicLinkName;
    WorkItem->SymbolicLinkName.Buffer = WorkItem->SymbolicLinkBuffer;
    WorkItem->SymbolicLinkName.MaximumLength = NameLength + sizeof(WCHAR);
    if (NameLength != 0)
    {
        RtlCopyMemory(WorkItem->SymbolicLinkBuffer,
                      Notification->SymbolicLinkName->Buffer,
                      NameLength);
    }
    WorkItem->SymbolicLinkBuffer[NameLength / sizeof(WCHAR)] = UNICODE_NULL;
    WorkItem->Notification.SymbolicLinkName = &WorkItem->SymbolicLinkName;

    ExInitializeWorkItem(&WorkItem->WorkItem,
                         PopProcessSysCapsWorkItem,
                         WorkItem);
    ExQueueWorkItem(&WorkItem->WorkItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}
