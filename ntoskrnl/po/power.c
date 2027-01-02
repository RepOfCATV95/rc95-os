/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/po/power.c
 * PURPOSE:         Power Manager
 * PROGRAMMERS:     Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                  Hervé Poussineau (hpoussin@reactos.com)
 *                  Republic of CATV 95 (catv95republic@proton.me)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#include <reactos/rc95power.h>
#include <acpiioct.h>
#if defined(_M_IX86)
#include <reactos/drivers/apm/ntapmif.h>
#endif
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

typedef struct _POWER_STATE_TRAVERSE_CONTEXT
{
    SYSTEM_POWER_STATE SystemPowerState;
    POWER_ACTION PowerAction;
    PDEVICE_OBJECT PowerDevice;
} POWER_STATE_TRAVERSE_CONTEXT, *PPOWER_STATE_TRAVERSE_CONTEXT;

PDEVICE_NODE PopSystemPowerDeviceNode = NULL;
BOOLEAN PopAcpiPresent = FALSE;
POP_POWER_ACTION PopAction;
WORK_QUEUE_ITEM PopShutdownWorkItem;
SYSTEM_POWER_CAPABILITIES PopCapabilities;
/* Retain each PnP notification registration so phase-1 failure can roll back. */
static PVOID PopPowerButtonNotification;
static PVOID PopLidNotification;
static PVOID PopBatteryNotification;
static BOOLEAN PopPnpNotificationsInitialized;

/*
 * NT 5.x execution-state and Vista power-setting registrations share one
 * phase-0 initialized registry and one handle-validation/lifetime domain.
 */
typedef enum _POP_POWER_POLICY_REGISTRATION_TYPE
{
    PopPolicyRegistrationSystemState,
    PopPolicyRegistrationPowerSetting,
    PopPolicyRegistrationDevicePower
} POP_POWER_POLICY_REGISTRATION_TYPE;

typedef struct _POP_POWER_POLICY_REGISTRATION
{
    LIST_ENTRY ListEntry;
    POP_POWER_POLICY_REGISTRATION_TYPE Type;
    union
    {
        struct { EXECUTION_STATE Flags; } SystemState;
        struct
        {
            PDEVICE_OBJECT DeviceObject;
            GUID SettingGuid;
            PPOWER_SETTING_CALLBACK Callback;
            PVOID Context;
            PKEVENT Event;
            PRC95_PO_DEVICE_POWER_CALLBACK DeviceCallback;
            POWER_STATE_TYPE DeviceType;
            ULONG DeviceValue;
            ULONGLONG DeviceGeneration;
            BOOLEAN DeviceValueValid;
            EX_RUNDOWN_REF Rundown;
            PKTHREAD CallbackThread;
            ULONGLONG DeliveredGeneration;
            BOOLEAN DeferredFree;
        } PowerSetting;
    } u;
} POP_POWER_POLICY_REGISTRATION, *PPOP_POWER_POLICY_REGISTRATION;

static KSPIN_LOCK PopPowerPolicyLock;
static LIST_ENTRY PopPowerPolicyList;
static KSPIN_LOCK PopDeviceIdleLock;
static LIST_ENTRY PopDeviceIdleList;
static BOOLEAN PopPhase0Initialized;

/* Values are cached only after a real producer has reported them. */
typedef struct _POP_SETTING_VALUE
{
    GUID Guid;
    ULONG Value;
    ULONGLONG Generation;
    BOOLEAN Valid;
} POP_SETTING_VALUE;

static POP_SETTING_VALUE PopSettingValues[] =
{
    /* Keep these in sync with sdk/include/xdk/potypes.h. */
    {{0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}}, 0, 0, FALSE},
    {{0xa7ad8041, 0xb45a, 0x4cae, {0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1}}, 0, 0, FALSE},
    {{0xba3e0f4d, 0xb817, 0x4094, {0xa2, 0xd1, 0xd5, 0x63, 0x79, 0xe6, 0xa0, 0xf3}}, 0, 0, FALSE},
    {{0x02731015, 0x4510, 0x4526, {0x99, 0xe6, 0xe5, 0xa1, 0x7e, 0xbd, 0x1a, 0xea}}, 0, 0, FALSE},
    {{0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}}, 0, 0, FALSE}
};
static WORK_QUEUE_ITEM PopPolicyWorkItem;
static BOOLEAN PopPolicyWorkQueued;
static BOOLEAN PopPolicySampleRequested;
static BOOLEAN PopPolicySampling;
static ULONG PopPolicyPauseCount;
static KEVENT PopBatterySampleComplete;
static KTIMER PopBatteryPollTimer;
static KDPC PopBatteryPollDpc;
static VOID NTAPI PopBatteryPoll(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2);
static VOID PopQueuePowerSettingWorker(VOID);

static NTSTATUS PopQueryBatteryState(PSYSTEM_BATTERY_STATE BatteryState);
static NTSTATUS PopRefreshBatteryPresence(VOID);
static VOID PopPublishBatteryState(PSYSTEM_BATTERY_STATE State);
static VOID NTAPI PopPowerSettingWorker(PVOID Context);
static VOID PopRemovePowerSettingRegistrations(PDEVICE_OBJECT DeviceObject);

/* Pending wait/wake requests are tracked only while the IRP is alive. */
typedef struct _POP_WAIT_WAKE_REQUEST
{
    LIST_ENTRY ListEntry;
    PIRP Irp;
    PDEVICE_OBJECT DeviceObject;
    PREQUEST_POWER_COMPLETE CompletionRoutine;
} POP_WAIT_WAKE_REQUEST, *PPOP_WAIT_WAKE_REQUEST;

static LIST_ENTRY PopWaitWakeRequests;
static PDEVICE_OBJECT PopLastWakeDevice;

/* Reserved RC95 IRP flag, reset by IoInitializeIrp/IoReuseIrp. */
#define IRP_RC95_SYSTEM_WAKE 0x00010000UL

VOID NTAPI PoSetSystemWake(_Inout_ PIRP Irp);
BOOLEAN NTAPI PoGetSystemWake(_In_ PIRP Irp);

#if defined(_M_IX86)
static BOOLEAN PopLegacyApmFirmwareAllowed;

BOOLEAN
PopIsLegacyApmAllowed(VOID)
{
    KAFFINITY Processors;

    if (!PopPhase0Initialized || PopAcpiPresent || !PopLegacyApmFirmwareAllowed)
        return FALSE;

    Processors = KeQueryActiveProcessors();
    return Processors != 0 && !(Processors & (Processors - 1));
}

/* Both native and legacy BIOS handoffs publish firmware buses immediately
 * under the ARC System node. Snapshot the loader tree while it is owned by
 * the kernel; the APM runtime must never depend on reclaimed loader memory. */
static BOOLEAN
PopHasLoaderFirmwareBus(IN PCONFIGURATION_COMPONENT_DATA Root,
                        IN PCSTR Identifier)
{
    PCONFIGURATION_COMPONENT_DATA Node;
    SIZE_T Length = strlen(Identifier);
    ULONG Count = 0;

    if (!Root)
        return FALSE;
    for (Node = Root->Child; Node && Count < 4096; Node = Node->Sibling, ++Count)
    {
        PCONFIGURATION_COMPONENT Component = &Node->ComponentEntry;

        if (Component->Class == AdapterClass &&
            Component->Type == MultiFunctionAdapter &&
            Component->Identifier &&
            (Component->IdentifierLength == Length ||
             Component->IdentifierLength == Length + 1) &&
            _strnicmp(Component->Identifier, Identifier, Length) == 0 &&
            (Component->IdentifierLength == Length ||
             Component->Identifier[Length] == '\0'))
            return TRUE;
    }
    return FALSE;
}
#endif

typedef struct _POP_DEVICE_IDLE_REGISTRATION
{
    LIST_ENTRY ListEntry;
    PDEVICE_OBJECT DeviceObject;
    KTIMER Timer;
    KDPC Dpc;
    WORK_QUEUE_ITEM WorkItem;
    KEVENT WorkComplete;
    volatile LONG WorkQueued;
    volatile LONG Removing;
    volatile ULONG IdleCount;
    ULONG LastIdleCount;
    ULONG ConservationIdleTime;
    ULONG PerformanceIdleTime;
    ULONG IdleThreshold;
    DEVICE_POWER_STATE TargetState;
    DEVICE_POWER_STATE CurrentState;
    ULONGLONG LastActivityTime;
} POP_DEVICE_IDLE_REGISTRATION, *PPOP_DEVICE_IDLE_REGISTRATION;

/* PRIVATE FUNCTIONS *********************************************************/

static
NTSTATUS
PopQuerySystemPowerCapabilities(VOID)
{
    PDEVICE_OBJECT DeviceObject;
    PDEVICE_OBJECT TopDeviceObject;
    ULONG SupportedStates = 0;
    ULONG_PTR Information;
    IO_STATUS_BLOCK IoStatusBlock;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    PopCapabilities.SystemS1 = FALSE;
    PopCapabilities.SystemS2 = FALSE;
    PopCapabilities.SystemS3 = FALSE;
    /* A reserved file is not proof that this processor configuration
     * can actually save and restore an image. */
    PopCapabilities.SystemS4 = PopHiberIsSupported();
    PopCapabilities.SystemS5 = FALSE;
    PopCapabilities.FullWake = FALSE;
    PopCapabilities.AcOnLineWake = PowerSystemUnspecified;
    PopCapabilities.SoftLidWake = PowerSystemUnspecified;
    PopCapabilities.RtcWake = PowerSystemUnspecified;
    PopCapabilities.MinDeviceWakeState = PowerSystemUnspecified;
    PopCapabilities.DefaultLowLatencyWake = PowerSystemUnspecified;

    if (!PopAcpiPresent)
    {
#if defined(_M_IX86)
        SupportedStates = PopQueryLegacyPowerCapabilities();
        PopCapabilities.SystemS1 = BooleanFlagOn(SupportedStates, NTAPM_CAP_STANDBY);
        PopCapabilities.SystemS2 = BooleanFlagOn(SupportedStates, NTAPM_CAP_SUSPEND);
        PopCapabilities.SystemS5 = BooleanFlagOn(SupportedStates, NTAPM_CAP_POWER_OFF);
        if (SupportedStates & NTAPM_CAP_RTC_SUSPEND)
            PopCapabilities.RtcWake = PowerSystemSleeping2;
        else if (SupportedStates & NTAPM_CAP_RTC_STANDBY)
            PopCapabilities.RtcWake = PowerSystemSleeping1;
        /* S4 is OS-managed hibernation, not the BIOS suspend state. */
        PopCapabilities.SystemS4 = PopHiberIsSupported() &&
                                   BooleanFlagOn(SupportedStates, NTAPM_CAP_HIBERNATE);
#else
        PopCapabilities.SystemS4 = FALSE;
#endif
        return STATUS_SUCCESS;
    }

    Status = IopGetSystemPowerDeviceObject(&DeviceObject);
    if (!NT_SUCCESS(Status))
        return STATUS_SUCCESS;

    TopDeviceObject = IoGetAttachedDeviceReference(DeviceObject);
    if (TopDeviceObject == DeviceObject)
    {
        ObDereferenceObject(TopDeviceObject);
        ObDereferenceObject(DeviceObject);
        return STATUS_SUCCESS;
    }

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_ACPI_QUERY_SYSTEM_POWER_CAPABILITIES,
                                        TopDeviceObject,
                                        NULL,
                                        0,
                                        &SupportedStates,
                                        sizeof(SupportedStates),
                                        FALSE,
                                        &Event,
                                        &IoStatusBlock);
    if (Irp == NULL)
    {
        ObDereferenceObject(TopDeviceObject);
        ObDereferenceObject(DeviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(TopDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
        Status = IoStatusBlock.Status;
    }

    Information = IoStatusBlock.Information;
    ObDereferenceObject(TopDeviceObject);
    ObDereferenceObject(DeviceObject);

    if (!NT_SUCCESS(Status))
        return Status;
    if (Information != sizeof(SupportedStates))
        return STATUS_DEVICE_DATA_ERROR;

    PopCapabilities.SystemS1 =
        BooleanFlagOn(SupportedStates, ACPI_SYSTEM_POWER_S1_SUPPORTED);
    PopCapabilities.SystemS2 =
        BooleanFlagOn(SupportedStates, ACPI_SYSTEM_POWER_S2_SUPPORTED);
    PopCapabilities.SystemS5 =
        BooleanFlagOn(SupportedStates, ACPI_SYSTEM_POWER_S5_SUPPORTED);

    /*
     * S3 is not implemented by this kernel. S4 requires both an available
     * hibernation image mechanism and a valid ACPI _S4_ sleep description
     * when the ACPI power driver is present.
     */
    PopCapabilities.SystemS3 = FALSE;
    PopCapabilities.SystemS4 =
        PopHiberIsSupported() &&
        BooleanFlagOn(SupportedStates, ACPI_SYSTEM_POWER_S4_SUPPORTED);

    return STATUS_SUCCESS;
}

static WORKER_THREAD_ROUTINE PopPassivePowerCall;
_Use_decl_annotations_
static
VOID
NTAPI
PopPassivePowerCall(
    PVOID Parameter)
{
    PIRP Irp = Parameter;
    PIO_STACK_LOCATION IoStack;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    _Analysis_assume_(Irp != NULL);
    IoStack = IoGetNextIrpStackLocation(Irp);

    (VOID)IoCallDriver(IoStack->DeviceObject, Irp);
}

_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
static
NTSTATUS
PopPresentIrp(
    _In_ PIO_STACK_LOCATION NextStack,
    _In_ PIRP Irp)
{
    NTSTATUS Status;
    BOOLEAN CallAtPassiveLevel;
    PDEVICE_OBJECT DeviceObject;
    PWORK_QUEUE_ITEM WorkQueueItem;

    ASSERT(NextStack->MajorFunction == IRP_MJ_POWER);

    DeviceObject = NextStack->DeviceObject;

    /* Determine whether the IRP must be handled at PASSIVE_LEVEL.
     * Only SET_POWER to working state can happen at raised IRQL. */
    CallAtPassiveLevel = TRUE;
    if ((NextStack->MinorFunction == IRP_MN_SET_POWER) &&
        !(DeviceObject->Flags & DO_POWER_PAGABLE))
    {
        if (NextStack->Parameters.Power.Type == DevicePowerState &&
            NextStack->Parameters.Power.State.DeviceState == PowerDeviceD0)
        {
            CallAtPassiveLevel = FALSE;
        }
        if (NextStack->Parameters.Power.Type == SystemPowerState &&
            NextStack->Parameters.Power.State.SystemState == PowerSystemWorking)
        {
            CallAtPassiveLevel = FALSE;
        }
    }

    if (CallAtPassiveLevel)
    {
        /* We need to fit a work item into the DriverContext below */
        C_ASSERT(sizeof(Irp->Tail.Overlay.DriverContext) >= sizeof(WORK_QUEUE_ITEM));

        if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            /* Already at passive, call next driver directly */
            return IoCallDriver(DeviceObject, Irp);
        }

        /* Need to schedule a work item and return pending */
        NextStack->Control |= SL_PENDING_RETURNED;

        WorkQueueItem = (PWORK_QUEUE_ITEM)&Irp->Tail.Overlay.DriverContext;
        ExInitializeWorkItem(WorkQueueItem,
                             PopPassivePowerCall,
                             Irp);
        ExQueueWorkItem(WorkQueueItem, DelayedWorkQueue);

        return STATUS_PENDING;
    }

    /* Direct call. Raise IRQL in debug to catch invalid paged memory access. */
#if DBG
    {
    KIRQL OldIrql;
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
#endif

    Status = IoCallDriver(DeviceObject, Irp);

#if DBG
    KeLowerIrql(OldIrql);
    }
#endif

    return Status;
}

static IO_COMPLETION_ROUTINE PopRequestPowerIrpCompletion;

static VOID NTAPI PopDeviceIdleDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2);

static VOID NTAPI PopDeviceIdleWorker(_In_ PVOID Context);

static NTSTATUS
PopSendDevicePowerState(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ DEVICE_POWER_STATE PowerState)
{
    PDEVICE_OBJECT TopDeviceObject;
    KEVENT Event;
    IO_STATUS_BLOCK IoStatusBlock;
    PIRP Irp;
    PIO_STACK_LOCATION Stack;
    NTSTATUS Status;

    TopDeviceObject = IoGetAttachedDeviceReference(DeviceObject);
    if (TopDeviceObject == NULL)
        return STATUS_NO_SUCH_DEVICE;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_POWER,
                                       TopDeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatusBlock);
    if (Irp == NULL)
    {
        ObDereferenceObject(TopDeviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_SET_POWER;
    Stack->Parameters.Power.Type = DevicePowerState;
    Stack->Parameters.Power.State.DeviceState = PowerState;
    Stack->Parameters.Power.ShutdownType = PowerActionNone;

    Status = PoCallDriver(TopDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatusBlock.Status;
    }

    ObDereferenceObject(TopDeviceObject);
    return Status;
}

static VOID NTAPI
PopDeviceIdleDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PPOP_DEVICE_IDLE_REGISTRATION Registration = DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (Registration == NULL || Registration->Removing)
        return;

    if (InterlockedCompareExchange(&Registration->WorkQueued, 1, 0) == 0)
    {
        KeClearEvent(&Registration->WorkComplete);
        ExQueueWorkItem(&Registration->WorkItem, DelayedWorkQueue);
    }
}

static VOID NTAPI
PopDeviceIdleWorker(_In_ PVOID Context)
{
    PPOP_DEVICE_IDLE_REGISTRATION Registration = Context;
    ULONG IdleCount;
    ULONGLONG Now;
    ULONGLONG IdleDuration;
    DEVICE_POWER_STATE RequestedState;
    KIRQL OldIrql;
    LARGE_INTEGER DueTime;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (!Registration->Removing)
    {
        IdleCount = Registration->IdleCount;
        Now = KeQueryInterruptTime();

        if (IdleCount != Registration->LastIdleCount)
        {
            Registration->LastIdleCount = IdleCount;
            Registration->LastActivityTime = Now;
            RequestedState = PowerDeviceD0;
        }
        else
        {
            IdleDuration = Now - Registration->LastActivityTime;
            RequestedState =
                (IdleDuration >= ((ULONGLONG)Registration->IdleThreshold *
                                  10000000ULL)) ?
                Registration->TargetState : Registration->CurrentState;
        }

        if (!Registration->Removing &&
            RequestedState != Registration->CurrentState)
        {
            NTSTATUS Status = PopSendDevicePowerState(
                Registration->DeviceObject,
                RequestedState);

            if (NT_SUCCESS(Status))
                Registration->CurrentState = RequestedState;
            else
                DPRINT1("Power idle transition for %p to D%u failed: 0x%08lx\n",
                        Registration->DeviceObject,
                        RequestedState,
                        Status);
        }
    }

    /*
     * Rearm a one-shot timer only after this policy pass.  This prevents the
     * same WORK_QUEUE_ITEM from being queued while its previous invocation
     * is still returning.
     */
    InterlockedExchange(&Registration->WorkQueued, 0);
    KeAcquireSpinLock(&PopDeviceIdleLock, &OldIrql);
    if (!Registration->Removing)
    {
        DueTime.QuadPart = -10000000LL;
        KeSetTimerEx(&Registration->Timer, DueTime, 0, &Registration->Dpc);
    }
    KeReleaseSpinLock(&PopDeviceIdleLock, OldIrql);
    KeSetEvent(&Registration->WorkComplete, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
NTAPI
PopRequestPowerIrpCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PIO_STACK_LOCATION Stack;
    PREQUEST_POWER_COMPLETE CompletionRoutine;
    POWER_STATE PowerState;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    CompletionRoutine = Context;

    if ((UCHAR)(ULONG_PTR)Stack->Parameters.Others.Argument2 == IRP_MN_WAIT_WAKE)
    {
        PPOP_WAIT_WAKE_REQUEST Request = Context;
        KIRQL OldIrql;

        PowerState.SystemState = (ULONG_PTR)Stack->Parameters.Others.Argument3;
        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        RemoveEntryList(&Request->ListEntry);
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        CompletionRoutine = Request->CompletionRoutine;
        ExFreePoolWithTag(Request, 'wPoP');
    }
    else
        PowerState.DeviceState = (ULONG_PTR)Stack->Parameters.Others.Argument3;

    if (CompletionRoutine)
    {
        CompletionRoutine(Stack->Parameters.Others.Argument1,
                          (UCHAR)(ULONG_PTR)Stack->Parameters.Others.Argument2,
                          PowerState,
                          Stack->Parameters.Others.Argument4,
                          &Irp->IoStatus);
    }

    /*
     * PoRequestPowerIrp holds independent references on the original PDO
     * and the top of its stack.  The completion callback's DeviceObject is
     * the top-of-stack reference; Argument1 carries the original reference.
     */
    ObDereferenceObject(Stack->Parameters.Others.Argument1);
    IoFreeIrp(Irp);
    ObDereferenceObject(DeviceObject);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

VOID
NTAPI
PopCleanupPowerState(_Inout_ PUCHAR PowerState)
{
    *PowerState = 0;
}

NTSTATUS
PopSendQuerySystemPowerState(PDEVICE_OBJECT DeviceObject, SYSTEM_POWER_STATE SystemState, POWER_ACTION PowerAction)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatusBlock;
    PIO_STACK_LOCATION IrpSp;
    PIRP Irp;
    NTSTATUS Status;

    KeInitializeEvent(&Event,
                      NotificationEvent,
                      FALSE);

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_POWER,
                                       DeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatusBlock);
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;

    IrpSp = IoGetNextIrpStackLocation(Irp);
    IrpSp->MinorFunction = IRP_MN_QUERY_POWER;
    IrpSp->Parameters.Power.Type = SystemPowerState;
    IrpSp->Parameters.Power.State.SystemState = SystemState;
    IrpSp->Parameters.Power.ShutdownType = PowerAction;

    Status = PoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
        Status = IoStatusBlock.Status;
    }

    return Status;
}

NTSTATUS
PopSendSetSystemPowerState(PDEVICE_OBJECT DeviceObject, SYSTEM_POWER_STATE SystemState, POWER_ACTION PowerAction)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatusBlock;
    PIO_STACK_LOCATION IrpSp;
    PIRP Irp;
    NTSTATUS Status;

    KeInitializeEvent(&Event,
                      NotificationEvent,
                      FALSE);

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_POWER,
                                       DeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatusBlock);
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;

    IrpSp = IoGetNextIrpStackLocation(Irp);
    IrpSp->MinorFunction = IRP_MN_SET_POWER;
    IrpSp->Parameters.Power.Type = SystemPowerState;
    IrpSp->Parameters.Power.State.SystemState = SystemState;
    IrpSp->Parameters.Power.ShutdownType = PowerAction;

    Status = PoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
        Status = IoStatusBlock.Status;
    }

    return Status;
}

NTSTATUS
PopQuerySystemPowerStateTraverse(PDEVICE_NODE DeviceNode,
                                 PVOID Context)
{
    PPOWER_STATE_TRAVERSE_CONTEXT PowerStateContext = Context;
    PDEVICE_OBJECT TopDeviceObject;
    NTSTATUS Status;

    DPRINT("PopQuerySystemPowerStateTraverse(%p, %p)\n", DeviceNode, Context);

    if (DeviceNode == IopRootDeviceNode)
        return STATUS_SUCCESS;

    if (DeviceNode->Flags & DNF_LEGACY_DRIVER)
        return STATUS_SUCCESS;

    TopDeviceObject = IoGetAttachedDeviceReference(DeviceNode->PhysicalDeviceObject);

    Status = PopSendQuerySystemPowerState(TopDeviceObject,
                                          PowerStateContext->SystemPowerState,
                                          PowerStateContext->PowerAction);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Device '%wZ' failed IRP_MN_QUERY_POWER\n", &DeviceNode->InstancePath);
    }
    ObDereferenceObject(TopDeviceObject);

    return Status;
}

NTSTATUS
PopSetSystemPowerStateTraverse(PDEVICE_NODE DeviceNode,
                               PVOID Context)
{
    PPOWER_STATE_TRAVERSE_CONTEXT PowerStateContext = Context;
    PDEVICE_OBJECT TopDeviceObject;
    NTSTATUS Status;

    DPRINT("PopSetSystemPowerStateTraverse(%p, %p)\n", DeviceNode, Context);

    if (DeviceNode == IopRootDeviceNode)
        return STATUS_SUCCESS;

    if (DeviceNode->PhysicalDeviceObject == PowerStateContext->PowerDevice)
        return STATUS_SUCCESS;

    if (DeviceNode->Flags & DNF_LEGACY_DRIVER)
        return STATUS_SUCCESS;

    TopDeviceObject = IoGetAttachedDeviceReference(DeviceNode->PhysicalDeviceObject);
    if (TopDeviceObject == PowerStateContext->PowerDevice)
    {
        ObDereferenceObject(TopDeviceObject);
        return STATUS_SUCCESS;
    }

    Status = PopSendSetSystemPowerState(TopDeviceObject,
                                        PowerStateContext->SystemPowerState,
                                        PowerStateContext->PowerAction);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Device '%wZ' failed IRP_MN_SET_POWER\n", &DeviceNode->InstancePath);
    }

    ObDereferenceObject(TopDeviceObject);

    return Status;
}

static
NTSTATUS
PopTraverseSystemPowerState(
    _In_ SYSTEM_POWER_STATE SystemPowerState,
    _In_ POWER_ACTION PowerAction,
    _In_opt_ PDEVICE_OBJECT PowerDevice)
{
    DEVICETREE_TRAVERSE_CONTEXT Context;
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;

    PowerContext.PowerAction = PowerAction;
    PowerContext.SystemPowerState = SystemPowerState;
    PowerContext.PowerDevice = PowerDevice;

    IopInitDeviceTreeTraverseContext(&Context,
                                    IopRootDeviceNode,
                                    PopSetSystemPowerStateTraverse,
                                    &PowerContext);

    return IopTraverseDeviceTree(&Context);
}

typedef struct _POP_RESTORE_CONTEXT
{
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;
    NTSTATUS FirstFailure;
} POP_RESTORE_CONTEXT, *PPOP_RESTORE_CONTEXT;

static
NTSTATUS
PopRestoreDevice(
    _In_ PDEVICE_NODE DeviceNode,
    _In_ PVOID Context)
{
    PPOP_RESTORE_CONTEXT Restore = Context;
    NTSTATUS Status;

    Status = PopSetSystemPowerStateTraverse(DeviceNode, &Restore->PowerContext);
    if (!NT_SUCCESS(Status) && NT_SUCCESS(Restore->FirstFailure))
        Restore->FirstFailure = Status;

    /* One failed resume must not strand the remaining devices in low power. */
    return STATUS_SUCCESS;
}

static
NTSTATUS
PopRestoreDevices(
    _In_ POWER_ACTION PowerAction,
    _In_opt_ PDEVICE_OBJECT PowerDevice)
{
    DEVICETREE_TRAVERSE_CONTEXT Context;
    POP_RESTORE_CONTEXT Restore;
    NTSTATUS Status;

    Restore.PowerContext.PowerAction = PowerAction;
    Restore.PowerContext.SystemPowerState = PowerSystemWorking;
    Restore.PowerContext.PowerDevice = PowerDevice;
    Restore.FirstFailure = STATUS_SUCCESS;
    IopInitDeviceTreeTraverseContext(&Context,
                                    IopRootDeviceNode,
                                    PopRestoreDevice,
                                    &Restore);
    Status = IopTraverseDeviceTree(&Context);
    return NT_SUCCESS(Status) ? Restore.FirstFailure : Status;
}

static
NTSTATUS
PopRestoreWorkingPowerState(
    _In_ POWER_ACTION PowerAction,
    _In_opt_ PDEVICE_OBJECT PowerDevice)
{
    NTSTATUS Status, DeviceStatus;

    Status = STATUS_SUCCESS;
    if (PowerDevice != NULL)
    {
        Status = PopSendSetSystemPowerState(PowerDevice,
                                            PowerSystemWorking,
                                            PowerAction);
    }

    DeviceStatus = PopRestoreDevices(PowerAction, PowerDevice);
    if (NT_SUCCESS(Status))
        Status = DeviceStatus;

    return Status;
}

/* Collect discard ranges without asking firmware to enter S4. */
static NTSTATUS
PopPrepareHibernateDevices(VOID)
{
    PDEVICE_OBJECT DeviceObject = NULL, Fdo = NULL;
    DEVICETREE_TRAVERSE_CONTEXT Context;
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;
    NTSTATUS Status, RestoreStatus;

    if (NT_SUCCESS(IopGetSystemPowerDeviceObject(&DeviceObject)))
        Fdo = IoGetAttachedDeviceReference(DeviceObject);

    PowerContext.PowerAction = PowerActionHibernate;
    PowerContext.SystemPowerState = PowerSystemHibernate;
    PowerContext.PowerDevice = Fdo;
    IopInitDeviceTreeTraverseContext(&Context, IopRootDeviceNode,
                                    PopQuerySystemPowerStateTraverse,
                                    &PowerContext);
    Status = IopTraverseDeviceTree(&Context);
    if (NT_SUCCESS(Status))
    {
        Status = PopTraverseSystemPowerState(PowerSystemHibernate,
                                             PowerActionHibernate, Fdo);
        RestoreStatus = PopRestoreDevices(PowerActionHibernate, Fdo);
        if (NT_SUCCESS(Status))
            Status = RestoreStatus;
    }

    if (Fdo != NULL)
        ObDereferenceObject(Fdo);
    if (DeviceObject != NULL)
        ObDereferenceObject(DeviceObject);
    return Status;
}

/*
 * Entering a sleeping state (S1-S3 for sleep, S4 for hibernation) moves all
 * devices to a low power state. When it does not work out, or when the system
 * comes back, the devices have to be put back to D0 here.
 */
static
BOOLEAN
PopMustRestoreWorkingPowerState(
    _In_ SYSTEM_POWER_STATE PowerState,
    _In_ POWER_ACTION PowerAction)
{
    if (PowerAction == PowerActionSleep)
        return TRUE;

    return (PowerAction == PowerActionHibernate) &&
           (PowerState != PowerSystemWorking);
}

#if defined(_M_IX86)
static volatile LONG PopLegacySleepInProgress;

/*
 * APM is the platform transition only. The NT power manager must query,
 * lower and restore devices around the firmware call, just like ACPI.
 */
static
NTSTATUS
PopSetLegacySleepState(
    _In_ SYSTEM_POWER_STATE PowerState)
{
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;
    DEVICETREE_TRAVERSE_CONTEXT Context;
    ULONG Required, Generation;
    NTSTATUS Status, RestoreStatus, PollStatus;
    BOOLEAN PollingHeld = FALSE;
    BOOLEAN FirmwareResumed = FALSE;

    if (PowerState == PowerSystemSleeping1)
        Required = NTAPM_CAP_STANDBY;
    else if (PowerState == PowerSystemSleeping2)
        Required = NTAPM_CAP_SUSPEND;
    else
        return STATUS_NOT_SUPPORTED;

    Status = PopGetLegacySleepGeneration(Required, &Generation);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InterlockedCompareExchange(&PopLegacySleepInProgress, 1, 0))
        return STATUS_DEVICE_BUSY;

    PowerContext.PowerAction = PowerActionSleep;
    PowerContext.SystemPowerState = PowerState;
    PowerContext.PowerDevice = NULL;
    IopInitDeviceTreeTraverseContext(&Context,
                                    IopRootDeviceNode,
                                    PopQuerySystemPowerStateTraverse,
                                    &PowerContext);
    Status = IopTraverseDeviceTree(&Context);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Pause BIOS polling and battery callbacks before lowering devices. */
    Status = PopInvokeLegacySleep(PowerSystemUnspecified, Generation);
    if (!NT_SUCCESS(Status))
        goto Exit;
    PollingHeld = TRUE;

    Status = PopTraverseSystemPowerState(PowerState, PowerActionSleep, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = PopInvokeLegacySleep((ULONG)PowerState |
                                      ((PopAction.Flags & POWER_ACTION_DISABLE_WAKES) ?
                                       NTAPM_OP_NO_WAKE : 0), Generation);
        FirmwareResumed = NT_SUCCESS(Status);
    }

    /* Even a failed device or firmware transition may have lowered devices. */
    RestoreStatus = PopRestoreDevices(PowerActionSleep, NULL);
    if (!NT_SUCCESS(RestoreStatus))
    {
        DPRINT1("APM device resume failed: 0x%08lx\n", RestoreStatus);
        if (NT_SUCCESS(Status))
            Status = RestoreStatus;
    }

    if (FirmwareResumed)
        PopResyncSystemTimeAfterResume();

    if (PollingHeld)
    {
        /* Release the provider's polling hold only after attempting D0. */
        PollStatus = PopInvokeLegacySleep(PowerSystemWorking, Generation);
        if (NT_SUCCESS(Status))
            Status = PollStatus;
    }

Exit:
    InterlockedExchange(&PopLegacySleepInProgress, 0);
    return Status;
}

/*
 * S4 preparation collects driver discard ranges and restores D0 before
 * serialization. The final pass only occurs after the image is committed;
 * a returning power-off callback is always failure and requires rollback.
 */
static
NTSTATUS
PopLegacyHibernateDevices(
    _In_ BOOLEAN Prepare,
    _In_ ULONG Generation)
{
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;
    DEVICETREE_TRAVERSE_CONTEXT Context;
    NTSTATUS Status, RestoreStatus;

    PowerContext.PowerAction = PowerActionHibernate;
    PowerContext.SystemPowerState = PowerSystemHibernate;
    PowerContext.PowerDevice = NULL;
    IopInitDeviceTreeTraverseContext(&Context,
                                    IopRootDeviceNode,
                                    PopQuerySystemPowerStateTraverse,
                                    &PowerContext);
    Status = IopTraverseDeviceTree(&Context);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PopTraverseSystemPowerState(PowerSystemHibernate,
                                         PowerActionHibernate, NULL);
    if (NT_SUCCESS(Status) && !Prepare)
    {
        Status = PopInvokeLegacySleep(PowerSystemHibernate, Generation);
        if (NT_SUCCESS(Status))
            Status = STATUS_UNSUCCESSFUL;
    }

    RestoreStatus = PopRestoreDevices(PowerActionHibernate, NULL);
    if (!NT_SUCCESS(RestoreStatus))
    {
        DPRINT1("APM hibernation device rollback failed: 0x%08lx\n", RestoreStatus);
        if (NT_SUCCESS(Status))
            Status = RestoreStatus;
    }

    return Status;
}
#endif

NTSTATUS
NTAPI
PopSetSystemPowerState(
    _In_ SYSTEM_POWER_STATE PowerState,
    _In_ POWER_ACTION PowerAction)
{
    PDEVICE_OBJECT DeviceObject = NULL;
    PDEVICE_OBJECT Fdo = NULL;
    NTSTATUS Status;
    DEVICETREE_TRAVERSE_CONTEXT Context;
    POWER_STATE_TRAVERSE_CONTEXT PowerContext;
    NTSTATUS RestoreStatus;
    BOOLEAN Restore = PopMustRestoreWorkingPowerState(PowerState, PowerAction);

    if (PowerAction == PowerActionSleep && !PopAcpiPresent)
    {
#if defined(_M_IX86)
        return PopSetLegacySleepState(PowerState);
#else
        return STATUS_NOT_SUPPORTED;
#endif
    }

    Status = IopGetSystemPowerDeviceObject(&DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("No system power driver available\n");
        if (PowerAction == PowerActionSleep)
            return Status;

        Fdo = NULL;
    }
    else
    {
        Fdo = IoGetAttachedDeviceReference(DeviceObject);
        if (Fdo == DeviceObject)
        {
            DPRINT("An FDO was not attached\n");
            ObDereferenceObject(Fdo);
            Fdo = NULL;
            if (PowerState != PowerSystemWorking)
            {
                ObDereferenceObject(DeviceObject);
                return STATUS_UNSUCCESSFUL;
            }
        }
    }

    /* Set up context */
    PowerContext.PowerAction = PowerAction;
    PowerContext.SystemPowerState = PowerState;
    PowerContext.PowerDevice = Fdo;

    /* A resume is mandatory, not a vetoable query. */
    if (PowerState == PowerSystemWorking)
    {
        Status = PopRestoreWorkingPowerState(PowerAction, Fdo);
        if (Fdo != NULL)
            ObDereferenceObject(Fdo);
        if (DeviceObject != NULL)
            ObDereferenceObject(DeviceObject);
        return Status;
    }

    /* Query for system power change */
    IopInitDeviceTreeTraverseContext(&Context,
                                     IopRootDeviceNode,
                                     PopQuerySystemPowerStateTraverse,
                                     &PowerContext);

    Status = IopTraverseDeviceTree(&Context);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Query system power state failed: 0x%lx\n", Status);
        if (PowerAction == PowerActionSleep || PowerAction == PowerActionHibernate)
        {
            if (Fdo != NULL)
                ObDereferenceObject(Fdo);
            if (DeviceObject != NULL)
                ObDereferenceObject(DeviceObject);
            return Status;
        }
    }

    /* Set system power change */
    Status = PopTraverseSystemPowerState(PowerState, PowerAction, Fdo);
    if (!NT_SUCCESS(Status) && Restore)
    {
        DPRINT1("Setting device power state failed: 0x%lx\n", Status);
        RestoreStatus = PopRestoreDevices(PowerAction, Fdo);
        if (!NT_SUCCESS(RestoreStatus))
            DPRINT1("Restoring device power states failed: 0x%lx\n",
                    RestoreStatus);
        if (Fdo != NULL)
            ObDereferenceObject(Fdo);
        if (DeviceObject != NULL)
            ObDereferenceObject(DeviceObject);
        return Status;
    }

    if (!PopAcpiPresent)
    {
        /* Without ACPI nobody can enter the state: the devices stay in D0 */
        if (Restore)
        {
            RestoreStatus = PopRestoreDevices(PowerAction, Fdo);
            if (!NT_SUCCESS(RestoreStatus))
                DPRINT1("Restoring device power states failed: 0x%lx\n",
                        RestoreStatus);
        }
        if (Fdo != NULL)
            ObDereferenceObject(Fdo);
        if (DeviceObject != NULL)
            ObDereferenceObject(DeviceObject);
        return PowerAction == PowerActionHibernate ?
               STATUS_DEVICE_DOES_NOT_EXIST : STATUS_NOT_IMPLEMENTED;
    }

    if (Fdo != NULL)
    {
        if (PowerAction != PowerActionShutdownReset)
        {
            Status = PopSendSetSystemPowerState(Fdo, PowerState, PowerAction);
            if (!NT_SUCCESS(Status) && !Restore)
                DPRINT1("Setting system power state failed: 0x%lx\n", Status);
        }

        /*
         * For sleep this is the wake-up. For hibernation the machine normally
         * powers off here and never returns; if it does, entering S4 failed.
         */
        if (Restore)
        {
            if (!NT_SUCCESS(Status))
                DPRINT1("Entering system power state failed: 0x%lx\n", Status);

            RestoreStatus = PopRestoreWorkingPowerState(PowerAction, Fdo);
            if (!NT_SUCCESS(RestoreStatus))
                DPRINT1("Restoring working power state failed: 0x%lx\n",
                        RestoreStatus);
            else if (NT_SUCCESS(Status))
                Status = RestoreStatus;
        }

        ObDereferenceObject(Fdo);
    }
    if (DeviceObject != NULL)
        ObDereferenceObject(DeviceObject);

    if (Fdo == NULL && Restore)
    {
        /* No system power driver to talk to, but the devices were lowered */
        RestoreStatus = PopRestoreWorkingPowerState(PowerAction, NULL);
        if (!NT_SUCCESS(RestoreStatus))
            DPRINT1("Restoring working power state failed: 0x%lx\n",
                    RestoreStatus);
        if (NT_SUCCESS(Status))
            Status = NT_SUCCESS(RestoreStatus) ? STATUS_DEVICE_DOES_NOT_EXIST : RestoreStatus;
    }

    return Status;
}

/*
 * Validate and dispatch a system sleep request.  Transition details,
 * including suspend/resume callouts and device-state rollback, live in
 * sleep.c so the Power Manager entry point remains small and stable.
 */
NTSTATUS
NTAPI
PoSleepSystem(
    _In_ SYSTEM_POWER_STATE SystemState
)
{
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;

    if (SystemState < PowerSystemSleeping1 ||
        SystemState > PowerSystemSleeping3)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = PopQuerySystemPowerCapabilities();
    if (!NT_SUCCESS(Status))
        return Status;

    if ((SystemState == PowerSystemSleeping1 && !PopCapabilities.SystemS1) ||
        (SystemState == PowerSystemSleeping2 && !PopCapabilities.SystemS2) ||
        (SystemState == PowerSystemSleeping3 && !PopCapabilities.SystemS3))
    {
        return STATUS_NOT_SUPPORTED;
    }

    return PopEnterSleepState(SystemState);
}

/* Power-state callbacks are defined below PoInitSystem(). */
VOID
NTAPI
PopPerfIdleDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID DeferredContext,
    _In_ PVOID SystemArgument1,
    _In_ PVOID SystemArgument2);

VOID
FASTCALL
PopIdle0(
    _In_ PPROCESSOR_POWER_STATE PowerState);

/*
 * Validate the per-processor state installed by PoInitializePrcb().
 * Phase 1 runs after processor startup and must not publish a usable
 * Power Manager until every online PRCB has its idle and performance
 * objects initialized.
 */
static
BOOLEAN
PopValidatePrcbPowerState(
    _In_ PKPRCB Prcb)
{
    if (Prcb == NULL)
        return FALSE;

    if (Prcb->PowerState.IdleFunction != PopIdle0 ||
        Prcb->PowerState.Idle0KernelTimeLimit != 0xFFFFFFFF ||
        Prcb->PowerState.CurrentThrottle != 100 ||
        Prcb->PowerState.CurrentThrottleIndex != 0)
    {
        return FALSE;
    }

    if (Prcb->PowerState.PerfDpc.Type != DpcObject ||
        Prcb->PowerState.PerfDpc.DeferredRoutine != PopPerfIdleDpc ||
        Prcb->PowerState.PerfDpc.DeferredContext != Prcb ||
        Prcb->PowerState.PerfDpc.Number !=
            (USHORT)(Prcb->Number + MAXIMUM_PROCESSORS))
    {
        return FALSE;
    }

    if (Prcb->PowerState.PerfTimer.Header.Type != TimerSynchronizationObject)
        return FALSE;

    return TRUE;
}

CODE_SEG("INIT")
BOOLEAN
NTAPI
PoInitSystem(_In_ ULONG BootPhase)
{
    PCHAR CommandLine;
    PCHAR Option;
    ULONG ProcessorNumber;
    PKPRCB Prcb;
    BOOLEAN ForceAcpiDisable = FALSE;
    BOOLEAN IsUefi = FALSE;
    BOOLEAN AcpiFound;

    /* Check if this is phase 1 init */
    if (BootPhase == 1)
    {
        NTSTATUS Status;
        LARGE_INTEGER DueTime;

        /* Phase 1 depends on all phase-0 locks, lists and hibernation state. */
        if (!PopPhase0Initialized)
            return FALSE;

        /*
         * Every processor must have completed PoInitializePrcb() before
         * Power Manager phase 1 can proceed.  In particular, the idle loop
         * dereferences IdleFunction and the performance worker relies on
         * the DPC and timer being valid dispatcher objects.
         */
        for (ProcessorNumber = 0;
             ProcessorNumber < KeNumberProcessors;
             ProcessorNumber++)
        {
            Prcb = KiProcessorBlock[ProcessorNumber];
            if (!PopValidatePrcbPowerState(Prcb))
            {
                DPRINT1("PoInitSystem(1): invalid PRCB power state for CPU %lu (PRCB %p)\n",
                        ProcessorNumber,
                        Prcb);
                return FALSE;
            }
        }

        /*
         * Device-interface notifications are optional power-policy inputs.
         * A machine may have no button, lid, or battery interface, and a
         * notification registration failure must not prevent kernel startup.
         * Remember that the attempt was made so phase-1 retries do not
         * repeatedly register the interfaces that did succeed.
         */
        if (!PopPnpNotificationsInitialized)
        {
            if (IopRootDeviceNode == NULL ||
                IopRootDeviceNode->PhysicalDeviceObject == NULL ||
                IopRootDeviceNode->PhysicalDeviceObject->DriverObject == NULL)
            {
                DPRINT("PoInitSystem(1): root PnP driver unavailable; "
                       "skipping optional power notifications\n");
            }
            else
            {
                if (PopPowerButtonNotification == NULL)
                {
                    Status = IoRegisterPlugPlayNotification(
                        EventCategoryDeviceInterfaceChange,
                        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                        (PVOID)&GUID_DEVICE_SYS_BUTTON,
                        IopRootDeviceNode->PhysicalDeviceObject->DriverObject,
                        PopAddRemoveSysCapsCallback,
                        (PVOID)(ULONG_PTR)PolicyDeviceSystemButton,
                        &PopPowerButtonNotification);
                    if (!NT_SUCCESS(Status))
                    {
                        PopPowerButtonNotification = NULL;
                        DPRINT1("PoInitSystem(1): optional power-button "
                                "notification unavailable (0x%08lx)\n",
                                Status);
                    }
                }

                if (PopLidNotification == NULL)
                {
                    Status = IoRegisterPlugPlayNotification(
                        EventCategoryDeviceInterfaceChange,
                        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                        (PVOID)&GUID_DEVICE_LID,
                        IopRootDeviceNode->PhysicalDeviceObject->DriverObject,
                        PopAddRemoveSysCapsCallback,
                        (PVOID)(ULONG_PTR)PolicyDeviceSystemButton,
                        &PopLidNotification);
                    if (!NT_SUCCESS(Status))
                    {
                        PopLidNotification = NULL;
                        DPRINT1("PoInitSystem(1): optional lid notification "
                                "unavailable (0x%08lx)\n",
                                Status);
                    }
                }

                if (PopBatteryNotification == NULL)
                {
                    Status = IoRegisterPlugPlayNotification(
                        EventCategoryDeviceInterfaceChange,
                        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                        (PVOID)&GUID_DEVICE_BATTERY,
                        IopRootDeviceNode->PhysicalDeviceObject->DriverObject,
                        PopAddRemoveSysCapsCallback,
                        (PVOID)(ULONG_PTR)PolicyDeviceBattery,
                        &PopBatteryNotification);
                    if (!NT_SUCCESS(Status))
                    {
                        PopBatteryNotification = NULL;
                        DPRINT1("PoInitSystem(1): optional battery notification "
                                "unavailable (0x%08lx)\n",
                                Status);
                    }
                }
            }

            PopPnpNotificationsInitialized = TRUE;
            /* DPC only schedules work; all battery I/O occurs at PASSIVE_LEVEL. */
            DueTime.QuadPart = -50000000LL;
            KeSetTimerEx(&PopBatteryPollTimer, DueTime, 5000, &PopBatteryPollDpc);
            PopRequestBatteryRefresh();
        }

        /*
         * Query only after the ACPI/PnP stack is available. Failure is
         * non-fatal: conservative zeroed capabilities remain in force.
         */
        Status = PopQuerySystemPowerCapabilities();
        if (!NT_SUCCESS(Status))
            DPRINT1("Power capability query failed (0x%08lx); using conservative defaults\n",
                    Status);

        return TRUE;
    }

    if (BootPhase != 0)
        return FALSE;

    if (PopPhase0Initialized)
        return TRUE;

    /* Initialize the power capabilities */
    RtlZeroMemory(&PopCapabilities, sizeof(SYSTEM_POWER_CAPABILITIES));

    /* Get the command line. Some boot paths provide no load-options string. */
    CommandLine = (KeLoaderBlock != NULL) ? KeLoaderBlock->LoadOptions : NULL;

    /* Upcase and inspect it only when the loader supplied one. */
    if (CommandLine != NULL)
    {
        /* Loader-owned load options are read-only from the kernel's point of view. */
        for (Option = CommandLine; *Option != '\0'; ++Option)
        {
            if (_strnicmp(Option, "NOACPI", sizeof("NOACPI") - 1) == 0)
            {
                ForceAcpiDisable = TRUE;
                break;
            }
        }
    }

    /* Native RC95LDR preserves a validated firmware type.
     * UEFI always uses ACPI; /NOACPI must not select a legacy BIOS path. */
    if (KeLoaderBlock && !KiRc95QueryBootFirmware(KeLoaderBlock, &IsUefi))
    {
#if (RC95_ARC_LOADER_NTDDI >= NTDDI_LONGHORN)
        IsUefi = !!KeLoaderBlock->FirmwareInformation.FirmwareTypeEfi;
#endif
    }

    AcpiFound = (KeLoaderBlock != NULL &&
                 KeLoaderBlock->Extension != NULL &&
                 KeLoaderBlock->Extension->AcpiTable != NULL);
#if defined(_M_IX86)
    if (KeLoaderBlock)
    {
        /* RC95LDR provides ACPI through the ARC resource node, not the
         * synthesized NT loader extension. ACPI wins even if an old BIOS
         * loader supplied both firmware bus identifiers. */
        AcpiFound = AcpiFound ||
            PopHasLoaderFirmwareBus(KeLoaderBlock->ConfigurationRoot, "ACPI BIOS");
        PopLegacyApmFirmwareAllowed = !IsUefi && !AcpiFound &&
            PopHasLoaderFirmwareBus(KeLoaderBlock->ConfigurationRoot, "APM");
    }
#endif
    PopAcpiPresent = IsUefi || (!ForceAcpiDisable && AcpiFound);

    if (IsUefi && ForceAcpiDisable)
        DPRINT1("Ignoring NOACPI on UEFI: ACPI is required\n");

    /*
     * The unified policy registry is initialized exactly once in phase 0.
     * Phase 1 only verifies phase-0 completion and never resets this state.
     */
    KeInitializeSpinLock(&PopPowerPolicyLock);
    InitializeListHead(&PopPowerPolicyList);
    ExInitializeWorkItem(&PopPolicyWorkItem, PopPowerSettingWorker, NULL);
    KeInitializeEvent(&PopBatterySampleComplete, NotificationEvent, TRUE);
    KeInitializeTimerEx(&PopBatteryPollTimer, SynchronizationTimer);
    KeInitializeDpc(&PopBatteryPollDpc, PopBatteryPoll, NULL);
    InitializeListHead(&PopWaitWakeRequests);

    /* Initialize volume support */
    InitializeListHead(&PopVolumeDevices);
    KeInitializeGuardedMutex(&PopVolumeLock);

    /* Initialize support for device idle registrations and DOPE. */
    KeInitializeSpinLock(&PopDopeGlobalLock);
    KeInitializeSpinLock(&PopDeviceIdleLock);
    InitializeListHead(&PopDeviceIdleList);

    /* Initialize support for shutdown waits and work-items */
    PopInitShutdownList();

    /* Hibernation state must exist before power requests can enter S4. */
    {
        NTSTATUS HiberStatus = PopHiberInitSystem();
        if (!NT_SUCCESS(HiberStatus))
            DPRINT1("PopHiberInitSystem failed (0x%08lx); hibernation disabled\n",
                    HiberStatus);
    }

    PopPhase0Initialized = TRUE;
    return TRUE;
}

VOID
NTAPI
PopPerfIdle(_In_ PPROCESSOR_POWER_STATE PowerState)
{
    DPRINT1("PerfIdle function: %p\n", PowerState);
}

VOID
NTAPI
PopPerfIdleDpc(_In_ PKDPC Dpc,
               _In_ PVOID DeferredContext,
               _In_ PVOID SystemArgument1,
               _In_ PVOID SystemArgument2)
{
    /* Call the Perf Idle function */
    PopPerfIdle(&((PKPRCB)DeferredContext)->PowerState);
}

VOID
FASTCALL
PopIdle0(_In_ PPROCESSOR_POWER_STATE PowerState)
{
    /* FIXME: Extremly naive implementation */
    HalProcessorIdle();
}

CODE_SEG("INIT")
VOID
NTAPI
PoInitializePrcb(_In_ PKPRCB Prcb)
{
    /* Initialize the Power State */
    RtlZeroMemory(&Prcb->PowerState, sizeof(Prcb->PowerState));
    Prcb->PowerState.Idle0KernelTimeLimit = 0xFFFFFFFF;
    Prcb->PowerState.CurrentThrottle = 100;
    Prcb->PowerState.CurrentThrottleIndex = 0;
    Prcb->PowerState.IdleFunction = PopIdle0;

    /* Initialize the Perf DPC and Timer */
    KeInitializeDpc(&Prcb->PowerState.PerfDpc, PopPerfIdleDpc, Prcb);
    KeSetTargetProcessorDpc(&Prcb->PowerState.PerfDpc, Prcb->Number);
    KeInitializeTimerEx(&Prcb->PowerState.PerfTimer, SynchronizationTimer);
}

/* PUBLIC FUNCTIONS **********************************************************/

/* The mark belongs to the IRP itself, not its address in a side table.
 * It remains visible to upper completion routines until the IRP is reused. */
VOID
NTAPI
PoSetSystemWake(_Inout_ PIRP Irp)
{
    ASSERT_IRQL_LESS_OR_EQUAL(DISPATCH_LEVEL);
    if (Irp)
        InterlockedOr((PLONG)&Irp->Flags, IRP_RC95_SYSTEM_WAKE);
}

BOOLEAN
NTAPI
PoGetSystemWake(_In_ PIRP Irp)
{
    ASSERT_IRQL_LESS_OR_EQUAL(DISPATCH_LEVEL);
    return Irp && BooleanFlagOn(Irp->Flags, IRP_RC95_SYSTEM_WAKE);
}

/* The existing USB hub caller provides this ABI. Record the last reported
 * wake source even if its wait/wake IRP already completed. Mark any still
 * pending manager-created wait/wake IRPs for that exact device object. */
VOID
NTAPI
PoSetSystemWakeDevice(_In_opt_ PDEVICE_OBJECT DeviceObject)
{
    KIRQL OldIrql;
    PDEVICE_OBJECT Previous;
    PLIST_ENTRY Entry;
    PPOP_WAIT_WAKE_REQUEST Request;

    ASSERT_IRQL_LESS_OR_EQUAL(DISPATCH_LEVEL);
    if (!PopPhase0Initialized)
        return;

    if (DeviceObject)
        ObReferenceObject(DeviceObject);

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    if (DeviceObject && (IoGetDevObjExtension(DeviceObject)->ExtensionFlags & DOE_DELETE_PENDING))
    {
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        ObDereferenceObject(DeviceObject);
        return;
    }

    Previous = PopLastWakeDevice;
    PopLastWakeDevice = DeviceObject;
    for (Entry = PopWaitWakeRequests.Flink; DeviceObject && Entry != &PopWaitWakeRequests; Entry = Entry->Flink)
    {
        Request = CONTAINING_RECORD(Entry, POP_WAIT_WAKE_REQUEST, ListEntry);
        if (Request->DeviceObject == DeviceObject)
            PoSetSystemWake(Request->Irp);
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    if (Previous)
        ObDereferenceObject(Previous);
}

/* RC95 extension: caller must dereference the returned wake-source object. */
PDEVICE_OBJECT
NTAPI
Rc95PoReferenceWakeDevice(VOID)
{
    KIRQL OldIrql;
    PDEVICE_OBJECT DeviceObject;

    if (!PopPhase0Initialized)
        return NULL;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    DeviceObject = PopLastWakeDevice;
    if (DeviceObject)
        ObReferenceObject(DeviceObject);
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return DeviceObject;
}

/*
 * @unimplemented
 */
NTSTATUS
NTAPI
PoCancelDeviceNotify(_In_ PVOID NotifyBlock)
{
    UNREFERENCED_PARAMETER(NotifyBlock);
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/*
 * The parameter ABI and callback contract are undocumented. Keep this
 * unimplemented until the callers and dispatch semantics are established.
 * RC95 drivers can use Rc95PoRegisterDevicePowerNotify and
 * Rc95PoCancelDevicePowerNotify instead; do not alias incompatible ABIs.
 *
 * @unimplemented
 */
NTSTATUS
NTAPI
PoRegisterDeviceNotify(_Out_ PVOID Unknown0,
                       _In_ ULONG Unknown1,
                       _In_ ULONG Unknown2,
                       _In_ ULONG Unknown3,
                       _In_ PVOID Unknown4,
                       _In_ PVOID Unknown5)
{
    UNREFERENCED_PARAMETER(Unknown0);
    UNREFERENCED_PARAMETER(Unknown1);
    UNREFERENCED_PARAMETER(Unknown2);
    UNREFERENCED_PARAMETER(Unknown3);
    UNREFERENCED_PARAMETER(Unknown4);
    UNREFERENCED_PARAMETER(Unknown5);
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/*
 * @unimplemented
 */
VOID
NTAPI
PoShutdownBugCheck(_In_ BOOLEAN LogError,
                   _In_ ULONG BugCheckCode,
                   _In_ ULONG_PTR BugCheckParameter1,
                   _In_ ULONG_PTR BugCheckParameter2,
                   _In_ ULONG_PTR BugCheckParameter3,
                   _In_ ULONG_PTR BugCheckParameter4)
{
    DPRINT1("PoShutdownBugCheck called\n");

    /* FIXME: Log error if requested */
    /* FIXME: Initiate a shutdown */

    /* Bugcheck the system */
    KeBugCheckEx(BugCheckCode,
                 BugCheckParameter1,
                 BugCheckParameter2,
                 BugCheckParameter3,
                 BugCheckParameter4);
}

/*
 * @implemented
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
PoCallDriver(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ __drv_aliasesMem PIRP Irp)
{
    PIO_STACK_LOCATION NextStack;

    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);

    ASSERT(DeviceObject);
    ASSERT(Irp);

    NextStack = IoGetNextIrpStackLocation(Irp);
    ASSERT(NextStack->MajorFunction == IRP_MJ_POWER);

    /* Set DeviceObject for PopPresentIrp */
    NextStack->DeviceObject = DeviceObject;

    /* Only QUERY_POWER and SET_POWER use special handling */
    if (NextStack->MinorFunction != IRP_MN_SET_POWER &&
        NextStack->MinorFunction != IRP_MN_QUERY_POWER)
    {
        return IoCallDriver(DeviceObject, Irp);
    }

    /* Call the next driver, either directly or at PASSIVE_LEVEL */
    return PopPresentIrp(NextStack, Irp);
}

/*
 * @implemented
 *
 * The idle counter is sampled once per second.  Any change records device
 * activity; after the shortest enabled idle policy interval the worker
 * requests the caller-selected low-power state.  Power IRPs are sent only
 * from the PASSIVE_LEVEL worker, never from the timer DPC.
 */
PULONG
NTAPI
PoRegisterDeviceForIdleDetection(_In_ PDEVICE_OBJECT DeviceObject,
                                 _In_ ULONG ConservationIdleTime,
                                 _In_ ULONG PerformanceIdleTime,
                                 _In_ DEVICE_POWER_STATE State)
{
    PPOP_DEVICE_IDLE_REGISTRATION Registration;
    PEXTENDED_DEVOBJ_EXTENSION DeviceExtension;
    ULONG IdleThreshold = MAXULONG;
    KIRQL OldIrql;
    PLIST_ENTRY Entry;
    LARGE_INTEGER DueTime;

    PAGED_CODE();

    if (!PopPhase0Initialized ||
        DeviceObject == NULL ||
        State <= PowerDeviceD0 ||
        State >= PowerDeviceMaximum)
        return NULL;

    if (ConservationIdleTime != 0 && ConservationIdleTime != MAXULONG)
        IdleThreshold = ConservationIdleTime;
    if (PerformanceIdleTime != 0 &&
        PerformanceIdleTime != MAXULONG &&
        PerformanceIdleTime < IdleThreshold)
        IdleThreshold = PerformanceIdleTime;

    /* MAXULONG for both policies registers a tracked, always-active device.
     * Input stacks use this to report activity without risking loss of
     * keyboard or mouse input through an unsupported idle D-state. */

    Registration = ExAllocatePoolWithTag(NonPagedPool,
                                         sizeof(*Registration),
                                         'iPoP');
    if (Registration == NULL)
        return NULL;

    RtlZeroMemory(Registration, sizeof(*Registration));
    Registration->DeviceObject = DeviceObject;
    Registration->ConservationIdleTime = ConservationIdleTime;
    Registration->PerformanceIdleTime = PerformanceIdleTime;
    Registration->IdleThreshold = IdleThreshold;
    Registration->TargetState = State;
    Registration->CurrentState = PowerDeviceD0;
    Registration->LastActivityTime = KeQueryInterruptTime();
    KeInitializeTimerEx(&Registration->Timer, NotificationTimer);
    KeInitializeDpc(&Registration->Dpc, PopDeviceIdleDpc, Registration);
    ExInitializeWorkItem(&Registration->WorkItem,
                         PopDeviceIdleWorker,
                         Registration);
    KeInitializeEvent(&Registration->WorkComplete, NotificationEvent, TRUE);

    ObReferenceObject(DeviceObject);
    DeviceExtension = IoGetDevObjExtension(DeviceObject);

    KeAcquireSpinLock(&PopDeviceIdleLock, &OldIrql);
    if (DeviceExtension->ExtensionFlags & DOE_DELETE_PENDING)
    {
        KeReleaseSpinLock(&PopDeviceIdleLock, OldIrql);
        ObDereferenceObject(DeviceObject);
        ExFreePoolWithTag(Registration, 'iPoP');
        return NULL;
    }

    /* One idle policy per device object; callers may not alias its counter. */
    for (Entry = PopDeviceIdleList.Flink;
         Entry != &PopDeviceIdleList;
         Entry = Entry->Flink)
    {
        PPOP_DEVICE_IDLE_REGISTRATION Existing =
            CONTAINING_RECORD(Entry, POP_DEVICE_IDLE_REGISTRATION, ListEntry);
        if (Existing->DeviceObject == DeviceObject)
        {
            KeReleaseSpinLock(&PopDeviceIdleLock, OldIrql);
            ObDereferenceObject(DeviceObject);
            ExFreePoolWithTag(Registration, 'iPoP');
            return NULL;
        }
    }

    InsertTailList(&PopDeviceIdleList, &Registration->ListEntry);

    /*
     * Start the one-shot timer before publishing the registration.  The
     * worker rearms it after each scan, avoiding concurrent reuse of the
     * embedded work item.
     */
    if (IdleThreshold != MAXULONG)
    {
        DueTime.QuadPart = -10000000LL;
        KeSetTimerEx(&Registration->Timer, DueTime, 0, &Registration->Dpc);
    }
    KeReleaseSpinLock(&PopDeviceIdleLock, OldIrql);

    return (PULONG)&Registration->IdleCount;
}

/*
 * Called by IoDeleteDevice before the object is marked delete-pending.
 * Removing the registration from the list prevents new DPC/work references;
 * cancel + DPC flush + worker event wait drains anything already in flight.
 */
VOID
NTAPI
PoRemoveDevice(_In_ PDEVICE_OBJECT DeviceObject)
{
    PPOP_DEVICE_IDLE_REGISTRATION Registration = NULL;
    PEXTENDED_DEVOBJ_EXTENSION DeviceExtension;
    PDEVICE_OBJECT WakeDevice = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    PAGED_CODE();

    if (DeviceObject == NULL)
        return;

    DeviceExtension = IoGetDevObjExtension(DeviceObject);
    if (!PopPhase0Initialized)
    {
        DeviceExtension->ExtensionFlags |= DOE_DELETE_PENDING;
        return;
    }

    KeAcquireSpinLock(&PopDeviceIdleLock, &OldIrql);

    KeAcquireSpinLockAtDpcLevel(&PopPowerPolicyLock);
    DeviceExtension->ExtensionFlags |= DOE_DELETE_PENDING;
    if (PopLastWakeDevice == DeviceObject)
    {
        WakeDevice = PopLastWakeDevice;
        PopLastWakeDevice = NULL;
    }
    KeReleaseSpinLockFromDpcLevel(&PopPowerPolicyLock);

    for (Entry = PopDeviceIdleList.Flink;
         Entry != &PopDeviceIdleList;
         Entry = Entry->Flink)
    {
        PPOP_DEVICE_IDLE_REGISTRATION Current =
            CONTAINING_RECORD(Entry, POP_DEVICE_IDLE_REGISTRATION, ListEntry);
        if (Current->DeviceObject == DeviceObject)
        {
            Registration = Current;
            InterlockedExchange(&Registration->Removing, 1);
            RemoveEntryList(&Registration->ListEntry);
            break;
        }
    }

    KeReleaseSpinLock(&PopDeviceIdleLock, OldIrql);

    if (WakeDevice)
        ObDereferenceObject(WakeDevice);
    PopRemovePowerSettingRegistrations(DeviceObject);

    if (Registration == NULL)
        return;

    KeCancelTimer(&Registration->Timer);
    KeFlushQueuedDpcs();
    KeWaitForSingleObject(&Registration->WorkComplete,
                          Executive,
                          KernelMode,
                          FALSE,
                          NULL);

    ObDereferenceObject(Registration->DeviceObject);
    ExFreePoolWithTag(Registration, 'iPoP');
}

/* The lock protects registration and value generations. Driver code is
 * invoked by the PASSIVE_LEVEL worker, never under the registry spin lock. */
static POP_SETTING_VALUE *
PopFindSettingValue(LPCGUID Guid)
{
    ULONG Index;
    for (Index = 0; Index < RTL_NUMBER_OF(PopSettingValues); ++Index)
    {
        if (RtlCompareMemory(Guid, &PopSettingValues[Index].Guid, sizeof(GUID)) == sizeof(GUID))
            return &PopSettingValues[Index];
    }
    return NULL;
}

static VOID
PopQueuePowerSettingWorker(VOID)
{
    /* Caller holds PopPowerPolicyLock. The work item has been dequeued before
     * the worker clears this flag, and is not touched again on that path. */
    if (!PopPolicyWorkQueued)
    {
        PopPolicyWorkQueued = TRUE;
        ExQueueWorkItem(&PopPolicyWorkItem, DelayedWorkQueue);
    }
}

static VOID
PopFreePowerSettingRegistration(PPOP_POWER_POLICY_REGISTRATION Registration)
{
    if (Registration->u.PowerSetting.DeviceObject)
        ObDereferenceObject(Registration->u.PowerSetting.DeviceObject);
    if (Registration->u.PowerSetting.Event)
        ObDereferenceObject(Registration->u.PowerSetting.Event);
    ExFreePoolWithTag(Registration, 'sPoP');
}

static VOID NTAPI
PopPowerSettingWorker(PVOID Context)
{
    KIRQL OldIrql;
    PLIST_ENTRY Entry;
    PPOP_POWER_POLICY_REGISTRATION Registration, Selected;
    POP_SETTING_VALUE *Setting;
    GUID Guid = {0};
    ULONG Value;
    BOOLEAN DeferredFree;

    UNREFERENCED_PARAMETER(Context);
    PAGED_CODE();

    for (;;)
    {
        Selected = NULL;
        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        if (PopPolicySampleRequested && !PopPolicyPauseCount)
        {
            SYSTEM_BATTERY_STATE State;
            NTSTATUS Status;
            PopPolicySampleRequested = FALSE;
            PopPolicySampling = TRUE;
            KeClearEvent(&PopBatterySampleComplete);
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);

            /* Match SystemBatteryState's conservative non-battery default.
             * Do not synthesize AC power when a real battery query fails. */
            Status = PopRefreshBatteryPresence();
            if (NT_SUCCESS(Status) && PopCapabilities.SystemBatteriesPresent)
                Status = PopQueryBatteryState(&State);
            else if (NT_SUCCESS(Status))
            {
                RtlZeroMemory(&State, sizeof(State));
                State.AcOnLine = TRUE;
                Status = STATUS_SUCCESS;
            }
            if (NT_SUCCESS(Status))
                PopPublishBatteryState(&State);
            KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
            PopPolicySampling = FALSE;
            KeSetEvent(&PopBatterySampleComplete, IO_NO_INCREMENT, FALSE);
            if (!NT_SUCCESS(Status))
            {
                /* Do not replay an old AC or capacity observation to a
                 * subscriber after the hardware has become unavailable. */
                PopSettingValues[0].Valid = FALSE;
                PopSettingValues[1].Valid = FALSE;
            }
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
            continue;
        }
        for (Entry = PopPowerPolicyList.Flink; Entry != &PopPowerPolicyList; Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
            if (Registration->Type == PopPolicyRegistrationDevicePower)
            {
                if (!Registration->u.PowerSetting.DeviceValueValid ||
                    Registration->u.PowerSetting.DeviceGeneration == Registration->u.PowerSetting.DeliveredGeneration)
                    continue;
                if (!ExAcquireRundownProtection(&Registration->u.PowerSetting.Rundown))
                    continue;
                Value = Registration->u.PowerSetting.DeviceValue;
                Registration->u.PowerSetting.DeliveredGeneration = Registration->u.PowerSetting.DeviceGeneration;
            }
            else
            {
                if (Registration->Type != PopPolicyRegistrationPowerSetting)
                    continue;
                Setting = PopFindSettingValue(&Registration->u.PowerSetting.SettingGuid);
                if (!Setting || !Setting->Valid ||
                    Setting->Generation == Registration->u.PowerSetting.DeliveredGeneration)
                    continue;
                if (!ExAcquireRundownProtection(&Registration->u.PowerSetting.Rundown))
                    continue;
                Registration->u.PowerSetting.DeliveredGeneration = Setting->Generation;
                Guid = Setting->Guid;
                Value = Setting->Value;
            }
            Registration->u.PowerSetting.CallbackThread = KeGetCurrentThread();
            Selected = Registration;
            break;
        }

        if (!Selected)
        {
            PopPolicyWorkQueued = FALSE;
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
            return;
        }
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);

        if (Selected->Type == PopPolicyRegistrationDevicePower)
        {
            POWER_STATE State;
            if (Selected->u.PowerSetting.DeviceType == SystemPowerState)
                State.SystemState = (SYSTEM_POWER_STATE)Value;
            else
                State.DeviceState = (DEVICE_POWER_STATE)Value;
            Selected->u.PowerSetting.DeviceCallback(Selected->u.PowerSetting.DeviceObject,
                                                     Selected->u.PowerSetting.DeviceType,
                                                     State, Selected->u.PowerSetting.Context);
        }
        else if (Selected->u.PowerSetting.Event)
            KeSetEvent(Selected->u.PowerSetting.Event, IO_NO_INCREMENT, FALSE);
        else
            Selected->u.PowerSetting.Callback(&Guid, &Value, sizeof(Value),
                                             Selected->u.PowerSetting.Context);

        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        Selected->u.PowerSetting.CallbackThread = NULL;
        DeferredFree = Selected->u.PowerSetting.DeferredFree;
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        ExReleaseRundownProtection(&Selected->u.PowerSetting.Rundown);
        /* Normal unregister waits for rundown and frees the record itself.
         * Self-deletion via IoDeleteDevice instead leaves reclamation here. */
        if (DeferredFree)
            PopFreePowerSettingRegistration(Selected);
    }
}

static VOID
PopPublishSettingValue(POP_SETTING_VALUE *Setting, ULONG Value)
{
    if (!Setting->Valid || Setting->Value != Value)
    {
        Setting->Value = Value;
        Setting->Valid = TRUE;
        if (++Setting->Generation == 0)
            ++Setting->Generation;
        PopQueuePowerSettingWorker();
    }
}

static VOID
PopPublishBatteryState(PSYSTEM_BATTERY_STATE State)
{
    KIRQL OldIrql;
    ULONG Percent;

    if (!PopPhase0Initialized)
        return;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    /* SYSTEM_POWER_CONDITION values: AC = 0, DC = 1. */
    PopPublishSettingValue(&PopSettingValues[0], State->AcOnLine ? 0 : 1);

    if (State->BatteryPresent && State->MaxCapacity &&
        State->MaxCapacity != BATTERY_UNKNOWN_CAPACITY &&
        State->RemainingCapacity != BATTERY_UNKNOWN_CAPACITY)
    {
        Percent = (ULONG)min(100ULL,
                            ((ULONGLONG)State->RemainingCapacity * 100) / State->MaxCapacity);
        PopPublishSettingValue(&PopSettingValues[1], Percent);
    }
    else
    {
        /* Keep generations monotonic across invalidation and rediscovery. */
        PopSettingValues[1].Valid = FALSE;
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
}

static NTSTATUS
PopRegisterPowerSetting(
    _In_opt_ PDEVICE_OBJECT DeviceObject,
    _In_ LPCGUID SettingGuid,
    _In_opt_ PPOWER_SETTING_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PKEVENT Event,
    _Out_ PVOID *Handle)
{
    PPOP_POWER_POLICY_REGISTRATION Registration;
    KIRQL OldIrql;

    PAGED_CODE();
    if (Handle == NULL)
        return STATUS_INVALID_PARAMETER;
    *Handle = NULL;
    if (SettingGuid == NULL || (!Callback && !Event) || (Callback && Event))
        return STATUS_INVALID_PARAMETER;
    if (!PopPhase0Initialized)
        return STATUS_DEVICE_NOT_READY;

    Registration = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Registration), 'sPoP');
    if (Registration == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Registration, sizeof(*Registration));
    Registration->Type = PopPolicyRegistrationPowerSetting;
    Registration->u.PowerSetting.DeviceObject = DeviceObject;
    Registration->u.PowerSetting.SettingGuid = *SettingGuid;
    Registration->u.PowerSetting.Callback = Callback;
    Registration->u.PowerSetting.Context = Context;
    Registration->u.PowerSetting.Event = Event;
    ExInitializeRundownProtection(&Registration->u.PowerSetting.Rundown);

    if (DeviceObject)
        ObReferenceObject(DeviceObject);
    if (Event)
        ObReferenceObject(Event);

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    if (DeviceObject && (IoGetDevObjExtension(DeviceObject)->ExtensionFlags & DOE_DELETE_PENDING))
    {
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        PopFreePowerSettingRegistration(Registration);
        return STATUS_DELETE_PENDING;
    }
    InsertTailList(&PopPowerPolicyList, &Registration->ListEntry);
    *Handle = Registration;
    /* Obtain an initial value asynchronously for the battery-backed GUIDs.
     * The callback is never invoked inside the registration API. */
    if (PopFindSettingValue(SettingGuid))
    {
        POP_SETTING_VALUE *Setting = PopFindSettingValue(SettingGuid);
        if (PopPnpNotificationsInitialized &&
            (Setting == &PopSettingValues[0] || Setting == &PopSettingValues[1]) &&
            !PopPolicySampling)
            PopPolicySampleRequested = TRUE;
        PopQueuePowerSettingWorker();
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PopRegisterPowerSettingPolicy(
    _In_opt_ PDEVICE_OBJECT DeviceObject,
    _In_ LPCGUID SettingGuid,
    _In_ PPOWER_SETTING_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _Out_ PVOID *Handle)
{
    return PopRegisterPowerSetting(DeviceObject, SettingGuid, Callback, Context, NULL, Handle);
}

/* The event object is global, even when its consumer lives in a session-local
 * Win32k image. No session code or session-space pointer crosses into PO. */
NTSTATUS
NTAPI
Rc95PoRegisterPowerSettingEvent(_In_ LPCGUID Guid, _In_ PKEVENT Event, _Out_ PVOID *Handle)
{
    if (!Handle)
        return STATUS_INVALID_PARAMETER;
    *Handle = NULL;
    if (!Guid || !Event || !PopFindSettingValue(Guid))
        return STATUS_NOT_SUPPORTED;
    return PopRegisterPowerSetting(NULL, Guid, NULL, NULL, Event, Handle);
}

NTSTATUS
NTAPI
Rc95PoQueryPowerSetting(_In_ LPCGUID Guid, _Out_ PULONG Value, _Out_ PULONGLONG Generation)
{
    POP_SETTING_VALUE *Setting;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;

    if (!Guid || !Value || !Generation)
        return STATUS_INVALID_PARAMETER;
    *Value = 0;
    *Generation = 0;
    if (!PopPhase0Initialized)
        return Status;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    Setting = PopFindSettingValue(Guid);
    if (!Setting)
        Status = STATUS_NOT_SUPPORTED;
    else if (Setting->Valid)
    {
        *Value = Setting->Value;
        *Generation = Setting->Generation;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return Status;
}

static NTSTATUS
PopUnregisterPolicyType(_In_ PVOID Handle, POP_POWER_POLICY_REGISTRATION_TYPE Type)
{
    PLIST_ENTRY Entry;
    PPOP_POWER_POLICY_REGISTRATION Registration;
    KIRQL OldIrql;

    PAGED_CODE();
    if (Handle == NULL)
        return STATUS_INVALID_PARAMETER;
    if (!PopPhase0Initialized)
        return STATUS_DEVICE_NOT_READY;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    for (Entry = PopPowerPolicyList.Flink;
         Entry != &PopPowerPolicyList;
         Entry = Entry->Flink)
    {
        Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
        if ((PVOID)Registration == Handle && Registration->Type == Type)
        {
            /* A callback must not synchronously wait for itself. */
            if (Registration->u.PowerSetting.CallbackThread == KeGetCurrentThread())
            {
                KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
                return STATUS_DEVICE_BUSY;
            }
            RemoveEntryList(Entry);
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
            ExWaitForRundownProtectionRelease(&Registration->u.PowerSetting.Rundown);
            PopFreePowerSettingRegistration(Registration);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return STATUS_INVALID_PARAMETER;
}

NTSTATUS
NTAPI
PopUnregisterPowerSettingPolicy(_In_ PVOID Handle)
{
    return PopUnregisterPolicyType(Handle, PopPolicyRegistrationPowerSetting);
}

NTSTATUS
NTAPI
Rc95PoCancelDevicePowerNotify(_In_ PVOID Handle)
{
    return PopUnregisterPolicyType(Handle, PopPolicyRegistrationDevicePower);
}

static VOID
PopRemovePowerSettingRegistrations(PDEVICE_OBJECT DeviceObject)
{
    PPOP_POWER_POLICY_REGISTRATION Registration, Selected;
    KIRQL OldIrql;
    PLIST_ENTRY Entry;
    BOOLEAN Deferred;

    for (;;)
    {
        Selected = NULL;
        Deferred = FALSE;
        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        for (Entry = PopPowerPolicyList.Flink; Entry != &PopPowerPolicyList; Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
            if ((Registration->Type != PopPolicyRegistrationPowerSetting &&
                 Registration->Type != PopPolicyRegistrationDevicePower) ||
                Registration->u.PowerSetting.DeviceObject != DeviceObject)
                continue;
            Selected = Registration;
            RemoveEntryList(Entry);
            if (Registration->u.PowerSetting.CallbackThread == KeGetCurrentThread())
            {
                Registration->u.PowerSetting.DeferredFree = TRUE;
                Deferred = TRUE;
            }
            break;
        }
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        if (!Selected)
            return;
        if (!Deferred)
        {
            ExWaitForRundownProtectionRelease(&Selected->u.PowerSetting.Rundown);
            PopFreePowerSettingRegistration(Selected);
        }
    }
}

NTSTATUS
NTAPI
PoRegisterPowerSettingCallback(
    _In_opt_ PDEVICE_OBJECT DeviceObject,
    _In_ LPCGUID SettingGuid,
    _In_ PPOWER_SETTING_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _Outptr_opt_ PVOID *Handle)
{
    PVOID LocalHandle;

    /* A device-scoped registration can be automatically removed at delete
     * time even when the driver does not request an explicit handle. */
    if (!Handle && !DeviceObject)
        return STATUS_INVALID_PARAMETER;
    return PopRegisterPowerSettingPolicy(DeviceObject, SettingGuid, Callback, Context,
                                         Handle ? Handle : &LocalHandle);
}

NTSTATUS
NTAPI
PoUnregisterPowerSettingCallback(_Inout_ PVOID Handle)
{
    return PopUnregisterPowerSettingPolicy(Handle);
}

NTSTATUS
NTAPI
Rc95PoUnregisterPowerSettingEvent(_In_ PVOID Handle)
{
    return PopUnregisterPowerSettingPolicy(Handle);
}

/* Ask for a fresh value on battery-interface arrival/removal or resume.
 * Safe at DISPATCH_LEVEL; the worker performs the actual device I/O. */
VOID
NTAPI
PopRequestBatteryRefresh(VOID)
{
    KIRQL OldIrql;

    if (!PopPhase0Initialized || !PopPnpNotificationsInitialized)
        return;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    PopPolicySampleRequested = TRUE;
    if (!PopPolicyPauseCount)
        PopQueuePowerSettingWorker();
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
}

static VOID NTAPI
PopBatteryPoll(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    KIRQL OldIrql;
    PLIST_ENTRY Entry;
    PPOP_POWER_POLICY_REGISTRATION Registration;
    POP_SETTING_VALUE *Setting;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    if (!PopPolicyPauseCount && !PopPolicySampling && !PopPolicySampleRequested)
    {
        for (Entry = PopPowerPolicyList.Flink; Entry != &PopPowerPolicyList; Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
            if (Registration->Type != PopPolicyRegistrationPowerSetting)
                continue;
            Setting = PopFindSettingValue(&Registration->u.PowerSetting.SettingGuid);
            if (Setting == &PopSettingValues[0] || Setting == &PopSettingValues[1])
            {
                PopPolicySampleRequested = TRUE;
                PopQueuePowerSettingWorker();
                break;
            }
        }
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
}

/* RC95-owned producer ABI. These are observed hardware states, not policy
 * requests. MAXULONG invalidates a cached observation without delivering a
 * fabricated notification. Session-local display state is intentionally
 * excluded from this global registry. */
NTSTATUS
NTAPI
Rc95PoReportPowerSetting(_In_ LPCGUID Guid, _In_ ULONG Value)
{
    KIRQL OldIrql;
    POP_SETTING_VALUE *Setting;

    if (!Guid)
        return STATUS_INVALID_PARAMETER;
    if (!PopPhase0Initialized)
        return STATUS_DEVICE_NOT_READY;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    Setting = PopFindSettingValue(Guid);
    if (!Setting || Setting == &PopSettingValues[0] || Setting == &PopSettingValues[1] ||
        (Value != MAXULONG && Value > (Setting == &PopSettingValues[4] ? 2UL : 1UL)))
    {
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        return STATUS_INVALID_PARAMETER;
    }
    if (Value == MAXULONG)
        Setting->Valid = FALSE;
    else
        PopPublishSettingValue(Setting, Value);
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return STATUS_SUCCESS;
}

/* Device state observations share the callback worker and rundown domain.
 * Lock order: DOPE state lock, then power-policy registry lock. */
static VOID
PopPublishDevicePowerLocked(PPOP_POWER_POLICY_REGISTRATION Registration, ULONG Value)
{
    if (!Value)
    {
        Registration->u.PowerSetting.DeviceValueValid = FALSE;
        return;
    }
    if (!Registration->u.PowerSetting.DeviceValueValid ||
        Registration->u.PowerSetting.DeviceValue != Value)
    {
        Registration->u.PowerSetting.DeviceValue = Value;
        Registration->u.PowerSetting.DeviceValueValid = TRUE;
        if (++Registration->u.PowerSetting.DeviceGeneration == 0)
            ++Registration->u.PowerSetting.DeviceGeneration;
        PopQueuePowerSettingWorker();
    }
}

NTSTATUS
NTAPI
Rc95PoRegisterDevicePowerNotify(_In_ PDEVICE_OBJECT Device, _In_ POWER_STATE_TYPE Type,
                                _In_ PRC95_PO_DEVICE_POWER_CALLBACK Callback,
                                _In_opt_ PVOID Context, _Out_ PVOID *Handle)
{
    KIRQL OldIrql;
    ULONG Flags, Value;
    PPOP_POWER_POLICY_REGISTRATION Registration;

    PAGED_CODE();
    if (!Handle)
        return STATUS_INVALID_PARAMETER;
    *Handle = NULL;
    if (!Device || !Callback || (Type != SystemPowerState && Type != DevicePowerState))
        return STATUS_INVALID_PARAMETER;
    if (!PopPhase0Initialized)
        return STATUS_DEVICE_NOT_READY;
    Registration = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Registration), 'sPoP');
    if (!Registration)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Registration, sizeof(*Registration));
    Registration->Type = PopPolicyRegistrationDevicePower;
    Registration->u.PowerSetting.DeviceObject = Device;
    Registration->u.PowerSetting.DeviceType = Type;
    Registration->u.PowerSetting.DeviceCallback = Callback;
    Registration->u.PowerSetting.Context = Context;
    ExInitializeRundownProtection(&Registration->u.PowerSetting.Rundown);
    ObReferenceObject(Device);

    KeAcquireSpinLock(&PopDopeGlobalLock, &OldIrql);
    KeAcquireSpinLockAtDpcLevel(&PopPowerPolicyLock);
    if (IoGetDevObjExtension(Device)->ExtensionFlags & DOE_DELETE_PENDING)
    {
        KeReleaseSpinLockFromDpcLevel(&PopPowerPolicyLock);
        KeReleaseSpinLock(&PopDopeGlobalLock, OldIrql);
        PopFreePowerSettingRegistration(Registration);
        return STATUS_DELETE_PENDING;
    }
    Flags = Device->DeviceObjectExtension->PowerFlags;
    Value = Type == SystemPowerState ? (Flags & 0x0f) : ((Flags >> 4) & 0x0f);
    InsertTailList(&PopPowerPolicyList, &Registration->ListEntry);
    *Handle = Registration;
    if (Value < (Type == SystemPowerState ? (ULONG)PowerSystemMaximum : (ULONG)PowerDeviceMaximum))
        PopPublishDevicePowerLocked(Registration, Value);
    KeReleaseSpinLockFromDpcLevel(&PopPowerPolicyLock);
    KeReleaseSpinLock(&PopDopeGlobalLock, OldIrql);
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
PVOID
NTAPI
PoRegisterSystemState(_In_opt_ PVOID StateHandle,
                      _In_ EXECUTION_STATE Flags)
{
    const EXECUTION_STATE ValidFlags = ES_CONTINUOUS |
                                       ES_SYSTEM_REQUIRED |
                                       ES_DISPLAY_REQUIRED |
                                       ES_USER_PRESENT;
    PPOP_POWER_POLICY_REGISTRATION Registration;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    PAGED_CODE();
    if ((Flags & ~ValidFlags) || !PopPhase0Initialized)
        return NULL;

    if (StateHandle != NULL)
    {
        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        for (Entry = PopPowerPolicyList.Flink;
             Entry != &PopPowerPolicyList;
             Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
            if ((PVOID)Registration == StateHandle &&
                Registration->Type == PopPolicyRegistrationSystemState)
            {
                Registration->u.SystemState.Flags = Flags;
                KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
                return StateHandle;
            }
        }
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
        return NULL;
    }

    Registration = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Registration), 'sPoP');
    if (Registration == NULL)
        return NULL;
    RtlZeroMemory(Registration, sizeof(*Registration));
    Registration->Type = PopPolicyRegistrationSystemState;
    Registration->u.SystemState.Flags = Flags;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    InsertTailList(&PopPowerPolicyList, &Registration->ListEntry);
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    return Registration;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PoRequestPowerIrp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PREQUEST_POWER_COMPLETE CompletionFunction,
    _In_opt_ __drv_aliasesMem PVOID Context,
    _Outptr_opt_ PIRP *pIrp)
{
    PDEVICE_OBJECT TopDeviceObject;
    PIO_STACK_LOCATION Stack;
    PIRP Irp;
    PPOP_WAIT_WAKE_REQUEST WakeRequest = NULL;
    PVOID CompletionContext = CompletionFunction;
    KIRQL OldIrql;

    if (pIrp != NULL)
        *pIrp = NULL;

    if (DeviceObject == NULL)
        return STATUS_INVALID_PARAMETER_1;

    if (MinorFunction != IRP_MN_QUERY_POWER &&
        MinorFunction != IRP_MN_SET_POWER &&
        MinorFunction != IRP_MN_WAIT_WAKE)
        return STATUS_INVALID_PARAMETER_2;

    /* Validate the union member before publishing an asynchronous request. */
    if (MinorFunction == IRP_MN_WAIT_WAKE)
    {
        /* A wait/wake request targets a sleep state, never shutdown. */
        if (PowerState.SystemState < PowerSystemSleeping1 ||
            PowerState.SystemState > PowerSystemHibernate)
            return STATUS_INVALID_PARAMETER_3;
    }
    else if (PowerState.DeviceState <= PowerDeviceUnspecified ||
             PowerState.DeviceState >= PowerDeviceMaximum)
    {
        return STATUS_INVALID_PARAMETER_3;
    }

    /*
     * Keep both objects alive until the completion routine runs.  The
     * original PDO is passed through Argument1; the attached top object is
     * the object used to send the IRP and is released by the completion.
     */
    ObReferenceObject(DeviceObject);
    TopDeviceObject = IoGetAttachedDeviceReference(DeviceObject);
    if (TopDeviceObject == NULL)
    {
        ObDereferenceObject(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    Irp = IoAllocateIrp(TopDeviceObject->StackSize + 2, FALSE);
    if (!Irp)
    {
        ObDereferenceObject(TopDeviceObject);
        ObDereferenceObject(DeviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp->IoStatus.Information = 0;

    IoSetNextIrpStackLocation(Irp);

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->Parameters.Others.Argument1 = DeviceObject;
    Stack->Parameters.Others.Argument2 = (PVOID)(ULONG_PTR)MinorFunction;
    Stack->Parameters.Others.Argument3 =
        (PVOID)(ULONG_PTR)((MinorFunction == IRP_MN_WAIT_WAKE) ?
                           PowerState.SystemState : PowerState.DeviceState);
    Stack->Parameters.Others.Argument4 = Context;
    Stack->DeviceObject = TopDeviceObject;
    IoSetNextIrpStackLocation(Irp);

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_POWER;
    Stack->MinorFunction = MinorFunction;
    if (MinorFunction == IRP_MN_WAIT_WAKE)
    {
        Stack->Parameters.WaitWake.PowerState = PowerState.SystemState;
        WakeRequest = ExAllocatePoolWithTag(NonPagedPool, sizeof(*WakeRequest), 'wPoP');
        if (!WakeRequest)
        {
            IoFreeIrp(Irp);
            ObDereferenceObject(TopDeviceObject);
            ObDereferenceObject(DeviceObject);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        WakeRequest->Irp = Irp;
        WakeRequest->DeviceObject = DeviceObject;
        WakeRequest->CompletionRoutine = CompletionFunction;
        CompletionContext = WakeRequest;
        KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
        if (IoGetDevObjExtension(DeviceObject)->ExtensionFlags & DOE_DELETE_PENDING)
        {
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
            ExFreePoolWithTag(WakeRequest, 'wPoP');
            IoFreeIrp(Irp);
            ObDereferenceObject(TopDeviceObject);
            ObDereferenceObject(DeviceObject);
            return STATUS_DELETE_PENDING;
        }
        InsertTailList(&PopWaitWakeRequests, &WakeRequest->ListEntry);
        KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    }
    else
    {
        Stack->Parameters.Power.Type = DevicePowerState;
        Stack->Parameters.Power.State = PowerState;
    }

    if (pIrp != NULL)
        *pIrp = Irp;

    IoSetCompletionRoutine(Irp, PopRequestPowerIrpCompletion, CompletionContext, TRUE, TRUE, TRUE);
    PoCallDriver(TopDeviceObject, Irp);

    /* Always return STATUS_PENDING. The completion routine
     * will call CompletionFunction and complete the Irp.
     */
    return STATUS_PENDING;
}

/*
 * @implemented
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
POWER_STATE
NTAPI
PoSetPowerState(_In_ PDEVICE_OBJECT DeviceObject,
                _In_ POWER_STATE_TYPE Type,
                _In_ POWER_STATE State)
{
    POWER_STATE PreviousState;
    KIRQL OldIrql;
    ULONG PowerFlags;

    ASSERT_IRQL_LESS_OR_EQUAL(DISPATCH_LEVEL);

    if (DeviceObject == NULL)
    {
        PreviousState.SystemState = PowerSystemUnspecified;
        PreviousState.DeviceState = PowerDeviceUnspecified;
        return PreviousState;
    }

    /*
     * The low nibble stores the last reported system state and the next
     * nibble stores the device state. Preserve the remaining extension flags.
     * Serialize the read/modify/write because drivers may report state
     * changes concurrently.
     */
    KeAcquireSpinLock(&PopDopeGlobalLock, &OldIrql);
    PowerFlags = DeviceObject->DeviceObjectExtension->PowerFlags;
    PreviousState.SystemState = (SYSTEM_POWER_STATE)(PowerFlags & 0x0F);
    PreviousState.DeviceState = (DEVICE_POWER_STATE)((PowerFlags >> 4) & 0x0F);

    switch (Type)
    {
        case SystemPowerState:
            if (State.SystemState >= PowerSystemUnspecified && State.SystemState < PowerSystemMaximum)
            {
                PowerFlags = (PowerFlags & ~0x0FUL) |
                             ((ULONG)State.SystemState & 0x0FUL);
            }
            break;

        case DevicePowerState:
            if (State.DeviceState >= PowerDeviceUnspecified && State.DeviceState < PowerDeviceMaximum)
            {
                PowerFlags = (PowerFlags & ~0xF0UL) |
                             (((ULONG)State.DeviceState & 0x0FUL) << 4);
            }
            break;

        default:
            break;
    }

    DeviceObject->DeviceObjectExtension->PowerFlags = PowerFlags;
    if (PopPhase0Initialized &&
        ((Type == SystemPowerState && State.SystemState >= PowerSystemUnspecified && State.SystemState < PowerSystemMaximum) ||
         (Type == DevicePowerState && State.DeviceState >= PowerDeviceUnspecified && State.DeviceState < PowerDeviceMaximum)))
    {
        PLIST_ENTRY Entry;
        PPOP_POWER_POLICY_REGISTRATION Registration;
        ULONG Value = Type == SystemPowerState ? (ULONG)State.SystemState : (ULONG)State.DeviceState;

        KeAcquireSpinLockAtDpcLevel(&PopPowerPolicyLock);
        for (Entry = PopPowerPolicyList.Flink; Entry != &PopPowerPolicyList; Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
            if (Registration->Type == PopPolicyRegistrationDevicePower &&
                Registration->u.PowerSetting.DeviceObject == DeviceObject &&
                Registration->u.PowerSetting.DeviceType == Type)
                PopPublishDevicePowerLocked(Registration, Value);
        }
        KeReleaseSpinLockFromDpcLevel(&PopPowerPolicyLock);
    }
    KeReleaseSpinLock(&PopDopeGlobalLock, OldIrql);

    return PreviousState;
}

/*
 * @unimplemented
 */
VOID
NTAPI
PoSetSystemState(_In_ EXECUTION_STATE Flags)
{
    UNIMPLEMENTED;
}

/*
 * NT 6.0 does not require drivers to start the next power IRP explicitly.
 */
VOID
NTAPI
PoStartNextPowerIrp(_In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Irp);
}

/*
 * @implemented
 */
VOID
NTAPI
PoUnregisterSystemState(_In_ PVOID StateHandle)
{
    PLIST_ENTRY Entry;
    PPOP_POWER_POLICY_REGISTRATION Registration;
    KIRQL OldIrql;

    PAGED_CODE();
    if (StateHandle == NULL || !PopPhase0Initialized)
        return;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    for (Entry = PopPowerPolicyList.Flink;
         Entry != &PopPowerPolicyList;
         Entry = Entry->Flink)
    {
        Registration = CONTAINING_RECORD(Entry, POP_POWER_POLICY_REGISTRATION, ListEntry);
        if ((PVOID)Registration == StateHandle &&
            Registration->Type == PopPolicyRegistrationSystemState)
        {
            RemoveEntryList(Entry);
            KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
            ExFreePoolWithTag(Registration, 'sPoP');
            return;
        }
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    DPRINT1("PoUnregisterSystemState: invalid registration handle %p\n", StateHandle);
}

/*
 * @unimplemented
 */
NTSTATUS
NTAPI
NtInitiatePowerAction(_In_ POWER_ACTION SystemAction,
                      _In_ SYSTEM_POWER_STATE MinSystemState,
                      _In_ ULONG Flags,
                      _In_ BOOLEAN Asynchronous)
{
    UNREFERENCED_PARAMETER(Asynchronous);
    return NtSetSystemPowerState(SystemAction, MinSystemState, Flags);
}

/* Drain an in-flight query before drivers enter low power. Keep requests
 * pending while suspended; the eventual resume queues a new observation. */
static VOID
PopPauseBatterySampling(VOID)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    ++PopPolicyPauseCount;
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
    KeWaitForSingleObject(&PopBatterySampleComplete, Executive, KernelMode,
                          FALSE, NULL);
}

static VOID
PopResumeBatterySampling(VOID)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&PopPowerPolicyLock, &OldIrql);
    ASSERT(PopPolicyPauseCount > 0);
    if (--PopPolicyPauseCount == 0 && PopPnpNotificationsInitialized)
    {
        PopPolicySampleRequested = TRUE;
        PopQueuePowerSettingWorker();
    }
    KeReleaseSpinLock(&PopPowerPolicyLock, OldIrql);
}

static NTSTATUS
PopRefreshBatteryPresence(VOID)
{
    PWSTR Interfaces = NULL;
    NTSTATUS Status;

    PAGED_CODE();
    Status = IoGetDeviceInterfaces(&GUID_DEVICE_BATTERY, NULL, 0, &Interfaces);
    if (NT_SUCCESS(Status))
    {
        PopCapabilities.SystemBatteriesPresent = Interfaces && *Interfaces != UNICODE_NULL;
        if (Interfaces)
            ExFreePool(Interfaces);
    }
    return Status;
}

static
NTSTATUS
PopQueryBatteryState(
    _Out_ PSYSTEM_BATTERY_STATE BatteryState)
{
    static const UNICODE_STRING CompBattDeviceName =
        RTL_CONSTANT_STRING(L"\\Device\\CompositeBattery");
    OBJECT_ATTRIBUTES ObjectAttributes = RTL_CONSTANT_OBJECT_ATTRIBUTES(
        &CompBattDeviceName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE);
    HANDLE CompBattHandle;
    IO_STATUS_BLOCK IoStatusBlock;
    BATTERY_QUERY_INFORMATION BatteryQueryInfo = {0};
    BATTERY_INFORMATION BatteryInfo = { 0 };
    BATTERY_STATUS BatteryStatus = {0};
    NTSTATUS Status;

    /* Open the CompositeBattery device */
    Status = ZwOpenFile(&CompBattHandle,
                        GENERIC_READ | SYNCHRONIZE,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open CompositeBattery device: Status: 0x%08lX\n", Status);
        return Status;
    }

    /* Query the battery tag */
    ULONG Wait = 0;
    Status = ZwDeviceIoControlFile(CompBattHandle,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatusBlock,
                                   IOCTL_BATTERY_QUERY_TAG,
                                   &Wait,
                                   sizeof(Wait),
                                   &BatteryQueryInfo.BatteryTag,
                                   sizeof(BatteryQueryInfo.BatteryTag));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to query battery tag: Status: 0x%08lX\n", Status);
        goto Exit;
    }
    if (IoStatusBlock.Information != sizeof(BatteryQueryInfo.BatteryTag) ||
        BatteryQueryInfo.BatteryTag == 0)
    {
        Status = STATUS_DEVICE_DATA_ERROR;
        goto Exit;
    }

    /* Query the battery information */
    BatteryQueryInfo.InformationLevel = BatteryInformation;
    Status = ZwDeviceIoControlFile(CompBattHandle,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatusBlock,
                                   IOCTL_BATTERY_QUERY_INFORMATION,
                                   &BatteryQueryInfo,
                                   sizeof(BatteryQueryInfo),
                                   &BatteryInfo,
                                   sizeof(BatteryInfo));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to query battery information: Status: 0x%08lX\n", Status);
        goto Exit;
    }
    if (IoStatusBlock.Information != sizeof(BatteryInfo))
    {
        Status = STATUS_DEVICE_DATA_ERROR;
        goto Exit;
    }

    /* Query the battery status */
    BATTERY_WAIT_STATUS BatteryWait = {0};
    BatteryWait.BatteryTag = BatteryQueryInfo.BatteryTag;
    BatteryWait.PowerState = 0xF ; // Wait for all power states
    BatteryWait.HighCapacity = MAXULONG;
    Status = ZwDeviceIoControlFile(CompBattHandle,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatusBlock,
                                   IOCTL_BATTERY_QUERY_STATUS,
                                   &BatteryWait,
                                   sizeof(BatteryWait),
                                   &BatteryStatus,
                                   sizeof(BatteryStatus));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to query battery status: Status: 0x%08lX\n", Status);
        goto Exit;
    }
    if (IoStatusBlock.Information != sizeof(BatteryStatus))
    {
        Status = STATUS_DEVICE_DATA_ERROR;
        goto Exit;
    }

    RtlZeroMemory(BatteryState, sizeof(*BatteryState));
    BatteryState->BatteryPresent = TRUE;
    BatteryState->AcOnLine = BooleanFlagOn(BatteryStatus.PowerState, BATTERY_POWER_ON_LINE);
    BatteryState->Charging = BooleanFlagOn(BatteryStatus.PowerState, BATTERY_CHARGING);
    BatteryState->Discharging = BooleanFlagOn(BatteryStatus.PowerState, BATTERY_DISCHARGING);
    BatteryState->MaxCapacity = BatteryInfo.FullChargedCapacity;
    BatteryState->RemainingCapacity = BatteryStatus.Capacity;
    BatteryState->Rate = BatteryStatus.Rate;
    if (BatteryState->Discharging && BatteryStatus.Rate < 0 &&
        BatteryStatus.Rate != (LONG)BATTERY_UNKNOWN_RATE &&
        BatteryState->RemainingCapacity != BATTERY_UNKNOWN_CAPACITY)
    {
        ULONGLONG Seconds = (3600ULL * BatteryState->RemainingCapacity) /
                            (ULONGLONG)(-(LONGLONG)BatteryStatus.Rate);
        BatteryState->EstimatedTime = (ULONG)min(Seconds, (ULONGLONG)MAXULONG);
    }
    else
    {
        BatteryState->EstimatedTime = 0;
    }

Exit:
    ZwClose(CompBattHandle);
    return Status;
}


/*
 * @unimplemented
 */
NTSTATUS
NTAPI
NtPowerInformation(_In_ POWER_INFORMATION_LEVEL PowerInformationLevel,
                   _In_reads_bytes_opt_(InputBufferLength) PVOID InputBuffer,
                   _In_ ULONG InputBufferLength,
                   _Out_writes_bytes_opt_(OutputBufferLength) PVOID OutputBuffer,
                   _In_ ULONG OutputBufferLength)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();

    PAGED_CODE();

    DPRINT("NtPowerInformation(PowerInformationLevel 0x%x, InputBuffer 0x%p, "
           "InputBufferLength 0x%x, OutputBuffer 0x%p, OutputBufferLength 0x%x)\n",
           PowerInformationLevel,
           InputBuffer, InputBufferLength,
           OutputBuffer, OutputBufferLength);

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(InputBuffer, InputBufferLength, 1);
            ProbeForWrite(OutputBuffer, OutputBufferLength, sizeof(ULONG));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    switch (PowerInformationLevel)
    {
        case SystemBatteryState:
        {
            SYSTEM_BATTERY_STATE BatteryState;

            if (InputBuffer != NULL)
                return STATUS_INVALID_PARAMETER;
            if (OutputBufferLength < sizeof(SYSTEM_BATTERY_STATE))
                return STATUS_BUFFER_TOO_SMALL;

            if (PopCapabilities.SystemBatteriesPresent)
            {
                /* Open the battery driver and query the battery state */
                Status = PopQueryBatteryState(&BatteryState);
                if (!NT_SUCCESS(Status))
                {
                    DPRINT1("Failed to query battery state: Status: 0x%08X\n", Status);
                    return Status;
                }
            }
            else
            {
                /* No batteries present, set defaults */
                RtlZeroMemory(&BatteryState, sizeof(BatteryState));
                BatteryState.AcOnLine = TRUE;
            }

            PopPublishBatteryState(&BatteryState);

            _SEH2_TRY
            {
                /* Copy the battery state to the output buffer */
                RtlCopyMemory(OutputBuffer, &BatteryState, sizeof(BatteryState));
                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case SystemPowerCapabilities:
        {
            PSYSTEM_POWER_CAPABILITIES PowerCapabilities = (PSYSTEM_POWER_CAPABILITIES)OutputBuffer;

            if (InputBuffer != NULL)
                return STATUS_INVALID_PARAMETER;
            if (OutputBufferLength < sizeof(SYSTEM_POWER_CAPABILITIES))
                return STATUS_BUFFER_TOO_SMALL;

            Status = PopQuerySystemPowerCapabilities();
            if (!NT_SUCCESS(Status))
                return Status;

            _SEH2_TRY
            {
                RtlCopyMemory(PowerCapabilities,
                              &PopCapabilities,
                              sizeof(SYSTEM_POWER_CAPABILITIES));

                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case ProcessorInformation:
        {
            PPROCESSOR_POWER_INFORMATION PowerInformation = (PPROCESSOR_POWER_INFORMATION)OutputBuffer;

            if (InputBuffer != NULL)
                return STATUS_INVALID_PARAMETER;
            if (OutputBufferLength < sizeof(PROCESSOR_POWER_INFORMATION))
                return STATUS_BUFFER_TOO_SMALL;

            /* FIXME: return structures for all processors */

            _SEH2_TRY
            {
                /* FIXME: some values are hardcoded */
                PowerInformation->Number = 0;
                PowerInformation->MaxMhz = 1000;
                PowerInformation->CurrentMhz = KeGetCurrentPrcb()->MHz;
                PowerInformation->MhzLimit = 1000;
                PowerInformation->MaxIdleState = 0;
                PowerInformation->CurrentIdleState = 0;

                Status = STATUS_SUCCESS;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        default:
            Status = STATUS_NOT_IMPLEMENTED;
            DPRINT1("PowerInformationLevel 0x%x is UNIMPLEMENTED! Have a nice day.\n",
                    PowerInformationLevel);
            break;
    }

    return Status;
}

NTSTATUS
NTAPI
NtGetDevicePowerState(_In_ HANDLE Device,
                      _Out_ PDEVICE_POWER_STATE PowerState)
{
    PDEVICE_OBJECT DeviceObject;
    DEVICE_POWER_STATE CurrentState;
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    KIRQL OldIrql;
    ULONG PowerFlags;
    NTSTATUS Status;

    PAGED_CODE();

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWrite(PowerState, sizeof(*PowerState), sizeof(UCHAR));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = ObReferenceObjectByHandle(Device,
                                       0,
                                       IoDeviceObjectType,
                                       PreviousMode,
                                       (PVOID *)&DeviceObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    KeAcquireSpinLock(&PopDopeGlobalLock, &OldIrql);
    PowerFlags = DeviceObject->DeviceObjectExtension->PowerFlags;
    KeReleaseSpinLock(&PopDopeGlobalLock, OldIrql);

    CurrentState = (DEVICE_POWER_STATE)((PowerFlags >> 4) & 0x0F);
    if (CurrentState >= PowerDeviceMaximum)
        CurrentState = PowerDeviceUnspecified;

    _SEH2_TRY
    {
        *PowerState = CurrentState;
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ObDereferenceObject(DeviceObject);
    return Status;
}

BOOLEAN
NTAPI
NtIsSystemResumeAutomatic(VOID)
{
    UNIMPLEMENTED;
    return FALSE;
}

NTSTATUS
NTAPI
NtRequestWakeupLatency(_In_ LATENCY_TIME Latency)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtSetThreadExecutionState(_In_ EXECUTION_STATE esFlags,
                          _Out_ EXECUTION_STATE *PreviousFlags)
{
    PKTHREAD Thread = KeGetCurrentThread();
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    EXECUTION_STATE PreviousState;
    PAGED_CODE();

    /* Validate flags */
    if (esFlags & ~(ES_CONTINUOUS |
                    ES_SYSTEM_REQUIRED |
                    ES_DISPLAY_REQUIRED |
                    ES_USER_PRESENT))
    {
        /* Reject unsupported execution-state bits, but accept all NT 5.x bits. */
        return STATUS_INVALID_PARAMETER;
    }

    /* Check for user parameters */
    if (PreviousMode != KernelMode)
    {
        /* Protect the probes */
        _SEH2_TRY
        {
            /* Check if the pointer is valid */
            ProbeForWriteUlong(PreviousFlags);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* It isn't -- fail */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Save the previous state, always masking in the continous flag */
    PreviousState = Thread->PowerState | ES_CONTINUOUS;

    /* Check if we need to update the power state */
    if (esFlags & ES_CONTINUOUS) Thread->PowerState = (UCHAR)esFlags;

    /* Protect the write back to user mode */
    _SEH2_TRY
    {
        /* Return the previous flags */
        *PreviousFlags = PreviousState;
    }
    _SEH2_EXCEPT(ExSystemExceptionFilter())
    {
        /* Something's wrong, fail */
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* All is good */
    return STATUS_SUCCESS;
}

/*
 * The system time stood still while the machine was off. Take the time of the
 * RTC, the same way as boot does.
 */
VOID
PopResyncSystemTimeAfterResume(VOID)
{
    TIME_FIELDS TimeFields;
    LARGE_INTEGER LocalTime, SystemTime, OldTime;

    if (!HalQueryRealTimeClock(&TimeFields) ||
        !RtlTimeFieldsToTime(&TimeFields, &LocalTime))
    {
        DPRINT1("Could not read the RTC after resume\n");
        PopRequestBatteryRefresh();
        return;
    }

#ifdef _M_IX86
    if (KiRc95IsNativeUefiBoot() && ExpRealTimeIsUniversal)
        SystemTime = LocalTime;
    else
#endif
        ExLocalTimeToSystemTime(&LocalTime, &SystemTime);
    KeSetSystemTime(&SystemTime, &OldTime, FALSE, NULL);
    PoNotifySystemTimeSet();
    PopRequestBatteryRefresh();
}

static NTSTATUS
PopSetSystemPowerActionInternal(_In_ POWER_ACTION SystemAction,
                      _In_ SYSTEM_POWER_STATE MinSystemState,
                      _In_ ULONG Flags)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    POP_POWER_ACTION Action = {0};
    NTSTATUS Status;
    ULONG Dummy;
    BOOLEAN LegacyHibernate = FALSE;
    BOOLEAN HiberAppsNotified = FALSE, HiberServicesNotified = FALSE;
    WIN32_POWERSTATE_PARAMETERS HiberParameters = {0};
#if defined(_M_IX86)
    ULONG HiberGeneration = 0;
    BOOLEAN HiberPollingHeld = FALSE;
#endif

    /* Check for invalid parameter combinations */
    if ((MinSystemState >= PowerSystemMaximum) ||
        (MinSystemState <= PowerSystemUnspecified) ||
        (SystemAction > PowerActionWarmEject) ||
        (SystemAction < PowerActionReserved) ||
        (Flags & ~(POWER_ACTION_QUERY_ALLOWED  |
                   POWER_ACTION_UI_ALLOWED     |
                   POWER_ACTION_OVERRIDE_APPS  |
                   POWER_ACTION_LIGHTEST_FIRST |
                   POWER_ACTION_LOCK_CONSOLE   |
                   POWER_ACTION_DISABLE_WAKES  |
                   POWER_ACTION_CRITICAL)))
    {
        DPRINT1("NtSetSystemPowerState: Bad parameters!\n");
        DPRINT1("                       SystemAction: 0x%x\n", SystemAction);
        DPRINT1("                       MinSystemState: 0x%x\n", MinSystemState);
        DPRINT1("                       Flags: 0x%x\n", Flags);
        return STATUS_INVALID_PARAMETER;
    }

    if (SystemAction == PowerActionSleep &&
        (MinSystemState < PowerSystemSleeping1 ||
         MinSystemState > PowerSystemSleeping3))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Check for user caller */
    if (PreviousMode != KernelMode)
    {
        /* Check for shutdown permission */
        if (!SeSinglePrivilegeCheck(SeShutdownPrivilege, PreviousMode))
        {
            /* Not granted */
            DPRINT1("ERROR: Privilege not held for shutdown\n");
            return STATUS_PRIVILEGE_NOT_HELD;
        }

        /* Do it as a kernel-mode caller for consistency with system state */
        return ZwSetSystemPowerState(SystemAction, MinSystemState, Flags);
    }

    if (SystemAction == PowerActionSleep)
    {
        Status = PopQuerySystemPowerCapabilities();
        if (!NT_SUCCESS(Status))
            return Status;

        if ((MinSystemState == PowerSystemSleeping1 &&
             !PopCapabilities.SystemS1) ||
            (MinSystemState == PowerSystemSleeping2 &&
             !PopCapabilities.SystemS2) ||
            (MinSystemState == PowerSystemSleeping3 &&
             !PopCapabilities.SystemS3))
        {
            return STATUS_NOT_SUPPORTED;
        }
    }

    /* Fail before anything is flushed, disabled or announced. */
    if (SystemAction == PowerActionHibernate)
    {
        if (!PopHiberIsSupported())
            return STATUS_NOT_SUPPORTED;

        if (!PopAcpiPresent)
        {
#if defined(_M_IX86)
            Status = PopGetLegacySleepGeneration(NTAPM_CAP_HIBERNATE,
                                                 &HiberGeneration);
            if (!NT_SUCCESS(Status))
                return Status;
            LegacyHibernate = TRUE;
#else
            return STATUS_NOT_SUPPORTED;
#endif
        }
    }

    if ((SystemAction == PowerActionSleep || SystemAction == PowerActionHibernate) &&
        PopStateCallout != NULL)
    {
        WIN32_POWERSTATE_PARAMETERS Parameters = {0};

        Parameters.SystemAction = SystemAction;
        Parameters.MinSystemState = MinSystemState;
        Parameters.Flags = Flags;
        Parameters.PowerStateTask = PowerState_QueryApps;
        Status = PopStateCallout(&Parameters);
        if (!NT_SUCCESS(Status))
        {
            Parameters.PowerStateTask = PowerState_QueryAppsFailed;
            (VOID)PopStateCallout(&Parameters);
            return Status;
        }

        Parameters.PowerStateTask = PowerState_QueryServices;
        Status = PopStateCallout(&Parameters);
        if (!NT_SUCCESS(Status))
        {
            Parameters.PowerStateTask = PowerState_QueryAppsFailed;
            (VOID)PopStateCallout(&Parameters);
            Parameters.PowerStateTask = PowerState_QueryServicesFailed;
            (VOID)PopStateCallout(&Parameters);
            return Status;
        }
    }

    if (SystemAction == PowerActionSleep || SystemAction == PowerActionHibernate)
        PoSetSystemWakeDevice(NULL);

    PopPauseBatterySampling();

    /* Read policy settings (partial shutdown vs. full shutdown) */
    if (SystemAction == PowerActionShutdown) PopReadShutdownPolicy();

    /* Disable lazy flushing of registry */
    DPRINT("Stopping lazy flush\n");
    CmSetLazyFlushState(FALSE);

    /* Setup the power action */
    Action.Action = SystemAction;
    Action.Flags = Flags;
    Action.SystemState = MinSystemState;

    /* Notify callbacks */
    DPRINT("Notifying callbacks\n");
    ExNotifyCallback(PowerStateCallback, (PVOID)3, NULL);

    /* Swap in any worker thread stacks */
    DPRINT("Swapping worker threads\n");
    ExSwapinWorkerThreads(FALSE);

    /* Make our action global */
    PopAction = Action;

    /* Hibernation uses the same app/service suspend protocol as sleep.
     * Publish the attempt flags before callbacks so failures also unwind. */
    if (SystemAction == PowerActionHibernate && PopStateCallout != NULL)
    {
        HiberParameters.SystemAction = SystemAction;
        HiberParameters.MinSystemState = PowerSystemHibernate;
        HiberParameters.Flags = Flags;
        HiberAppsNotified = TRUE;
        HiberParameters.PowerStateTask = PowerState_SuspendApps;
        Status = PopStateCallout(&HiberParameters);
        if (!NT_SUCCESS(Status))
            goto Exit;
        HiberServicesNotified = TRUE;
        HiberParameters.PowerStateTask = PowerState_SuspendServices;
        Status = PopStateCallout(&HiberParameters);
        if (!NT_SUCCESS(Status))
            goto Exit;
    }

    /* Start power loop */
    Status = STATUS_CANCELLED;
    while (TRUE)
    {
        /* Break out if there's nothing to do */
        if (Action.Action == PowerActionNone) break;

        /* Check for first-pass or restart */
        if (Status == STATUS_CANCELLED)
        {
            /* Check for shutdown action */
            if ((PopAction.Action == PowerActionShutdown) ||
                (PopAction.Action == PowerActionShutdownReset) ||
                (PopAction.Action == PowerActionShutdownOff))
            {
                /* Set the action */
                PopAction.Shutdown = TRUE;
            }

            /* Now we are good to go */
            Status = STATUS_SUCCESS;
        }

        /* Check if we're still in an invalid status */
        if (!NT_SUCCESS(Status)) break;

        /* Flush all volumes and the registry */
        DPRINT("Flushing volumes\n");
        PopFlushVolumes(PopAction.Shutdown);

#ifndef NEWCC
        /* Flush dirty cache pages */
        /* XXX: Is that still mandatory? As now we'll wait on lazy writer to complete? */
        CcRosFlushDirtyPages(MAXULONG, &Dummy, TRUE, FALSE);
        DPRINT("Cache flushed %lu pages\n", Dummy);
#else
        Dummy = 0;
#endif

        /* Set IRP for drivers */
        PopAction.IrpMinor = IRP_MN_SET_POWER;
        if (PopAction.Action == PowerActionHibernate)
        {
#if defined(_M_IX86)
            if (LegacyHibernate)
            {
                Status = PopInvokeLegacySleep(NTAPM_OP_HIBER_PREPARE,
                                             HiberGeneration);
                if (!NT_SUCCESS(Status))
                    break;
                HiberPollingHeld = TRUE;
            }
#endif
            Status = PopHiberOpenFile(0);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Could not open the hibernation file: 0x%lx\n", Status);
                break;
            }

            /*
             * Do not leave an older image marked complete if this attempt
             * fails before the serializer initializes a new header.
             */
            Status = PopHiberInvalidateCommittedImage(PopHiberContext);
            if (!NT_SUCCESS(Status))
            {
                PopHiberCloseFile();
                break;
            }

            /*
             * First run the S4 device transition as a preparation pass.
             * Drivers register PO_MEM_DISCARD ranges while handling this
             * transition; the preparation helper restores working devices
             * without invoking firmware, leaving the dump stack available for
             * writing the image. Keep the second S4 transition below: that is
             * the actual power-off attempt after the image is complete.
             */
#if defined(_M_IX86)
            if (LegacyHibernate)
                Status = PopLegacyHibernateDevices(TRUE, HiberGeneration);
            else
#endif
                Status = PopPrepareHibernateDevices();
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Could not prepare devices for hibernation: 0x%lx\n",
                        Status);
                PopHiberCloseFile();
                break;
            }

            Status = PopHiberSystemHandler(PopHiberContext, LegacyHibernate);
            if (!NT_SUCCESS(Status) && !PopHiberContext->ResumeFlag)
            {
                /*
                 * A failure after the header was committed (the final flush,
                 * for one) must not leave a resumable image behind.
                 */
                if (PopHiberContext->ImageHeader.Flags &
                    HIBERFILE_FLAG_IMAGE_COMPLETE)
                {
                    NTSTATUS InvalidateStatus;

                    InvalidateStatus = PopHiberInvalidateCommittedImage(PopHiberContext);
                    if (!NT_SUCCESS(InvalidateStatus))
                        DPRINT1("Could not invalidate a failed hibernation image: 0x%08lx\n",
                                InvalidateStatus);
                }

                PopHiberCloseFile();
                break;
            }

            if (PopHiberContext->ResumeFlag)
            {
                NTSTATUS InvalidateStatus;
                NTSTATUS ProcessorStatus = Status;
                BOOLEAN DeviceRestoreSucceeded;

                PopHiberContext->ResumeFlag = 0;
                PopResyncSystemTimeAfterResume();
#if defined(_M_IX86)
                if (LegacyHibernate)
                    Status = PopRestoreDevices(PowerActionHibernate, NULL);
                else
#endif
                    Status = PopSetSystemPowerState(PowerSystemWorking,
                                                    PowerActionHibernate);
                DeviceRestoreSucceeded = NT_SUCCESS(Status);
                if (!NT_SUCCESS(ProcessorStatus))
                    Status = ProcessorStatus;

                InvalidateStatus =
                    PopHiberInvalidateCommittedImage(PopHiberContext);
                if (!NT_SUCCESS(InvalidateStatus))
                {
                    DPRINT1("Could not invalidate the resumed hibernation image: 0x%lx\n",
                            InvalidateStatus);
                    if (NT_SUCCESS(Status))
                        Status = InvalidateStatus;
                }

                PopHiberCloseFile();

#if defined(_M_IX86)
                if (LegacyHibernate)
                {
                    NTSTATUS FirmwareStatus;

                    FirmwareStatus = PopInvokeLegacySleep(NTAPM_OP_HIBER_RESUME,
                                                         HiberGeneration);
                    HiberPollingHeld = FALSE;
                    if (!NT_SUCCESS(FirmwareStatus))
                    {
                        DPRINT1("APM hibernation firmware resume failed: 0x%08lx\n",
                                FirmwareStatus);
                        if (NT_SUCCESS(Status))
                            Status = FirmwareStatus;
                    }
                }
#endif

                /*
                 * Relinquish boot-video ownership only after device power
                 * restoration and hibernation-file cleanup have completed.
                 * Keep VIDEOPRT's registered reset callback intact so the
                 * resumed WIN32K display stack can reclaim the adapter.
                 */
                if (DeviceRestoreSucceeded)
                    InbvSetDisplayOwnership(FALSE);

                break;
            }

            if (!(PopHiberContext->ImageHeader.Flags &
                  HIBERFILE_FLAG_IMAGE_COMPLETE))
            {
                DPRINT1("Hibernation image is incomplete; refusing to power off\n");
                Status = STATUS_NOT_SUPPORTED;
                PopHiberCloseFile();
                break;
            }

            DPRINT("Entering system hibernation state\n");
#if defined(_M_IX86)
            if (LegacyHibernate)
                Status = PopLegacyHibernateDevices(FALSE, HiberGeneration);
            else
#endif
                Status = PopSetSystemPowerState(PowerSystemHibernate,
                                                PowerActionHibernate);

            /*
             * Without a power-off device PopHiberFinished asks the user to
             * switch the machine off by hand, and never returns. That has to
             * happen while the image is still valid: invalidating it first
             * would leave nothing to resume from.
             */
            if (!LegacyHibernate && Status == STATUS_DEVICE_DOES_NOT_EXIST)
                (VOID)PopHiberFinished(Status);

            /* Reaching this point means the system did not remain in S4. */
            if (NT_SUCCESS(Status))
                Status = STATUS_UNSUCCESSFUL;
            {
                NTSTATUS InvalidateStatus;

                InvalidateStatus = PopHiberInvalidateCommittedImage(PopHiberContext);
                if (!NT_SUCCESS(InvalidateStatus))
                {
                    DPRINT1("Could not invalidate the hibernation image: 0x%lx\n",
                            InvalidateStatus);
                    if (NT_SUCCESS(Status))
                        Status = InvalidateStatus;
                }
            }

            if (!LegacyHibernate)
                Status = PopHiberFinished(Status);
            PopHiberCloseFile();
            break;
        }

        if (PopAction.Action == PowerActionSleep)
        {
            Status = PoSleepSystem(PopAction.SystemState);
            break;
        }

        if (PopAction.Shutdown)
        {
            DPRINT("Queueing shutdown thread\n");
            /* Check if we are running in the system context */
            if (PsGetCurrentProcess() != PsInitialSystemProcess)
            {
                /* We're not, so use a worker thread for shutdown */
                ExInitializeWorkItem(&PopShutdownWorkItem,
                                     &PopGracefulShutdown,
                                     NULL);

                ExQueueWorkItem(&PopShutdownWorkItem, CriticalWorkQueue);

                /* Spend us -- when we wake up, the system is good to go down */
                KeSuspendThread(KeGetCurrentThread());
                Status = STATUS_SYSTEM_SHUTDOWN;
                goto Exit;

            }
            else
            {
                /* Do the shutdown inline */
                PopGracefulShutdown(NULL);
            }
        }

        /* You should not have made it this far */
        // ASSERTMSG("System is still up and running?!\n", FALSE);
        DPRINT1("System is still up and running, you may not have chosen a yet supported power option: %u\n", PopAction.Action);
        break;
    }

Exit:
#if defined(_M_IX86)
    if (HiberPollingHeld)
    {
        NTSTATUS PollStatus;

        PollStatus = PopInvokeLegacySleep(PowerSystemWorking, HiberGeneration);
        if (NT_SUCCESS(Status))
            Status = PollStatus;
    }
#endif
    if (SystemAction == PowerActionHibernate)
    {
        /*
         * Driver ranges are scoped to one hibernation attempt. Clear them on
         * every exit (including file-open, serialization, resume and power
         * transition failures) so a later attempt cannot discard stale PFNs.
         */
        PopHiberFreeRanges(PopHiberContext);
    }

    if (SystemAction == PowerActionSleep ||
        SystemAction == PowerActionHibernate)
    {
        /* Sleeping or hibernating temporarily disables lazy registry flushing. */
        CmSetLazyFlushState(TRUE);
    }

    PopResumeBatterySampling();

    if (SystemAction == PowerActionHibernate && PopStateCallout != NULL)
    {
        NTSTATUS NotifyStatus;
        if (HiberServicesNotified)
        {
            HiberParameters.PowerStateTask = PowerState_ResumeServices;
            NotifyStatus = PopStateCallout(&HiberParameters);
            if (NT_SUCCESS(Status))
                Status = NotifyStatus;
        }
        if (HiberAppsNotified)
        {
            HiberParameters.PowerStateTask = PowerState_ResumeApps;
            NotifyStatus = PopStateCallout(&HiberParameters);
            if (NT_SUCCESS(Status))
                Status = NotifyStatus;
        }
    }

    /* We're done, return */
    return Status;
}

/* Serialize the entire kernel-mode transition, including the image handle
 * and global PopAction. User entry re-enters through Zw after privilege
 * checks, so only the kernel-mode invocation owns this gate. */
static volatile LONG PopSystemPowerActionBusy;

NTSTATUS
PopSetSystemPowerAction(
    _In_ POWER_ACTION SystemAction,
    _In_ SYSTEM_POWER_STATE MinSystemState,
    _In_ ULONG Flags)
{
    NTSTATUS Status;
    if (KeGetPreviousMode() != KernelMode)
        return PopSetSystemPowerActionInternal(SystemAction, MinSystemState, Flags);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchange(&PopSystemPowerActionBusy, 1, 0))
        return STATUS_DEVICE_BUSY;
    Status = PopSetSystemPowerActionInternal(SystemAction, MinSystemState, Flags);
    InterlockedExchange(&PopSystemPowerActionBusy, 0);
    return Status;
}

#if defined(_M_IX86)
/*
 * The legacy provider needs the complete system action serialized, including
 * app/service queries and volume flushing, not just the device traversal.
 * The firmware event worker reserves this gate before it queues the action.
 */
static volatile LONG PopLegacyPowerActionBusy;

BOOLEAN
PopTryAcquireLegacyPowerAction(VOID)
{
    return InterlockedCompareExchange(&PopLegacyPowerActionBusy, 1, 0) == 0;
}

VOID
PopReleaseLegacyPowerAction(VOID)
{
    InterlockedExchange(&PopLegacyPowerActionBusy, 0);
}

NTSTATUS
PopPerformLegacySleepRequest(
    _In_ SYSTEM_POWER_STATE SystemState)
{
    ASSERT(KeGetPreviousMode() == KernelMode);
    return PopSetSystemPowerAction(PowerActionSleep, SystemState,
                                   POWER_ACTION_QUERY_ALLOWED);
}
#endif

NTSTATUS
NTAPI
NtSetSystemPowerState(
    _In_ POWER_ACTION SystemAction,
    _In_ SYSTEM_POWER_STATE MinSystemState,
    _In_ ULONG Flags)
{
#if defined(_M_IX86)
    NTSTATUS Status;

    /*
     * User requests enter again through Zw after the privilege check. Do not
     * take the gate until that kernel-mode entry or it would reject itself.
     */
    if (!PopAcpiPresent && KeGetPreviousMode() == KernelMode)
    {
        if (!PopTryAcquireLegacyPowerAction())
            return STATUS_DEVICE_BUSY;

        Status = PopSetSystemPowerAction(SystemAction, MinSystemState, Flags);
        PopReleaseLegacyPowerAction();
        return Status;
    }
#endif
    return PopSetSystemPowerAction(SystemAction, MinSystemState, Flags);
}
