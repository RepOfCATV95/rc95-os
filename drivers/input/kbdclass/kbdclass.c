/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Keyboard class driver
 * FILE:            drivers/kbdclass/kbdclass.c
 * PURPOSE:         Keyboard class driver
 *
 * PROGRAMMERS:     Hervé Poussineau (hpoussin@reactos.org)
 */

#include "kbdclass.h"

#include <stdio.h>
#include <kbdmou.h>
#include <hidclass.h>
#include <poclass.h>
#include <pseh/pseh2.h>
#include <debug.h>

static DRIVER_UNLOAD DriverUnload;
static DRIVER_DISPATCH ClassCreate;
static DRIVER_DISPATCH ClassClose;
static DRIVER_DISPATCH ClassCleanup;
static DRIVER_DISPATCH ClassRead;
static DRIVER_DISPATCH ClassDeviceControl;
static DRIVER_DISPATCH ClassPower;
static DRIVER_ADD_DEVICE ClassAddDevice;
static DRIVER_STARTIO ClassStartIo;
static DRIVER_CANCEL ClassCancelRoutine;
static NTSTATUS
HandleReadIrp(
    IN PDEVICE_OBJECT DeviceObject,
    IN PREAD_DATA ReadData,
    IN PIRP Irp OPTIONAL);
static VOID CancelPendingReads(PREAD_DATA ReadData, PDEVICE_OBJECT DeviceObject, PFILE_OBJECT FileObject, BOOLEAN Removing);

static VOID NTAPI
DriverUnload(IN PDRIVER_OBJECT DriverObject)
{
    // nothing to do here yet
}

static NTSTATUS NTAPI
ClassCreate(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    TRACE_(CLASS_NAME, "IRP_MJ_CREATE\n");

    if (!((PCOMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsClassDO)
        return ForwardIrpAndForget(DeviceObject, Irp);

    /* FIXME: open all associated Port devices */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ClassClose(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    TRACE_(CLASS_NAME, "IRP_MJ_CLOSE\n");

    if (!((PCOMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsClassDO)
        return ForwardIrpAndForget(DeviceObject, Irp);

    /* FIXME: close all associated Port devices */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ClassCleanup(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PCOMMON_DEVICE_EXTENSION Common = DeviceObject->DeviceExtension;
    PCLASS_DEVICE_EXTENSION Class;
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;

    if (Common->IsClassDO)
        Class = DeviceObject->DeviceExtension;
    else
    {
        PPORT_DEVICE_EXTENSION Port = DeviceObject->DeviceExtension;
        Class = Port->PnpState != dsRemoved && Port->ClassDO ? Port->ClassDO->DeviceExtension : NULL;
    }

    if (Class)
        CancelPendingReads(Class->ReadData, DeviceObject, FileObject, FALSE);

    if (!Common->IsClassDO)
        return ForwardIrpAndForget(DeviceObject, Irp);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ClassRead(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PCOMMON_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    PREAD_DATA ReadData;

    TRACE_(CLASS_NAME, "IRP_MJ_READ\n");

    if (IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length < sizeof(KEYBOARD_INPUT_DATA))
    {
        Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);

        return STATUS_BUFFER_TOO_SMALL;
    }

    if (DeviceExtension->IsClassDO)
    {
        ReadData = ((PCLASS_DEVICE_EXTENSION)DeviceExtension)->ReadData;
    }
    else
    {
        PPORT_DEVICE_EXTENSION Port = (PPORT_DEVICE_EXTENSION)DeviceExtension;
        PCLASS_DEVICE_EXTENSION Class;

        if (Port->PnpState == dsRemoved || Port->PnpState == dsSurpriseRemoved || !Port->ClassDO)
        {
            Irp->IoStatus.Status = STATUS_DEVICE_REMOVED;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_DEVICE_REMOVED;
        }
        Class = Port->ClassDO->DeviceExtension;
        ReadData = Class->ReadData;
    }

    return HandleReadIrp(DeviceObject, ReadData, Irp);
}

/* Reference the selected lower device while the class list is locked.
 * Power suspension does not change PnpState: its commands may still queue. */
static PDEVICE_OBJECT
ClassReferencePort(IN PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_OBJECT Lower = NULL;
    PPORT_DEVICE_EXTENSION Port;
    if (((PCOMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsClassDO)
    {
        PCLASS_DEVICE_EXTENSION Class = DeviceObject->DeviceExtension;
        PLIST_ENTRY Entry;
        KIRQL Irql;
        KeAcquireSpinLock(&Class->ListSpinLock, &Irql);
        for (Entry = Class->ListHead.Flink; Entry != &Class->ListHead; Entry = Entry->Flink)
        {
            Port = CONTAINING_RECORD(Entry, PORT_DEVICE_EXTENSION, ListEntry);
            if (Port->PnpState == dsStarted && Port->LowerDevice)
            {
                Lower = Port->LowerDevice;
                ObReferenceObject(Lower);
                break;
            }
        }
        KeReleaseSpinLock(&Class->ListSpinLock, Irql);
    }
    else
    {
        Port = DeviceObject->DeviceExtension;
        if (Port->PnpState == dsStarted && Port->LowerDevice)
        {
            Lower = Port->LowerDevice;
            ObReferenceObject(Lower);
        }
    }
    return Lower;
}

static NTSTATUS NTAPI
ClassPortControlCompletion(IN PDEVICE_OBJECT DeviceObject, IN PIRP Irp, IN PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    ObDereferenceObject(Context);
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS
ClassForwardPortControl(IN PDEVICE_OBJECT Lower, IN PIRP Irp)
{
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoGetNextIrpStackLocation(Irp)->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    IoSetCompletionRoutine(Irp, ClassPortControlCompletion, Lower, TRUE, TRUE, TRUE);
    return IoCallDriver(Lower, Irp);
}

/* Snapshot referenced targets before waiting for a potentially deferred
 * command. Never hold the class list lock across a lower-stack call. */
static NTSTATUS
ClassSetKeyboardConfiguration(IN PCLASS_DEVICE_EXTENSION Class, IN PIRP Irp)
{
    PLIST_ENTRY Entry;
    PPORT_DEVICE_EXTENSION Port;
    PDEVICE_OBJECT *Targets;
    ULONG Capacity, Count, Index;
    KIRQL Irql;
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (KeGetCurrentIrql() > APC_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;

    for (;;)
    {
        Capacity = 0;
        KeAcquireSpinLock(&Class->ListSpinLock, &Irql);
        for (Entry = Class->ListHead.Flink; Entry != &Class->ListHead; Entry = Entry->Flink)
            ++Capacity;
        KeReleaseSpinLock(&Class->ListSpinLock, Irql);
        if (!Capacity)
            return STATUS_DEVICE_NOT_READY;
        Targets = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*Targets), 'sCbK');
        if (!Targets)
            return STATUS_INSUFFICIENT_RESOURCES;
        Count = 0;
        KeAcquireSpinLock(&Class->ListSpinLock, &Irql);
        for (Entry = Class->ListHead.Flink; Entry != &Class->ListHead; Entry = Entry->Flink)
        {
            Port = CONTAINING_RECORD(Entry, PORT_DEVICE_EXTENSION, ListEntry);
            if (Port->PnpState != dsStarted || !Port->LowerDevice)
                continue;
            if (Count == Capacity)
                break;
            Targets[Count] = Port->LowerDevice;
            ObReferenceObject(Targets[Count++]);
        }
        KeReleaseSpinLock(&Class->ListSpinLock, Irql);
        if (Entry == &Class->ListHead)
            break;
        while (Count)
            ObDereferenceObject(Targets[--Count]);
        ExFreePoolWithTag(Targets, 'sCbK');
    }

    if (!Count)
        Status = STATUS_DEVICE_NOT_READY;
    for (Index = 0; Index < Count; ++Index)
    {
        if (Irp->Cancel)
            Status = STATUS_CANCELLED;
        else
        {
            Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
            if (!IoForwardIrpSynchronously(Targets[Index], Irp))
                Status = STATUS_UNSUCCESSFUL;
            else if (!NT_SUCCESS(Irp->IoStatus.Status))
                Status = Irp->IoStatus.Status;
            Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
        }
        ObDereferenceObject(Targets[Index]);
    }
    ExFreePoolWithTag(Targets, 'sCbK');
    return Status;
}

static NTSTATUS NTAPI
ClassDeviceControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    TRACE_(CLASS_NAME, "IRP_MJ_DEVICE_CONTROL\n");

    switch (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_KEYBOARD_QUERY_ATTRIBUTES:
        case IOCTL_KEYBOARD_QUERY_INDICATOR_TRANSLATION:
        case IOCTL_KEYBOARD_QUERY_INDICATORS:
        case IOCTL_KEYBOARD_QUERY_TYPEMATIC:
        {
            PDEVICE_OBJECT Lower = ClassReferencePort(DeviceObject);
            if (Lower)
                return ClassForwardPortControl(Lower, Irp);
            Status = STATUS_DEVICE_NOT_READY;
            break;
        }
        case IOCTL_KEYBOARD_SET_INDICATORS:
        case IOCTL_KEYBOARD_SET_TYPEMATIC: /* not in MSDN, would seem logical */
        {
            if (((PCOMMON_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->IsClassDO)
                Status = ClassSetKeyboardConfiguration(DeviceObject->DeviceExtension, Irp);
            else
            {
                PDEVICE_OBJECT Lower = ClassReferencePort(DeviceObject);
                if (Lower)
                    return ClassForwardPortControl(Lower, Irp);
                Status = STATUS_DEVICE_NOT_READY;
            }
            break;
        }
        /* Every IOCTL HID, except IOCTL_HID_GET_INPUT_REPORT/IOCTL_HID_SET_OUTPUT_REPORT */
        case IOCTL_GET_PHYSICAL_DESCRIPTOR:
        case IOCTL_HID_FLUSH_QUEUE:
        case IOCTL_HID_GET_COLLECTION_DESCRIPTOR:
        case IOCTL_HID_GET_COLLECTION_INFORMATION:
        case IOCTL_HID_GET_FEATURE:
        case IOCTL_HID_GET_HARDWARE_ID:
        case IOCTL_HID_GET_INDEXED_STRING:
        case IOCTL_HID_GET_MANUFACTURER_STRING:
        case IOCTL_GET_NUM_DEVICE_INPUT_BUFFERS:
        case IOCTL_HID_GET_POLL_FREQUENCY_MSEC:
        case IOCTL_HID_GET_PRODUCT_STRING:
        case IOCTL_HID_GET_SERIALNUMBER_STRING:
        case IOCTL_HID_SET_FEATURE:
        case IOCTL_SET_NUM_DEVICE_INPUT_BUFFERS:
        case IOCTL_HID_SET_POLL_FREQUENCY_MSEC:
        case IOCTL_HID_GET_DRIVER_CONFIG:
        case IOCTL_HID_SET_DRIVER_CONFIG:
        case IOCTL_HID_GET_MS_GENRE_DESCRIPTOR:
        /* IOCTL used by Power Manager */
        case IOCTL_GET_SYS_BUTTON_CAPS:
        case IOCTL_GET_SYS_BUTTON_EVENT:
        {
            PPORT_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
            if (!DeviceExtension->Common.IsClassDO)
            {
                IoSkipCurrentIrpStackLocation(Irp);
                return IoCallDriver(DeviceExtension->LowerDevice, Irp);
            }
            break;
        }
        default:
            WARN_(CLASS_NAME, "IRP_MJ_DEVICE_CONTROL / unknown I/O control code 0x%lx\n",
                IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode);
            break;
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return Status;
}

/* Register the input stack with the Power Manager without permitting idle
 * suspension.  Actual hardware D-state transitions belong to the port/HID
 * driver, which must be able to reinitialize the device on resume. */
static VOID
ClassRegisterPowerDevice(IN PPORT_DEVICE_EXTENSION Extension)
{
    POWER_STATE State;

    if (!Extension->PowerIdleCounter)
    {
        Extension->PowerIdleCounter = PoRegisterDeviceForIdleDetection(
            Extension->DeviceObject, MAXULONG, MAXULONG, PowerDeviceD3);
    }

    State.DeviceState = PowerDeviceD0;
    PoSetPowerState(Extension->DeviceObject, DevicePowerState, State);
}

/* Publish the device state only after the lower stack accepts the transition. */
static NTSTATUS NTAPI
ClassPowerCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    POWER_STATE State;

    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        State.DeviceState = (DEVICE_POWER_STATE)(ULONG_PTR)Context;
        PoSetPowerState(DeviceObject, DevicePowerState, State);
    }

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS NTAPI
ClassPower(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    NTSTATUS Status;
    PPORT_DEVICE_EXTENSION DeviceExtension;

    DeviceExtension = DeviceObject->DeviceExtension;
    if (!DeviceExtension->Common.IsClassDO)
    {
        PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

        if (Stack->MinorFunction == IRP_MN_SET_POWER &&
            Stack->Parameters.Power.Type == DevicePowerState)
        {
            DEVICE_POWER_STATE State = Stack->Parameters.Power.State.DeviceState;

            if (State >= PowerDeviceD0 && State <= PowerDeviceD3)
            {
                PoStartNextPowerIrp(Irp);
                IoCopyCurrentIrpStackLocationToNext(Irp);
                IoSetCompletionRoutine(Irp, ClassPowerCompletion,
                                       (PVOID)(ULONG_PTR)State,
                                       TRUE, TRUE, TRUE);
                return PoCallDriver(DeviceExtension->LowerDevice, Irp);
            }
        }

        /* Forward port DO IRPs to lower device */
        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(DeviceExtension->LowerDevice, Irp);
    }

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_SET_POWER:
        case IRP_MN_QUERY_POWER:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }
    Status = Irp->IoStatus.Status;
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Never let a registry value of an unexpected type overwrite a driver
 * extension through RTL_QUERY_REGISTRY_DIRECT. */
static NTSTATUS NTAPI
QueryClassDword(
    PWSTR ValueName, ULONG ValueType, PVOID ValueData, ULONG ValueLength,
    PVOID Context, PVOID EntryContext)
{
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(Context);
    if (ValueType == REG_DWORD && ValueData && ValueLength == sizeof(ULONG))
        RtlCopyMemory(EntryContext, ValueData, sizeof(ULONG));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
QueryClassName(
    PWSTR ValueName, ULONG ValueType, PVOID ValueData, ULONG ValueLength,
    PVOID Context, PVOID EntryContext)
{
    PUNICODE_STRING Name = EntryContext;
    UNICODE_STRING Replacement;
    PWSTR Data = ValueData;
    ULONG Index;

    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(Context);
    /* Restrict the value to a single device-name component. */
    if (ValueType != REG_SZ || !Data || ValueLength < 2 * sizeof(WCHAR) ||
        ValueLength > 128 * sizeof(WCHAR) ||
        ValueLength % sizeof(WCHAR) ||
        Data[ValueLength / sizeof(WCHAR) - 1] != UNICODE_NULL)
        return STATUS_SUCCESS;

    for (Index = 0; Index < ValueLength / sizeof(WCHAR) - 1; Index++)
    {
        if (Data[Index] == UNICODE_NULL || Data[Index] == L'\\' ||
            Data[Index] == L'/' || Data[Index] < L' ')
            return STATUS_SUCCESS;
    }

    if (!RtlCreateUnicodeString(&Replacement, Data))
        return STATUS_NO_MEMORY;

    RtlFreeUnicodeString(Name);
    *Name = Replacement;
    return STATUS_SUCCESS;
}

static NTSTATUS
ReadRegistryEntries(
    IN PUNICODE_STRING RegistryPath,
    IN PCLASS_DRIVER_EXTENSION DriverExtension)
{
    UNICODE_STRING ParametersRegistryKey;
    RTL_QUERY_REGISTRY_TABLE Parameters[4];
    NTSTATUS Status;

    ULONG DefaultConnectMultiplePorts = 1;
    ULONG DefaultDataQueueSize = 0x64;
    PCWSTR DefaultDeviceBaseName = L"KeyboardClass";

    /* Defaults also cover absent keys and rejected/malformed values. */
    DriverExtension->ConnectMultiplePorts = DefaultConnectMultiplePorts;
    DriverExtension->DataQueueSize = DefaultDataQueueSize;
    if (!RtlCreateUnicodeString(&DriverExtension->DeviceBaseName, DefaultDeviceBaseName))
        return STATUS_NO_MEMORY;

    if (!RegistryPath || RegistryPath->Length >
        MAXUSHORT - sizeof(L"\\Parameters") - sizeof(UNICODE_NULL))
        return STATUS_INVALID_PARAMETER;

    ParametersRegistryKey.Length = 0;
    ParametersRegistryKey.MaximumLength = RegistryPath->Length + sizeof(L"\\Parameters") + sizeof(UNICODE_NULL);
    ParametersRegistryKey.Buffer = ExAllocatePoolWithTag(PagedPool, ParametersRegistryKey.MaximumLength, CLASS_TAG);
    if (!ParametersRegistryKey.Buffer)
    {
        WARN_(CLASS_NAME, "ExAllocatePoolWithTag() failed\n");
        return STATUS_NO_MEMORY;
    }
    RtlCopyUnicodeString(&ParametersRegistryKey, RegistryPath);
    RtlAppendUnicodeToString(&ParametersRegistryKey, L"\\Parameters");
    ParametersRegistryKey.Buffer[ParametersRegistryKey.Length / sizeof(WCHAR)] = UNICODE_NULL;

    RtlZeroMemory(Parameters, sizeof(Parameters));

    Parameters[0].Flags = RTL_QUERY_REGISTRY_NOEXPAND;
    Parameters[0].QueryRoutine = QueryClassDword;
    Parameters[0].Name = L"ConnectMultiplePorts";
    Parameters[0].EntryContext = &DriverExtension->ConnectMultiplePorts;
    Parameters[0].DefaultType = REG_DWORD;
    Parameters[0].DefaultData = &DefaultConnectMultiplePorts;
    Parameters[0].DefaultLength = sizeof(ULONG);

    Parameters[1].Flags = RTL_QUERY_REGISTRY_NOEXPAND;
    Parameters[1].QueryRoutine = QueryClassDword;
    Parameters[1].Name = L"KeyboardDataQueueSize";
    Parameters[1].EntryContext = &DriverExtension->DataQueueSize;
    Parameters[1].DefaultType = REG_DWORD;
    Parameters[1].DefaultData = &DefaultDataQueueSize;
    Parameters[1].DefaultLength = sizeof(ULONG);

    Parameters[2].Flags = RTL_QUERY_REGISTRY_NOEXPAND;
    Parameters[2].QueryRoutine = QueryClassName;
    Parameters[2].Name = L"KeyboardDeviceBaseName";
    Parameters[2].EntryContext = &DriverExtension->DeviceBaseName;
    Parameters[2].DefaultType = REG_SZ;
    Parameters[2].DefaultData = (PVOID)DefaultDeviceBaseName;
    Parameters[2].DefaultLength = 0;

    Status = RtlQueryRegistryValues(
        RTL_REGISTRY_ABSOLUTE | RTL_REGISTRY_OPTIONAL,
        ParametersRegistryKey.Buffer,
        Parameters,
        NULL,
        NULL);

    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        Status = STATUS_SUCCESS;

    if (NT_SUCCESS(Status))
    {
        /* Check values */
        if (DriverExtension->ConnectMultiplePorts != 0
            && DriverExtension->ConnectMultiplePorts != 1)
        {
            DriverExtension->ConnectMultiplePorts = DefaultConnectMultiplePorts;
        }
        if (DriverExtension->DataQueueSize == 0 ||
            DriverExtension->DataQueueSize > MAXULONG / sizeof(KEYBOARD_INPUT_DATA))
        {
            /* Prevent a 32-bit allocation-size multiplication from wrapping. */
            DriverExtension->DataQueueSize = DefaultDataQueueSize;
        }
    }

    ExFreePoolWithTag(ParametersRegistryKey.Buffer, CLASS_TAG);
    return Status;
}

static NTSTATUS
CreateClassDeviceObject(
    IN PDRIVER_OBJECT DriverObject,
    OUT PDEVICE_OBJECT *ClassDO OPTIONAL)
{
    PCLASS_DRIVER_EXTENSION DriverExtension;
    ULONG DeviceId = 0;
    ULONG PrefixLength;
    UNICODE_STRING DeviceNameU;
    PWSTR DeviceIdW = NULL; /* Pointer into DeviceNameU.Buffer */
    PDEVICE_OBJECT Fdo;
    PCLASS_DEVICE_EXTENSION DeviceExtension;
    NTSTATUS Status;

    TRACE_(CLASS_NAME, "CreateClassDeviceObject(0x%p)\n", DriverObject);

    /* Create new device object */
    DriverExtension = IoGetDriverObjectExtension(DriverObject, DriverObject);
    DeviceNameU.Length = 0;
    DeviceNameU.MaximumLength =
        (USHORT)wcslen(L"\\Device\\") * sizeof(WCHAR) /* "\Device\" */
        + DriverExtension->DeviceBaseName.Length /* "KeyboardClass" */
        + 4 * sizeof(WCHAR)                      /* Id between 0 and 9999 */
        + sizeof(UNICODE_NULL);                  /* Final NULL char */
    DeviceNameU.Buffer = ExAllocatePoolWithTag(PagedPool, DeviceNameU.MaximumLength, CLASS_TAG);
    if (!DeviceNameU.Buffer)
    {
        WARN_(CLASS_NAME, "ExAllocatePoolWithTag() failed\n");
        return STATUS_NO_MEMORY;
    }
    Status = RtlAppendUnicodeToString(&DeviceNameU, L"\\Device\\");
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "RtlAppendUnicodeToString() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    Status = RtlAppendUnicodeStringToString(&DeviceNameU, &DriverExtension->DeviceBaseName);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "RtlAppendUnicodeStringToString() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    PrefixLength = DeviceNameU.MaximumLength - 4 * sizeof(WCHAR) - sizeof(UNICODE_NULL);
    DeviceIdW = &DeviceNameU.Buffer[PrefixLength / sizeof(WCHAR)];
    while (DeviceId < 9999)
    {
        DeviceNameU.Length = (USHORT)(PrefixLength + _swprintf(DeviceIdW, L"%lu", DeviceId) * sizeof(WCHAR));
        Status = IoCreateDevice(
            DriverObject,
            sizeof(CLASS_DEVICE_EXTENSION),
            &DeviceNameU,
            FILE_DEVICE_KEYBOARD,
            FILE_DEVICE_SECURE_OPEN,
            FALSE,
            &Fdo);
        if (NT_SUCCESS(Status))
            goto cleanup;
        else if (Status != STATUS_OBJECT_NAME_COLLISION)
        {
            WARN_(CLASS_NAME, "IoCreateDevice() failed with status 0x%08lx\n", Status);
            goto cleanup;
        }
        DeviceId++;
    }
    WARN_(CLASS_NAME, "Too many devices starting with '\\Device\\%wZ'\n", &DriverExtension->DeviceBaseName);
    Status = STATUS_TOO_MANY_NAMES;
cleanup:
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(DeviceNameU.Buffer, CLASS_TAG);
        return Status;
    }

    DeviceExtension = (PCLASS_DEVICE_EXTENSION)Fdo->DeviceExtension;
    RtlZeroMemory(DeviceExtension, sizeof(CLASS_DEVICE_EXTENSION));
    DeviceExtension->Common.IsClassDO = TRUE;
    DeviceExtension->DriverExtension = DriverExtension;
    InitializeListHead(&DeviceExtension->ListHead);
    KeInitializeSpinLock(&DeviceExtension->ListSpinLock);
    DeviceExtension->ReadData = &DeviceExtension->ReadStorage;
    InitializeListHead(&DeviceExtension->ReadData->PendingReads);
    KeInitializeSpinLock(&DeviceExtension->ReadData->SpinLock);
    DeviceExtension->ReadData->PortData = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)DeviceExtension->DriverExtension->DataQueueSize * sizeof(KEYBOARD_INPUT_DATA), CLASS_TAG);
    if (!DeviceExtension->ReadData->PortData)
    {
        ExFreePoolWithTag(DeviceNameU.Buffer, CLASS_TAG);
        IoDeleteDevice(Fdo);
        return STATUS_NO_MEMORY;
    }
    DeviceExtension->DeviceName = DeviceNameU.Buffer;
    Fdo->Flags |= DO_POWER_PAGABLE;
    Fdo->Flags |= DO_BUFFERED_IO; /* FIXME: Why is it needed for 1st stage setup? */
    if (ClassDO)
        *ClassDO = Fdo;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;

    /* Add entry to HKEY_LOCAL_MACHINE\HARDWARE\DEVICEMAP\[DeviceBaseName] */
    Status = RtlWriteRegistryValue(
        RTL_REGISTRY_DEVICEMAP,
        DriverExtension->DeviceBaseName.Buffer,
        DeviceExtension->DeviceName,
        REG_SZ,
        DriverExtension->RegistryPath.Buffer,
        DriverExtension->RegistryPath.Length + sizeof(UNICODE_NULL));
    if (!NT_SUCCESS(Status))
        WARN_(CLASS_NAME, "Device map publication failed: 0x%08lx\n", Status);

    return STATUS_SUCCESS;
}

static VOID NTAPI
ClassCallback(
    IN PDEVICE_OBJECT ClassDeviceObject,
    IN OUT PKEYBOARD_INPUT_DATA DataStart,
    IN PKEYBOARD_INPUT_DATA DataEnd,
    IN OUT PULONG ConsumedCount)
{
    PCLASS_DEVICE_EXTENSION ClassDeviceExtension = ClassDeviceObject->DeviceExtension;
    KIRQL OldIrql;
    SIZE_T InputCount;
    SIZE_T ReadSize;

    if (DataEnd <= DataStart)
        return;
    InputCount = DataEnd - DataStart;

    TRACE_(CLASS_NAME, "ClassCallback()\n");

    ASSERT(ClassDeviceExtension->Common.IsClassDO);

    if (InputCount > 0)
    {
        KeAcquireSpinLock(&ClassDeviceExtension->ReadData->SpinLock, &OldIrql);
        /*
         * Keep the queue count within its allocated capacity.  In particular,
         * do not subtract an already-invalid InputCount from the capacity:
         * that would underflow SIZE_T and turn a full queue into an oversized
         * copy.
         */
        if (ClassDeviceExtension->ReadData->Removing ||
            ClassDeviceExtension->ReadData->InputCount >=
            ClassDeviceExtension->DriverExtension->DataQueueSize)
        {
            ReadSize = 0;
        }
        else
        {
            SIZE_T AvailableEntries =
                ClassDeviceExtension->DriverExtension->DataQueueSize -
                ClassDeviceExtension->ReadData->InputCount;
            ReadSize = MIN(InputCount, AvailableEntries);
        }

        /*
         * Move the input data from the port data queue to our class data
         * queue.
         */
        if (ReadSize != 0)
        {
            RtlCopyMemory(
                &ClassDeviceExtension->ReadData->PortData[ClassDeviceExtension->ReadData->InputCount],
                (PCHAR)DataStart,
                sizeof(KEYBOARD_INPUT_DATA) * ReadSize);
        }

        /* Move the counter up */
        ClassDeviceExtension->ReadData->InputCount += ReadSize;

        /* Entries that did not fit are intentionally dropped, not replayed. */
        (*ConsumedCount) += (ULONG)InputCount;

        KeReleaseSpinLock(&ClassDeviceExtension->ReadData->SpinLock, OldIrql);

        /* Complete pending IRP (if any) */
        HandleReadIrp(ClassDeviceObject, ClassDeviceExtension->ReadData, NULL);
    }

    TRACE_(CLASS_NAME, "Leaving ClassCallback()\n");
    return;
}

/* Send IOCTL_INTERNAL_*_CONNECT to port */
static NTSTATUS
ConnectPortDriver(
    IN PDEVICE_OBJECT PortDO,
    IN PDEVICE_OBJECT ClassDO)
{
    KEVENT Event;
    PIRP Irp;
    IO_STATUS_BLOCK IoStatus;
    CONNECT_DATA ConnectData;
    PDEVICE_OBJECT LowerDevice = ((PPORT_DEVICE_EXTENSION)PortDO->DeviceExtension)->LowerDevice;
    NTSTATUS Status;

    TRACE_(CLASS_NAME, "Connecting PortDO %p to ClassDO %p\n", PortDO, ClassDO);

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoStatus.Information = 0;
    ConnectData.ClassDeviceObject = ClassDO;
    ConnectData.ClassService      = ClassCallback;

    Irp = IoBuildDeviceIoControlRequest(
        IOCTL_INTERNAL_KEYBOARD_CONNECT,
        LowerDevice,
        &ConnectData, sizeof(CONNECT_DATA),
        NULL, 0,
        TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(LowerDevice, Irp);

    if (Status == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Suspended, KernelMode, FALSE, NULL);
    else
        IoStatus.Status = Status;

    if (NT_SUCCESS(IoStatus.Status))
    {
        ((PPORT_DEVICE_EXTENSION)PortDO->DeviceExtension)->Connected = TRUE;
        ObReferenceObject(PortDO);
        ExInterlockedInsertTailList(
            &((PCLASS_DEVICE_EXTENSION)ClassDO->DeviceExtension)->ListHead,
            &((PPORT_DEVICE_EXTENSION)PortDO->DeviceExtension)->ListEntry,
            &((PCLASS_DEVICE_EXTENSION)ClassDO->DeviceExtension)->ListSpinLock);
        if (ClassDO->StackSize <= PortDO->StackSize)
        {
            /* Increase the stack size, in case we have to
             * forward some IRPs to the port device object
             */
            ClassDO->StackSize = PortDO->StackSize + 1;
        }
    }

    return IoStatus.Status;
}

/* Release a port after removal, or unwind a failed AddDevice. */
static VOID
DestroyPortDriver(
    IN PDEVICE_OBJECT PortDO)
{
    PPORT_DEVICE_EXTENSION DeviceExtension = PortDO->DeviceExtension;
    PCLASS_DRIVER_EXTENSION DriverExtension =
        IoGetDriverObjectExtension(PortDO->DriverObject, PortDO->DriverObject);
    PCLASS_DEVICE_EXTENSION ClassDeviceExtension = NULL;
    KIRQL OldIrql;

    /* AddDevice may fail before attaching or creating a class object. */
    if (DeviceExtension->ClassDO)
        ClassDeviceExtension = DeviceExtension->ClassDO->DeviceExtension;

    if (DeviceExtension->Connected)
    {
        KeAcquireSpinLock(&ClassDeviceExtension->ListSpinLock, &OldIrql);
        RemoveEntryList(&DeviceExtension->ListEntry);
        KeReleaseSpinLock(&ClassDeviceExtension->ListSpinLock, OldIrql);
        DeviceExtension->Connected = FALSE;
        ObDereferenceObject(PortDO);
    }

    if (ClassDeviceExtension)
    {
        CancelPendingReads(ClassDeviceExtension->ReadData, PortDO, NULL, FALSE);
        if (!DriverExtension->ConnectMultiplePorts)
        {
            CancelPendingReads(ClassDeviceExtension->ReadData, NULL, NULL, TRUE);
            RtlDeleteRegistryValue(RTL_REGISTRY_DEVICEMAP,
                                   DriverExtension->DeviceBaseName.Buffer,
                                   ClassDeviceExtension->DeviceName);
            ExFreePoolWithTag(ClassDeviceExtension->ReadData->PortData, CLASS_TAG);
            ClassDeviceExtension->ReadData->PortData = NULL;
            ExFreePoolWithTag((PVOID)ClassDeviceExtension->DeviceName, CLASS_TAG);
            IoDeleteDevice(DeviceExtension->ClassDO);
        }
        DeviceExtension->ClassDO = NULL;
    }

    if (DeviceExtension->InterfaceName.Buffer)
        RtlFreeUnicodeString(&DeviceExtension->InterfaceName);

    if (DeviceExtension->LowerDevice)
        IoDetachDevice(DeviceExtension->LowerDevice);

    IoDeleteDevice(PortDO);
}

static NTSTATUS NTAPI
ClassAddDevice(
    IN PDRIVER_OBJECT DriverObject,
    IN PDEVICE_OBJECT Pdo)
{
    PCLASS_DRIVER_EXTENSION DriverExtension;
    PDEVICE_OBJECT Fdo = NULL;
    PPORT_DEVICE_EXTENSION DeviceExtension = NULL;
    NTSTATUS Status;

    TRACE_(CLASS_NAME, "ClassAddDevice called. Pdo = 0x%p\n", Pdo);

    DriverExtension = IoGetDriverObjectExtension(DriverObject, DriverObject);

    if (Pdo == NULL)
        /* We may get a NULL Pdo at the first call as we're a legacy driver. Ignore it */
        return STATUS_SUCCESS;

    /* Create new device object */
    Status = IoCreateDevice(
        DriverObject,
        sizeof(PORT_DEVICE_EXTENSION),
        NULL,
        Pdo->DeviceType,
        Pdo->Characteristics & FILE_DEVICE_SECURE_OPEN ? FILE_DEVICE_SECURE_OPEN : 0,
        FALSE,
        &Fdo);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "IoCreateDevice() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    IoSetStartIoAttributes(Fdo, TRUE, TRUE);

    DeviceExtension = (PPORT_DEVICE_EXTENSION)Fdo->DeviceExtension;
    RtlZeroMemory(DeviceExtension, sizeof(PORT_DEVICE_EXTENSION));
    DeviceExtension->Common.IsClassDO = FALSE;
    DeviceExtension->DeviceObject = Fdo;
    DeviceExtension->PnpState = dsStopped;
    Status = IoAttachDeviceToDeviceStackSafe(Fdo, Pdo, &DeviceExtension->LowerDevice);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "IoAttachDeviceToDeviceStackSafe() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    if (DeviceExtension->LowerDevice->Flags & DO_POWER_PAGABLE)
        Fdo->Flags |= DO_POWER_PAGABLE;
    /* ClassRead completes asynchronously from a port DPC. Never retain
     * a user-mode virtual address supplied by a neither-I/O device. */
    Fdo->Flags |= DO_BUFFERED_IO;

    if (DriverExtension->ConnectMultiplePorts)
        DeviceExtension->ClassDO = DriverExtension->MainClassDeviceObject;
    else
    {
        /* We need a new class device object for this Fdo */
        Status = CreateClassDeviceObject(
            DriverObject,
            &DeviceExtension->ClassDO);
        if (!NT_SUCCESS(Status))
        {
            WARN_(CLASS_NAME, "CreateClassDeviceObject() failed with status 0x%08lx\n", Status);
            goto cleanup;
        }
    }
    Status = ConnectPortDriver(Fdo, DeviceExtension->ClassDO);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "ConnectPortDriver() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    /* Register interface ; ignore the error (if any) as having
     * a registered interface is not so important... */
    Status = IoRegisterDeviceInterface(
        Pdo,
        &GUID_DEVINTERFACE_KEYBOARD,
        NULL,
        &DeviceExtension->InterfaceName);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "Device interface registration failed: 0x%08lx\n", Status);
        RtlFreeUnicodeString(&DeviceExtension->InterfaceName);
    }

    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

cleanup:
    if (Fdo)
        DestroyPortDriver(Fdo);
    return Status;
}

/* PendingReads and cancel routine ownership are serialized by the
 * cancel spin lock. The data lock is always acquired second. */
static VOID NTAPI
ClassCancelRoutine(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID
CancelPendingReads(
    PREAD_DATA ReadData,
    PDEVICE_OBJECT DeviceObject,
    PFILE_OBJECT FileObject,
    BOOLEAN Removing)
{
    LIST_ENTRY Cancelled;
    PLIST_ENTRY Entry, Next;
    PIRP Irp;
    KIRQL OldIrql;

    InitializeListHead(&Cancelled);
    IoAcquireCancelSpinLock(&OldIrql);
    if (Removing)
    {
        KeAcquireSpinLockAtDpcLevel(&ReadData->SpinLock);
        ReadData->Removing = TRUE;
        KeReleaseSpinLockFromDpcLevel(&ReadData->SpinLock);
    }

    for (Entry = ReadData->PendingReads.Flink;
         Entry != &ReadData->PendingReads; Entry = Next)
    {
        Next = Entry->Flink;
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if ((Removing || Irp->Tail.Overlay.DriverContext[0] == DeviceObject) &&
            (!FileObject || IoGetCurrentIrpStackLocation(Irp)->FileObject == FileObject))
        {
            if (IoSetCancelRoutine(Irp, NULL))
            {
                RemoveEntryList(Entry);
                InsertTailList(&Cancelled, Entry);
            }
        }
    }
    IoReleaseCancelSpinLock(OldIrql);

    while (!IsListEmpty(&Cancelled))
    {
        Entry = RemoveHeadList(&Cancelled);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Irp->IoStatus.Status = Removing ? STATUS_DEVICE_REMOVED : STATUS_CANCELLED;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static NTSTATUS
HandleReadIrp(
    IN PDEVICE_OBJECT DeviceObject,
    IN PREAD_DATA ReadData,
    IN PIRP Irp OPTIONAL)
{
    KIRQL OldIrql;
    PIRP ReadIrp;
    SIZE_T NumberOfEntries;
    NTSTATUS Status;

    IoAcquireCancelSpinLock(&OldIrql);
    if (Irp)
    {
        if (ReadData->Removing || Irp->Cancel || !Irp->AssociatedIrp.SystemBuffer)
        {
            Status = ReadData->Removing ? STATUS_DEVICE_REMOVED :
                     Irp->Cancel ? STATUS_CANCELLED : STATUS_INVALID_USER_BUFFER;
            IoReleaseCancelSpinLock(OldIrql);
            Irp->IoStatus.Status = Status;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }

        IoMarkIrpPending(Irp);
        Irp->Tail.Overlay.DriverContext[0] = DeviceObject;
        IoSetCancelRoutine(Irp, ClassCancelRoutine);
        InsertTailList(&ReadData->PendingReads, &Irp->Tail.Overlay.ListEntry);
    }

    while (!ReadData->Removing && !IsListEmpty(&ReadData->PendingReads))
    {
        KeAcquireSpinLockAtDpcLevel(&ReadData->SpinLock);
        if (!ReadData->InputCount)
        {
            KeReleaseSpinLockFromDpcLevel(&ReadData->SpinLock);
            break;
        }

        ReadIrp = CONTAINING_RECORD(ReadData->PendingReads.Flink,
                                    IRP, Tail.Overlay.ListEntry);
        if (!IoSetCancelRoutine(ReadIrp, NULL))
        {
            KeReleaseSpinLockFromDpcLevel(&ReadData->SpinLock);
            break;
        }
        RemoveEntryList(&ReadIrp->Tail.Overlay.ListEntry);
        NumberOfEntries = MIN(ReadData->InputCount,
            IoGetCurrentIrpStackLocation(ReadIrp)->Parameters.Read.Length / sizeof(KEYBOARD_INPUT_DATA));

        RtlCopyMemory(ReadIrp->AssociatedIrp.SystemBuffer, ReadData->PortData,
                      NumberOfEntries * sizeof(KEYBOARD_INPUT_DATA));
        ReadData->InputCount -= NumberOfEntries;
        if (ReadData->InputCount)
            RtlMoveMemory(ReadData->PortData, ReadData->PortData + NumberOfEntries,
                          ReadData->InputCount * sizeof(KEYBOARD_INPUT_DATA));

        KeReleaseSpinLockFromDpcLevel(&ReadData->SpinLock);
        IoReleaseCancelSpinLock(OldIrql);

        ReadIrp->IoStatus.Status = STATUS_SUCCESS;
        ReadIrp->IoStatus.Information = NumberOfEntries * sizeof(KEYBOARD_INPUT_DATA);
        IoCompleteRequest(ReadIrp, IO_KEYBOARD_INCREMENT);

        IoAcquireCancelSpinLock(&OldIrql);
    }
    IoReleaseCancelSpinLock(OldIrql);

    return Irp ? STATUS_PENDING : STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ClassPnp(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PPORT_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    if (DeviceExtension->Common.IsClassDO)
    {
        Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_NOT_SUPPORTED;
    }

    switch (IrpSp->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            if (IoForwardIrpSynchronously(DeviceExtension->LowerDevice, Irp))
                Status = Irp->IoStatus.Status;
            else
                Status = STATUS_UNSUCCESSFUL;

            if (NT_SUCCESS(Status))
            {
                DeviceExtension->PnpState = dsStarted;
                ClassRegisterPowerDevice(DeviceExtension);

                /* The interface is optional; the class connection is
                 * already established. Enable it before opening it. */
                if (DeviceExtension->InterfaceName.Length &&
                    NT_SUCCESS(IoSetDeviceInterfaceState(&DeviceExtension->InterfaceName, TRUE)) &&
                    !DeviceExtension->FileHandle)
                {
                    InitializeObjectAttributes(&ObjectAttributes,
                                               &DeviceExtension->InterfaceName,
                                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                               NULL, NULL);
                    if (!NT_SUCCESS(ZwOpenFile(&DeviceExtension->FileHandle,
                                              FILE_READ_DATA,
                                              &ObjectAttributes, &Iosb,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE, 0)))
                        DeviceExtension->FileHandle = NULL;
                }
            }
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            DeviceExtension->PnpState = IrpSp->MinorFunction == IRP_MN_STOP_DEVICE ?
                                        dsStopped : dsSurpriseRemoved;
            if (DeviceExtension->InterfaceName.Length)
                IoSetDeviceInterfaceState(&DeviceExtension->InterfaceName, FALSE);
            if (DeviceExtension->FileHandle)
            {
                ZwClose(DeviceExtension->FileHandle);
                DeviceExtension->FileHandle = NULL;
            }
            if (DeviceExtension->ClassDO)
            {
                PCLASS_DEVICE_EXTENSION Class = DeviceExtension->ClassDO->DeviceExtension;
                CancelPendingReads(Class->ReadData, DeviceObject, NULL, FALSE);
            }
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            DeviceExtension->PnpState = dsRemoved;
            if (DeviceExtension->InterfaceName.Length)
                IoSetDeviceInterfaceState(&DeviceExtension->InterfaceName, FALSE);
            if (DeviceExtension->FileHandle)
            {
                ZwClose(DeviceExtension->FileHandle);
                DeviceExtension->FileHandle = NULL;
            }

            /* Wait for the lower driver's remove to finish before deleting
             * the attachment. Never send a disconnect to a removed PDO. */
            if (IoForwardIrpSynchronously(DeviceExtension->LowerDevice, Irp))
                Status = Irp->IoStatus.Status;
            else
                Status = STATUS_UNSUCCESSFUL;
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            DestroyPortDriver(DeviceObject);
            return Status;

        default:
            Status = Irp->IoStatus.Status;
            break;
    }

    Irp->IoStatus.Status = Status;
    if (NT_SUCCESS(Status) || Status == STATUS_NOT_SUPPORTED)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(DeviceExtension->LowerDevice, Irp);
    }
    else
    {
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
}

static VOID NTAPI
ClassStartIo(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PCLASS_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;

    TRACE_(CLASS_NAME, "ClassStartIo(DeviceObject %p, Irp %p)\n", DeviceObject, Irp);

    ASSERT(DeviceExtension->Common.IsClassDO);

    HandleReadIrp(DeviceObject, DeviceExtension->ReadData, Irp);
}

static VOID NTAPI
SearchForLegacyDrivers(
    IN PDRIVER_OBJECT DriverObject,
    IN PVOID Context, /* PCLASS_DRIVER_EXTENSION */
    IN ULONG Count)
{
    UNICODE_STRING DeviceMapKeyU = RTL_CONSTANT_STRING(L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP");
    PCLASS_DRIVER_EXTENSION DriverExtension;
    UNICODE_STRING PortBaseName = { 0, 0, NULL };
    UNICODE_STRING ClassSuffix = RTL_CONSTANT_STRING(L"Class");
    UNICODE_STRING Suffix;
    PKEY_VALUE_BASIC_INFORMATION KeyValueInformation = NULL;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE hDeviceMapKey = (HANDLE)-1;
    HANDLE hPortKey = (HANDLE)-1;
    ULONG Index = 0;
    ULONG Size, ResultLength;
    NTSTATUS Status;

    TRACE_(CLASS_NAME, "SearchForLegacyDrivers(%p %p %lu)\n",
        DriverObject, Context, Count);

    if (Count != 1)
        return;
    DriverExtension = (PCLASS_DRIVER_EXTENSION)Context;

    /* Create port base name, by replacing Class by Port at the end of the class base name */
    Status = DuplicateUnicodeString(
        RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE,
        &DriverExtension->DeviceBaseName,
        &PortBaseName);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "DuplicateUnicodeString() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }
    if (PortBaseName.Length < ClassSuffix.Length)
        goto cleanup;
    Suffix.Length = Suffix.MaximumLength = ClassSuffix.Length;
    Suffix.Buffer = PortBaseName.Buffer + (PortBaseName.Length - ClassSuffix.Length) / sizeof(WCHAR);
    if (!RtlEqualUnicodeString(&Suffix, &ClassSuffix, TRUE))
        goto cleanup;
    PortBaseName.Length -= ClassSuffix.Length;
    if (!NT_SUCCESS(RtlAppendUnicodeToString(&PortBaseName, L"Port")))
        goto cleanup;

    /* Allocate memory */
    Size = sizeof(KEY_VALUE_BASIC_INFORMATION) + MAX_PATH;
    KeyValueInformation = ExAllocatePoolWithTag(PagedPool, Size, CLASS_TAG);
    if (!KeyValueInformation)
    {
        WARN_(CLASS_NAME, "ExAllocatePoolWithTag() failed\n");
        Status = STATUS_NO_MEMORY;
        goto cleanup;
    }

    /* Open HKEY_LOCAL_MACHINE\HARDWARE\DEVICEMAP */
    InitializeObjectAttributes(&ObjectAttributes, &DeviceMapKeyU, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenKey(&hDeviceMapKey, 0, &ObjectAttributes);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        INFO_(CLASS_NAME, "HKLM\\HARDWARE\\DEVICEMAP is non-existent\n");
        Status = STATUS_SUCCESS;
        goto cleanup;
    }
    else if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "ZwOpenKey() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }

    /* Open sub key */
    InitializeObjectAttributes(&ObjectAttributes, &PortBaseName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, hDeviceMapKey, NULL);
    Status = ZwOpenKey(&hPortKey, KEY_QUERY_VALUE, &ObjectAttributes);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        INFO_(CLASS_NAME, "HKLM\\HARDWARE\\DEVICEMAP\\%wZ is non-existent\n", &PortBaseName);
        Status = STATUS_SUCCESS;
        goto cleanup;
    }
    else if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "ZwOpenKey() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }

    /* Read each value name */
    while (ZwEnumerateValueKey(hPortKey, Index++, KeyValueBasicInformation, KeyValueInformation, Size, &ResultLength) == STATUS_SUCCESS)
    {
        UNICODE_STRING PortName;
        PDEVICE_OBJECT PortDeviceObject = NULL;
        PFILE_OBJECT FileObject = NULL;

        PortName.Length = PortName.MaximumLength = (USHORT)KeyValueInformation->NameLength;
        PortName.Buffer = KeyValueInformation->Name;

        /* Open the device object pointer */
        Status = IoGetDeviceObjectPointer(&PortName, FILE_READ_ATTRIBUTES, &FileObject, &PortDeviceObject);
        if (!NT_SUCCESS(Status))
        {
            WARN_(CLASS_NAME, "IoGetDeviceObjectPointer(%wZ) failed with status 0x%08lx\n", &PortName, Status);
            continue;
        }
        INFO_(CLASS_NAME, "Legacy driver found\n");

        /* PnP may already have attached this class driver. Do not
         * connect to our own filter or publish a second class device. */
        if (PortDeviceObject->DriverObject == DriverObject)
        {
            ObDereferenceObject(FileObject);
            continue;
        }

        Status = ClassAddDevice(DriverObject, PortDeviceObject);
        if (!NT_SUCCESS(Status))
        {
            /* FIXME: Log the error */
            WARN_(CLASS_NAME, "ClassAddDevice() failed with status 0x%08lx\n", Status);
        }

        ObDereferenceObject(FileObject);
    }

cleanup:
    if (PortBaseName.Buffer)
        ExFreePoolWithTag(PortBaseName.Buffer, CLASS_TAG);
    if (KeyValueInformation != NULL)
        ExFreePoolWithTag(KeyValueInformation, CLASS_TAG);
    if (hDeviceMapKey != (HANDLE)-1)
        ZwClose(hDeviceMapKey);
    if (hPortKey != (HANDLE)-1)
        ZwClose(hPortKey);
}

/*
 * Standard DriverEntry method.
 */
NTSTATUS NTAPI
DriverEntry(
    IN PDRIVER_OBJECT DriverObject,
    IN PUNICODE_STRING RegistryPath)
{
    PCLASS_DRIVER_EXTENSION DriverExtension;
    NTSTATUS Status;

    Status = IoAllocateDriverObjectExtension(
        DriverObject,
        DriverObject,
        sizeof(CLASS_DRIVER_EXTENSION),
        (PVOID*)&DriverExtension);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "IoAllocateDriverObjectExtension() failed with status 0x%08lx\n", Status);
        return Status;
    }
    RtlZeroMemory(DriverExtension, sizeof(CLASS_DRIVER_EXTENSION));

    Status = DuplicateUnicodeString(
        RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE,
        RegistryPath,
        &DriverExtension->RegistryPath);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "DuplicateUnicodeString() failed with status 0x%08lx\n", Status);
        return Status;
    }

    Status = ReadRegistryEntries(RegistryPath, DriverExtension);
    if (!NT_SUCCESS(Status))
    {
        WARN_(CLASS_NAME, "ReadRegistryEntries() failed with status 0x%08lx\n", Status);
        goto failed;
    }

    DriverObject->DriverExtension->AddDevice = ClassAddDevice;
    DriverObject->DriverUnload = DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = ClassCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = ClassClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = ClassCleanup;
    DriverObject->MajorFunction[IRP_MJ_READ]           = ClassRead;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = ClassPower;
    DriverObject->MajorFunction[IRP_MJ_PNP]            = ClassPnp;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ClassDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = ForwardIrpAndForget;
    DriverObject->DriverStartIo                        = ClassStartIo;

    if (DriverExtension->ConnectMultiplePorts == 1)
    {
        Status = CreateClassDeviceObject(
            DriverObject,
            &DriverExtension->MainClassDeviceObject);
        if (!NT_SUCCESS(Status))
        {
            WARN_(CLASS_NAME, "CreateClassDeviceObject() failed with status 0x%08lx\n", Status);
            goto failed;
        }
    }

    /* We will detect the legacy devices later */
    IoRegisterDriverReinitialization(
        DriverObject,
        SearchForLegacyDrivers,
        DriverExtension);

    return STATUS_SUCCESS;

failed:
    RtlFreeUnicodeString(&DriverExtension->DeviceBaseName);
    if (DriverExtension->RegistryPath.Buffer)
        ExFreePoolWithTag(DriverExtension->RegistryPath.Buffer, CLASS_TAG);
    return Status;
}
