/*
 * PROJECT:         ReactOS Win32k subsystem
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Power management of the Win32 kernel-mode subsystem
 * COPYRIGHT:       Copyright 2024 George Bișoc <george.bisoc@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>
#include <reactos/rc95power.h>
DBG_DEFAULT_CHANNEL(UserPowerManager);

/* GLOBALS *******************************************************************/

LIST_ENTRY gPowerCalloutsQueueList;
PFAST_MUTEX gpPowerCalloutMutexLock;
PKEVENT gpPowerRequestCalloutEvent;
PKTHREAD gpPowerCalloutMutexOwnerThread;

/* Each session-local Win32k image owns its list. PO holds only executive
 * event references; it never dereferences a session-local window or callback. */
typedef struct _USER_POWER_REGISTRATION
{
    LIST_ENTRY Link;
    PWND Window;
    GUID Guid;
    GUID SourceGuid;
    PVOID KernelHandle;
    ULONG_PTR Cookie;
    ULONG Value;
    ULONGLONG Generation;
    BOOLEAN SessionLocal;
    BOOLEAN Delivered;
} USER_POWER_REGISTRATION, *PUSER_POWER_REGISTRATION;

static LIST_ENTRY gPowerSettings;
static ULONG_PTR gPowerCookie;
static ULONG gPowerRegistrationCount;
static BOOLEAN gPowerSettingsInitialized;
static const GUID ConsoleDisplay = {0x6fe69556, 0x704a, 0x47a0,
                                     {0x8f,0x24,0xc2,0x8d,0x93,0x6f,0xda,0x47}};
static const GUID SessionDisplay = {0x73a5e93a, 0x5bb1, 0x4f93,
                                     {0x89,0x5b,0xdb,0xd0,0xda,0x85,0x59,0x67}};

static VOID
IntFreePowerRegistration(PUSER_POWER_REGISTRATION Registration)
{
    RemoveEntryList(&Registration->Link);
    --gPowerRegistrationCount;
    MsqCancelPowerSetting(Registration->Window, Registration->Cookie);
    Rc95PoUnregisterPowerSettingEvent(Registration->KernelHandle);
    UserDereferenceObject(Registration->Window);
    ExFreePoolWithTag(Registration, USERTAG_POWER);
}

ULONG_PTR
IntRegisterPowerSettingWindow(HWND Hwnd, LPCGUID UserGuid)
{
    PWND Window;
    GUID Guid;
    PUSER_POWER_REGISTRATION Registration;
    NTSTATUS Status;

    if (!gPowerSettingsInitialized || !gpPowerRequestCalloutEvent)
    {
        EngSetLastError(ERROR_NOT_READY);
        return 0;
    }
    Window = UserGetWindowObject(Hwnd);
    if (!Window)
        return 0;
    if (PsGetThreadProcess(Window->head.pti->pEThread) != PsGetCurrentProcess() ||
        Window->head.pti->TIF_flags & TIF_INCLEANUP ||
        Window->state & WNDS_DESTROYED || Window->state2 & WNDS2_INDESTROY)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return 0;
    }
    if (!UserGuid || gPowerCookie == (ULONG_PTR)-1 || gPowerRegistrationCount >= 4096)
    {
        EngSetLastError(UserGuid ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_PARAMETER);
        return 0;
    }
    _SEH2_TRY
    {
        ProbeForRead(UserGuid, sizeof(Guid), sizeof(ULONG));
        Guid = *UserGuid;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return 0);
    }
    _SEH2_END;

    Registration = ExAllocatePoolZero(PagedPool, sizeof(*Registration), USERTAG_POWER);
    if (!Registration)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    Registration->Window = Window;
    Registration->Guid = Guid;
    Registration->SessionLocal = RtlCompareMemory(&Guid, &SessionDisplay, sizeof(Guid)) == sizeof(Guid);
    Registration->SourceGuid = Registration->SessionLocal ? ConsoleDisplay : Guid;
    Status = Rc95PoRegisterPowerSettingEvent(&Registration->SourceGuid,
                                            gpPowerRequestCalloutEvent,
                                            &Registration->KernelHandle);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Registration, USERTAG_POWER);
        SetLastNtError(Status);
        return 0;
    }

    UserReferenceObject(Window);
    Registration->Cookie = ++gPowerCookie;
    InsertTailList(&gPowerSettings, &Registration->Link);
    ++gPowerRegistrationCount;
    KeSetEvent(gpPowerRequestCalloutEvent, IO_NO_INCREMENT, FALSE);
    return Registration->Cookie;
}

BOOL
IntUnregisterPowerSettingWindow(ULONG_PTR Cookie)
{
    PLIST_ENTRY Entry;
    PUSER_POWER_REGISTRATION Registration;

    if (gPowerSettingsInitialized)
    {
        for (Entry = gPowerSettings.Flink; Entry != &gPowerSettings; Entry = Entry->Flink)
        {
            Registration = CONTAINING_RECORD(Entry, USER_POWER_REGISTRATION, Link);
            if (Registration->Cookie != Cookie)
                continue;
            if (PsGetThreadProcess(Registration->Window->head.pti->pEThread) != PsGetCurrentProcess())
            {
                EngSetLastError(ERROR_ACCESS_DENIED);
                return FALSE;
            }
            IntFreePowerRegistration(Registration);
            return TRUE;
        }
    }
    EngSetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

VOID
IntRemovePowerSettingWindow(PWND Window)
{
    PLIST_ENTRY Entry;
    PUSER_POWER_REGISTRATION Registration;

    if (!gPowerSettingsInitialized)
        return;
    Entry = gPowerSettings.Flink;
    while (Entry != &gPowerSettings)
    {
        Registration = CONTAINING_RECORD(Entry, USER_POWER_REGISTRATION, Link);
        Entry = Entry->Flink;
        if (Registration->Window == Window)
            IntFreePowerRegistration(Registration);
    }
}

/* USER lock is held, and queuing never calls a window procedure inline.
 * Session-local display notifications use the physical console state only
 * for the active console session; disconnected local sessions have no
 * physical display attached. This is not a remote-display implementation. */
VOID
IntDispatchPowerNotifications(VOID)
{
    PLIST_ENTRY Entry;
    PUSER_POWER_REGISTRATION Registration;
    ULONG Value, ActiveConsole;
    ULONGLONG Generation;
    NTSTATUS Status;

    if (!gPowerSettingsInitialized)
        return;
    ActiveConsole = SharedUserData->ActiveConsoleId;
    for (Entry = gPowerSettings.Flink; Entry != &gPowerSettings; Entry = Entry->Flink)
    {
        Registration = CONTAINING_RECORD(Entry, USER_POWER_REGISTRATION, Link);
        if (Registration->SessionLocal && ActiveConsole == MAXULONG)
        {
            Registration->Delivered = FALSE;
            continue;
        }
        if (Registration->SessionLocal && ActiveConsole != PsGetCurrentProcessSessionId())
        {
            Value = 0;
            Generation = 0;
            Status = STATUS_SUCCESS;
        }
        else
        {
            Status = Rc95PoQueryPowerSetting(&Registration->SourceGuid, &Value, &Generation);
        }
        if (!NT_SUCCESS(Status))
        {
            Registration->Delivered = FALSE;
            continue;
        }
        if (Registration->Delivered && Registration->Value == Value &&
            (Registration->SessionLocal || Registration->Generation == Generation))
            continue;
        if (MsqQueuePowerSetting(Registration->Window, Registration->Cookie,
                                 &Registration->Guid, Value))
        {
            Registration->Delivered = TRUE;
            Registration->Value = Value;
            Registration->Generation = Generation;
        }
    }
}

/* PRIVATE FUNCTIONS *********************************************************/

/**
 * @brief
 * Handles a power event as a result from an incoming power
 * callout from the kernel power manager.
 *
 * @param[in] pParameters
 * A pointer to the power event parameters containing the
 * power event type and sub-code serving as additional datum
 * for that power event type.
 */
static
VOID
IntHandlePowerEventWorker(
    _In_ PWIN32_POWEREVENT_PARAMETERS pParameters)
{
    PSPOWEREVENTTYPE PwrEventType;
    ULONG Code;

    /* Cache the power event parameters and handle the power callout */
    PwrEventType = pParameters->EventNumber;
    Code = pParameters->Code;
    switch (PwrEventType)
    {
        case PsW32SystemTime:
        {
            /*
             * The power manager of the kernel notified us of an impending
             * time change, broadcast this notification to all present windows.
             */
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_TIMECHANGE,
                                  0,
                                  0);
            break;
        }

        default:
        {
            TRACE("Power event of type %d is currently UNIMPLEMENTED (code %lu)\n", PwrEventType, Code);
            break;
        }
    }
}

/**
 * @brief
 * Validates the power event parameters that come from
 * a power callout from the kernel power manager.
 *
 * @param[in] pParameters
 * A pointer to the power event parameters containing the
 * power event type of which is to be validated against
 * valid power events.
 *
 * @return
 * Returns STATUS_INVALID_PARAMETER if the captured power
 * event type is unknown, otherwise STATUS_SUCCESS is returned.
 */
static
NTSTATUS
IntValidateWin32PowerParams(
    _In_ PWIN32_POWEREVENT_PARAMETERS pParameters)
{
    PSPOWEREVENTTYPE PwrEventType;

    /* Capture the event number and check if it is within bounds */
    PwrEventType = pParameters->EventNumber;
    if (PwrEventType < PsW32FullWake || PwrEventType > PsW32MonitorOff)
    {
        TRACE("Unknown event number found -> %d\n", PwrEventType);
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Gets the next pending power callout from the global queue
 * list and returns it to the caller. Note that the returned
 * power callout is delisted from the list.
 *
 * @param[in] pPowerCallout
 * A pointer to a power callout entry that was previously returned
 * by the same function. If this parameter is set to NULL the function
 * will return the first callout entry from the list. Otherwise the
 * function will return the next callout entry of the current power
 * callout.
 *
 * @return
 * Returns a pointer to a power callout to the caller. If the list is
 * empty then it will return NULL.
 *
 * @remarks
 * The caller ASSUMES responsibility to lock down the power callout list
 * before it begins enumerating the global list!
 */
static
PWIN32POWERCALLOUT
IntGetNextPowerCallout(
    _In_ PWIN32POWERCALLOUT pPowerCallout)
{
    PLIST_ENTRY Entry;
    PWIN32POWERCALLOUT pPowerCalloutEntry = NULL;

    /* Ensure the current calling thread owns the power callout lock */
    ASSERT_POWER_CALLOUT_LOCK_ACQUIRED();

    /* This list is empty, acknowledge the caller */
    if (IsListEmpty(&gPowerCalloutsQueueList))
    {
        return NULL;
    }

    /* The caller supplied a NULL argument, give them the first entry */
    if (!pPowerCallout)
    {
        Entry = gPowerCalloutsQueueList.Flink;
    }
    else
    {
        /* Otherwise give the caller the next power callout entry from the list */
        Entry = pPowerCallout->Link.Flink;
    }

    /* Delist the power callout entry from the list and give it to caller */
    pPowerCalloutEntry = CONTAINING_RECORD(Entry, WIN32POWERCALLOUT, Link);
    RemoveEntryList(&pPowerCalloutEntry->Link);
    return pPowerCalloutEntry;
}

static
NTSTATUS
IntQueryApplicationsForSuspend(VOID)
{
    PWND DesktopWindow;
    PWND WindowObject;
    HWND DesktopHandle;
    HWND *Windows, *Window, *WriteWindow;
    ULONG_PTR MessageResult;
    LRESULT SendResult;
    NTSTATUS Status = STATUS_SUCCESS;

    DesktopWindow = UserGetDesktopWindow();
    if (DesktopWindow == NULL)
        return STATUS_UNSUCCESSFUL;

    DesktopHandle = UserHMGetHandle(DesktopWindow);
    Windows = IntWinListChildren(DesktopWindow);
    if (Windows == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    WriteWindow = Windows;
    for (Window = Windows; *Window != NULL; Window++)
    {
        WindowObject = UserGetWindowObject(*Window);
        if (WindowObject == NULL ||
            WindowObject->pcls == NULL ||
            WindowObject->fnid == FNID_MENU ||
            WindowObject->pcls->atomClassName ==
                gpsi->atomSysClass[ICLS_SWITCH])
        {
            continue;
        }

        *WriteWindow++ = *Window;
    }
    *WriteWindow = NULL;

    UserLeave();

    MessageResult = 0;
    SendResult = co_IntSendMessageTimeout(DesktopHandle,
                                          WM_POWERBROADCAST,
                                          PBT_APMQUERYSUSPEND,
                                          0,
                                          SMTO_ABORTIFHUNG,
                                          2000,
                                          &MessageResult);
    if (MessageResult == BROADCAST_QUERY_DENY ||
        (!SendResult && EngGetLastError() == ERROR_TIMEOUT))
    {
        Status = STATUS_CANCELLED;
    }

    for (Window = Windows; *Window != NULL; Window++)
    {
        MessageResult = 0;
        SendResult = co_IntSendMessageTimeout(*Window,
                                              WM_POWERBROADCAST,
                                              PBT_APMQUERYSUSPEND,
                                              0,
                                              SMTO_ABORTIFHUNG,
                                              2000,
                                              &MessageResult);
        if (MessageResult == BROADCAST_QUERY_DENY ||
            (!SendResult && EngGetLastError() == ERROR_TIMEOUT))
        {
            Status = STATUS_CANCELLED;
        }
    }

    UserEnterExclusive();
    ExFreePoolWithTag(Windows, USERTAG_WINDOWLIST);
    return Status;
}

static
NTSTATUS
IntHandlePowerStateWorker(
    _In_ PWIN32_POWERSTATE_PARAMETERS pParameters)
{
    ULONG NotificationResult;
    NTSTATUS Status = STATUS_SUCCESS;

    switch (pParameters->PowerStateTask)
    {
        case PowerState_QueryApps:
            Status = IntQueryApplicationsForSuspend();
            break;

        case PowerState_QueryAppsFailed:
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_POWERBROADCAST,
                                  PBT_APMQUERYSUSPENDFAILED,
                                  0);
            break;

        case PowerState_SuspendApps:
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_POWERBROADCAST,
                                  PBT_APMSUSPEND,
                                  0);
            break;

        case PowerState_ResumeApps:
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_POWERBROADCAST,
                                  PBT_APMRESUMEAUTOMATIC,
                                  0);
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_POWERBROADCAST,
                                  PBT_APMRESUMESUSPEND,
                                  0);
            break;

        case PowerState_QueryServices:
            UserLeave();
            NotificationResult = IoPnPDeliverServicePowerNotification(
                                     pParameters->SystemAction,
                                     PBT_APMQUERYSUSPEND,
                                     0,
                                     TRUE);
            UserEnterExclusive();
            if (!NotificationResult)
            {
                TRACE("Services did not acknowledge the suspend query\n");
                Status = STATUS_CANCELLED;
            }
            break;

        case PowerState_QueryServicesFailed:
            UserLeave();
            IoPnPDeliverServicePowerNotification(pParameters->SystemAction,
                                                 PBT_APMQUERYSUSPENDFAILED,
                                                 0,
                                                 FALSE);
            UserEnterExclusive();
            break;

        case PowerState_SuspendServices:
            UserLeave();
            NotificationResult = IoPnPDeliverServicePowerNotification(
                                     pParameters->SystemAction,
                                     PBT_APMSUSPEND,
                                     0,
                                     TRUE);
            UserEnterExclusive();
            if (!NotificationResult)
                TRACE("Services did not acknowledge the suspend notification\n");
            break;

        case PowerState_ResumeServices:
            UserLeave();
            IoPnPDeliverServicePowerNotification(pParameters->SystemAction,
                                                 PBT_APMRESUMEAUTOMATIC,
                                                 0,
                                                 FALSE);
            IoPnPDeliverServicePowerNotification(pParameters->SystemAction,
                                                 PBT_APMRESUMESUSPEND,
                                                 0,
                                                 FALSE);
            UserEnterExclusive();
            break;

        default:
            break;
    }

    return Status;
}

/**
 * @brief
 * Deploys all pending power callouts to appropriate power
 * callout workers.
 */
VOID
IntDeployPowerCallout(VOID)
{
    PWIN32POWERCALLOUT Callout;

    UserEnterExclusive();
    if (gpPowerCalloutMutexLock)
    {
        for (;;)
        {
            IntAcquirePowerCalloutLock();
            Callout = IntGetNextPowerCallout(NULL);
            IntReleasePowerCalloutLock();
            if (!Callout)
                break;

            if (Callout->Type == POWER_CALLOUT_EVENT)
            {
                IntHandlePowerEventWorker(&Callout->Params);
                ExFreePoolWithTag(Callout, USERTAG_POWER);
            }
            else
            {
                Callout->Status = IntHandlePowerStateWorker(&Callout->StateParams);
                /* The waiting caller can free Callout immediately. */
                KeSetEvent(&Callout->CompletionEvent, IO_NO_INCREMENT, FALSE);
            }
        }
        IntDispatchPowerNotifications();
    }
    UserLeave();
}

/**
 * @brief
 * Enlists a newly allocated power callout into the queue list
 * for later processing.
 *
 * @param[in] pPowerCallout
 * A pointer to a power callout that is to be inserted into the
 * queue list.
 */
static
VOID
IntEnlistPowerCallout(
    _In_ PWIN32POWERCALLOUT pPowerCallout)
{
    PETHREAD CurrentThread;

    /* Enlist it to the queue already */
    IntAcquirePowerCalloutLock();
    InsertTailList(&gPowerCalloutsQueueList, &pPowerCallout->Link);
    IntReleasePowerCalloutLock();

    /*
     * We have to let CSRSS process this power callout if one of the
     * following conditions is TRUE for the current calling thread:
     *
     * - The process of the calling thread is a system process;
     * - The process of the calling thread is attached;
     * - The current calling thread is not a Win32 thread.
     *
     * For the second point, we cannot process the power callout ourselves
     * as we must lock down USER exclusively for our own purpose, which requires
     * us to be in a critical section. So we do not want to fiddle with a process
     * that is attached with others.
     */
    CurrentThread = PsGetCurrentThread();
    if (PsIsSystemThread(CurrentThread) ||
        KeIsAttachedProcess() ||
        !IntIsThreadWin32Thread(CurrentThread))
    {
        /* Alert CSRSS of the presence of an enqueued power callout */
        KeSetEvent(gpPowerRequestCalloutEvent, EVENT_INCREMENT, FALSE);
        return;
    }

    /* Handle this power callout ourselves */
    IntDeployPowerCallout();
}

/* PUBLIC FUNCTIONS **********************************************************/

/**
 * @brief
 * Initializes the power management side of Win32 kernel-mode
 * subsystem component. This enables communication between
 * the power manager of the NT kernel and Win32k.
 *
 * @param[in] hPowerRequestEvent
 * A handle to the global power request event, provided by the
 * Winsrv module. This allows CSRSS to be notified of power callouts
 * that cannot be handled by Win32k.
 *
 * @return
 * Returns STATUS_INSUFFICIENT_RESOURCES if pool allocation for the
 * power callout lock has failed due to lack of necessary memory.
 * A failure NTSTATUS code is returned if the power request event
 * could not be referenced. Otherwise STATUS_SUCCESS is returned to
 * indicate the power management has initialized successfully.
 */
NTSTATUS
NTAPI
IntInitWin32PowerManagement(
    _In_ HANDLE hPowerRequestEvent)
{
    NTSTATUS Status;

    /* Allocate memory pool for the power callout mutex */
    gpPowerCalloutMutexLock = ExAllocatePoolZero(NonPagedPool,
                                                 sizeof(FAST_MUTEX),
                                                 USERTAG_POWER);
    if (gpPowerCalloutMutexLock == NULL)
    {
        ERR("Failed to allocate pool of memory for the power callout mutex\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Initialize the mutex and owner thread */
    ExInitializeFastMutex(gpPowerCalloutMutexLock);
    gpPowerCalloutMutexOwnerThread = NULL;

    /* Initialize the global queue list and the power callout (aka request) event object */
    InitializeListHead(&gPowerCalloutsQueueList);
    Status = ObReferenceObjectByHandle(hPowerRequestEvent,
                                       EVENT_ALL_ACCESS,
                                       *ExEventObjectType,
                                       KernelMode,
                                       (PVOID *)&gpPowerRequestCalloutEvent,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to reference the power callout event handle (Status 0x%08lx)\n", Status);
        ExFreePoolWithTag(gpPowerCalloutMutexLock, USERTAG_POWER);
        gpPowerCalloutMutexLock = NULL;
        return Status;
    }

    InitializeListHead(&gPowerSettings);
    gPowerSettingsInitialized = TRUE;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Cleanup procedure that frees all the allocated resources by
 * the power manager. It is triggered during Win32k subsystem unloading.
 */
NTSTATUS
NTAPI
IntWin32PowerManagementCleanup(VOID)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;

    UserEnterExclusive();
    if (gPowerSettingsInitialized)
    {
        while (!IsListEmpty(&gPowerSettings))
            IntFreePowerRegistration(CONTAINING_RECORD(gPowerSettings.Flink, USER_POWER_REGISTRATION, Link));
        gPowerSettingsInitialized = FALSE;
    }
    /* Dereference the power request event. Keep USER serialized against RIT. */
    if (!gpPowerCalloutMutexLock)
    {
        UserLeave();
        return STATUS_SUCCESS;
    }
    ObDereferenceObject(gpPowerRequestCalloutEvent);
    gpPowerRequestCalloutEvent = NULL;

    /*
     * Enumerate all pending power callouts and free them. We do not
     * need to do this with the lock held as the CSR process is tore
     * apart during Win32k cleanup, so future power callouts would not
     * be allowed anyway, therefore we are safe.
     */
    IntAcquirePowerCalloutLock();
    for (pWin32PwrCallout = IntGetNextPowerCallout(NULL);
         pWin32PwrCallout != NULL;
         pWin32PwrCallout = IntGetNextPowerCallout(NULL))
    {
        if (pWin32PwrCallout->Type == POWER_CALLOUT_STATE)
        {
            pWin32PwrCallout->Status = STATUS_UNSUCCESSFUL;
            KeSetEvent(&pWin32PwrCallout->CompletionEvent,
                       IO_NO_INCREMENT,
                       FALSE);
        }
        else
        {
            ExFreePoolWithTag(pWin32PwrCallout, USERTAG_POWER);
        }
    }
    IntReleasePowerCalloutLock();

    /* Tear apart the power callout lock mutex */
    ExFreePoolWithTag(gpPowerCalloutMutexLock, USERTAG_POWER);
    gpPowerCalloutMutexLock = NULL;
    UserLeave();
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles an incoming power event callout from the NT power
 * manager.
 *
 * @param[in] pWin32PwrEventParams
 * A pointer to power event parameters that is given by the
 * NT power manager of the kernel.
 *
 * @return
 * Returns STATUS_UNSUCCESSFUL if the Client/Server subsystem is
 * not running, of which power callouts cannot be handled.
 * Returns STATUS_INVALID_PARAMETER if the provided power event
 * parameters are not valid. Returns STATUS_INSUFFICIENT_RESOURCES
 * if there is a lack of memory to allocate for the power callout.
 * Otherwise it returns STATUS_SUCCESS to indicate the power callout
 * was handled successfully.
 */
NTSTATUS
NTAPI
IntHandlePowerEvent(
    _In_ PWIN32_POWEREVENT_PARAMETERS pWin32PwrEventParams)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;
    NTSTATUS Status;

    /*
     * CSRSS is not running. As a consequence, the USER subsystem is neither
     * up and running as the Client/Server subsystem is responsible to fire
     * up other subsystems. Another case is that the system undergoes shutdown
     * and Win32k cleanup is currently in effect. Either way, just quit.
     */
    if (!gpepCSRSS)
    {
        TRACE("CSRSS is not running, bailing out\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* Validate the power event parameters, just to be sure we have not gotten anything else */
    Status = IntValidateWin32PowerParams(pWin32PwrEventParams);
    if (!NT_SUCCESS(Status))
    {
        ERR("Could not deploy power callout, invalid Win32 power parameters!\n");
        return Status;
    }

    /* Allocate pool of memory for this power callout */
    pWin32PwrCallout = ExAllocatePoolZero(NonPagedPool,
                                          sizeof(WIN32POWERCALLOUT),
                                          USERTAG_POWER);
    if (pWin32PwrCallout == NULL)
    {
        ERR("Allocating memory for Win32 power callout failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Fill the necessary power datum */
    pWin32PwrCallout->Type = POWER_CALLOUT_EVENT;
    pWin32PwrCallout->Params.EventNumber = pWin32PwrEventParams->EventNumber;
    pWin32PwrCallout->Params.Code = pWin32PwrEventParams->Code;

    /* Enqueue this power request for later processing */
    IntEnlistPowerCallout(pWin32PwrCallout);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles an incoming power state callout from the NT power
 * manager.
 *
 * @param[in] pWin32PwrStateParams
 * A pointer to power state parameters that is given by the
 * NT power manager of the kernel.
 */
NTSTATUS
NTAPI
IntHandlePowerState(
    _In_ PWIN32_POWERSTATE_PARAMETERS pWin32PwrStateParams)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;
    NTSTATUS Status;

    if (!gpepCSRSS)
    {
        TRACE("CSRSS is not running, bailing out\n");
        return STATUS_UNSUCCESSFUL;
    }

    pWin32PwrCallout = ExAllocatePoolZero(NonPagedPool,
                                          sizeof(WIN32POWERCALLOUT),
                                          USERTAG_POWER);
    if (pWin32PwrCallout == NULL)
    {
        ERR("Allocating memory for Win32 power state callout failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    pWin32PwrCallout->Type = POWER_CALLOUT_STATE;
    pWin32PwrCallout->StateParams = *pWin32PwrStateParams;
    pWin32PwrCallout->Status = STATUS_PENDING;
    KeInitializeEvent(&pWin32PwrCallout->CompletionEvent,
                      NotificationEvent,
                      FALSE);

    IntEnlistPowerCallout(pWin32PwrCallout);
    KeWaitForSingleObject(&pWin32PwrCallout->CompletionEvent,
                          Executive,
                          KernelMode,
                          FALSE,
                          NULL);

    Status = pWin32PwrCallout->Status;
    ExFreePoolWithTag(pWin32PwrCallout, USERTAG_POWER);
    return Status;
}

/* EOF */
