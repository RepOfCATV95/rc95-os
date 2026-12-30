/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          General input functions
 * FILE:             win32ss/user/ntuser/input.c
 * PROGRAMERS:       Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                   Rafal Harabien (rafalh@reactos.org)
 */

#include <win32k.h>
#include <reactos/session/consoleroutekernel.h>
DBG_DEFAULT_CHANNEL(UserInput);

/* LastRITEventTickCount update cycle has been adjusted from 60s to 1s since NT6 */
#if (NTDDI_VERSION < NTDDI_VISTA)
#define LAST_RIT_EVENT_UPDATE_INTERVAL 60000UL
#else
#define LAST_RIT_EVENT_UPDATE_INTERVAL 1000UL
#endif

/* GLOBALS *******************************************************************/

PTHREADINFO ptiRawInput;
PKTIMER MasterTimer = NULL;
PATTACHINFO gpai = NULL;
INT paiCount = 0;
LONG gKeyboardFlags;
PKEVENT gKeyboardUpdatesEvent;
PINPUT_DEVICE_INFO gpInputDeviceInfo = NULL;
PERESOURCE gpDeviceInfoListMutex = NULL;

static DWORD gNumberOfKeyboards = 0;
static DWORD LastInputTick = 0;
static PKEVENT gDeviceListChangedEvent;

/* Only the raw input thread opens, cancels and closes physical device
 * handles. No completion APC may retain an INPUT_DEVICE_INFO after drain. */
typedef struct _INPUT_CONTROL_SYNC
{
    FAST_MUTEX Mutex;
    KEVENT Request, Complete;
} INPUT_CONTROL_SYNC, *PINPUT_CONTROL_SYNC;
static PINPUT_CONTROL_SYNC gInputControl;
static volatile LONG gInputThreadOnline;
static BOOLEAN gInputQuiesced, gInputRequested;
static BOOLEAN gConsoleRequest;
static RC95_CONSOLE_DEVICE_OPERATION gConsoleOperation;
static PETHREAD gInputWorkerThread;
static PDESKTOP gpConsoleSecureDesktop; /* referenced, protected by USER */
static NTSTATUS gInputControlStatus;

NTSTATUS NTAPI
IntInputDeviceIoControl(HANDLE Handle, ULONG Code, PVOID Input, ULONG InputLength,
                        PVOID Output, ULONG OutputLength)
{
    HANDLE Event;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateEvent(&Event, EVENT_ALL_ACCESS, &Attributes, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ZwDeviceIoControlFile(Handle, Event, NULL, NULL, &IoStatus,
                                   Code, Input, InputLength, Output, OutputLength);
    if (Status == STATUS_PENDING)
    {
        Status = ZwWaitForSingleObject(Event, FALSE, NULL);
        if (NT_SUCCESS(Status)) Status = IoStatus.Status;
    }
    ZwClose(Event);
    return Status;
}

/* FUNCTIONS *****************************************************************/

/*
 * IntLastInputTick
 *
 * Updates or gets last input tick count
 */
static DWORD FASTCALL
IntLastInputTick(BOOL bUpdate)
{
    if (bUpdate)
    {
        LastInputTick = EngGetTickCount32();
        if (gpsi)
        {
            gpsi->dwLastRITEventTickCount = LastInputTick;
            if (gpsi->dwLastRITEventTickCount - gpsi->dwLastSystemRITEventTickCountUpdate >
                LAST_RIT_EVENT_UPDATE_INTERVAL)
            {
                SharedUserData->LastSystemRITEventTickCount = LastInputTick;
                gpsi->dwLastSystemRITEventTickCountUpdate = LastInputTick;
            }
        }
    }
    return LastInputTick;
}

/*
 * DoTheScreenSaver
 *
 * Check if screensaver should be started and sends message to SAS window
 */
VOID FASTCALL
DoTheScreenSaver(VOID)
{
    DWORD Test, TO;

    if (gspv.iScrSaverTimeout > 0) // Zero means Off.
    {
        Test = EngGetTickCount32();
        Test = Test - LastInputTick;
        TO = 1000 * gspv.iScrSaverTimeout;
        if (Test > TO)
        {
            TRACE("Screensaver Message Start! Tick %lu Timeout %d \n", Test, gspv.iScrSaverTimeout);

            if (ppiScrnSaver) // We are or we are not the screensaver, prevent reentry...
            {
                if (!(ppiScrnSaver->W32PF_flags & W32PF_IDLESCREENSAVER))
                {
                    ppiScrnSaver->W32PF_flags |= W32PF_IDLESCREENSAVER;
                    ERR("Screensaver is Idle\n");
                }
            }
            else
            {
                PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
                if (ForegroundQueue && ForegroundQueue->spwndActive)
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 1); // lParam 1 == Secure
                else
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 0);
            }
        }
    }
}

/*
 * CreateInputDevice
 *
 * Create input device structure
 *
 */
static
PINPUT_DEVICE_INFO
CreateInputDevice(
    _In_ UCHAR DeviceType,
    _In_ PUNICODE_STRING DeviceName)
{
    PINPUT_DEVICE_INFO DeviceInfo;

    DeviceInfo = ExAllocatePoolWithTag(PagedPool, sizeof(*DeviceInfo) + DeviceName->Length + sizeof(UNICODE_NULL), USERTAG_PNP);
    if (!DeviceInfo)
    {
        ERR("Failed to allocate memory for INPUT_DEVICE_INFO\n");
        return NULL;
    }

    RtlZeroMemory(DeviceInfo, sizeof(*DeviceInfo));
    DeviceInfo->DeviceType = DeviceType;
    DeviceInfo->DeviceName.Buffer = (PWCH)(DeviceInfo + 1);
    DeviceInfo->DeviceName.MaximumLength = DeviceName->Length + sizeof(UNICODE_NULL);
    RtlCopyUnicodeString(&DeviceInfo->DeviceName, DeviceName);

    {
        OBJECT_ATTRIBUTES Attributes;
        NTSTATUS Status;
        InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        Status = ZwCreateEvent(&DeviceInfo->ReadEventHandle, EVENT_ALL_ACCESS, &Attributes,
                               NotificationEvent, FALSE);
        if (NT_SUCCESS(Status))
            Status = ObReferenceObjectByHandle(DeviceInfo->ReadEventHandle, SYNCHRONIZE,
                                               *ExEventObjectType, KernelMode,
                                               (PVOID *)&DeviceInfo->ReadEvent, NULL);
        if (!NT_SUCCESS(Status))
        {
            if (DeviceInfo->ReadEventHandle) ZwClose(DeviceInfo->ReadEventHandle);
            ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
            return NULL;
        }
    }

    AcquireDeviceInfoListMutex();
    DeviceInfo->pNextDeviceInfo = gpInputDeviceInfo;
    gpInputDeviceInfo = DeviceInfo;
    ReleaseDeviceInfoListMutex();

    KeSetEvent(gDeviceListChangedEvent, EVENT_INCREMENT, FALSE);
    return DeviceInfo;
}

/*
 * OpenInputDevice
 *
 * Opens input device for asynchronous access
 */
static
NTSTATUS NTAPI
OpenInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&ObjectAttributes,
                               &DeviceInfo->DeviceName,
                               OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    Status = ZwOpenFile(&DeviceInfo->Handle,
                        FILE_ALL_ACCESS,
                        &ObjectAttributes,
                        &Iosb,
                        0,
                        0);
    if (!NT_SUCCESS(Status))
    {
        ERR("ZwOpenFile('%wZ') failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        return Status;
    }

    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Status = IntInputDeviceIoControl(DeviceInfo->Handle,
                                         IOCTL_KEYBOARD_QUERY_ATTRIBUTES,
                                         NULL, 0, &DeviceInfo->Keyboard.Attributes,
                                         sizeof(DeviceInfo->Keyboard.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_KEYBOARD_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
        UserInitKeyboard(DeviceInfo->Handle);
        InterlockedOr(&gKeyboardFlags, KBD_UPDATE_LEDS | KBD_UPDATE_TYPEMATIC);
        KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Status = IntInputDeviceIoControl(DeviceInfo->Handle,
                                         IOCTL_MOUSE_QUERY_ATTRIBUTES,
                                         NULL, 0, &DeviceInfo->Mouse.Attributes,
                                         sizeof(DeviceInfo->Mouse.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_MOUSE_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
CloseInputDevice(PINPUT_DEVICE_INFO DeviceInfo)
{
    IO_STATUS_BLOCK CancelStatus;
    NTSTATUS Status;
    if (!DeviceInfo->Handle) return STATUS_SUCCESS;
    if (DeviceInfo->ReadPending)
    {
        Status = ZwCancelIoFile(DeviceInfo->Handle, &CancelStatus);
        if (!NT_SUCCESS(Status)) return Status;
        Status = ZwWaitForSingleObject(DeviceInfo->ReadEventHandle, FALSE, NULL);
        if (!NT_SUCCESS(Status)) return Status;
        DeviceInfo->ReadPending = FALSE;
    }
    Status = ObCloseHandle(DeviceInfo->Handle, KernelMode);
    if (!NT_SUCCESS(Status)) return Status;
    DeviceInfo->Handle = NULL;
    KeClearEvent(DeviceInfo->ReadEvent);
    return STATUS_SUCCESS;
}

static VOID
StartReadInputDevice(PINPUT_DEVICE_INFO DeviceInfo)
{
    PVOID Buffer;
    ULONG BufferSize;
    LARGE_INTEGER Offset;
    NTSTATUS Status;

    if (gInputQuiesced || !DeviceInfo->Handle || DeviceInfo->ReadPending)
        return;
    Offset.QuadPart = 0;
    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Buffer = &DeviceInfo->Keyboard.Data;
        BufferSize = sizeof(DeviceInfo->Keyboard.Data);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Buffer = &DeviceInfo->Mouse.Data;
        BufferSize = sizeof(DeviceInfo->Mouse.Data);
    }
    else return;

    KeClearEvent(DeviceInfo->ReadEvent);
    DeviceInfo->Iosb.Status = STATUS_PENDING;
    DeviceInfo->Iosb.Information = 0;
    Status = ZwReadFile(DeviceInfo->Handle, DeviceInfo->ReadEventHandle, NULL, NULL,
                        &DeviceInfo->Iosb, Buffer, BufferSize, &Offset, NULL);
    DeviceInfo->Status = Status;
    if (NT_SUCCESS(Status))
    {
        DeviceInfo->ReadPending = TRUE;
        if (Status != STATUS_PENDING)
            KeSetEvent(DeviceInfo->ReadEvent, IO_NO_INCREMENT, FALSE);
    }
    else
    {
        /* No request was queued. Stop using the failed handle; a later
         * device-list update can reopen it. */
        CloseInputDevice(DeviceInfo);
    }
}

static VOID
ProcessInputCompletion(PINPUT_DEVICE_INFO DeviceInfo)
{
    ULONG Expected;
    KeClearEvent(DeviceInfo->ReadEvent);
    if (!DeviceInfo->ReadPending || DeviceInfo->Iosb.Status == STATUS_PENDING) return;
    DeviceInfo->ReadPending = FALSE;
    Expected = DeviceInfo->DeviceType == RIM_TYPEKEYBOARD ?
               sizeof(DeviceInfo->Keyboard.Data) : sizeof(DeviceInfo->Mouse.Data);
    if (!NT_SUCCESS(DeviceInfo->Iosb.Status))
    {
        AcquireDeviceInfoListMutex();
        CloseInputDevice(DeviceInfo);
        ReleaseDeviceInfoListMutex();
        return;
    }
    if (DeviceInfo->Iosb.Information == Expected)
    {
        UserEnterExclusive();
        if (!gInputQuiesced && SharedUserData->ActiveConsoleId == PsGetCurrentProcessSessionId() &&
            gpdeskInputDesktop && InputWindowStation)
        {
            IntLastInputTick(TRUE);
            if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
                UserProcessKeyboardInput(DeviceInfo, &DeviceInfo->Keyboard.Data);
            else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
                UserProcessMouseInput(DeviceInfo, &DeviceInfo->Mouse.Data);
        }
        UserLeave();
    }
    AcquireDeviceInfoListMutex();
    StartReadInputDevice(DeviceInfo);
    ReleaseDeviceInfoListMutex();
}

static
VOID
ProcessDeviceChanges(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    DWORD PreviousNumberOfKeyboards = gNumberOfKeyboards;
    DWORD NumberOfKeyboards = 0;
    DWORD NumberOfMice = 0;
    DWORD MaxNumberOfButtons = 0;
    BOOL HasMouseWheel = FALSE;
#if (_WIN32_WINNT >= 0x0600)
    BOOL HasHorizontalMouseWheel = FALSE;
#endif
    DWORD MaxFunctionKeys = 0;

    if (gInputQuiesced) return;
    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Handle)
        {
            Status = OpenInputDevice(DeviceInfo);
            if (NT_SUCCESS(Status))
            {
                if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
                {
                    TRACE("Keyboard connected!\n");
                }
                else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
                {
                    TRACE("Mouse connected!\n");
                }
                StartReadInputDevice(DeviceInfo);
            }
        }

        if (!DeviceInfo->Handle) continue;

        if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
        {
            NumberOfKeyboards++;

            if (DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 4 /* Enhanced 101- or 102-key keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 7 /* Japanese keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 8 /* Korean keyboard */)
            {
                DWORD FunctionKeys = DeviceInfo->Keyboard.Attributes.NumberOfFunctionKeys;
                /* Keep current keyboard description */
                gKeyboardInfo = DeviceInfo->Keyboard.Attributes;
                if (FunctionKeys > MaxFunctionKeys)
                    MaxFunctionKeys = FunctionKeys;
            }
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
        {
            DWORD MouseIdentifier = DeviceInfo->Mouse.Attributes.MouseIdentifier & ~HORIZONTAL_WHEEL_PRESENT;
            DWORD NumberOfButtons = DeviceInfo->Mouse.Attributes.NumberOfButtons;

            NumberOfMice++;
            if (NumberOfButtons > MaxNumberOfButtons)
                MaxNumberOfButtons = NumberOfButtons;
            HasMouseWheel |= MouseIdentifier == WHEELMOUSE_I8042_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_SERIAL_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_HID_HARDWARE;
#if (_WIN32_WINNT >= 0x0600)
            HasHorizontalMouseWheel |= DeviceInfo->Mouse.Attributes.MouseIdentifier & HORIZONTAL_WHEEL_PRESENT;
#endif
        }
    }
    ReleaseDeviceInfoListMutex();

    /* Update metrics */
    gpsi->aiSysMet[SM_MOUSEPRESENT] = NumberOfMice > 0 ? 1 : 0;
    gpsi->aiSysMet[SM_CMOUSEBUTTONS] = MaxNumberOfButtons;
    gpsi->aiSysMet[SM_MOUSEWHEELPRESENT] = HasMouseWheel ? 1 : 0;
#if (_WIN32_WINNT >= 0x0600)
    gpsi->aiSysMet[SM_MOUSEHORIZONTALWHEELPRESENT] = HasHorizontalMouseWheel ? 1 : 0;
#endif
    /* FIXME: show/hide cursor depending of mouse presence */
    TRACE("Mouse present %u, buttons %u, wheel %u\n",
          gpsi->aiSysMet[SM_MOUSEPRESENT],
          gpsi->aiSysMet[SM_CMOUSEBUTTONS],
          gpsi->aiSysMet[SM_MOUSEWHEELPRESENT]);

    if (PreviousNumberOfKeyboards == 0 && NumberOfKeyboards > 0)
    {
        UserEnterExclusive();
        // Register the Window hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_WINKEY, MOD_WIN, 0);
        // Register the Window Snap hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT, MOD_WIN, VK_LEFT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT, MOD_WIN, VK_RIGHT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP, MOD_WIN, VK_UP);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN, MOD_WIN, VK_DOWN);
        // Register the debug hotkeys.
        SetDebugHotKeys();
        UserLeave();
    }
    else if (PreviousNumberOfKeyboards > 0 && NumberOfKeyboards == 0)
    {
        UserEnterExclusive();
        // Unregister the Window hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_WINKEY);
        // Unregister the Window Snap hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN);
        // Unregister the debug hotkeys.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_F12);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SHIFTF12);
        UserLeave();
    }
    gNumberOfKeyboards = NumberOfKeyboards;
    gKeyboardInfo.NumberOfFunctionKeys = MaxFunctionKeys;
    TRACE("Keyboard type %u, subtype %u and number of func keys %u\n",
          gKeyboardInfo.KeyboardIdentifier.Type,
          gKeyboardInfo.KeyboardIdentifier.Subtype,
          gKeyboardInfo.NumberOfFunctionKeys);
}

static
VOID
ProcessKeyboardUpdates(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    KEYBOARD_TYPEMATIC_PARAMETERS GlobalTypematic, LocalTypematic;
    DWORD Updates;

    if (gInputQuiesced) return;
    Updates = InterlockedExchange(&gKeyboardFlags, 0);
    if (!Updates)
        return;

    RtlZeroMemory(&LocalTypematic, sizeof(LocalTypematic));
    RtlZeroMemory(&GlobalTypematic, sizeof(GlobalTypematic));
    GlobalTypematic.Rate = gspv.dwKbdSpeed;
    GlobalTypematic.Delay = gspv.iKbdDelay;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Handle || DeviceInfo->DeviceType != RIM_TYPEKEYBOARD)
            continue;

        if (Updates & KBD_UPDATE_LEDS)
        {
            /* Update the lights on the hardware */
            IntInputDeviceIoControl(DeviceInfo->Handle,
                                  IOCTL_KEYBOARD_SET_INDICATORS,
                                  &gIndicators, sizeof(gIndicators),
                                  NULL, 0);
        }

        if (Updates & KBD_UPDATE_TYPEMATIC)
        {
            /* Update typematic */
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
            LocalTypematic.Rate = CLAMP(GlobalTypematic.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Rate);
            LocalTypematic.Delay = CLAMP(GlobalTypematic.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Delay);
            IntInputDeviceIoControl(DeviceInfo->Handle,
                                  IOCTL_KEYBOARD_SET_TYPEMATIC,
                                  &LocalTypematic, sizeof(LocalTypematic),
                                  NULL, 0);
        }
    }
    ReleaseDeviceInfoListMutex();
}

static NTSTATUS
SetPhysicalInputOnWorker(BOOLEAN Enable)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status = STATUS_SUCCESS, DeviceStatus;
    if (!Enable)
    {
        gInputQuiesced = TRUE;
        AcquireDeviceInfoListMutex();
        for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
        {
            DeviceStatus = CloseInputDevice(DeviceInfo);
            if (!NT_SUCCESS(DeviceStatus)) Status = DeviceStatus;
        }
        ReleaseDeviceInfoListMutex();
        UserEnterExclusive();
        /* A key released during handoff must not remain logically pressed. */
        IntResetPhysicalKeyState();
        UserLeave();
    }
    else
    {
        gInputQuiesced = FALSE;
        ProcessDeviceChanges();
        /* A physical console is not ready if no keyboard can be opened. */
        AcquireDeviceInfoListMutex();
        Status = STATUS_DEVICE_NOT_READY;
        for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
            if (DeviceInfo->Handle && DeviceInfo->ReadPending && DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
            {
                Status = STATUS_SUCCESS;
                break;
            }
        if (!NT_SUCCESS(Status))
        {
            gInputQuiesced = TRUE;
            for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
                CloseInputDevice(DeviceInfo);
        }
        ReleaseDeviceInfoListMutex();
    }
    return Status;
}

/* Runs exclusively on the session's own GUI raw-input thread. The kernel
 * coordinator suppresses ActiveConsoleId throughout a transaction. */
static NTSTATUS
ProcessConsoleDeviceOperation(RC95_CONSOLE_DEVICE_OPERATION Operation)
{
    NTSTATUS Status = STATUS_DEVICE_NOT_READY, InputStatus;
    PDESKTOP Desktop;
    ULONG Index;
    ULONG SessionId = PsGetCurrentProcessSessionId();

    if (!SessionId)
        return STATUS_NOT_SUPPORTED;

    if (Operation == Rc95DeviceQuiesce || Operation == Rc95DeviceDiscard)
    {
        InputStatus = SetPhysicalInputOnWorker(FALSE);
        UserEnterExclusive();
        if (gpdeskInputDesktop)
            IntHideDesktop(gpdeskInputDesktop);
        /* Even on an input-drain failure, attempt to stop display output.
         * The coordinator will not publish ownership unless both succeeded. */
        if (!gpmdev || MDEVOBJ_bDisable(gpmdev))
            Status = InputStatus;
        UserLeave();
        return Status;
    }

    UserEnterExclusive();
    Desktop = Operation == Rc95DeviceRestore ? gpdeskInputDesktop :
                                               gpConsoleSecureDesktop;
    if (!Desktop || Desktop->dwSessionId != SessionId ||
        Desktop->rpwinstaParent != InputWindowStation ||
        !Desktop->pDeskInfo || !Desktop->pDeskInfo->spwnd)
        goto Unlock;

    if (Operation == Rc95DevicePrepare)
    {
        /* Preparation must be non-owning. A detached display must already
         * be disabled; do not open hardware or modify a visible desktop. */
        for (Index = 0; gpmdev && Index < gpmdev->cDev; ++Index)
            if (!gpmdev->dev[Index].ppdev ||
                !(gpmdev->dev[Index].ppdev->flFlags & PDEV_DISABLED))
                goto Unlock;
        if (gInputQuiesced)
            Status = STATUS_SUCCESS;
        goto Unlock;
    }

    if (Operation != Rc95DeviceActivate && Operation != Rc95DeviceRestore)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Unlock;
    }

    if (!gpmdev)
    {
        /* First physical setup belongs to the activation stage, never to
         * CSRSS startup or an arbitrary detached GUI application's DC. */
        PDESKTOP OldDesktop = gpdeskInputDesktop;
        gpdeskInputDesktop = Desktop;
        InputWindowStation->ActiveDesktop = Desktop;
        if (!NT_SUCCESS(InitVideo()) || !co_IntInitializeDesktopGraphics())
        {
            if (gpmdev) MDEVOBJ_bDisable(gpmdev);
            gpdeskInputDesktop = OldDesktop;
            InputWindowStation->ActiveDesktop = OldDesktop;
            goto Unlock;
        }
    }
    if (!gpmdev || !gpmdev->cDev || !MDEVOBJ_bEnable(gpmdev))
        goto Unlock;

    Status = co_IntShowDesktop(Desktop,
                               UserGetSystemMetrics(SM_CXSCREEN),
                               UserGetSystemMetrics(SM_CYSCREEN), TRUE);
    if (NT_SUCCESS(Status))
    {
        if (gpdeskInputDesktop && gpdeskInputDesktop != Desktop)
            IntHideDesktop(gpdeskInputDesktop);
        gpdeskInputDesktop = Desktop;
        InputWindowStation->ActiveDesktop = Desktop;
    }
    else
    {
        IntHideDesktop(Desktop);
        MDEVOBJ_bDisable(gpmdev);
    }

Unlock:
    UserLeave();
    if (NT_SUCCESS(Status) &&
        (Operation == Rc95DeviceActivate || Operation == Rc95DeviceRestore))
    {
        Status = SetPhysicalInputOnWorker(TRUE);
        if (!NT_SUCCESS(Status))
        {
            /* The coordinator will also invoke its rollback operation.
             * Ensure a failed activation does not leave visible output. */
            UserEnterExclusive();
            if (gpdeskInputDesktop) IntHideDesktop(gpdeskInputDesktop);
            if (gpmdev) MDEVOBJ_bDisable(gpmdev);
            UserLeave();
        }
    }
    return Status;
}

static VOID
ProcessInputControl(VOID)
{
    gInputControlStatus = gConsoleRequest ?
        ProcessConsoleDeviceOperation(gConsoleOperation) :
        SetPhysicalInputOnWorker(gInputRequested);
    KeSetEvent(&gInputControl->Complete, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS
QueueInputControl(BOOLEAN ConsoleRequest, BOOLEAN Enable,
                  RC95_CONSOLE_DEVICE_OPERATION Operation)
{
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL ||
        PsGetCurrentThread() == gInputWorkerThread || UserIsEntered())
        return STATUS_INVALID_DEVICE_STATE;

    /* The caller can be attached to this session, but its THREADINFO may
     * belong to another session. Only the RIT performs GUI operations. */
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&gInputControl->Mutex);
    KeClearEvent(&gInputControl->Complete);
    if (InterlockedCompareExchange(&gInputThreadOnline, 0, 0))
    {
        gInputRequested = Enable;
        gConsoleRequest = ConsoleRequest;
        gConsoleOperation = Operation;
        KeSetEvent(&gInputControl->Request, IO_NO_INCREMENT, FALSE);
        if (InterlockedCompareExchange(&gInputThreadOnline, 0, 0))
        {
            KeWaitForSingleObject(&gInputControl->Complete, Executive, KernelMode, FALSE, NULL);
            Status = gInputControlStatus;
        }
    }
    ExReleaseFastMutexUnsafe(&gInputControl->Mutex);
    KeLeaveCriticalRegion();
    return Status;
}

NTSTATUS NTAPI
IntSetPhysicalInputEnabled(BOOLEAN Enable)
{
    return QueueInputControl(FALSE, Enable, Rc95DevicePrepare);
}

static NTSTATUS NTAPI
IntConsoleDeviceDispatch(RC95_CONSOLE_DEVICE_OPERATION Operation)
{
    return QueueInputControl(TRUE, FALSE, Operation);
}

/* Called under USER by Winlogon, with a validated secure desktop. A
 * globally mapped Win32k image will be rejected by the kernel registration. */
NTSTATUS
IntRegisterSecureConsoleDesktop(PDESKTOP Desktop)
{
    static const UNICODE_STRING SecureName = RTL_CONSTANT_STRING(L"Winlogon");
    UNICODE_STRING Name;
    ULONG SessionId = PsGetCurrentProcessSessionId();
    NTSTATUS Status;

    ASSERT(UserIsEnteredExclusive());
    if (!SessionId || gpidLogon != PsGetCurrentProcessId() ||
        !Desktop || Desktop->dwSessionId != SessionId ||
        Desktop->rpwinstaParent != InputWindowStation ||
        !Desktop->pDeskInfo || !Desktop->pDeskInfo->spwnd)
        return STATUS_ACCESS_DENIED;
    RtlInitUnicodeString(&Name, Desktop->pDeskInfo->szDesktopName);
    if (!RtlEqualUnicodeString(&Name, &SecureName, TRUE))
        return STATUS_ACCESS_DENIED;
    if (gpConsoleSecureDesktop)
        return gpConsoleSecureDesktop == Desktop ? STATUS_SUCCESS : STATUS_ALREADY_REGISTERED;

    ObReferenceObject(Desktop);
    gpConsoleSecureDesktop = Desktop;
    Status = Rc95ConsoleRegisterDeviceEndpoint(SessionId,
                                               RC95_CONSOLE_ENDPOINT_CHOOSER,
                                               IntConsoleDeviceDispatch);
    if (!NT_SUCCESS(Status))
    {
        gpConsoleSecureDesktop = NULL;
        ObDereferenceObject(Desktop);
    }
    return Status;
}

VOID
IntUnregisterSecureConsoleDesktop(VOID)
{
    PDESKTOP Desktop;
    ASSERT(UserIsEnteredExclusive());
    Desktop = gpConsoleSecureDesktop;
    gpConsoleSecureDesktop = NULL;
    if (Desktop) ObDereferenceObject(Desktop);
}

/*
 * RawInputThreadMain
 *
 * Reads data from input devices and supports win32 timers
 */
VOID NTAPI
RawInputThreadMain(VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    //LARGE_INTEGER WaitTimeout;
    PVOID WaitObjects[7], pSignaledObject = NULL;
    ULONGLONG NextPowerScan = 0;
    ULONG WaitCount;
    KWAIT_BLOCK WaitBlockArray[RTL_NUMBER_OF(WaitObjects)];
    PVOID ShutdownEvent;
    HWINSTA hWinSta;
    PINPUT_DEVICE_INFO Mouse;
    PINPUT_DEVICE_INFO Keyboard;
    UNICODE_STRING LegacyMouseName = RTL_CONSTANT_STRING(L"\\Device\\PointerClass0");
    UNICODE_STRING LegacyKeyboardName = RTL_CONSTANT_STRING(L"\\Device\\KeyboardClass0");

    if (!PsGetCurrentProcessSessionId()) return;

    gDeviceListChangedEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gDeviceListChangedEvent), USERTAG_PNP);
    if (!gDeviceListChangedEvent) return;
    KeInitializeEvent(gDeviceListChangedEvent, SynchronizationEvent, FALSE);

    gKeyboardUpdatesEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gKeyboardUpdatesEvent), USERTAG_PNP);
    if (!gKeyboardUpdatesEvent)
    {
        ExFreePoolWithTag(gDeviceListChangedEvent, USERTAG_PNP);
        gDeviceListChangedEvent = NULL;
        return;
    }
    KeInitializeEvent(gKeyboardUpdatesEvent, SynchronizationEvent, FALSE);

    //WaitTimeout.QuadPart = (LONGLONG)(-10000000);

    ptiRawInput = GetW32ThreadInfo();
    gInputWorkerThread = PsGetCurrentThread();
    gInputQuiesced = TRUE;

    TRACE("Raw Input Thread %p\n", ptiRawInput);

    KeSetPriorityThread(&PsGetCurrentThread()->Tcb,
                        LOW_REALTIME_PRIORITY + 3);

    if (!InputWindowStation)
        goto FailedStartup;
    Status = ObOpenObjectByPointer(InputWindowStation,
                                   0,
                                   NULL,
                                   MAXIMUM_ALLOWED,
                                   ExWindowStationObjectType,
                                   UserMode,
                                   (PHANDLE)&hWinSta);
    if (!NT_SUCCESS(Status))
        goto FailedStartup;
    UserEnterExclusive();
    if (!UserSetProcessWindowStation(hWinSta))
    {
        UserLeave();
        ObCloseHandle(hWinSta, UserMode);
        goto FailedStartup;
    }
    UserLeave();

    gpDeviceInfoListMutex = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gpDeviceInfoListMutex), USERTAG_SYSTEM);
    if (!gpDeviceInfoListMutex) goto FailedStartup;
    Status = ExInitializeResourceLite(gpDeviceInfoListMutex);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(gpDeviceInfoListMutex, USERTAG_SYSTEM);
        gpDeviceInfoListMutex = NULL;
        goto FailedStartup;
    }

    Mouse = CreateInputDevice(RIM_TYPEMOUSE, &LegacyMouseName);
    Keyboard = CreateInputDevice(RIM_TYPEKEYBOARD, &LegacyKeyboardName);
    UserEnterExclusive();
    StartTheTimers();
    UserLeave();

    PoRequestShutdownEvent(&ShutdownEvent);
    InterlockedExchange(&gInputThreadOnline, 1);
    for (;;)
    {
        /* Reset WaitHandles array */
        WaitObjects[0] = ShutdownEvent;
        WaitObjects[1] = MasterTimer;
        WaitObjects[2] = gDeviceListChangedEvent;
        WaitObjects[3] = gKeyboardUpdatesEvent;
        WaitObjects[4] = &gInputControl->Request;
        WaitCount = 5;
        if (Mouse) WaitObjects[WaitCount++] = Mouse->ReadEvent;
        if (Keyboard) WaitObjects[WaitCount++] = Keyboard->ReadEvent;

        Status = KeWaitForMultipleObjects(WaitCount,
                                          WaitObjects,
                                          WaitAny,
                                          UserRequest,
                                          KernelMode,
                                          FALSE,
                                          NULL,//&WaitTimeout,
                                          WaitBlockArray);

        if ((Status >= STATUS_WAIT_0) &&
            (Status < (STATUS_WAIT_0 + WaitCount)))
        {
            /* Some device has finished reading */
            pSignaledObject = WaitObjects[Status - STATUS_WAIT_0];

            if (pSignaledObject == &gInputControl->Request)
                ProcessInputControl();
            else if (Mouse && pSignaledObject == Mouse->ReadEvent)
                ProcessInputCompletion(Mouse);
            else if (Keyboard && pSignaledObject == Keyboard->ReadEvent)
                ProcessInputCompletion(Keyboard);
            else if (pSignaledObject == gDeviceListChangedEvent)
            {
                ProcessDeviceChanges();
            }
            else if (pSignaledObject == gKeyboardUpdatesEvent)
            {
                ProcessKeyboardUpdates();
            }
            else if (pSignaledObject == MasterTimer)
            {
                ProcessTimers();
                /* Retry a failed allocation and observe console ownership
                 * changes even when no physical setting changes. */
                if (KeQueryInterruptTime() >= NextPowerScan)
                {
                    NextPowerScan = KeQueryInterruptTime() + 10000000ULL;
                    UserEnterExclusive();
                    IntDispatchPowerNotifications();
                    UserLeave();
                }
            }
            else if (pSignaledObject == ShutdownEvent)
            {
                break;
            }
            else ASSERT(FALSE);
        }
    }

    InterlockedExchange(&gInputThreadOnline, 0);
    gInputWorkerThread = NULL;
    gInputControlStatus = STATUS_DEVICE_NOT_READY;
    KeSetEvent(&gInputControl->Complete, IO_NO_INCREMENT, FALSE);
    gInputQuiesced = TRUE;
    AcquireDeviceInfoListMutex();
    while (gpInputDeviceInfo)
    {
        DeviceInfo = gpInputDeviceInfo;
        gpInputDeviceInfo = DeviceInfo->pNextDeviceInfo;
        if (!NT_SUCCESS(CloseInputDevice(DeviceInfo)))
        {
            /* Do not free memory still owned by a lower driver. */
            ERR("Input device drain failed during shutdown\n");
            continue;
        }
        ObDereferenceObject(DeviceInfo->ReadEvent);
        ZwClose(DeviceInfo->ReadEventHandle);
        ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
    }
    gpInputDeviceInfo = NULL;
    ReleaseDeviceInfoListMutex();

    ExDeleteResourceLite(gpDeviceInfoListMutex);
    ExFreePoolWithTag(gpDeviceInfoListMutex, USERTAG_SYSTEM);
    gpDeviceInfoListMutex = NULL;

FailedStartup:
    gInputWorkerThread = NULL;
    ptiRawInput = NULL;
    ExFreePoolWithTag(gDeviceListChangedEvent, USERTAG_PNP);
    gDeviceListChangedEvent = NULL;
    ExFreePoolWithTag(gKeyboardUpdatesEvent, USERTAG_PNP);
    gKeyboardUpdatesEvent = NULL;

    ERR("Raw Input Thread Exit!\n");
}

/*
 * InitInputImpl
 *
 * Inits input implementation
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
InitInputImpl(VOID)
{
    MasterTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(KTIMER), USERTAG_SYSTEM);
    if (!MasterTimer)
    {
        ERR("Failed to allocate memory\n");
        ASSERT(FALSE);
        return STATUS_UNSUCCESSFUL;
    }
    KeInitializeTimer(MasterTimer);
    gInputControl = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gInputControl), USERTAG_SYSTEM);
    if (!gInputControl)
    {
        ExFreePoolWithTag(MasterTimer, USERTAG_SYSTEM);
        MasterTimer = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ExInitializeFastMutex(&gInputControl->Mutex);
    KeInitializeEvent(&gInputControl->Request, SynchronizationEvent, FALSE);
    KeInitializeEvent(&gInputControl->Complete, NotificationEvent, FALSE);

    return STATUS_SUCCESS;
}

BOOL FASTCALL
IntBlockInput(PTHREADINFO pti, BOOL BlockIt)
{
    PTHREADINFO OldBlock;
    ASSERT(pti);

    if(!pti->rpdesk || ((pti->TIF_flags & TIF_INCLEANUP) && BlockIt))
    {
        /*
         * Fail blocking if exiting the thread
         */

        return FALSE;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if(!ThreadHasInputAccess(pti) ||
       !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    ASSERT(pti->rpdesk);
    OldBlock = pti->rpdesk->BlockInputThread;
    if(OldBlock)
    {
        if(OldBlock != pti)
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
        return OldBlock == NULL;
    }

    pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
    return OldBlock == NULL;
}

BOOL
APIENTRY
NtUserBlockInput(
    BOOL BlockIt)
{
    BOOL ret;

    TRACE("Enter NtUserBlockInput\n");
    UserEnterExclusive();

    ret = IntBlockInput(PsGetCurrentThreadWin32Thread(), BlockIt);

    UserLeave();
    TRACE("Leave NtUserBlockInput, ret=%i\n", ret);

    return ret;
}

BOOL
FASTCALL
IsRemoveAttachThread(PTHREADINFO pti)
{
    NTSTATUS Status;
    PATTACHINFO pai;
    BOOL Ret = TRUE;
    PTHREADINFO ptiFrom = NULL, ptiTo = NULL;

    do
    {
       if (!gpai) return TRUE;

       pai = gpai; // Bottom of the list.

       do
       {
          if (pai->pti2 == pti)
          {
             ptiFrom = pai->pti1;
             ptiTo = pti;
             break;
          }
          if (pai->pti1 == pti)
          {
             ptiFrom = pti;
             ptiTo = pai->pti2;
             break;
          }
          pai = pai->paiNext;

       } while (pai);

       if (!pai && !ptiFrom && !ptiTo) break;

       Status = UserAttachThreadInput(ptiFrom, ptiTo, FALSE);
       if (!NT_SUCCESS(Status)) Ret = FALSE;

    } while (Ret);

    return Ret;
}

NTSTATUS FASTCALL
UserAttachThreadInput(PTHREADINFO ptiFrom, PTHREADINFO ptiTo, BOOL fAttach)
{
    MSG msg;
    PATTACHINFO pai;
    PCURICON_OBJECT CurIcon;

    /* Can not be the same thread. */
    if (ptiFrom == ptiTo) return STATUS_INVALID_PARAMETER;

    /* Do not attach to system threads or between different desktops. */
    if (ptiFrom->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiTo->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiFrom->rpdesk != ptiTo->rpdesk)
        return STATUS_ACCESS_DENIED;

    /* MSDN Note:
       Keyboard and mouse events received by both threads are processed by the thread specified by the idAttachTo.
     */

    /* If Attach set, allocate and link. */
    if (fAttach)
    {
        pai = ExAllocatePoolWithTag(PagedPool, sizeof(ATTACHINFO), USERTAG_ATTACHINFO);
        if (!pai) return STATUS_NO_MEMORY;

        pai->paiNext = gpai;
        pai->pti1 = ptiFrom;
        pai->pti2 = ptiTo;
        gpai = pai;
        paiCount++;
        ERR("Attach Allocated! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);

        if (ptiTo->MessageQueue != ptiFrom->MessageQueue)
        {

           ptiTo->MessageQueue->iCursorLevel -= ptiFrom->iCursorLevel;

           if (ptiFrom->MessageQueue == gpqForeground)
           {
              ERR("ptiFrom is Foreground\n");
              ptiTo->MessageQueue->spwndActive  = ptiFrom->MessageQueue->spwndActive;
              ptiTo->MessageQueue->spwndFocus   = ptiFrom->MessageQueue->spwndFocus;
              ptiTo->MessageQueue->spwndCapture = ptiFrom->MessageQueue->spwndCapture;
              ptiTo->MessageQueue->QF_flags    ^= ((ptiTo->MessageQueue->QF_flags ^ ptiFrom->MessageQueue->QF_flags) & QF_CAPTURELOCKED);
              RtlCopyMemory(&ptiTo->MessageQueue->CaretInfo,
                            &ptiFrom->MessageQueue->CaretInfo,
                            sizeof(ptiTo->MessageQueue->CaretInfo));
              IntSetFocusMessageQueue(NULL);
              IntSetFocusMessageQueue(ptiTo->MessageQueue);
              gptiForeground = ptiTo;
           }
           else
           {
              ERR("ptiFrom NOT Foreground\n");
              if ( ptiTo->MessageQueue->spwndActive == 0 )
                  ptiTo->MessageQueue->spwndActive = ptiFrom->MessageQueue->spwndActive;
              if ( ptiTo->MessageQueue->spwndFocus == 0 )
                  ptiTo->MessageQueue->spwndFocus  = ptiFrom->MessageQueue->spwndFocus;
           }

           CurIcon = ptiFrom->MessageQueue->CursorObject;

           MsqDestroyMessageQueue(ptiFrom);

           if (CurIcon)
           {
              // Could be global. Keep it above the water line!
              UserReferenceObject(CurIcon);
           }

           if (CurIcon && UserObjectInDestroy(UserHMGetHandle(CurIcon)))
           {
              UserDereferenceObject(CurIcon);
              CurIcon = NULL;
           }

           ptiFrom->MessageQueue = ptiTo->MessageQueue;

           // Pass cursor From if To is null. Pass test_SetCursor parent_id == current pti ID.
           if (CurIcon && ptiTo->MessageQueue->CursorObject == NULL)
           {
              ERR("ptiTo receiving ptiFrom Cursor\n");
              ptiTo->MessageQueue->CursorObject = CurIcon;
           }

           ptiFrom->MessageQueue->cThreads++;
           ERR("ptiTo S Share count %u\n", ptiFrom->MessageQueue->cThreads);

           IntReferenceMessageQueue(ptiTo->MessageQueue);
        }
        else
        {
           ERR("Attach Threads are already associated!\n");
        }
    }
    else /* If clear, unlink and free it. */
    {
        BOOL Hit = FALSE;
        PATTACHINFO *ppai;

        if (!gpai) return STATUS_INVALID_PARAMETER;

        /* Search list and free if found or return false. */
        ppai = &gpai;
        while (*ppai != NULL)
        {
           if ( (*ppai)->pti2 == ptiTo && (*ppai)->pti1 == ptiFrom )
           {
              pai = *ppai;
              /* Remove it from the list */
              *ppai = (*ppai)->paiNext;
              ExFreePoolWithTag(pai, USERTAG_ATTACHINFO);
              paiCount--;
              Hit = TRUE;
              break;
           }
           ppai = &((*ppai)->paiNext);
        }

        if (!Hit) return STATUS_INVALID_PARAMETER;

        ERR("Attach Free! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);

        if (ptiTo->MessageQueue == ptiFrom->MessageQueue)
        {
           PWND spwndActive = ptiTo->MessageQueue->spwndActive;
           PWND spwndFocus  = ptiTo->MessageQueue->spwndFocus;

           if (gptiForeground == ptiFrom)
           {
              ERR("ptiTo is now pti FG.\n");
              // MessageQueue foreground is set so switch threads.
              gptiForeground = ptiTo;
           }
           ptiTo->MessageQueue->cThreads--;
           ERR("ptiTo E Share count %u\n", ptiTo->MessageQueue->cThreads);
           ASSERT(ptiTo->MessageQueue->cThreads >= 1);

           IntDereferenceMessageQueue(ptiTo->MessageQueue);

           ptiFrom->MessageQueue = MsqCreateMessageQueue(ptiFrom);

           if (spwndActive)
           {
              if (spwndActive->head.pti == ptiFrom)
              {
                 ptiFrom->MessageQueue->spwndActive = spwndActive;
                 ptiTo->MessageQueue->spwndActive = 0;
              }
           }
           if (spwndFocus)
           {
              if (spwndFocus->head.pti == ptiFrom)
              {
                 ptiFrom->MessageQueue->spwndFocus = spwndFocus;
                 ptiTo->MessageQueue->spwndFocus = 0;
              }
           }
           ptiTo->MessageQueue->iCursorLevel -= ptiFrom->iCursorLevel;
        }
        else
        {
           ERR("Detaching Threads are not associated!\n");
        }
    }
    /* Note that key state, which can be ascertained by calls to the GetKeyState
       or GetKeyboardState function, is reset after a call to AttachThreadInput.
       ATM which one?
     */
    RtlCopyMemory(ptiTo->MessageQueue->afKeyState, gafAsyncKeyState, sizeof(gafAsyncKeyState));

    ptiTo->MessageQueue->msgDblClk.message = 0;

    /* Generate mouse move message */
    msg.message = WM_MOUSEMOVE;
    msg.wParam = UserGetMouseButtonsState();
    msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
    msg.pt = gpsi->ptCursor;
    co_MsqInsertMouseMessage(&msg, 0, 0, TRUE);

    return STATUS_SUCCESS;
}

BOOL
APIENTRY
NtUserAttachThreadInput(
    IN DWORD idAttach,
    IN DWORD idAttachTo,
    IN BOOL fAttach)
{
  NTSTATUS Status;
  PTHREADINFO pti, ptiTo;
  BOOL Ret = FALSE;

  UserEnterExclusive();
  TRACE("Enter NtUserAttachThreadInput %s\n",(fAttach ? "TRUE" : "FALSE" ));

  pti = IntTID2PTI(UlongToHandle(idAttach));
  ptiTo = IntTID2PTI(UlongToHandle(idAttachTo));

  if ( !pti || !ptiTo )
  {
     TRACE("AttachThreadInput pti or ptiTo NULL.\n");
     EngSetLastError(ERROR_INVALID_PARAMETER);
     goto Exit;
  }

  Status = UserAttachThreadInput( pti, ptiTo, fAttach);
  if (!NT_SUCCESS(Status))
  {
     TRACE("AttachThreadInput Error Status 0x%x. \n",Status);
     EngSetLastError(RtlNtStatusToDosError(Status));
  }
  else Ret = TRUE;

Exit:
  TRACE("Leave NtUserAttachThreadInput, ret=%d\n",Ret);
  UserLeave();
  return Ret;
}

/*
 * NtUserSendInput
 *
 * Generates input events from software
 */
UINT
APIENTRY
NtUserSendInput(
    UINT nInputs,
    LPINPUT pInput,
    INT cbSize)
{
    PTHREADINFO pti;
    UINT uRet = 0;

    TRACE("Enter NtUserSendInput\n");
    UserEnterExclusive();

    pti = PsGetCurrentThreadWin32Thread();
    ASSERT(pti);

    if (!pti->rpdesk)
    {
        goto cleanup;
    }

    if (!nInputs || !pInput || cbSize != sizeof(INPUT))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto cleanup;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if (!ThreadHasInputAccess(pti) ||
        !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto cleanup;
    }

    while (nInputs--)
    {
        INPUT SafeInput;
        NTSTATUS Status;

        Status = MmCopyFromCaller(&SafeInput, pInput++, sizeof(INPUT));
        if (!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            goto cleanup;
        }

        switch (SafeInput.type)
        {
            case INPUT_MOUSE:
                if (UserSendMouseInput(&SafeInput.mi, TRUE))
                    uRet++;
                break;
            case INPUT_KEYBOARD:
                if (UserSendKeyboardInput(&SafeInput.ki, TRUE))
                    uRet++;
                break;
            case INPUT_HARDWARE:
                FIXME("INPUT_HARDWARE not supported!\n");
                break;
            default:
                ERR("SendInput(): Invalid input type: 0x%x\n", SafeInput.type);
                break;
        }
    }

cleanup:
    TRACE("Leave NtUserSendInput, ret=%u\n", uRet);
    UserLeave();
    return uRet;
}

/* EOF */
