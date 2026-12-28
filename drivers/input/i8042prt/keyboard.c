/*
 * PROJECT:     ReactOS i8042 (ps/2 keyboard-mouse controller) driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/input/i8042prt/keyboard.c
 * PURPOSE:     Keyboard specific functions
 * PROGRAMMERS: Copyright Victor Kirhenshtein (sauros@iname.com)
                Copyright Jason Filby (jasonfilby@yahoo.com)
                Copyright Martijn Vernooij (o112w8r02@sneakemail.com)
                Copyright 2006-2007 Hervé Poussineau (hpoussin@reactos.org)
 */

/* INCLUDES ****************************************************************/

#include "i8042prt.h"

#include <poclass.h>
#include <ndk/kdfuncs.h>

#include <debug.h>

/* GLOBALS *******************************************************************/

static IO_WORKITEM_ROUTINE i8042PowerWorkItem;
static KDEFERRED_ROUTINE i8042KbdDpcRoutine;

/* This structure starts with the same layout as KEYBOARD_INDICATOR_TRANSLATION */
typedef struct _LOCAL_KEYBOARD_INDICATOR_TRANSLATION {
	USHORT NumberOfIndicatorKeys;
	INDICATOR_LIST IndicatorList[3];
} LOCAL_KEYBOARD_INDICATOR_TRANSLATION, *PLOCAL_KEYBOARD_INDICATOR_TRANSLATION;

static LOCAL_KEYBOARD_INDICATOR_TRANSLATION IndicatorTranslation = { 3, {
	{0x3A, KEYBOARD_CAPS_LOCK_ON},
	{0x45, KEYBOARD_NUM_LOCK_ON},
	{0x46, KEYBOARD_SCROLL_LOCK_ON}}};

/* FUNCTIONS *****************************************************************/

/*
 * These functions are callbacks for filter driver custom interrupt
 * service routines.
 */
static VOID NTAPI
i8042KbdIsrWritePort(IN PVOID Context, IN UCHAR Value)
{
    PI8042_KEYBOARD_EXTENSION Extension = Context;
    i8042IsrWritePort(Extension->Common.PortDeviceExtension, Value, 0);
}

static VOID NTAPI
i8042KbdQueuePacket(
	IN PVOID Context)
{
	PI8042_KEYBOARD_EXTENSION DeviceExtension;

	DeviceExtension = (PI8042_KEYBOARD_EXTENSION)Context;

	DeviceExtension->KeyComplete = TRUE;
	DeviceExtension->KeysInBuffer++;
	if (DeviceExtension->KeysInBuffer > DeviceExtension->Common.PortDeviceExtension->Settings.KeyboardDataQueueSize)
	{
		WARN_(I8042PRT, "Keyboard buffer overflow\n");
		DeviceExtension->KeysInBuffer--;
	}

	TRACE_(I8042PRT, "Irq completes key\n");
	KeInsertQueueDpc(&DeviceExtension->DpcKeyboard, NULL, NULL);
}

/*
 * These functions are callbacks for filter driver custom
 * initialization routines.
 */
NTSTATUS NTAPI
i8042SynchWritePortKbd(
	IN PVOID Context,
	IN UCHAR Value,
	IN BOOLEAN WaitForAck)
{
	return i8042SynchWritePort(
		(PPORT_DEVICE_EXTENSION)Context,
		0,
		Value,
		WaitForAck);
}

/*
 * Process the keyboard internal device requests
 */
VOID NTAPI
i8042KbdStartIo(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PIO_STACK_LOCATION Stack;
	PI8042_KEYBOARD_EXTENSION DeviceExtension;
	PPORT_DEVICE_EXTENSION PortDeviceExtension;
	UCHAR Packet[2];

	Stack = IoGetCurrentIrpStackLocation(Irp);
	DeviceExtension = (PI8042_KEYBOARD_EXTENSION)DeviceObject->DeviceExtension;
	PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;

	switch (Stack->Parameters.DeviceIoControl.IoControlCode)
	{
		case IOCTL_INTERNAL_I8042_CONTROLLER_WRITE_BUFFER:
		case IOCTL_INTERNAL_I8042_KEYBOARD_WRITE_BUFFER:
			i8042StartRawPacket(&DeviceExtension->Common, Irp);
			break;
		case IOCTL_KEYBOARD_SET_INDICATORS:
		{
			PKEYBOARD_INDICATOR_PARAMETERS Parameters = Irp->AssociatedIrp.SystemBuffer;
			TRACE_(I8042PRT, "IOCTL_KEYBOARD_SET_INDICATORS\n");
			INFO_(I8042PRT, "Leds: {%s%s%s }\n",
				Parameters->LedFlags & KEYBOARD_CAPS_LOCK_ON ? " CAPSLOCK" : "",
				Parameters->LedFlags & KEYBOARD_NUM_LOCK_ON ? " NUMLOCK" : "",
				Parameters->LedFlags & KEYBOARD_SCROLL_LOCK_ON ? " SCROLLLOCK" : "");

			Packet[0] = KBD_CMD_SET_LEDS;
			Packet[1] = 0;
			if (Parameters->LedFlags & KEYBOARD_CAPS_LOCK_ON)
				Packet[1] |= KBD_LED_CAPS;

			if (Parameters->LedFlags & KEYBOARD_NUM_LOCK_ON)
				Packet[1] |= KBD_LED_NUM;

			if (Parameters->LedFlags & KEYBOARD_SCROLL_LOCK_ON)
				Packet[1] |= KBD_LED_SCROLL;

			i8042StartPacket(
				PortDeviceExtension,
				&DeviceExtension->Common,
				Packet,
				2,
				Irp);
			break;
		}
		case IOCTL_KEYBOARD_SET_TYPEMATIC:
		{
			PKEYBOARD_TYPEMATIC_PARAMETERS Parameters = Irp->AssociatedIrp.SystemBuffer;
			ULONG Code, BestCode = 0, BestError = MAXULONG, Rate, Error;

			for (Code = 0; Code < 32; Code++)
			{
				Rate = 240000 / ((8 + (Code & 7)) << (Code >> 3));
				Error = Rate > Parameters->Rate * 1000 ?
				        Rate - Parameters->Rate * 1000 :
				        Parameters->Rate * 1000 - Rate;
				if (Error < BestError)
				{
					BestError = Error;
					BestCode = Code;
				}
			}
			Packet[0] = 0xF3; /* Set typematic rate and delay */
			Packet[1] = (UCHAR)(BestCode | ((Parameters->Delay / 250 - 1) << 5));
			i8042StartPacket(PortDeviceExtension, &DeviceExtension->Common,
			                 Packet, sizeof(Packet), Irp);
			break;
		}
		default:
		{
			ERR_(I8042PRT, "Unknown ioctl code 0x%lx\n",
				Stack->Parameters.DeviceIoControl.IoControlCode);
			Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
			IoCompleteRequest(Irp, IO_NO_INCREMENT);
		}
	}
}

/* System-button event IRPs share the same cancel lock as command IRPs.
 * Each pending request owns its FDO remove lock until exactly one path
 * detaches it and completes it. */
static VOID
i8042CompletePowerEvent(IN PI8042_KEYBOARD_EXTENSION Extension, IN PIRP Irp,
                        IN NTSTATUS Status, IN ULONG Key)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    if (NT_SUCCESS(Status))
    {
        *(PULONG)Irp->AssociatedIrp.SystemBuffer = Key;
        Irp->IoStatus.Information = sizeof(ULONG);
    }
    IoReleaseRemoveLock(&Extension->Common.CommandRemoveLock, Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID NTAPI
i8042PowerEventCancel(IN PDEVICE_OBJECT DeviceObject, IN PIRP Irp)
{
    PI8042_KEYBOARD_EXTENSION Extension = DeviceObject->DeviceExtension;
    ASSERT(Extension->PowerIrp == Irp);
    Extension->PowerIrp = NULL;
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    i8042CompletePowerEvent(Extension, Irp, STATUS_CANCELLED, 0);
}

VOID
i8042CancelPowerEvent(IN PI8042_KEYBOARD_EXTENSION Extension, IN NTSTATUS Status)
{
    KIRQL Irql;
    PIRP Irp;
    IoAcquireCancelSpinLock(&Irql);
    Irp = Extension->PowerIrp;
    Extension->PowerIrp = NULL;
    if (Irp)
        IoSetCancelRoutine(Irp, NULL);
    IoReleaseCancelSpinLock(Irql);
    if (Irp)
        i8042CompletePowerEvent(Extension, Irp, Status, 0);
}

VOID
i8042FreeKeyboardResources(IN PI8042_KEYBOARD_EXTENSION Extension)
{
    if (Extension->PowerInterfaceName.Buffer)
    {
        IoSetDeviceInterfaceState(&Extension->PowerInterfaceName, FALSE);
        RtlFreeUnicodeString(&Extension->PowerInterfaceName);
    }
    if (Extension->PowerWorkItem)
    {
        IoFreeWorkItem(Extension->PowerWorkItem);
        Extension->PowerWorkItem = NULL;
    }
    if (Extension->DebugWorkItem)
    {
        IoFreeWorkItem(Extension->DebugWorkItem);
        Extension->DebugWorkItem = NULL;
    }
    if (Extension->KeyboardBuffer)
    {
        ExFreePoolWithTag(Extension->KeyboardBuffer, I8042PRT_TAG);
        Extension->KeyboardBuffer = NULL;
    }
}

static VOID NTAPI
i8042PowerWorkItem(IN PDEVICE_OBJECT DeviceObject, IN PVOID Context)
{
    PI8042_KEYBOARD_EXTENSION Extension = Context;
    PIRP WaitingIrp = NULL;
    ULONG Key = 0;
    KIRQL Irql;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);
    if (Extension->Common.Quiescing)
        goto done;
    if (Extension->NewCaps != Extension->ReportedCaps)
    {
        i8042CancelPowerEvent(Extension, STATUS_UNSUCCESSFUL);
        if (!Extension->PowerInterfaceName.Buffer)
        {
            Status = IoRegisterDeviceInterface(Extension->Common.Pdo,
                       &GUID_DEVICE_SYS_BUTTON, NULL, &Extension->PowerInterfaceName);
            if (!NT_SUCCESS(Status))
                goto done;
        }
        else
        {
            Status = IoSetDeviceInterfaceState(&Extension->PowerInterfaceName, FALSE);
            if (!NT_SUCCESS(Status))
                goto done;
        }
        Status = IoSetDeviceInterfaceState(&Extension->PowerInterfaceName, TRUE);
        if (!NT_SUCCESS(Status))
            goto done;
    }

    IoAcquireCancelSpinLock(&Irql);
    if (!Extension->Common.Quiescing && Extension->PowerIrp && Extension->LastPowerKey)
    {
        WaitingIrp = Extension->PowerIrp;
        Extension->PowerIrp = NULL;
        IoSetCancelRoutine(WaitingIrp, NULL);
        Key = InterlockedExchange((PLONG)&Extension->LastPowerKey, 0);
    }
    IoReleaseCancelSpinLock(Irql);
    if (WaitingIrp)
        i8042CompletePowerEvent(Extension, WaitingIrp, STATUS_SUCCESS, Key);
done:
    IoReleaseRemoveLock(&Extension->Common.CommandRemoveLock, &Extension->PowerWorkItem);
    /* IoQueueWorkItem keeps the FDO referenced until this callback returns. */
    InterlockedExchange(&Extension->PowerWorkQueued, 0);
}

/* Called while the shared interrupt lock protects the input queue.
 * Remove only the power keys, preserving all ordinary entries. */
static BOOLEAN
i8042FilterPowerKeys(IN PI8042_KEYBOARD_EXTENSION Extension)
{
    ULONG Read, Write = 0, Key;
    BOOLEAN Notify = FALSE;
    PKEYBOARD_INPUT_DATA Input;

    for (Read = 0; Read < Extension->KeysInBuffer; ++Read)
    {
        Input = Extension->KeyboardBuffer + Read;
        Key = 0;
        if (Input->Flags & KEY_E0)
        {
            switch (Input->MakeCode)
            {
                case KEYBOARD_POWER_CODE: Key = SYS_BUTTON_POWER; break;
                case KEYBOARD_SLEEP_CODE: Key = SYS_BUTTON_SLEEP; break;
                case KEYBOARD_WAKE_CODE: Key = SYS_BUTTON_WAKE; break;
            }
        }
        if (!Key)
        {
            if (Write != Read)
                Extension->KeyboardBuffer[Write] = *Input;
            ++Write;
            continue;
        }
        if (!(Input->Flags & KEY_BREAK))
        {
            Extension->NewCaps |= Key;
            InterlockedExchange((PLONG)&Extension->LastPowerKey, Key);
            Notify = TRUE;
        }
    }
    Extension->KeysInBuffer = Write;
    return Notify;
}

static VOID
i8042QueuePowerWork(IN PI8042_KEYBOARD_EXTENSION Extension)
{
    if (!Extension->Common.Quiescing &&
        InterlockedCompareExchange(&Extension->PowerWorkQueued, 1, 0) == 0)
    {
        if (NT_SUCCESS(IoAcquireRemoveLock(&Extension->Common.CommandRemoveLock,
                                           &Extension->PowerWorkItem)))
            IoQueueWorkItem(Extension->PowerWorkItem, i8042PowerWorkItem,
                            DelayedWorkQueue, Extension);
        else
            InterlockedExchange(&Extension->PowerWorkQueued, 0);
    }
}

static VOID NTAPI
i8042KbdDpcRoutine(
	IN PKDPC Dpc,
	IN PVOID DeferredContext,
	IN PVOID SystemArgument1,
	IN PVOID SystemArgument2)
{
	PI8042_KEYBOARD_EXTENSION DeviceExtension;
	PPORT_DEVICE_EXTENSION PortDeviceExtension;
	ULONG KeysTransferred = 0;
	ULONG KeysInBufferCopy;
	KIRQL Irql;
	PKINTERRUPT Interrupt;
	CONNECT_DATA Connection;
	BOOLEAN Notify;

	UNREFERENCED_PARAMETER(Dpc);
	UNREFERENCED_PARAMETER(SystemArgument1);
	UNREFERENCED_PARAMETER(SystemArgument2);

	__analysis_assume(DeferredContext != NULL);
	DeviceExtension = DeferredContext;
	PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;
	if (DeviceExtension->Common.Quiescing)
		return;
	Interrupt = PortDeviceExtension->HighestDIRQLInterrupt;

	/* This DPC also completes command packets, such as setting the LEDs */
	i8042PacketDpc(PortDeviceExtension);
	if (!DeviceExtension->KeyComplete)
		return;

	/* We got the interrupt as it was being enabled, too bad */
	if (!Interrupt)
		return;

	Irql = KeAcquireInterruptSpinLock(Interrupt);

	DeviceExtension->KeyComplete = FALSE;
	Notify = i8042FilterPowerKeys(DeviceExtension);
	KeysInBufferCopy = DeviceExtension->KeysInBuffer;
	Connection = DeviceExtension->KeyboardData;

	KeReleaseInterruptSpinLock(Interrupt, Irql);

	if (Notify)
		i8042QueuePowerWork(DeviceExtension);
	if (!KeysInBufferCopy)
		return;

	TRACE_(I8042PRT, "Send a key\n");

	if (!Connection.ClassService)
		KeysTransferred = KeysInBufferCopy;
	else
	{

	INFO_(I8042PRT, "Sending %lu key(s)\n", KeysInBufferCopy);
	(*(PSERVICE_CALLBACK_ROUTINE)Connection.ClassService)(
		Connection.ClassDeviceObject,
		DeviceExtension->KeyboardBuffer,
		DeviceExtension->KeyboardBuffer + KeysInBufferCopy,
		&KeysTransferred);
	}

	/* Validate that the callback didn't change the Irql. */
	ASSERT(KeGetCurrentIrql() == Irql);

	Irql = KeAcquireInterruptSpinLock(Interrupt);
	/* Bound the callback's consumed count to the offered snapshot. */
	if (KeysTransferred > KeysInBufferCopy)
		KeysTransferred = KeysInBufferCopy;
	if (KeysTransferred > DeviceExtension->KeysInBuffer)
		KeysTransferred = DeviceExtension->KeysInBuffer;
	DeviceExtension->KeysInBuffer -= KeysTransferred;
	if (KeysTransferred && DeviceExtension->KeysInBuffer)
		RtlMoveMemory(DeviceExtension->KeyboardBuffer,
		              DeviceExtension->KeyboardBuffer + KeysTransferred,
		              DeviceExtension->KeysInBuffer * sizeof(KEYBOARD_INPUT_DATA));
	KeReleaseInterruptSpinLock(Interrupt, Irql);
}

/*
 * Runs the keyboard IOCTL dispatch.
 */
NTSTATUS NTAPI
i8042KbdDeviceControl(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PIO_STACK_LOCATION Stack;
	PI8042_KEYBOARD_EXTENSION DeviceExtension;
	NTSTATUS Status;

	Stack = IoGetCurrentIrpStackLocation(Irp);
	Irp->IoStatus.Information = 0;
	DeviceExtension = (PI8042_KEYBOARD_EXTENSION)DeviceObject->DeviceExtension;

	switch (Stack->Parameters.DeviceIoControl.IoControlCode)
	{
		case IOCTL_GET_SYS_BUTTON_CAPS:
		{
			/* Part of GUID_DEVICE_SYS_BUTTON interface */
			PULONG pCaps;
			TRACE_(I8042PRT, "IOCTL_GET_SYS_BUTTON_CAPS\n");

			if (Stack->Parameters.DeviceIoControl.OutputBufferLength != sizeof(ULONG))
				Status = STATUS_INVALID_PARAMETER;
			else
			{
				pCaps = (PULONG)Irp->AssociatedIrp.SystemBuffer;
				*pCaps = DeviceExtension->NewCaps;
				DeviceExtension->ReportedCaps = DeviceExtension->NewCaps;
				Irp->IoStatus.Information = sizeof(ULONG);
				Status = STATUS_SUCCESS;
			}
			break;
		}
		case IOCTL_GET_SYS_BUTTON_EVENT:
		{
			KIRQL Irql;
			ULONG Key = 0;
			if (Stack->Parameters.DeviceIoControl.OutputBufferLength != sizeof(ULONG))
			{
				Status = STATUS_INVALID_PARAMETER;
				break;
			}
			Status = IoAcquireRemoveLock(&DeviceExtension->Common.CommandRemoveLock, Irp);
			if (!NT_SUCCESS(Status))
				break;
			IoAcquireCancelSpinLock(&Irql);
			if (Irp->Cancel)
				Status = STATUS_CANCELLED;
			else if (DeviceExtension->Common.Quiescing ||
			         DeviceExtension->Common.PnpState != dsStarted)
				Status = STATUS_DEVICE_NOT_READY;
			else if (DeviceExtension->PowerIrp)
				Status = STATUS_DEVICE_BUSY;
			else if ((Key = InterlockedExchange((PLONG)&DeviceExtension->LastPowerKey, 0)) != 0)
				Status = STATUS_SUCCESS;
			else
			{
				IoMarkIrpPending(Irp);
				IoSetCancelRoutine(Irp, i8042PowerEventCancel);
				DeviceExtension->PowerIrp = Irp;
				IoReleaseCancelSpinLock(Irql);
				return STATUS_PENDING;
			}
			IoReleaseCancelSpinLock(Irql);
			i8042CompletePowerEvent(DeviceExtension, Irp, Status, Key);
			return Status;
		}
		default:
		{
			ERR_(I8042PRT, "IRP_MJ_DEVICE_CONTROL / unknown ioctl code 0x%lx\n",
				Stack->Parameters.DeviceIoControl.IoControlCode);
			return ForwardIrpAndForget(DeviceObject, Irp);
		}
	}

	if (Status != STATUS_PENDING)
	{
		Irp->IoStatus.Status = Status;
		IoCompleteRequest(Irp, IO_NO_INCREMENT);
	}

	return Status;
}

VOID
NTAPI
i8042InitializeKeyboardAttributes(
    PI8042_KEYBOARD_EXTENSION DeviceExtension)
{
    PPORT_DEVICE_EXTENSION PortDeviceExtension;
    PI8042_SETTINGS Settings;
    PKEYBOARD_ATTRIBUTES KeyboardAttributes;

    PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;
    Settings = &PortDeviceExtension->Settings;

    KeyboardAttributes = &DeviceExtension->KeyboardAttributes;

    KeyboardAttributes->KeyboardIdentifier.Type = (UCHAR)Settings->OverrideKeyboardType;
    KeyboardAttributes->KeyboardIdentifier.Subtype = (UCHAR)Settings->OverrideKeyboardSubtype;
    KeyboardAttributes->NumberOfFunctionKeys = 12;
    KeyboardAttributes->NumberOfIndicators = 3;
    KeyboardAttributes->NumberOfKeysTotal = 101;
    KeyboardAttributes->InputDataQueueLength = Settings->KeyboardDataQueueSize * sizeof(KEYBOARD_INPUT_DATA);
    KeyboardAttributes->KeyRepeatMinimum.UnitId = 0;
    KeyboardAttributes->KeyRepeatMinimum.Rate = 2;
    KeyboardAttributes->KeyRepeatMinimum.Delay = 250;
    KeyboardAttributes->KeyRepeatMaximum.UnitId = 0;
    KeyboardAttributes->KeyRepeatMaximum.Rate = 30;
    KeyboardAttributes->KeyRepeatMaximum.Delay = 1000;
}

/*
 * Runs the keyboard IOCTL_INTERNAL dispatch.
 */
NTSTATUS NTAPI
i8042KbdInternalDeviceControl(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PIO_STACK_LOCATION Stack;
	PI8042_KEYBOARD_EXTENSION DeviceExtension;
	NTSTATUS Status;

	Stack = IoGetCurrentIrpStackLocation(Irp);
	Irp->IoStatus.Information = 0;
	DeviceExtension = (PI8042_KEYBOARD_EXTENSION)DeviceObject->DeviceExtension;

	switch (Stack->Parameters.DeviceIoControl.IoControlCode)
	{
		case IOCTL_INTERNAL_KEYBOARD_CONNECT:
		{
			SIZE_T Size;
			PIO_WORKITEM WorkItem = NULL;
			PI8042_HOOK_WORKITEM WorkItemData = NULL;

			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_INTERNAL_KEYBOARD_CONNECT\n");
			if (Irp->RequestorMode != KernelMode ||
			    Stack->Parameters.DeviceIoControl.InputBufferLength != sizeof(CONNECT_DATA) ||
			    !Stack->Parameters.DeviceIoControl.Type3InputBuffer ||
			    !((PCONNECT_DATA)Stack->Parameters.DeviceIoControl.Type3InputBuffer)->ClassService ||
			    !((PCONNECT_DATA)Stack->Parameters.DeviceIoControl.Type3InputBuffer)->ClassDeviceObject)
			{
				Status = STATUS_INVALID_PARAMETER;
				break;
			}
			if (DeviceExtension->KeyboardBuffer)
			{
				PPORT_DEVICE_EXTENSION Port = DeviceExtension->Common.PortDeviceExtension;
				KIRQL CancelIrql, InterruptIrql = PASSIVE_LEVEL;
				PKINTERRUPT Interrupt;
				IoAcquireCancelSpinLock(&CancelIrql);
				Interrupt = Port->HighestDIRQLInterrupt;
				if (Interrupt)
					InterruptIrql = KeAcquireInterruptSpinLock(Interrupt);
				if (DeviceExtension->KeyboardData.ClassService)
					Status = STATUS_SHARING_VIOLATION;
				else if (DeviceExtension->Common.PnpState == dsRemoved ||
				         DeviceExtension->Common.PnpState == dsSurpriseRemoved)
					Status = STATUS_DEVICE_REMOVED;
				else
				{
					DeviceExtension->KeysInBuffer = 0;
					DeviceExtension->KeyboardData = *((PCONNECT_DATA)Stack->Parameters.DeviceIoControl.Type3InputBuffer);
					Status = STATUS_SUCCESS;
				}
				if (Interrupt)
					KeReleaseInterruptSpinLock(Interrupt, InterruptIrql);
				IoReleaseCancelSpinLock(CancelIrql);
				break;
			}

			DeviceExtension->KeyboardData =
				*((PCONNECT_DATA)Stack->Parameters.DeviceIoControl.Type3InputBuffer);

			/* Send IOCTL_INTERNAL_I8042_HOOK_KEYBOARD to device stack */
			WorkItem = IoAllocateWorkItem(DeviceObject);
			if (!WorkItem)
			{
				WARN_(I8042PRT, "IoAllocateWorkItem() failed\n");
				Status = STATUS_INSUFFICIENT_RESOURCES;
				goto cleanup;
			}
			WorkItemData = ExAllocatePoolWithTag(
				NonPagedPool,
				sizeof(I8042_HOOK_WORKITEM),
				I8042PRT_TAG);
			if (!WorkItemData)
			{
				WARN_(I8042PRT, "ExAllocatePoolWithTag() failed\n");
				Status = STATUS_NO_MEMORY;
				goto cleanup;
			}
			WorkItemData->WorkItem = WorkItem;
			WorkItemData->Irp = Irp;

			/* Initialize extension */
			DeviceExtension->Common.Type = Keyboard;
			Size = DeviceExtension->Common.PortDeviceExtension->Settings.KeyboardDataQueueSize * sizeof(KEYBOARD_INPUT_DATA);
			DeviceExtension->KeyboardBuffer = ExAllocatePoolWithTag(
				NonPagedPool,
				Size,
				I8042PRT_TAG);
			if (!DeviceExtension->KeyboardBuffer)
			{
				WARN_(I8042PRT, "ExAllocatePoolWithTag() failed\n");
				Status = STATUS_NO_MEMORY;
				goto cleanup;
			}
			RtlZeroMemory(DeviceExtension->KeyboardBuffer, Size);
			KeInitializeDpc(
				&DeviceExtension->DpcKeyboard,
				i8042KbdDpcRoutine,
				DeviceExtension);
			DeviceExtension->PowerWorkItem = IoAllocateWorkItem(DeviceObject);
			if (!DeviceExtension->PowerWorkItem)
			{
				WARN_(I8042PRT, "IoAllocateWorkItem() failed\n");
				Status = STATUS_INSUFFICIENT_RESOURCES;
				goto cleanup;
			}
			DeviceExtension->DebugWorkItem = IoAllocateWorkItem(DeviceObject);
			if (!DeviceExtension->DebugWorkItem)
			{
				WARN_(I8042PRT, "IoAllocateWorkItem() failed\n");
				Status = STATUS_INSUFFICIENT_RESOURCES;
				goto cleanup;
			}
			Status = IoAcquireRemoveLock(&DeviceExtension->Common.CommandRemoveLock, Irp);
			if (!NT_SUCCESS(Status))
				goto cleanup;
			DeviceExtension->Common.PortDeviceExtension->KeyboardExtension = DeviceExtension;
			DeviceExtension->Common.PortDeviceExtension->Flags |= KEYBOARD_CONNECTED;

            i8042InitializeKeyboardAttributes(DeviceExtension);

			IoMarkIrpPending(Irp);
			DeviceExtension->KeyboardHook.IsrWritePort = i8042KbdIsrWritePort;
			DeviceExtension->KeyboardHook.QueueKeyboardPacket = i8042KbdQueuePacket;
			DeviceExtension->KeyboardHook.CallContext = DeviceExtension;
			IoQueueWorkItem(WorkItem,
				i8042SendHookWorkItem,
				DelayedWorkQueue,
				WorkItemData);
			Status = STATUS_PENDING;
			break;

cleanup:
			if (DeviceExtension->KeyboardBuffer)
			{
				ExFreePoolWithTag(DeviceExtension->KeyboardBuffer, I8042PRT_TAG);
				DeviceExtension->KeyboardBuffer = NULL;
			}
			RtlZeroMemory(&DeviceExtension->KeyboardData, sizeof(DeviceExtension->KeyboardData));
			if (DeviceExtension->PowerWorkItem)
			{
				IoFreeWorkItem(DeviceExtension->PowerWorkItem);
				DeviceExtension->PowerWorkItem = NULL;
			}
			if (DeviceExtension->DebugWorkItem)
			{
				IoFreeWorkItem(DeviceExtension->DebugWorkItem);
				DeviceExtension->DebugWorkItem = NULL;
			}
			if (WorkItem)
				IoFreeWorkItem(WorkItem);
			if (WorkItemData)
				ExFreePoolWithTag(WorkItemData, I8042PRT_TAG);
			break;
		}
		case IOCTL_INTERNAL_KEYBOARD_DISCONNECT:
		{
			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_INTERNAL_KEYBOARD_DISCONNECT\n");
			Status = Irp->RequestorMode == KernelMode ?
			         i8042DisconnectClass(&DeviceExtension->Common) : STATUS_ACCESS_DENIED;
			break;
		}
		case IOCTL_INTERNAL_I8042_KEYBOARD_START_INFORMATION:
			Status = STATUS_SUCCESS;
			break;
		case IOCTL_INTERNAL_I8042_HOOK_KEYBOARD:
		{
			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_INTERNAL_I8042_HOOK_KEYBOARD\n");
			/* Nothing to do here */
			Status = STATUS_SUCCESS;
			break;
		}
		case IOCTL_INTERNAL_I8042_CONTROLLER_WRITE_BUFFER:
		case IOCTL_INTERNAL_I8042_KEYBOARD_WRITE_BUFFER:
			IoMarkIrpPending(Irp);
			i8042StartIo(DeviceObject, Irp);
			return STATUS_PENDING;
		case IOCTL_KEYBOARD_QUERY_ATTRIBUTES:
		{
		    PKEYBOARD_ATTRIBUTES KeyboardAttributes;

			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_KEYBOARD_QUERY_ATTRIBUTES\n");
			if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KEYBOARD_ATTRIBUTES))
			{
				Status = STATUS_BUFFER_TOO_SMALL;
				break;
			}

            KeyboardAttributes = Irp->AssociatedIrp.SystemBuffer;
            *KeyboardAttributes = DeviceExtension->KeyboardAttributes;

			Irp->IoStatus.Information = sizeof(KEYBOARD_ATTRIBUTES);
			Status = STATUS_SUCCESS;
			break;
		}
		case IOCTL_KEYBOARD_QUERY_TYPEMATIC:
		{
			if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KEYBOARD_TYPEMATIC_PARAMETERS))
				Status = STATUS_BUFFER_TOO_SMALL;
			else if (!DeviceExtension->KeyboardTypematicValid)
				Status = STATUS_DEVICE_NOT_READY;
			else
			{
				RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer,
				              &DeviceExtension->KeyboardTypematic,
				              sizeof(KEYBOARD_TYPEMATIC_PARAMETERS));
				Irp->IoStatus.Information = sizeof(KEYBOARD_TYPEMATIC_PARAMETERS);
				Status = STATUS_SUCCESS;
			}
			break;
		}
		case IOCTL_KEYBOARD_SET_TYPEMATIC:
		{
			PKEYBOARD_TYPEMATIC_PARAMETERS Parameters = Irp->AssociatedIrp.SystemBuffer;
			if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(*Parameters))
				Status = STATUS_BUFFER_TOO_SMALL;
			else if (Parameters->Rate < 2 || Parameters->Rate > 30 ||
			         Parameters->Delay < 250 || Parameters->Delay > 1000 ||
			         Parameters->Delay % 250)
				Status = STATUS_INVALID_PARAMETER;
			else
			{
				Status = STATUS_PENDING;
				IoMarkIrpPending(Irp);
				i8042StartIo(DeviceObject, Irp);
			}
			break;
		}
		case IOCTL_KEYBOARD_QUERY_INDICATOR_TRANSLATION:
		{
			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_KEYBOARD_QUERY_INDICATOR_TRANSLATION\n");

			/* We should check the UnitID, but it's kind of pointless as
			 * all keyboards are supposed to have the same one
			 */
			if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(LOCAL_KEYBOARD_INDICATOR_TRANSLATION))
			{
				Status = STATUS_BUFFER_TOO_SMALL;
			}
			else
			{
				RtlCopyMemory(
					Irp->AssociatedIrp.SystemBuffer,
					&IndicatorTranslation,
					sizeof(LOCAL_KEYBOARD_INDICATOR_TRANSLATION));
				Irp->IoStatus.Information = sizeof(LOCAL_KEYBOARD_INDICATOR_TRANSLATION);
				Status = STATUS_SUCCESS;
			}
			break;
		}
		case IOCTL_KEYBOARD_QUERY_INDICATORS:
		{
			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_KEYBOARD_QUERY_INDICATORS\n");

			if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KEYBOARD_INDICATOR_PARAMETERS))
			{
				Status = STATUS_BUFFER_TOO_SMALL;
			}
			else
			{
				RtlCopyMemory(
					Irp->AssociatedIrp.SystemBuffer,
					&DeviceExtension->KeyboardIndicators,
					sizeof(KEYBOARD_INDICATOR_PARAMETERS));
				Irp->IoStatus.Information = sizeof(KEYBOARD_INDICATOR_PARAMETERS);
				Status = STATUS_SUCCESS;
			}
			break;
		}
		case IOCTL_KEYBOARD_SET_INDICATORS:
		{
			TRACE_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / IOCTL_KEYBOARD_SET_INDICATORS\n");

			if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(KEYBOARD_INDICATOR_PARAMETERS))
			{
				Status = STATUS_BUFFER_TOO_SMALL;
			}
			else
			{
				Status = STATUS_PENDING;
				IoMarkIrpPending(Irp);
				i8042StartIo(DeviceObject, Irp);
			}
			break;
		}
		default:
		{
			ERR_(I8042PRT, "IRP_MJ_INTERNAL_DEVICE_CONTROL / unknown ioctl code 0x%lx\n",
				Stack->Parameters.DeviceIoControl.IoControlCode);
			ASSERT(FALSE);
			return ForwardIrpAndForget(DeviceObject, Irp);
		}
	}

	if (Status != STATUS_PENDING)
	{
		Irp->IoStatus.Status = Status;
		IoCompleteRequest(Irp, IO_NO_INCREMENT);
	}
	return Status;
}

/*
 * Call the customization hook. The ToReturn parameter is about whether
 * we should go on with the interrupt. The return value is what
 * we should return (indicating to the system whether someone else
 * should try to handle the interrupt)
 */
static BOOLEAN
i8042KbdCallIsrHook(
	IN PI8042_KEYBOARD_EXTENSION DeviceExtension,
	IN UCHAR Status,
	IN UCHAR Input,
	OUT PBOOLEAN ToReturn)
{
	BOOLEAN HookReturn, HookContinue;

	HookContinue = FALSE;

	if (DeviceExtension->KeyboardHook.IsrRoutine)
	{
		HookReturn = DeviceExtension->KeyboardHook.IsrRoutine(
			DeviceExtension->KeyboardHook.Context,
			DeviceExtension->KeyboardBuffer + DeviceExtension->KeysInBuffer,
			&DeviceExtension->Common.PortDeviceExtension->Packet,
			Status,
			&Input,
			&HookContinue,
			&DeviceExtension->KeyboardScanState);

		if (!HookContinue)
		{
			*ToReturn = HookReturn;
			return TRUE;
		}
	}
	return FALSE;
}

BOOLEAN NTAPI
i8042KbdInterruptService(
	IN PKINTERRUPT Interrupt,
	PVOID Context)
{
	PI8042_KEYBOARD_EXTENSION DeviceExtension;
	PPORT_DEVICE_EXTENSION PortDeviceExtension;
	PKEYBOARD_INPUT_DATA InputData;
	ULONG Counter;
	UCHAR PortStatus = 0, Output = 0;
	BOOLEAN ToReturn = FALSE;
	NTSTATUS Status;

	UNREFERENCED_PARAMETER(Interrupt);

	__analysis_assume(Context != NULL);
	DeviceExtension = Context;
	PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;
	/* Surprise removal must not access the vanished controller. */
	if (DeviceExtension->Common.Quiescing)
		return FALSE;

	Counter = PortDeviceExtension->Settings.PollStatusIterations;

	while (Counter)
	{
		Status = i8042ReadStatus(PortDeviceExtension, &PortStatus);
		if (!NT_SUCCESS(Status))
		{
			WARN_(I8042PRT, "i8042ReadStatus() failed with status 0x%08lx\n", Status);
			return FALSE;
		}
		Status = i8042ReadKeyboardData(PortDeviceExtension, &Output);
		if (NT_SUCCESS(Status))
			break;
		KeStallExecutionProcessor(1);
		Counter--;
	}
	if (Counter == 0)
	{
		WARN_(I8042PRT, "Spurious i8042 keyboard interrupt\n");
		return FALSE;
	}

	INFO_(I8042PRT, "Got: 0x%02x\n", Output);

	/* Command replies must not be consumed by scan-code processing or hooks. */
	if (PortDeviceExtension->PacketPort == 0 &&
	    i8042PacketIsr(PortDeviceExtension, Output))
	{
		if (PortDeviceExtension->PacketComplete)
			i8042KickCommands(PortDeviceExtension);
		return TRUE;
	}

	if (DeviceExtension->KeysInBuffer >=
	    PortDeviceExtension->Settings.KeyboardDataQueueSize)
	{
		DeviceExtension->KeyboardScanState = Normal;
		return TRUE;
	}

	InputData = DeviceExtension->KeyboardBuffer + DeviceExtension->KeysInBuffer;

	if (PortDeviceExtension->Settings.CrashOnCtrlScroll)
	{
		/* Test for CTRL + SCROLL LOCK twice */
		static const UCHAR ScanCodes[] = { 0x1d, 0x46, 0xc6, 0x46, 0 };

		if (Output == ScanCodes[DeviceExtension->ComboPosition])
		{
			DeviceExtension->ComboPosition++;
			if (ScanCodes[DeviceExtension->ComboPosition] == 0)
				KeBugCheck(MANUALLY_INITIATED_CRASH);
		}
		else if (Output == 0xfa)
		{
		    /* Ignore ACK */
		}
		else if (Output == ScanCodes[0])
			DeviceExtension->ComboPosition = 1;
		else
			DeviceExtension->ComboPosition = 0;

		/* Test for TAB + key combination */
		if (InputData->MakeCode == 0x0F)
			DeviceExtension->TabPressed = !(InputData->Flags & KEY_BREAK);
		else if (DeviceExtension->TabPressed)
		{
			DeviceExtension->TabPressed = FALSE;

            /* Check which action to do */
            if (InputData->MakeCode == 0x25)
            {
                /* k - Breakpoint */
                DbgBreakPointWithStatus(DBG_STATUS_SYSRQ);
            }
            else if (InputData->MakeCode == 0x30)
            {
                /* b - Bugcheck */
                KeBugCheck(MANUALLY_INITIATED_CRASH);
            }
            else
            {
			    /* Send request to the kernel debugger.
			     * Unknown requests will be ignored. */
			    KdSystemDebugControl(' soR',
			                         (PVOID)(ULONG_PTR)InputData->MakeCode,
			                         0,
			                         NULL,
			                         0,
			                         NULL,
			                         KernelMode);
            }
		}
	}

	if (i8042KbdCallIsrHook(DeviceExtension, PortStatus, Output, &ToReturn))
		return ToReturn;

	TRACE_(I8042PRT, "Irq is keyboard input\n");

	if (DeviceExtension->KeyboardScanState == Normal)
	{
		switch (Output)
		{
			case 0xe0:
				DeviceExtension->KeyboardScanState = GotE0;
				return TRUE;
			case 0xe1:
				DeviceExtension->KeyboardScanState = GotE1;
				return TRUE;
			default:
				break;
		}
	}

	/* Update InputData */
	InputData->Flags = 0;
	switch (DeviceExtension->KeyboardScanState)
	{
		case GotE0:
			InputData->Flags |= KEY_E0;
			break;
		case GotE1:
			InputData->Flags |= KEY_E1;
			break;
		default:
			break;
	}
	DeviceExtension->KeyboardScanState = Normal;
	if (Output & 0x80)
		InputData->Flags |= KEY_BREAK;
	else
		InputData->Flags |= KEY_MAKE;
	InputData->MakeCode = Output & 0x7f;
	InputData->Reserved = 0;

	DeviceExtension->KeyboardHook.QueueKeyboardPacket(DeviceExtension->KeyboardHook.CallContext);

	return TRUE;
}
