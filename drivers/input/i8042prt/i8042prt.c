/*
 * PROJECT:     ReactOS i8042 (ps/2 keyboard-mouse controller) driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/input/i8042prt/i8042prt.c
 * PURPOSE:     Driver entry function
 * PROGRAMMERS: Copyright Victor Kirhenshtein (sauros@iname.com)
                Copyright Jason Filby (jasonfilby@yahoo.com)
                Copyright Martijn Vernooij (o112w8r02@sneakemail.com)
                Copyright 2006-2007 Hervé Poussineau (hpoussin@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include "i8042prt.h"

#include <debug.h>

/* FUNCTIONS *****************************************************************/

static KDEFERRED_ROUTINE i8042CommandDpc;
static DRIVER_CANCEL i8042CancelCommand;
_Dispatch_type_(IRP_MJ_DEVICE_CONTROL)
static DRIVER_DISPATCH i8042DeviceControl;
_Dispatch_type_(IRP_MJ_INTERNAL_DEVICE_CONTROL)
static DRIVER_DISPATCH i8042InternalDeviceControl;
_Dispatch_type_(IRP_MJ_SYSTEM_CONTROL)
static DRIVER_DISPATCH i8042SystemControl;
_Dispatch_type_(IRP_MJ_POWER)
static DRIVER_DISPATCH i8042Power;
DRIVER_INITIALIZE DriverEntry;

NTSTATUS NTAPI
i8042AddDevice(
	IN PDRIVER_OBJECT DriverObject,
	IN PDEVICE_OBJECT Pdo)
{
	PI8042_DRIVER_EXTENSION DriverExtension;
	PFDO_DEVICE_EXTENSION DeviceExtension = NULL;
	PDEVICE_OBJECT Fdo = NULL;
	ULONG DeviceExtensionSize;
	NTSTATUS Status;

	TRACE_(I8042PRT, "i8042AddDevice(%p %p)\n", DriverObject, Pdo);

	DriverExtension = (PI8042_DRIVER_EXTENSION)IoGetDriverObjectExtension(DriverObject, DriverObject);

	if (Pdo == NULL)
	{
		/* We're getting a NULL Pdo at the first call as
		 * we are a legacy driver. Ignore it */
		return STATUS_SUCCESS;
	}

	/* Create new device object. As we don't know if the device would be a keyboard
	 * or a mouse, we have to allocate the biggest device extension. */
	DeviceExtensionSize = MAX(sizeof(I8042_KEYBOARD_EXTENSION), sizeof(I8042_MOUSE_EXTENSION));
	Status = IoCreateDevice(
		DriverObject,
		DeviceExtensionSize,
		NULL,
		Pdo->DeviceType,
		FILE_DEVICE_SECURE_OPEN,
		TRUE,
		&Fdo);
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "IoCreateDevice() failed with status 0x%08lx\n", Status);
		goto cleanup;
	}

	DeviceExtension = (PFDO_DEVICE_EXTENSION)Fdo->DeviceExtension;
	RtlZeroMemory(DeviceExtension, DeviceExtensionSize);
	DeviceExtension->Type = Unknown;
	DeviceExtension->Fdo = Fdo;
	DeviceExtension->Pdo = Pdo;
	DeviceExtension->PortDeviceExtension = &DriverExtension->Port;
	IoInitializeRemoveLock(&DeviceExtension->CommandRemoveLock, I8042PRT_TAG, 0, 0);
	Status = IoAttachDeviceToDeviceStackSafe(Fdo, Pdo, &DeviceExtension->LowerDevice);
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "IoAttachDeviceToDeviceStackSafe() failed with status 0x%08lx\n", Status);
		goto cleanup;
	}

	ExInterlockedInsertTailList(
		&DriverExtension->DeviceListHead,
		&DeviceExtension->ListEntry,
		&DriverExtension->DeviceListLock);

	Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
	return STATUS_SUCCESS;

cleanup:
	if (DeviceExtension && DeviceExtension->LowerDevice)
		IoDetachDevice(DeviceExtension->LowerDevice);
	if (Fdo)
		IoDeleteDevice(Fdo);
	return Status;
}

VOID NTAPI
i8042SendHookWorkItem(
	IN PDEVICE_OBJECT DeviceObject,
	IN PVOID Context)
{
	PI8042_HOOK_WORKITEM WorkItemData;
	PFDO_DEVICE_EXTENSION FdoDeviceExtension;
	PPORT_DEVICE_EXTENSION PortDeviceExtension;
	PDEVICE_OBJECT TopOfStack = NULL;
	ULONG IoControlCode;
	PVOID InputBuffer;
	ULONG InputBufferLength;
	IO_STATUS_BLOCK IoStatus;
	KEVENT Event;
	PIRP NewIrp;
	NTSTATUS Status;

	TRACE_(I8042PRT, "i8042SendHookWorkItem(%p %p)\n", DeviceObject, Context);

	WorkItemData = (PI8042_HOOK_WORKITEM)Context;
	FdoDeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
	PortDeviceExtension = FdoDeviceExtension->PortDeviceExtension;

	switch (FdoDeviceExtension->Type)
	{
		case Keyboard:
		{
			PI8042_KEYBOARD_EXTENSION DeviceExtension;
			DeviceExtension = (PI8042_KEYBOARD_EXTENSION)FdoDeviceExtension;
			IoControlCode = IOCTL_INTERNAL_I8042_HOOK_KEYBOARD;
			InputBuffer = &DeviceExtension->KeyboardHook;
			InputBufferLength = sizeof(INTERNAL_I8042_HOOK_KEYBOARD);
			break;
		}
		case Mouse:
		{
			PI8042_MOUSE_EXTENSION DeviceExtension;
			DeviceExtension = (PI8042_MOUSE_EXTENSION)FdoDeviceExtension;
			IoControlCode = IOCTL_INTERNAL_I8042_HOOK_MOUSE;
			InputBuffer = &DeviceExtension->MouseHook;
			InputBufferLength = sizeof(INTERNAL_I8042_HOOK_MOUSE);
			break;
		}
		default:
		{
			ERR_(I8042PRT, "Unknown FDO type %u\n", FdoDeviceExtension->Type);
			ASSERT(FALSE);
			WorkItemData->Irp->IoStatus.Status = STATUS_INTERNAL_ERROR;
			goto cleanup;
		}
	}

	KeInitializeEvent(&Event, NotificationEvent, FALSE);
	TopOfStack = IoGetAttachedDeviceReference(DeviceObject);

	NewIrp = IoBuildDeviceIoControlRequest(
		IoControlCode,
		TopOfStack,
		InputBuffer,
		InputBufferLength,
		NULL,
		0,
		TRUE,
		&Event,
		&IoStatus);

	if (!NewIrp)
	{
		WARN_(I8042PRT, "IoBuildDeviceIoControlRequest() failed\n");
		WorkItemData->Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
		goto cleanup;
	}

	Status = IoCallDriver(TopOfStack, NewIrp);
	if (Status == STATUS_PENDING)
	{
		KeWaitForSingleObject(
			&Event,
			Executive,
			KernelMode,
			FALSE,
			NULL);
		Status = IoStatus.Status;
	}
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "IoCallDriver() failed with status 0x%08lx\n", Status);
		WorkItemData->Irp->IoStatus.Status = Status;
		goto cleanup;
	}

	if (FdoDeviceExtension->Type == Keyboard)
	{
		PI8042_KEYBOARD_EXTENSION DeviceExtension;

		DeviceExtension = (PI8042_KEYBOARD_EXTENSION)FdoDeviceExtension;
		/* Call the hooked initialization if it exists */
		if (DeviceExtension->KeyboardHook.InitializationRoutine)
		{
			Status = DeviceExtension->KeyboardHook.InitializationRoutine(
				DeviceExtension->KeyboardHook.Context,
				PortDeviceExtension,
				i8042SynchReadPort,
				i8042SynchWritePortKbd,
				FALSE);
			if (!NT_SUCCESS(Status))
			{
				WARN_(I8042PRT, "KeyboardHook.InitializationRoutine() failed with status 0x%08lx\n", Status);
				WorkItemData->Irp->IoStatus.Status = Status;
				goto cleanup;
			}
		}
	}

	WorkItemData->Irp->IoStatus.Status = STATUS_SUCCESS;

cleanup:
	if (TopOfStack != NULL)
		ObDereferenceObject(TopOfStack);
	WorkItemData->Irp->IoStatus.Information = 0;
	IoCompleteRequest(WorkItemData->Irp, IO_NO_INCREMENT);

	IoFreeWorkItem(WorkItemData->WorkItem);
	ExFreePoolWithTag(WorkItemData, I8042PRT_TAG);
}

VOID NTAPI
i8042StartIo(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PFDO_DEVICE_EXTENSION DeviceExtension;

	DeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
	switch (DeviceExtension->Type)
	{
		case Keyboard:
			i8042KbdStartIo(DeviceObject, Irp);
			break;
		case Mouse:
			i8042MouStartIo(DeviceObject, Irp);
			break;
		default:
			ERR_(I8042PRT, "Unknown FDO type %u\n", DeviceExtension->Type);
			Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
			IoCompleteRequest(Irp, IO_NO_INCREMENT);
			break;
	}
}

/* Write the current byte of the packet. Returns FALSE in case
 * of problems.
 */
static BOOLEAN
i8042PacketWrite(
	IN PPORT_DEVICE_EXTENSION DeviceExtension)
{
	UCHAR Port = DeviceExtension->PacketPort;

	if (Port)
	{
		if (!i8042Write(DeviceExtension,
		                DeviceExtension->ControlPort,
		                Port))
		{
			/* something is really wrong! */
			WARN_(I8042PRT, "Failed to send packet byte!\n");
			return FALSE;
		}
	}

	return i8042Write(DeviceExtension,
	                  DeviceExtension->DataPort,
	                  DeviceExtension->Packet.Bytes[DeviceExtension->Packet.CurrentByte]);
}

BOOLEAN
i8042PacketIsr(
	IN PPORT_DEVICE_EXTENSION DeviceExtension,
	IN UCHAR Output)
{
	if (DeviceExtension->Packet.State == Idle)
		return FALSE;

	/* EB returns a movement report after its ACK. Keep the controller
	 * transaction until all report bytes arrive, including FA/FE values. */
	if (DeviceExtension->PacketResponseBytes)
	{
		PI8042_MOUSE_EXTENSION Mouse = DeviceExtension->MouseExtension;
		if (Mouse->MouseInBuffer < DeviceExtension->Settings.MouseDataQueueSize)
		{
			if (Mouse->MouseType == Ps2pp)
				i8042MouHandlePs2pp(Mouse, Output);
			else
				i8042MouHandle(Mouse, Output);
		}
		if (--DeviceExtension->PacketResponseBytes == 0)
		{
			DeviceExtension->Packet.State = Idle;
			DeviceExtension->PacketComplete = TRUE;
			DeviceExtension->PacketResult = STATUS_SUCCESS;
			Mouse->MouseState = MouseIdle;
		}
		return TRUE;
	}

	switch (Output)
	{
		case KBD_RESEND:
			DeviceExtension->PacketResends++;
			if (DeviceExtension->PacketResends > DeviceExtension->Settings.ResendIterations)
			{
				DeviceExtension->Packet.State = Idle;
				DeviceExtension->PacketComplete = TRUE;
				DeviceExtension->PacketResult = STATUS_IO_TIMEOUT;
				DeviceExtension->PacketResends = 0;
				return TRUE;
			}
			DeviceExtension->Packet.CurrentByte--;
			break;

		case KBD_NACK:
			DeviceExtension->Packet.State = Idle;
			DeviceExtension->PacketComplete = TRUE;
			DeviceExtension->PacketResult = STATUS_UNEXPECTED_IO_ERROR;
			DeviceExtension->PacketResends = 0;
			return TRUE;

		case KBD_ACK:
			DeviceExtension->PacketResends = 0;
			break;
		default:
			/* An ordinary input byte, not a command reply. */
			return FALSE;
	}

	if (DeviceExtension->Packet.CurrentByte >= DeviceExtension->Packet.ByteCount)
	{
		if (DeviceExtension->PacketPort == CTRL_WRITE_MOUSE &&
		    DeviceExtension->Packet.ByteCount == 1 && DeviceExtension->PacketBuffer[0] == 0xEB)
		{
			PI8042_MOUSE_EXTENSION Mouse = DeviceExtension->MouseExtension;
			Mouse->MouseState = MouseIdle;
			DeviceExtension->PacketResponseBytes =
				(Mouse->MouseType == Intellimouse || Mouse->MouseType == IntellimouseExplorer) ? 4 : 3;
			return TRUE;
		}
		DeviceExtension->Packet.State = Idle;
		DeviceExtension->PacketComplete = TRUE;
		DeviceExtension->PacketResult = STATUS_SUCCESS;
		return TRUE;
	}

	if (!i8042PacketWrite(DeviceExtension))
	{
		DeviceExtension->Packet.State = Idle;
		DeviceExtension->PacketComplete = TRUE;
		DeviceExtension->PacketResult = STATUS_IO_TIMEOUT;
		return TRUE;
	}
	DeviceExtension->Packet.CurrentByte++;

	return TRUE;
}

/* One controller, two independently powered children. Queued commands
 * own a copy of the bytes and a remove lock until their final completion.
 * Lock order: cancel spin lock, then the shared interrupt spin lock. */
typedef struct _I8042_COMMAND
{
	PFDO_DEVICE_EXTENSION Extension;
	ULONG Count;
	UCHAR Bytes[16];
} I8042_COMMAND, *PI8042_COMMAND;

static LONG
i8042PortBit(IN PFDO_DEVICE_EXTENSION Extension)
{
	return Extension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED;
}

static VOID
i8042CompleteCommand(IN PIRP Irp, IN NTSTATUS Status)
{
	PI8042_COMMAND Command = Irp->Tail.Overlay.DriverContext[0];
	PFDO_DEVICE_EXTENSION Extension = Command->Extension;

	Irp->Tail.Overlay.DriverContext[0] = NULL;
	Irp->IoStatus.Status = Status;
	Irp->IoStatus.Information = 0;
	ExFreePoolWithTag(Command, I8042PRT_TAG);
	IoReleaseRemoveLock(&Extension->CommandRemoveLock, Irp);
	IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID NTAPI
i8042CancelCommand(IN PDEVICE_OBJECT DeviceObject, IN PIRP Irp)
{
	UNREFERENCED_PARAMETER(DeviceObject);
	RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
	IoReleaseCancelSpinLock(Irp->CancelIrql);
	i8042CompleteCommand(Irp, STATUS_CANCELLED);
}

VOID
i8042KickCommands(IN PPORT_DEVICE_EXTENSION Port)
{
	KeInsertQueueDpc(&Port->CommandDpc, NULL, NULL);
}

NTSTATUS
i8042StartPacket(IN PPORT_DEVICE_EXTENSION Port,
                 IN PFDO_DEVICE_EXTENSION Extension,
                 IN PUCHAR Bytes, IN ULONG ByteCount, IN PIRP Irp)
{
	PI8042_COMMAND Command;
	KIRQL Irql;
	NTSTATUS Status;

	if (!Bytes || !ByteCount || ByteCount > sizeof(Port->PacketBuffer))
		Status = STATUS_INVALID_PARAMETER;
	else if ((Status = IoAcquireRemoveLock(&Extension->CommandRemoveLock, Irp)) == STATUS_SUCCESS)
	{
		Command = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Command), I8042PRT_TAG);
		if (Command)
		{
			Command->Extension = Extension;
			Command->Count = ByteCount;
			RtlCopyMemory(Command->Bytes, Bytes, ByteCount);
			Irp->Tail.Overlay.DriverContext[0] = Command;
			IoAcquireCancelSpinLock(&Irql);
			if (Irp->Cancel || Extension->PnpState != dsStarted)
			{
				Status = Irp->Cancel ? STATUS_CANCELLED : STATUS_DEVICE_NOT_READY;
				IoReleaseCancelSpinLock(Irql);
				i8042CompleteCommand(Irp, Status);
				return Status;
			}
			IoSetCancelRoutine(Irp, i8042CancelCommand);
			InsertTailList(&Port->CommandQueue, &Irp->Tail.Overlay.ListEntry);
			IoReleaseCancelSpinLock(Irql);
			i8042KickCommands(Port);
			return STATUS_PENDING;
		}
		IoReleaseRemoveLock(&Extension->CommandRemoveLock, Irp);
		Status = STATUS_INSUFFICIENT_RESOURCES;
	}
	Irp->IoStatus.Status = Status;
	Irp->IoStatus.Information = 0;
	IoCompleteRequest(Irp, IO_NO_INCREMENT);
	return Status;
}

/* Called only with the shared interrupt spin lock held. */
static VOID
i8042BeginPacket(IN PPORT_DEVICE_EXTENSION Port, IN PFDO_DEVICE_EXTENSION Extension,
                 IN PUCHAR Bytes, IN ULONG Count, IN PIRP Irp)
{
	Port->PacketPort = Extension->Type == Keyboard ? 0 : CTRL_WRITE_MOUSE;
	RtlCopyMemory(Port->PacketBuffer, Bytes, Count);
	Port->Packet.Bytes = Port->PacketBuffer;
	Port->Packet.CurrentByte = 0;
	Port->Packet.ByteCount = Count;
	Port->Packet.State = SendingBytes;
	Port->PacketComplete = FALSE;
	Port->PacketResends = 0;
	Port->PacketResponseBytes = 0;
	Port->PacketResult = STATUS_PENDING;
	Port->PacketDeadline = KeQueryInterruptTime() + 20000000ULL;
	Port->CurrentIrp = Irp;
	Port->CurrentIrpDevice = Extension->Fdo;
	if (i8042PacketWrite(Port))
		Port->Packet.CurrentByte++;
	else
	{
		Port->Packet.State = Idle;
		Port->PacketComplete = TRUE;
		Port->PacketResult = STATUS_IO_TIMEOUT;
	}
}

static BOOLEAN
i8042CanSend(IN PPORT_DEVICE_EXTENSION Port, IN PFDO_DEVICE_EXTENSION Extension)
{
	LONG Bit = i8042PortBit(Extension);
	if (Extension->PnpState != dsStarted ||
	    !(Port->ActivePowerPorts & Bit) || (Port->PendingPowerPorts & Bit) ||
	    !(Port->Flags & (Extension->Type == Keyboard ? KEYBOARD_INITIALIZED : MOUSE_INITIALIZED)))
		return FALSE;
	if (Extension->Type == Mouse)
	{
		PI8042_MOUSE_EXTENSION Mouse = (PI8042_MOUSE_EXTENSION)Extension;
		if ((Mouse->MouseState == XMovement || Mouse->MouseState == YMovement ||
		     Mouse->MouseState == ZMovement) &&
		    KeQueryInterruptTime() - Mouse->MousePacketStartTime.QuadPart > Port->Settings.MouseSynchIn100ns)
			Mouse->MouseState = MouseIdle;
		return Mouse->MouseState == MouseIdle;
	}
	return TRUE;
}

static VOID
i8042CacheCompletedCommand(IN PPORT_DEVICE_EXTENSION Port)
{
	PFDO_DEVICE_EXTENSION Extension = Port->CurrentIrpDevice->DeviceExtension;
	PIRP Irp = Port->CurrentIrp;
	ULONG Code;

	if (Extension->Type == Mouse)
	{
		i8042CacheMouseCommand((PI8042_MOUSE_EXTENSION)Extension,
		                       Port->PacketBuffer, Port->Packet.ByteCount);
		return;
	}
	Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
	if (Code == IOCTL_KEYBOARD_SET_INDICATORS)
	{
		PI8042_KEYBOARD_EXTENSION Keyboard = (PI8042_KEYBOARD_EXTENSION)Extension;
		Keyboard->KeyboardIndicators = *(PKEYBOARD_INDICATOR_PARAMETERS)Irp->AssociatedIrp.SystemBuffer;
		Keyboard->KeyboardIndicatorsValid = TRUE;
	}
	else if (Code == IOCTL_KEYBOARD_SET_TYPEMATIC)
	{
		PI8042_KEYBOARD_EXTENSION Keyboard = (PI8042_KEYBOARD_EXTENSION)Extension;
		Keyboard->KeyboardTypematic = *(PKEYBOARD_TYPEMATIC_PARAMETERS)Irp->AssociatedIrp.SystemBuffer;
		Keyboard->KeyboardTypematicValid = TRUE;
		Keyboard->SavedTypematicByte = Port->PacketBuffer[1];
	}
}

/* Restore acknowledged settings before dispatching new requests on resume. */
static ULONG
i8042BuildRestore(IN PFDO_DEVICE_EXTENSION Extension, OUT PUCHAR Bytes)
{
	ULONG Count = 0;
	if (Extension->Type == Keyboard)
	{
		PI8042_KEYBOARD_EXTENSION Keyboard = (PI8042_KEYBOARD_EXTENSION)Extension;
		if (Keyboard->KeyboardIndicatorsValid)
		{
			USHORT Flags = Keyboard->KeyboardIndicators.LedFlags;
			Bytes[Count++] = KBD_CMD_SET_LEDS;
			Bytes[Count++] = ((Flags & KEYBOARD_CAPS_LOCK_ON) ? KBD_LED_CAPS : 0) |
			                 ((Flags & KEYBOARD_NUM_LOCK_ON) ? KBD_LED_NUM : 0) |
			                 ((Flags & KEYBOARD_SCROLL_LOCK_ON) ? KBD_LED_SCROLL : 0);
		}
		if (Keyboard->KeyboardTypematicValid)
		{
			Bytes[Count++] = 0xF3;
			Bytes[Count++] = Keyboard->SavedTypematicByte;
		}
	}
	else
	{
		PI8042_MOUSE_EXTENSION Mouse = (PI8042_MOUSE_EXTENSION)Extension;
		if (Mouse->SavedReportingValid)
			Bytes[Count++] = 0xF5;
		if (Mouse->SavedSampleRateValid)
		{
			Bytes[Count++] = 0xF3;
			Bytes[Count++] = Mouse->SavedSampleRate;
		}
		if (Mouse->SavedResolutionValid)
		{
			Bytes[Count++] = 0xE8;
			Bytes[Count++] = Mouse->SavedResolution;
		}
		if (Mouse->SavedReportingModeValid)
			Bytes[Count++] = Mouse->SavedReportingMode;
		if (Mouse->SavedReportingValid && Mouse->SavedReportingEnabled)
			Bytes[Count++] = 0xF4;
	}
	return Count;
}

VOID
i8042PacketDpc(IN PPORT_DEVICE_EXTENSION Port)
{
	KIRQL CancelIrql, InterruptIrql;
	PIRP Completed = NULL, Candidate = NULL, Selected = NULL, PowerIrp = NULL;
	PDEVICE_OBJECT PowerLower = NULL;
	NTSTATUS Result = STATUS_SUCCESS;
	PLIST_ENTRY Entry;
	PFDO_DEVICE_EXTENSION Extension;
	PI8042_COMMAND Command;
	BOOLEAN Again = FALSE, Watch = FALSE;
	UCHAR Restore[16];
	ULONG Count, Index;
	LARGE_INTEGER Due;

	IoAcquireCancelSpinLock(&CancelIrql);
	if (!Port->HighestDIRQLInterrupt)
		goto unlock;
	InterruptIrql = KeAcquireInterruptSpinLock(Port->HighestDIRQLInterrupt);

	if (Port->CurrentIrpDevice && !Port->PacketComplete &&
	    KeQueryInterruptTime() >= Port->PacketDeadline)
	{
		Port->Packet.State = Idle;
		Port->PacketComplete = TRUE;
		Port->PacketResult = STATUS_IO_TIMEOUT;
		if (Port->PacketResponseBytes && Port->MouseExtension)
			Port->MouseExtension->MouseState = MouseIdle;
		Port->PacketResponseBytes = 0;
	}
	if (Port->PacketComplete)
	{
		Completed = Port->CurrentIrp;
		Result = Port->PacketResult;
		if (Completed && NT_SUCCESS(Result))
			i8042CacheCompletedCommand(Port);
		else if (!Completed && !NT_SUCCESS(Result))
			WARN_(I8042PRT, "Configuration replay failed: %lx\n", Result);
		if (Completed && Completed->Cancel)
			Result = STATUS_CANCELLED;
		Port->CurrentIrp = NULL;
		Port->CurrentIrpDevice = NULL;
		Port->PacketComplete = FALSE;
		Again = TRUE;
	}
	if (!Port->CurrentIrpDevice && !Completed)
	{
		for (Index = 0; Index != 2; ++Index)
		{
			Extension = Index == 0 ? (PFDO_DEVICE_EXTENSION)Port->KeyboardExtension :
			                        (PFDO_DEVICE_EXTENSION)Port->MouseExtension;
			if (!Extension || !(Port->RestorePowerPorts & i8042PortBit(Extension)) ||
			    !i8042CanSend(Port, Extension))
				continue;
			InterlockedAnd(&Port->RestorePowerPorts, ~i8042PortBit(Extension));
			Count = Extension->Type == Mouse && !(Port->Flags & MOUSE_PRESENT) ?
			        0 : i8042BuildRestore(Extension, Restore);
			if (Count)
			{
				i8042BeginPacket(Port, Extension, Restore, Count, NULL);
				break;
			}
		}
		if (!Port->CurrentIrpDevice)
		{
			for (Entry = Port->CommandQueue.Flink; Entry != &Port->CommandQueue; Entry = Entry->Flink)
			{
				Candidate = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
				Command = Candidate->Tail.Overlay.DriverContext[0];
				Extension = Command->Extension;
				if (!i8042CanSend(Port, Extension))
					continue;
				Selected = Candidate;
				RemoveEntryList(Entry);
				if (Extension->Type == Mouse && !(Port->Flags & MOUSE_PRESENT))
				{
					Completed = Candidate;
					Result = STATUS_DEVICE_NOT_READY;
					Again = TRUE;
				}
				else if (Extension->Type == Mouse && Command->Bytes[0] == 0xEB &&
				         ((PI8042_MOUSE_EXTENSION)Extension)->SavedReportingMode != 0xF0)
				{
					Completed = Candidate;
					Result = STATUS_INVALID_DEVICE_STATE;
					Again = TRUE;
				}
				else
					i8042BeginPacket(Port, Extension, Command->Bytes, Command->Count, Candidate);
				break;
			}
		}
	}
	/* Finish the in-flight transaction before forwarding a device power IRP. */
	for (Index = 0; Index != 2; ++Index)
	{
		Extension = Index == 0 ? (PFDO_DEVICE_EXTENSION)Port->KeyboardExtension :
		                        (PFDO_DEVICE_EXTENSION)Port->MouseExtension;
		if (Extension && Extension->DeferredPowerIrp &&
		    Port->CurrentIrpDevice != Extension->Fdo)
		{
			PowerIrp = Extension->DeferredPowerIrp;
			Extension->DeferredPowerIrp = NULL;
			PowerLower = Extension->LowerDevice;
			Again = TRUE;
			break;
		}
	}
	Watch = Port->CurrentIrpDevice != NULL;
	if (!Watch && (Port->ActivePowerPorts & ~Port->PendingPowerPorts & MOUSE_STARTED))
	{
		if (Port->RestorePowerPorts & MOUSE_STARTED)
			Watch = TRUE;
		for (Entry = Port->CommandQueue.Flink; !Watch && Entry != &Port->CommandQueue; Entry = Entry->Flink)
		{
			Candidate = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
			Command = Candidate->Tail.Overlay.DriverContext[0];
			Watch = Command->Extension->Type == Mouse;
		}
	}
	Again |= Port->PacketComplete;
	KeReleaseInterruptSpinLock(Port->HighestDIRQLInterrupt, InterruptIrql);
unlock:
	if (Selected)
		IoSetCancelRoutine(Selected, NULL);
	IoReleaseCancelSpinLock(CancelIrql);
	if (Completed)
		i8042CompleteCommand(Completed, Result);
	if (PowerIrp)
	{
		PoStartNextPowerIrp(PowerIrp);
		PoCallDriver(PowerLower, PowerIrp);
	}
	if (Again)
		i8042KickCommands(Port);
	if (Watch)
	{
		Due.QuadPart = -1000000; /* 100 ms watchdog tick */
		KeSetTimer(&Port->CommandTimer, Due, &Port->CommandDpc);
	}
}

static VOID NTAPI
i8042CommandDpc(IN PKDPC Dpc, IN PVOID Context, IN PVOID Arg1, IN PVOID Arg2)
{
	UNREFERENCED_PARAMETER(Dpc);
	UNREFERENCED_PARAMETER(Arg1);
	UNREFERENCED_PARAMETER(Arg2);
	i8042PacketDpc(Context);
}

/* Drain queued and active requests before the child can be deleted. */
VOID
i8042RemoveCommands(IN PFDO_DEVICE_EXTENSION Extension)
{
	PPORT_DEVICE_EXTENSION Port = Extension->PortDeviceExtension;
	KIRQL Irql, InterruptIrql;
	LIST_ENTRY Removed;
	PLIST_ENTRY Entry, Next;
	PIRP Irp, PowerIrp;
	PKINTERRUPT Interrupt = NULL, Highest;
	UCHAR Mode;

	InitializeListHead(&Removed);
	IoAcquireCancelSpinLock(&Irql);
	Extension->PnpState = dsRemoved;
	PowerIrp = Extension->DeferredPowerIrp;
	Extension->DeferredPowerIrp = NULL;
	if (Extension->Type == Keyboard || Extension->Type == Mouse)
	{
		InterlockedAnd(&Port->RestorePowerPorts, ~i8042PortBit(Extension));
		InterlockedAnd(&Port->ActivePowerPorts, ~i8042PortBit(Extension));
		InterlockedAnd(&Port->PendingPowerPorts, ~i8042PortBit(Extension));
	}
	for (Entry = Port->CommandQueue.Flink; Entry != &Port->CommandQueue; Entry = Next)
	{
		Next = Entry->Flink;
		Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
		if (((PI8042_COMMAND)Irp->Tail.Overlay.DriverContext[0])->Extension == Extension)
		{
			IoSetCancelRoutine(Irp, NULL);
			RemoveEntryList(Entry);
			InsertTailList(&Removed, Entry);
		}
	}
	Highest = Port->HighestDIRQLInterrupt;
	if (Highest)
	{
		InterruptIrql = KeAcquireInterruptSpinLock(Highest);
		if (Port->CurrentIrpDevice == Extension->Fdo)
		{
			if (Port->CurrentIrp)
				InsertTailList(&Removed, &Port->CurrentIrp->Tail.Overlay.ListEntry);
			Port->CurrentIrp = NULL;
			Port->CurrentIrpDevice = NULL;
			Port->Packet.State = Idle;
			Port->PacketComplete = FALSE;
			Port->PacketResponseBytes = 0;
		}
		Mode = Port->ControllerMode;
		if (Extension->Type == Keyboard && Port->KeyboardExtension == (PI8042_KEYBOARD_EXTENSION)Extension)
		{
			Interrupt = Port->KeyboardInterrupt.Object;
			Mode = (Mode & ~CCB_KBD_INT_ENAB) | CCB_KBD_DISAB;
			Port->Flags &= ~(KEYBOARD_INITIALIZED | KEYBOARD_STARTED | KEYBOARD_CONNECTED);
			Port->KeyboardInterrupt.Object = NULL;
		}
		else if (Extension->Type == Mouse && Port->MouseExtension == (PI8042_MOUSE_EXTENSION)Extension)
		{
			Interrupt = Port->MouseInterrupt.Object;
			Mode = (Mode & ~CCB_MOUSE_INT_ENAB) | CCB_MOUSE_DISAB;
			Port->Flags &= ~(MOUSE_INITIALIZED | MOUSE_STARTED | MOUSE_CONNECTED);
			Port->MouseInterrupt.Object = NULL;
		}
		if (Interrupt && i8042Write(Port, Port->ControlPort, KBD_WRITE_MODE) &&
		    i8042Write(Port, Port->DataPort, Mode))
			Port->ControllerMode = Mode;
		KeReleaseInterruptSpinLock(Highest, InterruptIrql);
		if (Interrupt && Highest == Interrupt)
			Port->HighestDIRQLInterrupt = Extension->Type == Keyboard ?
			                             Port->MouseInterrupt.Object : Port->KeyboardInterrupt.Object;
	}
	if (Extension->Type == Keyboard && Port->KeyboardExtension == (PI8042_KEYBOARD_EXTENSION)Extension)
		Port->KeyboardExtension = NULL;
	else if (Extension->Type == Mouse && Port->MouseExtension == (PI8042_MOUSE_EXTENSION)Extension)
		Port->MouseExtension = NULL;
	IoReleaseCancelSpinLock(Irql);
	if (Interrupt)
	{
		/* No new input DPCs are queued once PnpState is dsRemoved.
		 * Drain DPCs that may still have the old interrupt pointer before
		 * disconnecting it, then drain any last ISR-scheduled DPC. */
		if (Extension->Type == Mouse)
			KeCancelTimer(&((PI8042_MOUSE_EXTENSION)Extension)->TimerMouseTimeout);
		KeFlushQueuedDpcs();
		IoDisconnectInterrupt(Interrupt);
		if (Extension->Type == Mouse)
			KeCancelTimer(&((PI8042_MOUSE_EXTENSION)Extension)->TimerMouseTimeout);
		KeFlushQueuedDpcs();
	}
	if (PowerIrp)
	{
		PoStartNextPowerIrp(PowerIrp);
		PowerIrp->IoStatus.Status = STATUS_DEVICE_REMOVED;
		/* The completion routine is on the lower stack and was never called. */
		IoReleaseRemoveLock(&Extension->CommandRemoveLock, PowerIrp);
		IoCompleteRequest(PowerIrp, IO_NO_INCREMENT);
	}
	while (!IsListEmpty(&Removed))
	{
		Entry = RemoveHeadList(&Removed);
		i8042CompleteCommand(CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry), STATUS_DEVICE_REMOVED);
	}
	IoAcquireRemoveLock(&Extension->CommandRemoveLock, Extension);
	IoReleaseRemoveLockAndWait(&Extension->CommandRemoveLock, Extension);
	i8042KickCommands(Port);
}

static NTSTATUS NTAPI
i8042DeviceControl(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PFDO_DEVICE_EXTENSION DeviceExtension;

	TRACE_(I8042PRT, "i8042DeviceControl(%p %p)\n", DeviceObject, Irp);
	DeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;

	switch (DeviceExtension->Type)
	{
		case Keyboard:
			return i8042KbdDeviceControl(DeviceObject, Irp);
		default:
			Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
			IoCompleteRequest(Irp, IO_NO_INCREMENT);
			return STATUS_INVALID_DEVICE_REQUEST;
	}
}

static NTSTATUS NTAPI
i8042InternalDeviceControl(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PFDO_DEVICE_EXTENSION DeviceExtension;
	ULONG ControlCode;
	NTSTATUS Status;

	TRACE_(I8042PRT, "i8042InternalDeviceControl(%p %p)\n", DeviceObject, Irp);
	DeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;

	switch (DeviceExtension->Type)
	{
		case Unknown:
		{
			ControlCode = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
			switch (ControlCode)
			{
				case IOCTL_INTERNAL_KEYBOARD_CONNECT:
					Status = i8042KbdInternalDeviceControl(DeviceObject, Irp);
					break;
				case IOCTL_INTERNAL_MOUSE_CONNECT:
					Status = i8042MouInternalDeviceControl(DeviceObject, Irp);
					break;
				default:
					ERR_(I8042PRT, "Unknown IO control code 0x%lx\n", ControlCode);
					ASSERT(FALSE);
					Status = STATUS_INVALID_DEVICE_REQUEST;
					break;
			}
			break;
		}
		case Keyboard:
			Status = i8042KbdInternalDeviceControl(DeviceObject, Irp);
			break;
		case Mouse:
			Status = i8042MouInternalDeviceControl(DeviceObject, Irp);
			break;
		default:
			ERR_(I8042PRT, "Unknown FDO type %u\n", DeviceExtension->Type);
			ASSERT(FALSE);
			Status = STATUS_INTERNAL_ERROR;
			IoCompleteRequest(Irp, IO_NO_INCREMENT);
			break;
	}

	return Status;
}

/* Restore the cached controller configuration without resetting either port.
 * The shared interrupt lock also serializes command packet transmission.
 * Do not disturb a live sibling or an outstanding command transaction. */
static VOID
i8042RestoreControllerMode(
	IN PPORT_DEVICE_EXTENSION Port)
{
	KIRQL Irql;

	if (!Port->HighestDIRQLInterrupt || !Port->ControlPort || !Port->DataPort)
		return;

	Irql = KeAcquireInterruptSpinLock(Port->HighestDIRQLInterrupt);
	if (InterlockedCompareExchange(&Port->ActivePowerPorts, 0, 0) == 0 &&
	    Port->Packet.State == Idle && !Port->CurrentIrp)
	{
		if (!i8042Write(Port, Port->ControlPort, KBD_WRITE_MODE) ||
		    !i8042Write(Port, Port->DataPort, Port->ControllerMode))
		{
			WARN_(I8042PRT, "Failed to restore controller mode after power transition\n");
		}
	}
	KeReleaseInterruptSpinLock(Port->HighestDIRQLInterrupt, Irql);
}

/* Report only device power transitions accepted by the lower stack. */
static NTSTATUS NTAPI
i8042PowerCompletion(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp,
	IN PVOID Context)
{
	PFDO_DEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
	POWER_STATE State;
	LONG PortBit;
	KIRQL Irql;

	IoAcquireCancelSpinLock(&Irql);
	if (NT_SUCCESS(Irp->IoStatus.Status))
	{
		State.DeviceState = (DEVICE_POWER_STATE)(ULONG_PTR)Context;
		if ((Extension->Type == Keyboard || Extension->Type == Mouse) && Extension->PnpState != dsRemoved)
		{
			PortBit = Extension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED;
			if (State.DeviceState == PowerDeviceD0)
			{
				i8042RestoreControllerMode(Extension->PortDeviceExtension);
				if (!(InterlockedOr(&Extension->PortDeviceExtension->ActivePowerPorts, PortBit) & PortBit))
					InterlockedOr(&Extension->PortDeviceExtension->RestorePowerPorts, PortBit);
			}
			else
				InterlockedAnd(&Extension->PortDeviceExtension->ActivePowerPorts, ~PortBit);
		}
	}

	if (Extension->Type == Keyboard || Extension->Type == Mouse)
		InterlockedAnd(&Extension->PortDeviceExtension->PendingPowerPorts,
		               ~(LONG)(Extension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED));

	IoReleaseCancelSpinLock(Irql);
	if (NT_SUCCESS(Irp->IoStatus.Status))
		PoSetPowerState(DeviceObject, DevicePowerState, State);
	i8042KickCommands(Extension->PortDeviceExtension);
	IoReleaseRemoveLock(&Extension->CommandRemoveLock, Irp);
	if (Irp->PendingReturned)
		IoMarkIrpPending(Irp);

	return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS NTAPI
i8042Power(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	PFDO_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
	PDEVICE_OBJECT LowerDevice = DeviceExtension->LowerDevice;
	PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

	if (Stack->MinorFunction == IRP_MN_SET_POWER &&
	    Stack->Parameters.Power.Type == DevicePowerState &&
	    Stack->Parameters.Power.State.DeviceState >= PowerDeviceD0 &&
	    Stack->Parameters.Power.State.DeviceState <= PowerDeviceD3)
	{
		PPORT_DEVICE_EXTENSION Port = DeviceExtension->PortDeviceExtension;
		KIRQL Irql;
		NTSTATUS Status = IoAcquireRemoveLock(&DeviceExtension->CommandRemoveLock, Irp);
		if (!NT_SUCCESS(Status))
		{
			PoStartNextPowerIrp(Irp);
			Irp->IoStatus.Status = Status;
			IoCompleteRequest(Irp, IO_NO_INCREMENT);
			return Status;
		}
		IoCopyCurrentIrpStackLocationToNext(Irp);
		IoSetCompletionRoutine(Irp, i8042PowerCompletion,
			(PVOID)(ULONG_PTR)Stack->Parameters.Power.State.DeviceState,
			TRUE, TRUE, TRUE);
		if (DeviceExtension->Type == Keyboard || DeviceExtension->Type == Mouse)
		{
			IoAcquireCancelSpinLock(&Irql);
			if (DeviceExtension->PnpState == dsRemoved || DeviceExtension->PnpState == dsSurpriseRemoved)
			{
				IoReleaseCancelSpinLock(Irql);
				PoStartNextPowerIrp(Irp);
				IoReleaseRemoveLock(&DeviceExtension->CommandRemoveLock, Irp);
				Irp->IoStatus.Status = STATUS_DEVICE_REMOVED;
				IoCompleteRequest(Irp, IO_NO_INCREMENT);
				return STATUS_DEVICE_REMOVED;
			}
			InterlockedOr(&Port->PendingPowerPorts, i8042PortBit(DeviceExtension));
			if (Port->CurrentIrpDevice == DeviceObject)
			{
				ASSERT(!DeviceExtension->DeferredPowerIrp);
				IoMarkIrpPending(Irp);
				DeviceExtension->DeferredPowerIrp = Irp;
				IoReleaseCancelSpinLock(Irql);
				i8042KickCommands(Port);
				return STATUS_PENDING;
			}
			IoReleaseCancelSpinLock(Irql);
		}
	}
	else
	{
		IoSkipCurrentIrpStackLocation(Irp);
	}
	PoStartNextPowerIrp(Irp);
	return PoCallDriver(LowerDevice, Irp);
}

static NTSTATUS NTAPI
i8042SystemControl(
	IN PDEVICE_OBJECT DeviceObject,
	IN PIRP Irp)
{
	return ForwardIrpAndForget(DeviceObject, Irp);
}

NTSTATUS NTAPI
DriverEntry(
	IN PDRIVER_OBJECT DriverObject,
	IN PUNICODE_STRING RegistryPath)
{
	PI8042_DRIVER_EXTENSION DriverExtension;
	NTSTATUS Status;

	Status = IoAllocateDriverObjectExtension(
		DriverObject,
		DriverObject,
		sizeof(I8042_DRIVER_EXTENSION),
		(PVOID*)&DriverExtension);
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "IoAllocateDriverObjectExtension() failed with status 0x%08lx\n", Status);
		return Status;
	}
	RtlZeroMemory(DriverExtension, sizeof(I8042_DRIVER_EXTENSION));
	KeInitializeSpinLock(&DriverExtension->Port.SpinLock);
	InitializeListHead(&DriverExtension->Port.CommandQueue);
	KeInitializeTimer(&DriverExtension->Port.CommandTimer);
	KeInitializeDpc(&DriverExtension->Port.CommandDpc, i8042CommandDpc, &DriverExtension->Port);
	InitializeListHead(&DriverExtension->DeviceListHead);
	KeInitializeSpinLock(&DriverExtension->DeviceListLock);

	Status = DuplicateUnicodeString(
		RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE,
		RegistryPath,
		&DriverExtension->RegistryPath);
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "DuplicateUnicodeString() failed with status 0x%08lx\n", Status);
		return Status;
	}

	Status = ReadRegistryEntries(&DriverExtension->RegistryPath, &DriverExtension->Port.Settings);
	if (!NT_SUCCESS(Status))
	{
		WARN_(I8042PRT, "ReadRegistryEntries() failed with status 0x%08lx\n", Status);
		return Status;
	}

	DriverObject->DriverExtension->AddDevice = i8042AddDevice;
	DriverObject->DriverStartIo = i8042StartIo;

	DriverObject->MajorFunction[IRP_MJ_CREATE]  = i8042Create;
	DriverObject->MajorFunction[IRP_MJ_CLEANUP] = i8042Cleanup;
	DriverObject->MajorFunction[IRP_MJ_CLOSE]   = i8042Close;
	DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = i8042DeviceControl;
	DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = i8042InternalDeviceControl;
	DriverObject->MajorFunction[IRP_MJ_POWER]   = i8042Power;
	DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = i8042SystemControl;
	DriverObject->MajorFunction[IRP_MJ_PNP]     = i8042Pnp;

    i8042InitializeHwHacks();

	return STATUS_SUCCESS;
}
