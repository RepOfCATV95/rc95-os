/*
 * PROJECT:         ReactOS kernel-mode tests
 * LICENSE:         LGPLv2.1+ - See COPYING.LIB in the top level directory
 * PURPOSE:         Kernel-Mode Test Suite Power IRP management test
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

#include <kmt_test.h>
#include <ndk/pofuncs.h>
#include "PoIrp.h"

static PDRIVER_OBJECT TestDriverObject;
static KMT_MESSAGE_HANDLER TestMessageHandler;

static PDEVICE_OBJECT DeviceObject1;
static PDEVICE_OBJECT DeviceObject2;
static PDEVICE_OBJECT DeviceObject3;

static
NTSTATUS
CreateTestDevices(
    _In_ PDRIVER_OBJECT DriverObject)
{
    NTSTATUS Status;
    PDEVICE_OBJECT AttachedDevice;

    Status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &DeviceObject1);
    if (!NT_SUCCESS(Status))
        return Status;

    DeviceObject1->Flags &= ~DO_DEVICE_INITIALIZING;

    Status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &DeviceObject2);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(DeviceObject1);
        return Status;
    }

    AttachedDevice = IoAttachDeviceToDeviceStack(DeviceObject2, DeviceObject1);
    ok(AttachedDevice == DeviceObject1, "Device attached to %p is %p, expected %p\n", DeviceObject2, AttachedDevice, DeviceObject1);
    if (AttachedDevice == NULL)
    {
        IoDeleteDevice(DeviceObject2);
        IoDeleteDevice(DeviceObject1);
        return STATUS_UNSUCCESSFUL;
    }

    DeviceObject2->Flags &= ~DO_DEVICE_INITIALIZING;

    Status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &DeviceObject3);
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(DeviceObject1);
        IoDeleteDevice(DeviceObject2);
        IoDeleteDevice(DeviceObject1);
        return Status;
    }

    AttachedDevice = IoAttachDeviceToDeviceStack(DeviceObject3, DeviceObject1);
    ok(AttachedDevice == DeviceObject2, "Device attached to %p is %p, expected %p\n", DeviceObject2, AttachedDevice, DeviceObject2);
    if (AttachedDevice == NULL)
    {
        IoDeleteDevice(DeviceObject3);
        IoDetachDevice(DeviceObject1);
        IoDeleteDevice(DeviceObject2);
        IoDeleteDevice(DeviceObject1);
        return STATUS_UNSUCCESSFUL;
    }

    DeviceObject3->Flags &= ~DO_DEVICE_INITIALIZING;

    return Status;
}

NTSTATUS
TestEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCUNICODE_STRING RegistryPath,
    _Out_ PCWSTR *DeviceName,
    _Inout_ INT *Flags)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(RegistryPath);

    TestDriverObject = DriverObject;

    *DeviceName = L"PoIrp";
    *Flags = TESTENTRY_NO_EXCLUSIVE_DEVICE;

    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);

    return Status;
}

VOID
TestUnload(
    IN PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    PAGED_CODE();
}

//
// PoRequestPowerIrp test
//
static KEVENT TestDoneEvent;
static PIRP RequestedPowerIrp;
static PIRP RequestedPowerIrpReturned;
static DEVICE_POWER_STATE ExpectedDevicePowerState = PowerDeviceD0;

static
VOID
NTAPI
RequestedPowerCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PIRP Irp;
    PIO_STACK_LOCATION IoStackLocation;

    ok_eq_pointer(DeviceObject, DeviceObject2);
    ok_eq_uint(MinorFunction, IRP_MN_SET_POWER);
    ok_eq_uint(PowerState.DeviceState, ExpectedDevicePowerState);
    ok_eq_pointer(Context, &RequestedPowerIrp);
    Irp = CONTAINING_RECORD(IoStatus, IRP, IoStatus);
    ok_eq_pointer(Irp, RequestedPowerIrp);
    ok_eq_ulongptr(IoStatus->Information, 7);
    ok_eq_hex(IoStatus->Status, STATUS_WAIT_3);

    ok_eq_uint(Irp->StackCount, 5);
    ok_eq_uint(Irp->CurrentLocation, 4);
    ok_eq_pointer(Irp->Tail.Overlay.Thread, NULL);
    IoStackLocation = IoGetCurrentIrpStackLocation(Irp);
    ok_eq_uint(IoStackLocation->MajorFunction, 0);
    ok_eq_uint(IoStackLocation->MinorFunction, 0);
    ok_eq_pointer(IoStackLocation->CompletionRoutine, NULL);
    ok_eq_pointer(IoStackLocation->Context, NULL);
    ok_eq_pointer(IoStackLocation->Parameters.Others.Argument1, DeviceObject);
    ok_eq_pointer(IoStackLocation->Parameters.Others.Argument2, (PVOID)(ULONG_PTR)MinorFunction);
    ok_eq_pointer(IoStackLocation->Parameters.Others.Argument3, (PVOID)(ULONG_PTR)PowerState.SystemState);
    ok_eq_pointer(IoStackLocation->Parameters.Others.Argument4, Context);
    KeSetEvent(&TestDoneEvent, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
RequestedPowerIrpHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IoStackLocation)
{
    if (RequestedPowerIrp == NULL)
        RequestedPowerIrp = Irp;
    else
        ok_eq_pointer(Irp, RequestedPowerIrp);

    ok_eq_uint(Irp->StackCount, 5);
    ok_eq_ulongptr(Irp->IoStatus.Information, 0);
    ok_eq_hex(Irp->IoStatus.Status, STATUS_NOT_SUPPORTED);
    ok_eq_pointer(Irp->Tail.Overlay.Thread, NULL);
    ok_eq_uint(IoStackLocation->MajorFunction, IRP_MJ_POWER);
    ok_eq_uint(IoStackLocation->MinorFunction, IRP_MN_SET_POWER);
    ok_eq_pointer(IoStackLocation->Context, RequestedPowerCompletion);
    ok_eq_uint(IoStackLocation->Parameters.Power.Type, DevicePowerState);
    ok_eq_uint(IoStackLocation->Parameters.Power.State.DeviceState, ExpectedDevicePowerState);

    if (DeviceObject == DeviceObject1)
    {
        ok_eq_uint(Irp->CurrentLocation, 3);
        Irp->IoStatus.Information = 7;
        Irp->IoStatus.Status = STATUS_WAIT_3;
        PoSetPowerState(DeviceObject,
                        DevicePowerState,
                        IoStackLocation->Parameters.Power.State);
        PoStartNextPowerIrp(Irp);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    else if (DeviceObject == DeviceObject2)
    {
        ok_eq_uint(Irp->CurrentLocation, 3);
        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(DeviceObject1, Irp);
    }
    else if (DeviceObject == DeviceObject3)
    {
        ok_eq_uint(Irp->CurrentLocation, 3);
        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(DeviceObject2, Irp);
    }
    else
    {
        ok(0, "\n");
        PoStartNextPowerIrp(Irp);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_NOT_SUPPORTED;
    }
}

static
VOID
TestPoRequestPowerIrp(VOID)
{
    NTSTATUS Status;
    POWER_STATE PowerState;
    DEVICE_POWER_STATE PowerStates[] =
    {
        PowerDeviceD0,
        PowerDeviceD3,
        PowerDeviceD0
    };
    ULONG Index;

    KmtRegisterIrpHandler(IRP_MJ_POWER, NULL, RequestedPowerIrpHandler);

    for (Index = 0; Index < RTL_NUMBER_OF(PowerStates); ++Index)
    {
        KeInitializeEvent(&TestDoneEvent, NotificationEvent, FALSE);
        RequestedPowerIrp = NULL;
        RequestedPowerIrpReturned = NULL;
        ExpectedDevicePowerState = PowerStates[Index];
        PowerState.DeviceState = ExpectedDevicePowerState;

        Status = PoRequestPowerIrp(DeviceObject2,
                                   IRP_MN_SET_POWER,
                                   PowerState,
                                   RequestedPowerCompletion,
                                   &RequestedPowerIrp,
                                   &RequestedPowerIrpReturned);
        ok(Status == STATUS_PENDING, "PoRequestPowerIrp returned %lx\n", Status);
        ok_eq_pointer(RequestedPowerIrpReturned, RequestedPowerIrp);

        Status = KeWaitForSingleObject(&TestDoneEvent,
                                       Executive,
                                       KernelMode,
                                       FALSE,
                                       NULL);
        ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    }

    KmtUnregisterIrpHandler(IRP_MJ_POWER, NULL, RequestedPowerIrpHandler);
}


/* Exercise the exported Vista registration API without a static import
 * on downlevel systems. The callback is delivered at PASSIVE_LEVEL. */
typedef NTSTATUS (NTAPI *PPO_REGISTER_SETTING)(PDEVICE_OBJECT, LPCGUID,
                                              PPOWER_SETTING_CALLBACK, PVOID, PVOID *);
typedef NTSTATUS (NTAPI *PPO_UNREGISTER_SETTING)(PVOID);

static KEVENT PowerSettingEvent;
static const GUID AcDcSetting = {0x5d3e9a59, 0xe9d5, 0x4b00,
                                {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}};

static NTSTATUS NTAPI
TestPowerSettingCallback(LPCGUID Guid, PVOID Value, ULONG ValueLength, PVOID Context)
{
    ok_irql(PASSIVE_LEVEL);
    ok_eq_pointer(Context, &PowerSettingEvent);
    ok(RtlCompareMemory(Guid, &AcDcSetting, sizeof(GUID)) == sizeof(GUID),
       "Unexpected power setting GUID\n");
    ok_eq_ulong(ValueLength, sizeof(ULONG));
    if (ValueLength == sizeof(ULONG))
        ok(*(PULONG)Value <= 2, "Unexpected AC/DC source %lu\n", *(PULONG)Value);
    KeSetEvent(&PowerSettingEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static VOID
TestPowerSettingRegistration(VOID)
{
    PPO_REGISTER_SETTING Register;
    PPO_UNREGISTER_SETTING Unregister;
    PVOID Handle = NULL;
    NTSTATUS Status;
    SYSTEM_BATTERY_STATE State;
    LARGE_INTEGER Timeout;

    Register = KmtGetSystemRoutineAddress(L"PoRegisterPowerSettingCallback");
    Unregister = KmtGetSystemRoutineAddress(L"PoUnregisterPowerSettingCallback");
    if (skip(Register && Unregister, "Power-setting callback APIs unavailable\n"))
        return;

    KeInitializeEvent(&PowerSettingEvent, NotificationEvent, FALSE);
    Status = Register(DeviceObject2, &AcDcSetting, TestPowerSettingCallback,
                      &PowerSettingEvent, &Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (skip(NT_SUCCESS(Status) && Handle, "No power-setting registration\n"))
        return;

    Status = ZwPowerInformation(SystemBatteryState, NULL, 0, &State, sizeof(State));
    if (!skip(NT_SUCCESS(Status), "Battery-state query unavailable: %lx\n", Status))
    {
        Timeout.QuadPart = -50000000LL;
        Status = KeWaitForSingleObject(&PowerSettingEvent, Executive, KernelMode,
                                       FALSE, &Timeout);
        ok_eq_hex(Status, STATUS_SUCCESS);
    }
    Status = Unregister(Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

typedef VOID (NTAPI *PPO_SET_WAKE)(PIRP);
typedef BOOLEAN (NTAPI *PPO_GET_WAKE)(PIRP);
typedef VOID (NTAPI *PPO_SET_WAKE_DEVICE)(PDEVICE_OBJECT);
typedef PDEVICE_OBJECT (NTAPI *PPO_REFERENCE_WAKE_DEVICE)(VOID);

static VOID
TestSystemWake(VOID)
{
    PPO_SET_WAKE SetWake;
    PPO_GET_WAKE GetWake;
    PPO_SET_WAKE_DEVICE SetWakeDevice;
    PPO_REFERENCE_WAKE_DEVICE ReferenceWakeDevice;
    PIRP Irp;
    PDEVICE_OBJECT Previous, Observed, TestDevice;
    NTSTATUS Status;

    SetWake = KmtGetSystemRoutineAddress(L"PoSetSystemWake");
    GetWake = KmtGetSystemRoutineAddress(L"PoGetSystemWake");
    if (!skip(SetWake && GetWake, "System wake IRP APIs unavailable\n"))
    {
        Irp = IoAllocateIrp(1, FALSE);
        if (!skip(Irp != NULL, "Unable to allocate test IRP\n"))
        {
            ok(!GetWake(Irp), "New IRP unexpectedly marked\n");
            SetWake(Irp);
            ok(GetWake(Irp), "System wake mark not retained\n");
            IoReuseIrp(Irp, STATUS_SUCCESS);
            ok(!GetWake(Irp), "Reused IRP inherited an old wake mark\n");
            IoFreeIrp(Irp);
        }
    }

    SetWakeDevice = KmtGetSystemRoutineAddress(L"PoSetSystemWakeDevice");
    ReferenceWakeDevice = KmtGetSystemRoutineAddress(L"Rc95PoReferenceWakeDevice");
    if (skip(SetWakeDevice && ReferenceWakeDevice, "Wake source APIs unavailable\n"))
        return;

    Status = IoCreateDevice(TestDriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            0, FALSE, &TestDevice);
    if (skip(NT_SUCCESS(Status), "Cannot create wake source device: %lx\n", Status))
        return;
    TestDevice->Flags &= ~DO_DEVICE_INITIALIZING;

    Previous = ReferenceWakeDevice();
    SetWakeDevice(TestDevice);
    Observed = ReferenceWakeDevice();
    ok_eq_pointer(Observed, TestDevice);
    if (Observed)
        ObDereferenceObject(Observed);

    IoDeleteDevice(TestDevice);
    Observed = ReferenceWakeDevice();
    ok_eq_pointer(Observed, NULL);
    if (Observed)
        ObDereferenceObject(Observed);
    SetWakeDevice(Previous);
    if (Previous)
        ObDereferenceObject(Previous);
}

//
// Message handler
//
static
NTSTATUS
TestMessageHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_ PVOID Buffer OPTIONAL,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    switch (ControlCode)
    {
        case IOCTL_RUN_TEST:
        {
            Status = CreateTestDevices(TestDriverObject);
            ok_eq_hex(Status, STATUS_SUCCESS);
            if (!NT_SUCCESS(Status))
                return Status;

            TestPoRequestPowerIrp();
            TestPowerSettingRegistration();
            TestSystemWake();

            IoDetachDevice(DeviceObject2);
            IoDeleteDevice(DeviceObject3);
            IoDetachDevice(DeviceObject1);

            /*
             * IoDeleteDevice drains the idle-detection DPC registration.
             * Exercise that teardown while the caller is system-affinity
             * pinned, as happens on the shutdown path.
             */
            {
                PULONG IdleCounter;

                IdleCounter = PoRegisterDeviceForIdleDetection(DeviceObject2,
                                                               1000,
                                                               1000,
                                                               PowerDeviceD3);
                if (!skip(IdleCounter != NULL,
                          "PoRegisterDeviceForIdleDetection unavailable\n"))
                {
                    KeSetSystemAffinityThread(1);
                    IoDeleteDevice(DeviceObject2);
                    ok(KeGetCurrentThread()->SystemAffinityActive,
                       "IoDeleteDevice must preserve system affinity\n");
#if (NTDDI_VERSION >= NTDDI_WIN7)
                    ok_eq_ulongptr(KeGetCurrentThread()->Affinity.Mask, 1);
                    ok_eq_uint(KeGetCurrentThread()->Affinity.Group, 0);
#else
                    ok_eq_ulongptr(KeGetCurrentThread()->Affinity, 1);
#endif
                    KeRevertToUserAffinityThread();
                }
                else
                {
                    IoDeleteDevice(DeviceObject2);
                }
            }

            IoDeleteDevice(DeviceObject1);

            break;
        }
        default:
            return STATUS_NOT_SUPPORTED;
    }

    return Status;
}
