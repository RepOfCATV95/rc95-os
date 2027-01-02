/*
 * PROJECT:         CATV 95 Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/po/poshtdwn.c
 * PURPOSE:         Power Manager Shutdown Code
 * COPYRIGHT:       Copyright 2008-2011 ReactOS Portable Systems Group
 *                  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#ifdef NEWCC
#include <cache/newcc.h>
#endif

#define NDEBUG
#include <debug.h>

#include "inbv/logo.h"
#if defined(_M_IX86)
#include <reactos/drivers/apm/ntapmif.h>
#endif

/* GLOBALS *******************************************************************/

ULONG PopShutdownPowerOffPolicy;
KEVENT PopShutdownEvent;
PPOP_SHUTDOWN_WAIT_ENTRY PopShutdownThreadList;
LIST_ENTRY PopShutdownQueue;
KGUARDED_MUTEX PopShutdownListMutex;
BOOLEAN PopShutdownListAvailable;

#if defined(_M_IX86)
static KMUTEX PopLegacyPowerOffMutex;
static PDEVICE_OBJECT PopLegacyPowerOffDevice;
static PNTAPM_POWER_OFF_ROUTINE PopLegacyPowerOffRoutine;
static PNTAPM_SLEEP_ROUTINE PopLegacySleepRoutine;

/*
 * Separate from the provider mutex: the BIOS worker may queue or poll while
 * the power manager holds that mutex waiting for a firmware response.
 */
static KSPIN_LOCK PopLegacyRequestLock;
/* Generation protects all multi-stage operations from provider replacement. */
static ULONG PopLegacyProviderGeneration;
static PDEVICE_OBJECT PopLegacyRequestProvider;
static ULONG PopLegacySleepCapabilities;
static BOOLEAN PopLegacyRequestActive;
static BOOLEAN PopLegacyRequestComplete;
static NTSTATUS PopLegacyRequestStatus;

typedef struct _POP_LEGACY_SLEEP_REQUEST
{
    WORK_QUEUE_ITEM WorkItem;
    SYSTEM_POWER_STATE SystemState;
    ULONG Generation;
    ULONG RequiredCapability;
} POP_LEGACY_SLEEP_REQUEST, *PPOP_LEGACY_SLEEP_REQUEST;

typedef struct _POP_LEGACY_TIME_REQUEST
{
    WORK_QUEUE_ITEM WorkItem;
    ULONG Generation;
} POP_LEGACY_TIME_REQUEST, *PPOP_LEGACY_TIME_REQUEST;
#endif


/* PRIVATE FUNCTIONS *********************************************************/

VOID
NTAPI
PopInitShutdownList(VOID)
{
    PAGED_CODE();

    /* Initialize the global shutdown event */
    KeInitializeEvent(&PopShutdownEvent, NotificationEvent, FALSE);

    /* Initialize the shutdown lists */
    PopShutdownThreadList = NULL;
    InitializeListHead(&PopShutdownQueue);

    /* Initialize the shutdown list lock */
    KeInitializeGuardedMutex(&PopShutdownListMutex);

#if defined(_M_IX86)
    KeInitializeMutex(&PopLegacyPowerOffMutex, 0);
    KeInitializeSpinLock(&PopLegacyRequestLock);
#endif

    /* The list is available now */
    PopShutdownListAvailable = TRUE;
}

NTSTATUS
NTAPI
PoRequestShutdownWait(
    _In_ PETHREAD Thread)
{
    PPOP_SHUTDOWN_WAIT_ENTRY ShutDownWaitEntry;
    NTSTATUS Status;
    PAGED_CODE();

    /* Allocate a new shutdown wait entry */
    ShutDownWaitEntry = ExAllocatePoolWithTag(PagedPool, sizeof(*ShutDownWaitEntry), 'LSoP');
    if (ShutDownWaitEntry == NULL)
    {
        return STATUS_NO_MEMORY;
    }

    /* Reference the thread and save it in the wait entry */
    ObReferenceObject(Thread);
    ShutDownWaitEntry->Thread = Thread;

    /* Acquire the shutdown list lock */
    KeAcquireGuardedMutex(&PopShutdownListMutex);

    /* Check if the list is still available */
    if (PopShutdownListAvailable)
    {
        /* Insert the item in the list */
        ShutDownWaitEntry->NextEntry = PopShutdownThreadList;
        PopShutdownThreadList = ShutDownWaitEntry;

        /* We are successful */
        Status = STATUS_SUCCESS;
    }
    else
    {
        /* We cannot proceed, cleanup and return failure */
        ObDereferenceObject(Thread);
        ExFreePoolWithTag(ShutDownWaitEntry, 'LSoP');
        Status = STATUS_UNSUCCESSFUL;
    }

    /* Release the list lock */
    KeReleaseGuardedMutex(&PopShutdownListMutex);

    /* Return the status */
    return Status;
}

VOID
NTAPI
PopProcessShutDownLists(VOID)
{
    PPOP_SHUTDOWN_WAIT_ENTRY ShutDownWaitEntry;
    PWORK_QUEUE_ITEM WorkItem;
    PLIST_ENTRY ListEntry;

    /* First signal the shutdown event */
    KeSetEvent(&PopShutdownEvent, IO_NO_INCREMENT, FALSE);

    /* Acquire the shutdown list lock */
    KeAcquireGuardedMutex(&PopShutdownListMutex);

    /* Block any further attempts to register a shutdown event */
    PopShutdownListAvailable = FALSE;

    /* Release the list lock, since we are exclusively using the lists now */
    KeReleaseGuardedMutex(&PopShutdownListMutex);

    /* Process the shutdown queue */
    while (!IsListEmpty(&PopShutdownQueue))
    {
        /* Get the head entry */
        ListEntry = RemoveHeadList(&PopShutdownQueue);
        WorkItem = CONTAINING_RECORD(ListEntry, WORK_QUEUE_ITEM, List);

        /* Call the shutdown worker routine */
        WorkItem->WorkerRoutine(WorkItem->Parameter);
    }

    /* Now process the shutdown thread list */
    while (PopShutdownThreadList != NULL)
    {
        /* Get the top entry and remove it from the list */
        ShutDownWaitEntry = PopShutdownThreadList;
        PopShutdownThreadList = PopShutdownThreadList->NextEntry;

        /* Wait for the thread to finish and dereference it */
        KeWaitForSingleObject(ShutDownWaitEntry->Thread, 0, 0, 0, 0);
        ObDereferenceObject(ShutDownWaitEntry->Thread);

        /* Finally free the entry */
        ExFreePoolWithTag(ShutDownWaitEntry, 'LSoP');
    }
}

VOID
NTAPI
PopShutdownHandler(VOID)
{
    PKPRCB aPRCB = KeGetCurrentPrcb();

    /* Stop all interrupts */
    KeRaiseIrqlToDpcLevel();
    _disable();
    if (aPRCB->Number == 0)
    {
        UCHAR PBColor;
        PUCHAR Logo1, Logo2;

        /* Assign a background color */
        PBColor = BV_COLOR_DARK_GRAY;

        /* Display the shutdown screen only if boot video is installed */
        if (InbvBootDriverInstalled)
        {
            /* Yes we do, cleanup for shutdown screen*/
            if (!InbvCheckDisplayOwnership()) InbvAcquireDisplayOwnership();
            InbvResetDisplay();
            InbvSolidColorFill(0,0,SCREEN_WIDTH-1,SCREEN_HEIGHT-1,PBColor);
            InbvEnableDisplayString(TRUE);
            InbvSetScrollRegion(0,0,SCREEN_WIDTH-1,SCREEN_HEIGHT-1);

            Logo1 = InbvGetResourceAddress(IDB_SHUTDOWN_MSG);
            if (SharedUserData->NtProductType == NtProductWinNt)
            {
                /* Professional */
                Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_PRO);
            }
            else
            {
                /* Server */
                Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_SERVER);
            }

            if ((Logo1) && (Logo2))
            {
                InbvBitBlt(Logo1, VID_SHUTDOWN_MSG_LEFT, VID_SHUTDOWN_MSG_TOP);
                InbvBitBlt(Logo2, VID_SHUTDOWN_LOGO_LEFT, VID_SHUTDOWN_LOGO_TOP);
            }
        }
        else
        {
            ULONG i;

            for (i = 0; i < 25; ++i) InbvDisplayString("\r\n");
            InbvDisplayString("                       ");
            InbvDisplayString("The system may be powered off now.\r\n");
        }
    }

    /* Done, hang the system */
    for (;;)
    {
        HalHaltSystem();
    }
}

#if defined(_M_IX86)
NTSTATUS
NTAPI
PoRegisterLegacyPowerOff(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PNTAPM_POWER_OFF_ROUTINE Routine)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!DeviceObject || !Routine)
        return STATUS_INVALID_PARAMETER;
    if (!PopIsLegacyApmAllowed())
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    if (PopLegacyPowerOffDevice)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        KIRQL Irql;

        ObReferenceObject(DeviceObject);
        KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
        if (++PopLegacyProviderGeneration == 0)
            ++PopLegacyProviderGeneration;
        PopLegacyPowerOffDevice = DeviceObject;
        KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
        PopLegacyPowerOffRoutine = Routine;
    }
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
    return Status;
}

NTSTATUS
NTAPI
PoRegisterLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Capabilities,
    _In_ PNTAPM_SLEEP_ROUTINE Routine)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!DeviceObject || !Routine ||
        (Capabilities & ~(NTAPM_CAP_STANDBY | NTAPM_CAP_SUSPEND | NTAPM_CAP_HIBERNATE |
                          NTAPM_CAP_RTC_STANDBY | NTAPM_CAP_RTC_SUSPEND)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!PopIsLegacyApmAllowed())
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    if (DeviceObject != PopLegacyPowerOffDevice)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (PopLegacySleepRoutine)
        Status = STATUS_DEVICE_BUSY;
    else
    {
        KIRQL Irql;

        KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
        /* A retired provider's queued work must not sleep a new provider. */
        if (PopLegacyRequestActive)
            Status = STATUS_DEVICE_BUSY;
        else
        {
            PopLegacySleepRoutine = Routine;
            PopLegacyRequestProvider = DeviceObject;
            PopLegacySleepCapabilities = Capabilities;
        }
        KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
    }
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
    return Status;
}

/*
 * May be called by the firmware thread even while the provider mutex is
 * held by a synchronous sleep callback. Zero withdraws all sleep states,
 * but leaves the provider callable for polling release and future updates.
 */
NTSTATUS
NTAPI
PoUpdateLegacySleepCapabilities(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Capabilities)
{
    KIRQL Irql;
    NTSTATUS Status;

    PAGED_CODE();
    if (!DeviceObject ||
        (Capabilities & ~(NTAPM_CAP_STANDBY | NTAPM_CAP_SUSPEND | NTAPM_CAP_HIBERNATE |
                          NTAPM_CAP_RTC_STANDBY | NTAPM_CAP_RTC_SUSPEND)))
        return STATUS_INVALID_PARAMETER;

    if (!PopIsLegacyApmAllowed())
        return STATUS_NOT_SUPPORTED;

    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (DeviceObject != PopLegacyRequestProvider)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else
    {
        PopLegacySleepCapabilities = Capabilities;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
    return Status;
}

ULONG
PopQueryLegacyPowerCapabilities(VOID)
{
    ULONG Capabilities = 0;
    KIRQL Irql;

    PAGED_CODE();
    if (!PopIsLegacyApmAllowed())
        return 0;

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    if (PopLegacyPowerOffDevice && PopLegacyPowerOffRoutine)
    {
        KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
        Capabilities = NTAPM_CAP_POWER_OFF | PopLegacySleepCapabilities;
        KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
    }
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
    return Capabilities;
}

/*
 * Capture the provider identity before any device query or polling hold.
 * PnP may unregister without waiting for the full system power transition.
 */
NTSTATUS
PopGetLegacySleepGeneration(
    _In_ ULONG Required,
    _Out_ PULONG Generation)
{
    KIRQL Irql;
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    PAGED_CODE();
    *Generation = 0;
    if (!PopIsLegacyApmAllowed())
        return Status;

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (PopLegacyPowerOffDevice && PopLegacySleepRoutine &&
        (PopLegacySleepCapabilities & Required) == Required)
    {
        *Generation = PopLegacyProviderGeneration;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
    return Status;
}

NTSTATUS
PopInvokeLegacySleep(
    _In_ ULONG Operation,
    _In_ ULONG Generation)
{
    NTSTATUS Status = STATUS_NOT_SUPPORTED;
    ULONG Required;
    KIRQL Irql;
    BOOLEAN Supported;

    PAGED_CODE();
    if (!PopIsLegacyApmAllowed())
        return Status;

    switch (Operation & ~NTAPM_OP_NO_WAKE)
    {
        case PowerSystemSleeping1:
            Required = NTAPM_CAP_STANDBY;
            break;
        case PowerSystemSleeping2:
            Required = NTAPM_CAP_SUSPEND;
            break;
        case NTAPM_OP_HIBER_PREPARE:
        case PowerSystemHibernate:
            Required = NTAPM_CAP_HIBERNATE;
            break;
        case NTAPM_OP_HIBER_RESUME:
        case PowerSystemUnspecified: /* Prepare: pause firmware polling. */
        case PowerSystemWorking:
            Required = 0;
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    Supported = (!Required || (PopLegacySleepCapabilities & Required));
    if (!Generation || Generation != PopLegacyProviderGeneration ||
        !PopLegacyPowerOffDevice)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

    if (Status != STATUS_DEVICE_NOT_CONNECTED && PopLegacySleepRoutine && Supported)
        Status = PopLegacySleepRoutine(PopLegacyPowerOffDevice, Operation);
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
    return Status;
}

/*
 * Runs independently of the BIOS worker. Query-app/service callbacks and
 * device power IRPs may block; neither the provider mutex nor the request
 * spin lock may be held across the transition.
 */
static
VOID
NTAPI
PopLegacySleepWorker(
    _In_ PVOID Parameter)
{
    PPOP_LEGACY_SLEEP_REQUEST Request = Parameter;
    KIRQL Irql;
    BOOLEAN Present, Supported;
    NTSTATUS Status = STATUS_DEVICE_NOT_CONNECTED;

    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    Present = PopLegacyRequestProvider &&
              Request->Generation == PopLegacyProviderGeneration;
    Supported = (PopLegacySleepCapabilities & Request->RequiredCapability) ==
                Request->RequiredCapability;
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

    if (Present)
    {
        if (Supported && PopIsLegacyApmAllowed() &&
            !KeReadStateEvent(&PopShutdownEvent))
            Status = PopPerformLegacySleepRequest(Request->SystemState);
        else
            Status = STATUS_NOT_SUPPORTED;
    }

    /* The policy action is synchronous; never publish its pending sentinel. */
    if (Status == STATUS_PENDING)
        Status = STATUS_UNSUCCESSFUL;

    ExFreePoolWithTag(Request, 'qPoP');

    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (PopLegacyRequestProvider)
    {
        PopLegacyRequestStatus = Status;
        PopLegacyRequestComplete = TRUE;
    }
    else
    {
        /* Stop/remove does not wait for policy work or device traversal. */
        PopLegacyRequestActive = FALSE;
        PopLegacyRequestComplete = FALSE;
    }
    PopReleaseLegacyPowerAction();
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
}

NTSTATUS
NTAPI
PoQueueLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ SYSTEM_POWER_STATE SystemState)
{
    PPOP_LEGACY_SLEEP_REQUEST Request;
    ULONG Required;
    KIRQL Irql;
    NTSTATUS Status;

    PAGED_CODE();
    if (SystemState == PowerSystemSleeping1)
        Required = NTAPM_CAP_STANDBY;
    else if (SystemState == PowerSystemSleeping2)
        Required = NTAPM_CAP_SUSPEND;
    else
        return STATUS_INVALID_PARAMETER;

    if (!PopIsLegacyApmAllowed() || KeReadStateEvent(&PopShutdownEvent))
        return STATUS_NOT_SUPPORTED;

    Request = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Request), 'qPoP');
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (!DeviceObject || DeviceObject != PopLegacyRequestProvider)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (!(PopLegacySleepCapabilities & Required))
        Status = STATUS_NOT_SUPPORTED;
    else if (PopLegacyRequestActive || !PopTryAcquireLegacyPowerAction())
        Status = STATUS_DEVICE_BUSY;
    else
    {
        PopLegacyRequestActive = TRUE;
        PopLegacyRequestComplete = FALSE;
        PopLegacyRequestStatus = STATUS_PENDING;
        Request->Generation = PopLegacyProviderGeneration;
        Request->RequiredCapability = Required;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Request, 'qPoP');
        return Status;
    }

    Request->SystemState = SystemState;
    ExInitializeWorkItem(&Request->WorkItem, PopLegacySleepWorker, Request);
    ExQueueWorkItem(&Request->WorkItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PoPollLegacySleep(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    KIRQL Irql;
    NTSTATUS Status;

    PAGED_CODE();
    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (!DeviceObject || DeviceObject != PopLegacyRequestProvider ||
        !PopLegacyRequestActive)
    {
        Status = STATUS_DEVICE_NOT_CONNECTED;
    }
    else if (!PopLegacyRequestComplete)
    {
        Status = STATUS_PENDING;
    }
    else
    {
        Status = PopLegacyRequestStatus;
        PopLegacyRequestActive = FALSE;
        PopLegacyRequestComplete = FALSE;
    }
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);
    return Status;
}

/*
 * An unsolicited resume/update-time event is advisory. Never call BIOS,
 * suspend devices, or run application callbacks from this work item.
 * It only reconciles the clock using the existing kernel RTC path.
 */
static
VOID
NTAPI
PopLegacyTimeWorker(
    _In_ PVOID Parameter)
{
    PPOP_LEGACY_TIME_REQUEST Request = Parameter;
    KIRQL Irql;
    BOOLEAN Present;

    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    Present = PopLegacyPowerOffDevice &&
              Request->Generation == PopLegacyProviderGeneration;
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

    if (Present && PopIsLegacyApmAllowed() && !KeReadStateEvent(&PopShutdownEvent))
        PopResyncSystemTimeAfterResume();

    ExFreePoolWithTag(Request, 'tPoP');
    PopReleaseLegacyPowerAction();
}

NTSTATUS
NTAPI
PoQueueLegacyTimeUpdate(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PPOP_LEGACY_TIME_REQUEST Request;
    KIRQL Irql;
    NTSTATUS Status;

    PAGED_CODE();
    if (!PopIsLegacyApmAllowed() || KeReadStateEvent(&PopShutdownEvent))
        return STATUS_NOT_SUPPORTED;
    if (!DeviceObject)
        return STATUS_INVALID_PARAMETER;

    Request = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Request), 'tPoP');
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;

    /*
     * Never wait for the provider mutex on the BIOS worker. Reserve the
     * ordinary power action gate so clock updates cannot overlap a sleep,
     * hibernation or shutdown action. The caller can retry STATUS_DEVICE_BUSY.
     */
    KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
    if (DeviceObject != PopLegacyPowerOffDevice)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (!PopTryAcquireLegacyPowerAction())
        Status = STATUS_DEVICE_BUSY;
    else
    {
        Request->Generation = PopLegacyProviderGeneration;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Request, 'tPoP');
        return Status;
    }

    ExInitializeWorkItem(&Request->WorkItem, PopLegacyTimeWorker, Request);
    ExQueueWorkItem(&Request->WorkItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}

VOID
NTAPI
PoUnregisterLegacyPowerOff(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_OBJECT Previous = NULL;

    PAGED_CODE();
    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    if (DeviceObject == PopLegacyPowerOffDevice)
    {
        KIRQL Irql;

        KeAcquireSpinLock(&PopLegacyRequestLock, &Irql);
        Previous = PopLegacyPowerOffDevice;
        PopLegacyPowerOffDevice = NULL;
        PopLegacyRequestProvider = NULL;
        PopLegacySleepCapabilities = 0;
        if (PopLegacyRequestComplete)
        {
            PopLegacyRequestActive = FALSE;
            PopLegacyRequestComplete = FALSE;
        }
        KeReleaseSpinLock(&PopLegacyRequestLock, Irql);

        PopLegacyPowerOffRoutine = NULL;
        PopLegacySleepRoutine = NULL;
    }
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);

    if (Previous)
        ObDereferenceObject(Previous);
}

/* The provider owns the firmware worker until its unregister call returns. */
static
VOID
PopTryLegacyPowerOff(
    _In_ POWER_ACTION SystemAction)
{
    NTSTATUS Status;

    if (!PopIsLegacyApmAllowed() ||
        (SystemAction != PowerActionShutdownOff &&
         SystemAction != PowerActionShutdown) ||
        (SystemAction == PowerActionShutdown && PopShutdownPowerOffPolicy))
    {
        return;
    }

    KeWaitForSingleObject(&PopLegacyPowerOffMutex, Executive, KernelMode, FALSE, NULL);
    if (PopLegacyPowerOffDevice && PopLegacyPowerOffRoutine)
    {
        /* A successful firmware power-off never returns. */
        Status = PopLegacyPowerOffRoutine(PopLegacyPowerOffDevice);
        DPRINT1("Legacy power-off returned: 0x%08lx; using manual shutdown\n", Status);
    }
    KeReleaseMutex(&PopLegacyPowerOffMutex, FALSE);
}
#endif

VOID
NTAPI
PopShutdownSystem(_In_ POWER_ACTION SystemAction)
{
    /* Note should notify caller of NtPowerInformation(PowerShutdownNotification) */

    /* Unload symbols */
    DPRINT("It's the final countdown...%lx\n", SystemAction);
    DbgUnLoadImageSymbols(NULL, (PVOID)-1, 0);

    /* Run the thread on the boot processor */
    KeSetSystemAffinityThread(1);

    /* Now check what the caller wants */
    switch (SystemAction)
    {
        /* Reset */
        case PowerActionShutdownReset:

            /* Try platform driver first, then legacy */
            //PopInvokeSystemStateHandler(PowerStateShutdownReset, NULL);
            PopSetSystemPowerState(PowerSystemShutdown, SystemAction);
            HalReturnToFirmware(HalRebootRoutine);
            break;

        case PowerActionShutdown:

            /* Check for group policy that says to use "it is now safe" screen */
            if (PopShutdownPowerOffPolicy)
            {
                /* FIXFIX: Switch to legacy shutdown handler */
                //PopPowerStateHandlers[PowerStateShutdownOff].Handler = PopShutdownHandler;
            }

        case PowerActionShutdownOff:

            /* Call shutdown handler */
            //PopInvokeSystemStateHandler(PowerStateShutdownOff, NULL);

            /* ReactOS Hack */
            PopSetSystemPowerState(PowerSystemShutdown, SystemAction);
#if defined(_M_IX86)
            /* All graceful shutdown phases and device power IRPs are complete. */
            PopTryLegacyPowerOff(SystemAction);
            /* ACPI S5 has already been requested. If it returned, try EFI
             * shutdown while still at PASSIVE_LEVEL, before the manual
             * shutdown handler disables interrupts and never returns. */
            if (KiRc95IsNativeUefiBoot() &&
                (SystemAction == PowerActionShutdownOff ||
                 !PopShutdownPowerOffPolicy))
            {
                NTSTATUS EfiStatus = ExpEfiResetSystem(2u);
                DPRINT1("EFI shutdown returned: 0x%08lx; using manual shutdown\n",
                         EfiStatus);
            }
#endif
            PopShutdownHandler();

            /* If that didn't work, call the HAL */
            HalReturnToFirmware(HalPowerDownRoutine);
            break;

        default:
            break;
    }

    /* Anything else should not happen */
    KeBugCheckEx(INTERNAL_POWER_ERROR, 5, 0, 0, 0);
}

VOID
NTAPI
PopGracefulShutdown(_In_opt_ PVOID Context)
{

    /* Process the registered waits and work items */
    PopProcessShutDownLists();

    /* Terminate user processes before shutting down their devices. */
    DPRINT("Process manager shutting down\n");
    PsShutdownSystem();

    /* First, the HAL handles any "end of boot" special functionality */
    DPRINT("HAL shutting down\n");
    HalEndOfBoot();

    /* Shut down the Shim cache if enabled */
    ApphelpCacheShutdown();

    /* In this step, the I/O manager does first-chance shutdown notification */
    DPRINT("I/O manager shutting down in phase 0\n");
    IoShutdownSystem(0);

    /* In this step, all workers are killed and hives are flushed */
    DPRINT("Configuration Manager shutting down\n");
    CmShutdownSystem();

    /* Shut down the Executive */
    DPRINT("Executive shutting down\n");
    ExShutdownSystem();

    /* Note that modified pages should be written here (MiShutdownSystem) */
    MmShutdownSystem(0);

    /* Flush all user files before we start shutting down IO */
    /* This is where modified pages are written back by the IO manager */
    CcShutdownSystem();

    /* In this step, the I/O manager does last-chance shutdown notification */
    DPRINT("I/O manager shutting down in phase 1\n");
    IoShutdownSystem(1);
    CcWaitForCurrentLazyWriterActivity();

    /* FIXME: Calling Mm shutdown phase 1 here to get page file dereference
     * but it shouldn't be called here. Only phase 2 should be called.
     */
    MmShutdownSystem(1);

    /* Note that here, we should broadcast the power IRP to devices */

    /* In this step, the HAL disables any wake timers */
    DPRINT("Disabling wake timers\n");
    HalSetWakeEnable(FALSE);

    /* And finally the power request is sent */
    DPRINT("Taking the system down\n");
    PopShutdownSystem(PopAction.Action);
}

VOID
NTAPI
PopReadShutdownPolicy(VOID)
{
    UNICODE_STRING KeyString;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    HANDLE KeyHandle;
    ULONG Length;
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Buffer;

    /* Default to automatic power-off unless the policy explicitly forbids it. */
    PopShutdownPowerOffPolicy = 0;

    /* Setup object attributes */
    RtlInitUnicodeString(&KeyString,
                         L"\\Registry\\Machine\\Software\\Policies\\Microsoft\\Windows NT");
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyString,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    /* Open the key */
    Status = ZwOpenKey(&KeyHandle, KEY_READ, &ObjectAttributes);
    if (NT_SUCCESS(Status))
    {
        /* Open the policy value and query it */
        RtlInitUnicodeString(&KeyString, L"DontPowerOffAfterShutdown");
        Status = ZwQueryValueKey(KeyHandle,
                                 &KeyString,
                                 KeyValuePartialInformation,
                                 Info,
                                 sizeof(Buffer),
                                 &Length);
        if (NT_SUCCESS(Status) && Info->Type == REG_DWORD &&
            Info->DataLength == sizeof(ULONG))
        {
            /* Read the policy */
            PopShutdownPowerOffPolicy = *(PULONG)Info->Data == 1;
        }

        /* Close the key */
        ZwClose(KeyHandle);
    }
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @unimplemented
 */
NTSTATUS
NTAPI
PoQueueShutdownWorkItem(
    _In_ PWORK_QUEUE_ITEM WorkItem)
{
    NTSTATUS Status;

    /* Acquire the shutdown list lock */
    KeAcquireGuardedMutex(&PopShutdownListMutex);

    /* Check if the list is (already/still) available */
    if (PopShutdownListAvailable)
    {
        /* Insert the item into the list */
        InsertTailList(&PopShutdownQueue, &WorkItem->List);
        Status = STATUS_SUCCESS;
    }
    else
    {
        /* We are already in shutdown */
        Status = STATUS_SYSTEM_SHUTDOWN;
    }

    /* Release the list lock */
    KeReleaseGuardedMutex(&PopShutdownListMutex);

    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PoRequestShutdownEvent(_Out_opt_ PVOID *Event)
{
    NTSTATUS Status;
    PAGED_CODE();

    /* Initialize to NULL */
    if (Event) *Event = NULL;

    /* Request a shutdown wait */
    Status = PoRequestShutdownWait(PsGetCurrentThread());
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* Return the global shutdown event */
    if (Event) *Event = &PopShutdownEvent;
    return STATUS_SUCCESS;
}

