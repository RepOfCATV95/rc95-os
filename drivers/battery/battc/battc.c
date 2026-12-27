/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            drivers/battery/battc/battc.c
 * PURPOSE:         Battery Class Driver
 * PROGRAMMERS:     Cameron Gutman (cameron.gutman@reactos.org)
 */

#include <battc.h>

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject,
            PUNICODE_STRING RegistryPath)
{
    DPRINT("Battery class driver initialized\n");

    return STATUS_SUCCESS;
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassUnload(PVOID ClassData)
{
    PBATTERY_CLASS_DATA BattClass;

    DPRINT("Battery %p is being unloaded\n", ClassData);

    BattClass = ClassData;
    if (BattClass->InterfaceName.Length != 0)
    {
        IoSetDeviceInterfaceState(&BattClass->InterfaceName, FALSE);
        RtlFreeUnicodeString(&BattClass->InterfaceName);
    }

    ExFreePoolWithTag(BattClass,
                      BATTERY_CLASS_DATA_TAG);

    return STATUS_SUCCESS;
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassSystemControl(PVOID ClassData,
                          PVOID WmiLibContext,
                          PDEVICE_OBJECT DeviceObject,
                          PIRP Irp,
                          PVOID Disposition)
{
    UNIMPLEMENTED;

    return STATUS_WMI_GUID_NOT_FOUND;
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassQueryWmiDataBlock(PVOID ClassData,
                              PDEVICE_OBJECT DeviceObject,
                              PIRP Irp,
                              ULONG GuidIndex,
                              PULONG InstanceLengthArray,
                              ULONG OutBufferSize,
                              PUCHAR Buffer)
{
    UNIMPLEMENTED;

    return STATUS_WMI_GUID_NOT_FOUND;
}

/* Each synchronous IOCTL owns a waiter until it removes it under Mutex. */
typedef struct _BATTERY_CLASS_WAITER
{
    LIST_ENTRY Entry;
    KEVENT Event;
} BATTERY_CLASS_WAITER, *PBATTERY_CLASS_WAITER;

/* Periodic rechecks also cover miniports with a single hardware notify slot. */
#define BATTERY_CLASS_POLL_INTERVAL 50000000ULL

static
VOID
BatteryClassAddWaiter(
    _In_ PBATTERY_CLASS_DATA BattClass,
    _Out_ PBATTERY_CLASS_WAITER Waiter)
{
    KeInitializeEvent(&Waiter->Event, NotificationEvent, FALSE);
    ExAcquireFastMutex(&BattClass->Mutex);
    InsertTailList(&BattClass->Waiters, &Waiter->Entry);
    ExReleaseFastMutex(&BattClass->Mutex);
}

static
VOID
BatteryClassRemoveWaiter(
    _In_ PBATTERY_CLASS_DATA BattClass,
    _In_ PBATTERY_CLASS_WAITER Waiter)
{
    ExAcquireFastMutex(&BattClass->Mutex);
    RemoveEntryList(&Waiter->Entry);
    ExReleaseFastMutex(&BattClass->Mutex);
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassStatusNotify(
    _In_ PVOID ClassData)
{
    PBATTERY_CLASS_DATA BattClass = ClassData;
    PLIST_ENTRY Entry;

    /*
     * Wake every waiter, including callers whose battery disappeared.
     * The list lock protects each waiter's lifetime. Do not retain a waiter
     * after releasing it or call a miniport from this notification path.
     */
    ExAcquireFastMutex(&BattClass->Mutex);
    for (Entry = BattClass->Waiters.Flink;
         Entry != &BattClass->Waiters;
         Entry = Entry->Flink)
    {
        PBATTERY_CLASS_WAITER Waiter =
            CONTAINING_RECORD(Entry, BATTERY_CLASS_WAITER, Entry);
        KeSetEvent(&Waiter->Event, IO_NO_INCREMENT, FALSE);
    }
    ExReleaseFastMutex(&BattClass->Mutex);
    return STATUS_SUCCESS;
}

/* Wait no longer than the original deadline, even after unrelated events. */
static
NTSTATUS
BatteryClassWait(
    _In_ PIRP Irp,
    _In_ PBATTERY_CLASS_WAITER Waiter,
    _In_ ULONG TimeoutMilliseconds,
    _In_ ULONGLONG Deadline)
{
    ULONGLONG Remaining = BATTERY_CLASS_POLL_INTERVAL;
    ULONGLONG Now;
    LARGE_INTEGER Interval;
    NTSTATUS Status;

    if (Irp->Cancel)
        return STATUS_CANCELLED;

    if (TimeoutMilliseconds != MAXULONG)
    {
        Now = KeQueryInterruptTime();
        if (Now >= Deadline)
            return STATUS_TIMEOUT;
        if (Deadline - Now < Remaining)
            Remaining = Deadline - Now;
    }

    Interval.QuadPart = -(LONGLONG)Remaining;
    Status = KeWaitForSingleObject(&Waiter->Event, Executive, KernelMode,
                                   FALSE, &Interval);
    if (Irp->Cancel)
        return STATUS_CANCELLED;

    /* A periodic timeout is a recheck, not the caller's final timeout. */
    if (Status == STATUS_TIMEOUT &&
        (TimeoutMilliseconds == MAXULONG || KeQueryInterruptTime() < Deadline))
        return STATUS_SUCCESS;

    return Status;
}

static
NTSTATUS
BatteryClassWaitTag(
    _In_ PBATTERY_CLASS_DATA BattClass,
    _In_ PIRP Irp,
    _In_ ULONG WaitTime,
    _Out_ PULONG Tag)
{
    BATTERY_CLASS_WAITER Waiter;
    ULONGLONG Deadline = KeQueryInterruptTime() + (ULONGLONG)WaitTime * 10000;
    NTSTATUS Status, WaitStatus;

    BatteryClassAddWaiter(BattClass, &Waiter);
    for (;;)
    {
        /* Clear before the query so a notification during it is not lost. */
        KeClearEvent(&Waiter.Event);
        *Tag = BATTERY_TAG_INVALID;
        Status = BattClass->MiniportInfo.QueryTag(BattClass->MiniportInfo.Context, Tag);
        if (NT_SUCCESS(Status))
        {
            if (*Tag != BATTERY_TAG_INVALID)
                break;
            Status = STATUS_NO_SUCH_DEVICE;
        }

        if (!WaitTime ||
            (Status != STATUS_NO_SUCH_DEVICE && Status != STATUS_DEVICE_NOT_CONNECTED))
            break;

        WaitStatus = BatteryClassWait(Irp, &Waiter, WaitTime, Deadline);
        if (WaitStatus == STATUS_TIMEOUT)
            break;
        if (WaitStatus != STATUS_SUCCESS)
        {
            Status = WaitStatus;
            break;
        }
    }
    BatteryClassRemoveWaiter(BattClass, &Waiter);
    return Status;
}

static
NTSTATUS
BatteryClassWaitStatus(
    _In_ PBATTERY_CLASS_DATA BattClass,
    _In_ PIRP Irp,
    _In_ const BATTERY_WAIT_STATUS *Request,
    _Out_ PBATTERY_STATUS StatusBuffer)
{
    BATTERY_CLASS_WAITER Waiter;
    BATTERY_NOTIFY Notify;
    ULONGLONG Deadline = KeQueryInterruptTime() + (ULONGLONG)Request->Timeout * 10000;
    BOOLEAN Armed = FALSE;
    NTSTATUS Status, WaitStatus;

    BatteryClassAddWaiter(BattClass, &Waiter);
    for (;;)
    {
        KeClearEvent(&Waiter.Event);
        RtlZeroMemory(StatusBuffer, sizeof(*StatusBuffer));
        Status = BattClass->MiniportInfo.QueryStatus(BattClass->MiniportInfo.Context,
                                                     Request->BatteryTag, StatusBuffer);
        if (!NT_SUCCESS(Status) || !Request->Timeout ||
            Request->PowerState != StatusBuffer->PowerState ||
            Request->HighCapacity < StatusBuffer->Capacity ||
            Request->LowCapacity > StatusBuffer->Capacity)
            break;

        if (!Armed)
        {
            Notify.PowerState = Request->PowerState;
            Notify.HighCapacity = Request->HighCapacity;
            Notify.LowCapacity = Request->LowCapacity;
            KeWaitForSingleObject(&BattClass->NotifyMutex, Executive,
                                  KernelMode, FALSE, NULL);
            ++BattClass->StatusWaiters;
            if (BattClass->MiniportInfo.SetStatusNotify)
                (VOID)BattClass->MiniportInfo.SetStatusNotify(
                    BattClass->MiniportInfo.Context, Request->BatteryTag, &Notify);
            KeReleaseMutex(&BattClass->NotifyMutex, FALSE);
            Armed = TRUE;
            /* Recheck after arming to close the query-to-registration race. */
            continue;
        }

        WaitStatus = BatteryClassWait(Irp, &Waiter, Request->Timeout, Deadline);
        if (WaitStatus == STATUS_TIMEOUT)
        {
            /* On timeout return a final sample, not the earlier snapshot. */
            RtlZeroMemory(StatusBuffer, sizeof(*StatusBuffer));
            Status = BattClass->MiniportInfo.QueryStatus(BattClass->MiniportInfo.Context,
                                                         Request->BatteryTag, StatusBuffer);
            break;
        }
        if (WaitStatus != STATUS_SUCCESS)
        {
            Status = WaitStatus;
            break;
        }
    }

    if (Armed)
    {
        KeWaitForSingleObject(&BattClass->NotifyMutex, Executive,
                              KernelMode, FALSE, NULL);
        ASSERT(BattClass->StatusWaiters != 0);
        if (--BattClass->StatusWaiters == 0 && BattClass->MiniportInfo.DisableStatusNotify)
            (VOID)BattClass->MiniportInfo.DisableStatusNotify(BattClass->MiniportInfo.Context);
        KeReleaseMutex(&BattClass->NotifyMutex, FALSE);
    }
    BatteryClassRemoveWaiter(BattClass, &Waiter);
    return Status;
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassInitializeDevice(PBATTERY_MINIPORT_INFO MiniportInfo,
                             PVOID *ClassData)
{
    NTSTATUS Status;
    PBATTERY_CLASS_DATA BattClass;

    BattClass = ExAllocatePoolWithTag(NonPagedPool,
                                      sizeof(BATTERY_CLASS_DATA),
                                      BATTERY_CLASS_DATA_TAG);
    if (BattClass == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(BattClass, sizeof(BATTERY_CLASS_DATA));

    RtlCopyMemory(&BattClass->MiniportInfo,
                  MiniportInfo,
                  sizeof(BattClass->MiniportInfo));

    InitializeListHead(&BattClass->Waiters);
    ExInitializeFastMutex(&BattClass->Mutex);
    KeInitializeMutex(&BattClass->NotifyMutex, 0);

    if (MiniportInfo->Pdo != NULL)
    {
        Status = IoRegisterDeviceInterface(MiniportInfo->Pdo,
                                           &GUID_DEVICE_BATTERY,
                                           NULL,
                                           &BattClass->InterfaceName);
        if (NT_SUCCESS(Status))
        {
            DPRINT("Initialized battery interface: %wZ\n", &BattClass->InterfaceName);
            Status = IoSetDeviceInterfaceState(&BattClass->InterfaceName, TRUE);
            if (Status == STATUS_OBJECT_NAME_EXISTS)
            {
                DPRINT1("Got STATUS_OBJECT_NAME_EXISTS for SetDeviceInterfaceState\n");
                Status = STATUS_SUCCESS;
            }
        }
        else
        {
            DPRINT1("IoRegisterDeviceInterface failed (0x%x)\n", Status);
        }
    }

    *ClassData = BattClass;

    return STATUS_SUCCESS;
}

BCLASSAPI
NTSTATUS
NTAPI
BatteryClassIoctl(PVOID ClassData,
                  PIRP Irp)
{
    PBATTERY_CLASS_DATA BattClass;
    PIO_STACK_LOCATION IrpSp;
    NTSTATUS Status;
    ULONG WaitTime;
    BATTERY_WAIT_STATUS BattWait;
    PBATTERY_QUERY_INFORMATION BattQueryInfo;
    PBATTERY_SET_INFORMATION BattSetInfo;
    PBATTERY_STATUS BattStatus;
    ULONG ReturnedLength;

    DPRINT("BatteryClassIoctl(%p %p)\n", ClassData, Irp);

    BattClass = ClassData;

    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    Irp->IoStatus.Information = 0;

    DPRINT("Received IOCTL %x for %p\n", IrpSp->Parameters.DeviceIoControl.IoControlCode,
           ClassData);

    switch (IrpSp->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_BATTERY_QUERY_TAG:
            if ((IrpSp->Parameters.DeviceIoControl.InputBufferLength != sizeof(ULONG) && IrpSp->Parameters.DeviceIoControl.InputBufferLength != 0) ||
                IrpSp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            WaitTime = IrpSp->Parameters.DeviceIoControl.InputBufferLength == sizeof(ULONG) ? *(PULONG)Irp->AssociatedIrp.SystemBuffer : 0;

            Status = BatteryClassWaitTag(BattClass, Irp, WaitTime,
                                         (PULONG)Irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(Status))
                Irp->IoStatus.Information = sizeof(ULONG);
            break;

        case IOCTL_BATTERY_QUERY_STATUS:
            if (IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(BattWait) ||
                IrpSp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(BATTERY_STATUS))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            BattWait = *(PBATTERY_WAIT_STATUS)Irp->AssociatedIrp.SystemBuffer;

            BattStatus = Irp->AssociatedIrp.SystemBuffer;
            Status = BatteryClassWaitStatus(BattClass, Irp, &BattWait, BattStatus);
            if (NT_SUCCESS(Status))
            {
                Irp->IoStatus.Information = sizeof(BATTERY_STATUS);
            }
            break;

        case IOCTL_BATTERY_QUERY_INFORMATION:
            if (IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(*BattQueryInfo))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            BattQueryInfo = Irp->AssociatedIrp.SystemBuffer;

            Status = BattClass->MiniportInfo.QueryInformation(BattClass->MiniportInfo.Context,
                                                              BattQueryInfo->BatteryTag,
                                                              BattQueryInfo->InformationLevel,
                                                              BattQueryInfo->AtRate,
                                                              Irp->AssociatedIrp.SystemBuffer,
                                                              IrpSp->Parameters.DeviceIoControl.OutputBufferLength,
                                                              &ReturnedLength);
            Irp->IoStatus.Information = ReturnedLength;
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("QueryInformation failed (0x%x)\n", Status);
            }
            break;

        case IOCTL_BATTERY_SET_INFORMATION:
            if (IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(*BattSetInfo))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            BattSetInfo = Irp->AssociatedIrp.SystemBuffer;

            Status = BattClass->MiniportInfo.SetInformation(BattClass->MiniportInfo.Context,
                                                            BattSetInfo->BatteryTag,
                                                            BattSetInfo->InformationLevel,
                                                            BattSetInfo->Buffer);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("SetInformation failed (0x%x)\n", Status);
            }
            break;

        default:
            DPRINT1("Received unsupported IRP %x\n", IrpSp->Parameters.DeviceIoControl.IoControlCode);
            /* Do NOT complete the irp */
            return STATUS_NOT_SUPPORTED;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return Status;
}
