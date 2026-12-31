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
#include <pseh/pseh2.h>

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
	IoStatus.Status = STATUS_UNSUCCESSFUL;
	IoStatus.Information = 0;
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

	WorkItemData->Irp->IoStatus.Status = STATUS_SUCCESS;

cleanup:
	if (TopOfStack != NULL)
		ObDereferenceObject(TopOfStack);
	WorkItemData->Irp->IoStatus.Information = 0;
	IoReleaseRemoveLock(&FdoDeviceExtension->CommandRemoveLock, WorkItemData->Irp);
	IoCompleteRequest(WorkItemData->Irp, IO_NO_INCREMENT);

	IoFreeWorkItem(WorkItemData->WorkItem);
	ExFreePoolWithTag(WorkItemData, I8042PRT_TAG);
}

/* WDK start-information requests originate in the port driver and
 * inform upper filters of the interrupt object, not the other way round. */
VOID
i8042SendStartInformation(IN PFDO_DEVICE_EXTENSION Extension)
{
    INTERNAL_I8042_START_INFORMATION Information;
    PPORT_DEVICE_EXTENSION Port = Extension->PortDeviceExtension;
    PDEVICE_OBJECT Top;
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIRP Irp;
    ULONG Code;
    NTSTATUS Status;

    RtlZeroMemory(&Information, sizeof(Information));
    Information.Size = sizeof(Information);
    if (Extension->Type == Keyboard)
    {
        Code = IOCTL_INTERNAL_I8042_KEYBOARD_START_INFORMATION;
        Information.InterruptObject = Port->KeyboardInterrupt.Object;
    }
    else if (Extension->Type == Mouse)
    {
        Code = IOCTL_INTERNAL_I8042_MOUSE_START_INFORMATION;
        Information.InterruptObject = Port->MouseInterrupt.Object;
    }
    else
        return;
    if (!Information.InterruptObject)
        return;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Top = IoGetAttachedDeviceReference(Extension->Fdo);
    Irp = IoBuildDeviceIoControlRequest(Code, Top, &Information, sizeof(Information),
                                      NULL, 0, TRUE, &Event, &IoStatus);
    if (Irp)
    {
        Status = IoCallDriver(Top, Irp);
        if (Status == STATUS_PENDING)
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }
    ObDereferenceObject(Top);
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

static VOID
i8042FinishPacket(IN PPORT_DEVICE_EXTENSION Port, IN NTSTATUS Status)
{
    Port->Packet.State = Idle;
    Port->PacketComplete = TRUE;
    Port->PacketResult = Status;
    Port->PacketResponseBytes = 0;
}

/* Decode one complete movement report only after all bytes have arrived.
 * A failed or truncated remote read must not leave a partial input packet. */
static VOID
i8042DeliverRemoteReport(IN PPORT_DEVICE_EXTENSION Port)
{
    PI8042_MOUSE_EXTENSION Mouse = Port->MouseExtension;
    ULONG Index;

    Mouse->MouseState = MouseIdle;
    if (!Mouse->MouseBuffer ||
        Mouse->MouseInBuffer >= Port->Settings.MouseDataQueueSize ||
        !(Port->PacketResponse[0] & 8))
        return;

    for (Index = 0; Index < Port->PacketResponseLength; ++Index)
    {
        if (Mouse->MouseType == Ps2pp)
            i8042MouHandlePs2pp(Mouse, Port->PacketResponse[Index]);
        else
            i8042MouHandle(Mouse, Port->PacketResponse[Index]);
    }
    Mouse->MouseState = MouseIdle;
}

static BOOLEAN
i8042ReceiveReply(IN PPORT_DEVICE_EXTENSION Port, IN UCHAR Output)
{
    /* Older AT keyboards may have no ID. Only recognize standard
     * keyboard ID prefixes; leave unrelated scan bytes to the ISR. */
    if (Port->PacketReply == ReplyKeyboardId && !Port->PacketResponseLength &&
        Output != 0xAB && Output != 0xAC)
        return FALSE;

    ASSERT(Port->PacketResponseLength < sizeof(Port->PacketResponse));
    Port->PacketResponse[Port->PacketResponseLength++] = Output;
    if (--Port->PacketResponseBytes)
        return TRUE;

    switch (Port->PacketReply)
    {
        case ReplyMouseData:
            if (!(Port->PacketResponse[0] & 8))
            {
                i8042FinishPacket(Port, STATUS_DEVICE_DATA_ERROR);
                return TRUE;
            }
            i8042DeliverRemoteReport(Port);
            break;
        case ReplyMouseReset:
        case ReplyKeyboardReset:
            if (Port->PacketResponse[0] != 0xAA)
            {
                i8042FinishPacket(Port, STATUS_IO_DEVICE_ERROR);
                return TRUE;
            }
            break;
        case ReplyKeyboardScanSet:
            /* The controller may translate the scan-set number. */
            if (Output != 1 && Output != 2 && Output != 3 &&
                Output != 0x43 && Output != 0x41 && Output != 0x3F)
            {
                i8042FinishPacket(Port, STATUS_DEVICE_DATA_ERROR);
                return TRUE;
            }
            break;
        default:
            break;
    }
    i8042FinishPacket(Port, STATUS_SUCCESS);
    return TRUE;
}

BOOLEAN
i8042PacketIsr(IN PPORT_DEVICE_EXTENSION Port, IN UCHAR Output)
{
    if (Port->Packet.State == Idle)
        return FALSE;

    /* Response bytes may have any value, including ACK and RESEND. */
    if (Port->PacketResponseBytes)
        return i8042ReceiveReply(Port, Output);

    /* Echo replies do not have an ACK phase. FE is an ordinary echo
     * in mouse wrap mode, while a keyboard FE requests retransmission. */
    if ((Port->PacketReply == ReplyKeyboardEcho && Output == 0xEE) ||
        (Port->PacketReply == ReplyMouseEcho && Output == Port->PacketBuffer[0]))
    {
        Port->PacketResponse[0] = Output;
        Port->PacketResponseLength = 1;
        i8042FinishPacket(Port, STATUS_SUCCESS);
        return TRUE;
    }
    if (Port->PacketReply == ReplyMouseEcho ||
        (Port->PacketReply == ReplyKeyboardEcho &&
         Output != KBD_RESEND && Output != KBD_NACK))
        return FALSE;

    switch (Output)
    {
        case KBD_RESEND:
            if (++Port->PacketResends > Port->Settings.ResendIterations ||
                !Port->Packet.CurrentByte)
            {
                i8042FinishPacket(Port, STATUS_IO_TIMEOUT);
                return TRUE;
            }
            Port->Packet.CurrentByte--;
            break;
        case KBD_NACK:
            i8042FinishPacket(Port, STATUS_UNEXPECTED_IO_ERROR);
            return TRUE;
        case KBD_ACK:
            Port->PacketResends = 0;
            /* A restore packet may exit and re-enter wrap mode. Track
             * the actual state even if a later restore byte fails. */
            if (!Port->CurrentIrp && !Port->PacketAutoPoll &&
                Port->PacketPort == CTRL_WRITE_MOUSE && Port->Packet.CurrentByte)
            {
                UCHAR Byte = Port->PacketBuffer[Port->Packet.CurrentByte - 1];
                if (Byte == 0xEC || Byte == 0xEE)
                    Port->MouseExtension->WrapActive = Byte == 0xEE;
            }
            break;
        default:
            return FALSE;
    }

    if (Port->Packet.CurrentByte >= Port->Packet.ByteCount)
    {
        switch (Port->PacketReply)
        {
            case ReplyMouseData:
                Port->PacketResponseBytes =
                    (Port->MouseExtension->MouseType == Intellimouse ||
                     Port->MouseExtension->MouseType == IntellimouseExplorer) ? 4 : 3;
                break;
            case ReplyMouseStatus:
                Port->PacketResponseBytes = 3;
                break;
            case ReplyMouseReset:
            case ReplyKeyboardId:
                Port->PacketResponseBytes = 2;
                if (Port->PacketReply == ReplyKeyboardId)
                {
                    ULONGLONG IdDeadline = KeQueryInterruptTime() + 2000000ULL; /* 200 ms */
                    if (IdDeadline < Port->PacketDeadline)
                        Port->PacketDeadline = IdDeadline;
                }
                break;
            case ReplyMouseId:
            case ReplyKeyboardReset:
            case ReplyKeyboardScanSet:
                Port->PacketResponseBytes = 1;
                break;
            default:
                i8042FinishPacket(Port, STATUS_SUCCESS);
                break;
        }
        return TRUE;
    }
    if (!i8042PacketWrite(Port))
    {
        i8042FinishPacket(Port, STATUS_IO_TIMEOUT);
        return TRUE;
    }
    Port->Packet.CurrentByte++;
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
	BOOLEAN Raw;
	BOOLEAN Controller;
	ULONG Offset;
	ULONGLONG SequenceDeadline;
	PMDL ReplyMdl;
	PUCHAR ReplyAddress;
	ULONG ReplyCapacity;
	ULONG ReplyLength;
	UCHAR Reply[16 * I8042_MAX_REPLY];
} I8042_COMMAND, *PI8042_COMMAND;

static LONG
i8042PortBit(IN PFDO_DEVICE_EXTENSION Extension)
{
	return Extension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED;
}

/* Validate one framed device command. The same validator is used by the
 * sequence preflight and by the live scheduler after each acknowledged step. */
static NTSTATUS
i8042RawProtocol(IN PFDO_DEVICE_EXTENSION Extension, IN PUCHAR Bytes,
                 IN ULONG Count, IN BOOLEAN Wrap, IN BOOLEAN Remote,
                 OUT I8042_REPLY *Reply)
{
    UCHAR Code = Bytes[0];
    *Reply = ReplyAck;
    if (Extension->Type == Mouse)
    {
        if (Wrap && Code != 0xEC && Code != 0xFF)
        {
            *Reply = ReplyMouseEcho;
            return Count == 1 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
        }
        switch (Code)
        {
            case 0xF3:
                if (Count != 2 || (Bytes[1] != 10 && Bytes[1] != 20 &&
                    Bytes[1] != 40 && Bytes[1] != 60 && Bytes[1] != 80 &&
                    Bytes[1] != 100 && Bytes[1] != 200))
                    return STATUS_INVALID_PARAMETER;
                return STATUS_SUCCESS;
            case 0xE8:
                return Count == 2 && Bytes[1] <= 3 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
            case 0xE9: *Reply = ReplyMouseStatus; break;
            case 0xF2: *Reply = ReplyMouseId; break;
            case 0xFF: *Reply = ReplyMouseReset; break;
            case 0xEB:
                if (!Remote)
                    return STATUS_INVALID_DEVICE_STATE;
                *Reply = ReplyMouseData;
                break;
            case 0xE6: case 0xE7: case 0xEA: case 0xEC: case 0xEE:
            case 0xF0: case 0xF4: case 0xF5: case 0xF6:
                break;
            default:
                return STATUS_NOT_SUPPORTED;
        }
    }
    else
    {
        switch (Code)
        {
            case 0xED:
                return Count == 2 && Bytes[1] <= 7 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
            case 0xF3:
                return Count == 2 && Bytes[1] <= 0x7F ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
            case 0xF0:
                if (Count != 2)
                    return STATUS_INVALID_PARAMETER;
                if (Bytes[1] == 0)
                    *Reply = ReplyKeyboardScanSet;
                else if (Bytes[1] != ((Extension->PortDeviceExtension->ControllerMode & CCB_TRANSLATE) ? 2 : 1))
                    return STATUS_NOT_SUPPORTED; /* input decoder expects set 1 */
                return STATUS_SUCCESS;
            case 0xEE: *Reply = ReplyKeyboardEcho; break;
            case 0xF2: *Reply = ReplyKeyboardId; break;
            case 0xFF:
                if (!(Extension->PortDeviceExtension->ControllerMode & CCB_TRANSLATE))
                    return STATUS_NOT_SUPPORTED;
                *Reply = ReplyKeyboardReset;
                break;
            case 0xF5: case 0xF6:
                if (!(Extension->PortDeviceExtension->ControllerMode & CCB_TRANSLATE))
                    return STATUS_NOT_SUPPORTED;
                break;
            case 0xF4:
                break;
            default:
                return STATUS_NOT_SUPPORTED;
        }
    }
    return Count == 1 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static ULONG
i8042ReplyCapacity(IN PPORT_DEVICE_EXTENSION Port, IN I8042_REPLY Reply)
{
    switch (Reply)
    {
        case ReplyMouseData:
            return (Port->MouseExtension->MouseType == Intellimouse ||
                    Port->MouseExtension->MouseType == IntellimouseExplorer) ? 4 : 3;
        case ReplyMouseStatus: return 3;
        case ReplyMouseReset: case ReplyKeyboardId: return 2;
        case ReplyAck: return 0;
        default: return 1;
    }
}

static ULONG
i8042RawCommandLength(IN I8042_DEVICE_TYPE Type, IN BOOLEAN Wrap, IN UCHAR Code)
{
    if (Type == Mouse)
        return !Wrap && (Code == 0xE8 || Code == 0xF3) ? 2 : 1;
    return Code == 0xED || Code == 0xF3 || Code == 0xF0 ? 2 : 1;
}

/* Preflight the entire input, including the worst-case reply budget.
 * Predict only explicit mode changes; a status/ID response is rechecked
 * at execution. Reserving four bytes for movement after identification
 * prevents a wheel-mode change from overflowing a three-byte buffer. */
static NTSTATUS
i8042PreflightSequence(IN PPORT_DEVICE_EXTENSION Port, IN PI8042_COMMAND Command)
{
    PFDO_DEVICE_EXTENSION Extension = Command->Extension;
    PI8042_MOUSE_EXTENSION Mou = Extension->Type == Mouse ? (PI8042_MOUSE_EXTENSION)Extension : NULL;
    BOOLEAN Wrap = Mou && Mou->WrapActive;
    BOOLEAN Remote = Mou && Mou->SavedReportingModeValid && Mou->SavedReportingMode == 0xF0;
    BOOLEAN FormatMayChange = FALSE;
    ULONG Offset = 0, Length, Capacity = 0;
    I8042_REPLY Reply;
    NTSTATUS Status;
    UCHAR Code;

    while (Offset < Command->Count)
    {
        Code = Command->Bytes[Offset];
        Length = i8042RawCommandLength(Extension->Type, Wrap, Code);
        if (Length > Command->Count - Offset)
            return STATUS_INVALID_PARAMETER;
        Status = i8042RawProtocol(Extension, Command->Bytes + Offset, Length, Wrap, Remote, &Reply);
        if (!NT_SUCCESS(Status))
            return Status;
        Capacity += Reply == ReplyMouseData && FormatMayChange ? 4 : i8042ReplyCapacity(Port, Reply);
        if (Mou && Reply != ReplyMouseEcho)
        {
            if (Code == 0xEE)
                Wrap = TRUE;
            else if (Code == 0xEC || Code == 0xFF)
                Wrap = FALSE;
            if (Code == 0xF0)
                Remote = TRUE;
            else if (Code == 0xEA || Code == 0xFF || Code == 0xF6)
                Remote = FALSE;
            if (Code == 0xF2 || Code == 0xFF || Code == 0xF3)
                FormatMayChange = TRUE;
        }
        Offset += Length;
    }
    return Command->ReplyMdl && Capacity > Command->ReplyCapacity ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

/* Controller requests are serialized with both devices. Only the cached
 * command byte and changes to its system flag are supported: altering
 * live clock, IRQ or translation bits would invalidate both child stacks. */
static NTSTATUS
i8042ControllerCommand(IN PPORT_DEVICE_EXTENSION Port, IN PI8042_COMMAND Command)
{
    if (Command->Bytes[0] == KBD_READ_MODE && Command->Count == 1)
    {
        Command->Reply[0] = Port->ControllerMode;
        Command->ReplyLength = 1;
        return STATUS_SUCCESS;
    }
    if (Command->Bytes[0] != KBD_WRITE_MODE || Command->Count != 2)
        return STATUS_NOT_SUPPORTED;
    if ((Command->Bytes[1] ^ Port->ControllerMode) & ~CCB_SYSTEM_FLAG)
        return STATUS_INVALID_DEVICE_STATE;
    if (Command->Bytes[1] == Port->ControllerMode)
        return STATUS_SUCCESS;
    if (!i8042Write(Port, Port->ControlPort, KBD_WRITE_MODE) ||
        !i8042Write(Port, Port->DataPort, Command->Bytes[1]))
        return STATUS_IO_TIMEOUT;
    Port->ControllerMode = Command->Bytes[1];
    return STATUS_SUCCESS;
}

/* Existing WDK write-buffer callers need not provide output. RC95 also
 * permits a kernel-only optional METHOD_NEITHER reply buffer. Pin and map
 * it at submission, before the request can be retained over a power IRP. */
static NTSTATUS
i8042MapRawReply(IN PIRP Irp, IN PI8042_COMMAND Command)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS Status = STATUS_SUCCESS;
    if (!Length)
        return STATUS_SUCCESS;
    if (!Irp->UserBuffer || KeGetCurrentIrql() > APC_LEVEL)
        return STATUS_INVALID_PARAMETER;
    Command->ReplyCapacity = Length < sizeof(Command->Reply) ? Length : sizeof(Command->Reply);
    Command->ReplyMdl = IoAllocateMdl(Irp->UserBuffer, Command->ReplyCapacity, FALSE, FALSE, NULL);
    if (!Command->ReplyMdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        MmProbeAndLockPages(Command->ReplyMdl, KernelMode, IoWriteAccess);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        IoFreeMdl(Command->ReplyMdl);
        Command->ReplyMdl = NULL;
        return Status;
    }
    Command->ReplyAddress = MmGetSystemAddressForMdlSafe(Command->ReplyMdl, NormalPagePriority);
    if (!Command->ReplyAddress)
    {
        MmUnlockPages(Command->ReplyMdl);
        IoFreeMdl(Command->ReplyMdl);
        Command->ReplyMdl = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static VOID
i8042CompleteCommand(IN PIRP Irp, IN NTSTATUS Status)
{
	PI8042_COMMAND Command = Irp->Tail.Overlay.DriverContext[0];
	PFDO_DEVICE_EXTENSION Extension = Command->Extension;

	Irp->Tail.Overlay.DriverContext[0] = NULL;
	Irp->IoStatus.Status = Status;
	Irp->IoStatus.Information = 0;
	if (Command->ReplyMdl)
	{
		if (NT_SUCCESS(Status))
		{
			if (Command->ReplyLength <= Command->ReplyCapacity)
			{
				RtlCopyMemory(Command->ReplyAddress, Command->Reply, Command->ReplyLength);
				Irp->IoStatus.Information = Command->ReplyLength;
			}
			else
				Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
		}
		MmUnlockPages(Command->ReplyMdl);
		IoFreeMdl(Command->ReplyMdl);
	}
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

static NTSTATUS
i8042QueuePacket(IN PPORT_DEVICE_EXTENSION Port,
                IN PFDO_DEVICE_EXTENSION Extension,
                IN PUCHAR Bytes, IN ULONG ByteCount, IN PIRP Irp, IN BOOLEAN Raw)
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
			RtlZeroMemory(Command, sizeof(*Command));
			Command->Raw = Raw;
			Command->Controller = Raw &&
			    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode ==
			    IOCTL_INTERNAL_I8042_CONTROLLER_WRITE_BUFFER;
			Command->Extension = Extension;
			Command->Count = ByteCount;
			RtlCopyMemory(Command->Bytes, Bytes, ByteCount);
			Irp->Tail.Overlay.DriverContext[0] = Command;
			if (Raw && !NT_SUCCESS(Status = i8042MapRawReply(Irp, Command)))
			{
				i8042CompleteCommand(Irp, Status);
				return Status;
			}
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

NTSTATUS
i8042StartPacket(IN PPORT_DEVICE_EXTENSION Port, IN PFDO_DEVICE_EXTENSION Extension,
                 IN PUCHAR Bytes, IN ULONG ByteCount, IN PIRP Irp)
{
    return i8042QueuePacket(Port, Extension, Bytes, ByteCount, Irp, FALSE);
}

NTSTATUS
i8042StartRawPacket(IN PFDO_DEVICE_EXTENSION Extension, IN PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Count = Stack->Parameters.DeviceIoControl.InputBufferLength;
    PUCHAR Bytes = Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    ULONG Expected = Extension->Type == Mouse ? IOCTL_INTERNAL_I8042_MOUSE_WRITE_BUFFER :
                                                IOCTL_INTERNAL_I8042_KEYBOARD_WRITE_BUFFER;
    if (Irp->RequestorMode != KernelMode ||
        (Stack->Parameters.DeviceIoControl.IoControlCode != Expected &&
         !(Extension->Type == Keyboard && Stack->Parameters.DeviceIoControl.IoControlCode ==
           IOCTL_INTERNAL_I8042_CONTROLLER_WRITE_BUFFER)) ||
        !Bytes || !Count || Count > sizeof(Extension->PortDeviceExtension->PacketBuffer))
    {
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }
    return i8042QueuePacket(Extension->PortDeviceExtension, Extension, Bytes, Count, Irp, TRUE);
}

/* Called only with the shared interrupt spin lock held. */
static VOID
i8042BeginPacket(IN PPORT_DEVICE_EXTENSION Port, IN PFDO_DEVICE_EXTENSION Extension,
                 IN PUCHAR Bytes, IN ULONG Count, IN PIRP Irp,
                 IN I8042_REPLY Reply, IN BOOLEAN AutoPoll)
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
	Port->PacketResponseLength = 0;
	Port->PacketReply = Reply;
	Port->PacketAutoPoll = AutoPoll;
	Port->PacketResult = STATUS_PENDING;
	Port->PacketDeadline = KeQueryInterruptTime() + (AutoPoll ? 2500000ULL : 20000000ULL);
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

/* Advance a sequence while retaining controller ownership. A batch is
 * bounded to five seconds, including the per-command response deadlines;
 * cancellation stops before the next command, never midway through a byte. */
static NTSTATUS
i8042StartSequenceStep(IN PPORT_DEVICE_EXTENSION Port, IN PI8042_COMMAND Command, IN PIRP Irp)
{
    PFDO_DEVICE_EXTENSION Extension = Command->Extension;
    PI8042_MOUSE_EXTENSION Mou = Extension->Type == Mouse ? (PI8042_MOUSE_EXTENSION)Extension : NULL;
    BOOLEAN Wrap = Mou && Mou->WrapActive;
    BOOLEAN Remote = Mou && Mou->SavedReportingModeValid && Mou->SavedReportingMode == 0xF0;
    PUCHAR Bytes;
    ULONG Length;
    I8042_REPLY Reply;
    NTSTATUS Status;

    if (KeQueryInterruptTime() >= Command->SequenceDeadline)
        return STATUS_IO_TIMEOUT;
    if (Mou && Mou->MouseState == MouseResetting)
        return STATUS_DEVICE_NOT_READY;
    if (Command->Offset >= Command->Count)
        return STATUS_INVALID_PARAMETER;
    Bytes = Command->Bytes + Command->Offset;
    Length = i8042RawCommandLength(Extension->Type, Wrap, Bytes[0]);
    if (Length > Command->Count - Command->Offset)
        return STATUS_INVALID_PARAMETER;
    Status = i8042RawProtocol(Extension, Bytes, Length, Wrap, Remote, &Reply);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Command->ReplyMdl &&
        i8042ReplyCapacity(Port, Reply) > Command->ReplyCapacity - Command->ReplyLength)
        return STATUS_BUFFER_TOO_SMALL;
    Command->Offset += Length;
    i8042BeginPacket(Port, Extension, Bytes, Length, Irp, Reply, FALSE);
    if (Port->PacketDeadline > Command->SequenceDeadline)
        Port->PacketDeadline = Command->SequenceDeadline;
    return STATUS_PENDING;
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
		if (Port->MouseDrainUntil > KeQueryInterruptTime())
			return FALSE;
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
		                       Port->PacketBuffer, Port->Packet.ByteCount,
		                       Port->PacketReply, Port->PacketResponse, Port->PacketResponseLength);
		return;
	}
	Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
	if (Code == IOCTL_INTERNAL_I8042_KEYBOARD_WRITE_BUFFER)
	{
		PI8042_KEYBOARD_EXTENSION Keyboard = (PI8042_KEYBOARD_EXTENSION)Extension;
		UCHAR Value = Port->PacketBuffer[1];
		switch (Port->PacketBuffer[0])
		{
			case 0xED:
				Keyboard->KeyboardIndicators.LedFlags = ((Value & KBD_LED_CAPS) ? KEYBOARD_CAPS_LOCK_ON : 0) |
				    ((Value & KBD_LED_NUM) ? KEYBOARD_NUM_LOCK_ON : 0) |
				    ((Value & KBD_LED_SCROLL) ? KEYBOARD_SCROLL_LOCK_ON : 0);
				Keyboard->KeyboardIndicatorsValid = TRUE;
				break;
			case 0xF3:
				Keyboard->SavedTypematicByte = Value;
				Keyboard->KeyboardTypematic.Rate =
				    (USHORT)((240 + ((8 + (Value & 7)) << ((Value >> 3) & 3)) / 2) /
				             ((8 + (Value & 7)) << ((Value >> 3) & 3)));
				Keyboard->KeyboardTypematic.Delay = (USHORT)(250 * (1 + (Value >> 5)));
				Keyboard->KeyboardTypematicValid = TRUE;
				break;
			case 0xFF:
				Keyboard->KeyboardIndicators.LedFlags = 0;
				Keyboard->KeyboardIndicatorsValid = TRUE;
				/* fall through */
			case 0xF5:
			case 0xF6:
				Keyboard->SavedTypematicByte = 0x2B;
				Keyboard->KeyboardTypematic.Rate = 11;
				Keyboard->KeyboardTypematic.Delay = 500;
				Keyboard->KeyboardTypematicValid = TRUE;
				/* fall through */
			case 0xF4:
				Keyboard->SavedScanningValid = TRUE;
				Keyboard->SavedScanningEnabled = Port->PacketBuffer[0] != 0xF5;
				Keyboard->KeyboardScanState = Normal;
				break;
		}
	}
	else if (Code == IOCTL_KEYBOARD_SET_INDICATORS)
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
		if (Keyboard->SavedScanningValid && !Keyboard->SavedScanningEnabled)
			Bytes[Count++] = 0xF5;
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
		if (Keyboard->SavedScanningValid && Keyboard->SavedScanningEnabled)
			Bytes[Count++] = 0xF4;
	}
	else
	{
		PI8042_MOUSE_EXTENSION Mouse = (PI8042_MOUSE_EXTENSION)Extension;
		if (Mouse->WrapActive)
			Bytes[Count++] = 0xEC;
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
		if (Mouse->SavedScalingValid)
			Bytes[Count++] = Mouse->SavedScaling;
		if (Mouse->SavedReportingModeValid)
			Bytes[Count++] = Mouse->SavedReportingMode;
		if (Mouse->SavedReportingValid && Mouse->SavedReportingEnabled)
			Bytes[Count++] = 0xF4;
		if (Mouse->SavedWrapMode)
			Bytes[Count++] = 0xEE;
	}
	return Count;
}

/* Poll only a reporting-enabled remote mouse. The normal request queue
 * and resume replay always take precedence over background reads. */
static BOOLEAN
i8042RemotePollingEnabled(IN PPORT_DEVICE_EXTENSION Port)
{
    PI8042_MOUSE_EXTENSION Mouse = Port->MouseExtension;
    return Mouse && Mouse->Common.PnpState == dsStarted &&
           (Port->Flags & (MOUSE_PRESENT | MOUSE_INITIALIZED)) == (MOUSE_PRESENT | MOUSE_INITIALIZED) &&
           (Port->ActivePowerPorts & MOUSE_STARTED) &&
           !(Port->PendingPowerPorts & MOUSE_STARTED) &&
           !(Port->RestorePowerPorts & MOUSE_STARTED) &&
           Mouse->SavedReportingModeValid && Mouse->SavedReportingMode == 0xF0 &&
           Mouse->SavedReportingValid && Mouse->SavedReportingEnabled &&
           !Mouse->SavedWrapMode && !Mouse->WrapActive && !Port->RemotePollBlocked;
}

static ULONGLONG
i8042RemoteInterval(IN PI8042_MOUSE_EXTENSION Mouse)
{
    ULONG Rate = Mouse->SavedSampleRateValid ? Mouse->SavedSampleRate : 100;
    if (Rate < 10 || Rate > 200)
        Rate = 100;
    return (10000000ULL + Rate - 1) / Rate;
}

static VOID
i8042ScheduleRemotePoll(IN PPORT_DEVICE_EXTENSION Port, IN BOOLEAN Success)
{
    ULONGLONG Interval = i8042RemoteInterval(Port->MouseExtension);
    if (Success)
        Port->RemotePollFailures = 0;
    else
    {
        /* A missing device must not cause a burst of immediate retries. */
        if (Port->RemotePollFailures < 5)
            Port->RemotePollFailures++;
        Interval = 1000000ULL << (Port->RemotePollFailures - 1);
        if (Interval > 10000000ULL)
            Interval = 10000000ULL;
    }
    Port->NextRemotePoll = KeQueryInterruptTime() + Interval;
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
	PI8042_COMMAND Command = NULL;
	BOOLEAN Again = FALSE, Watch = FALSE;
	UCHAR Restore[16];
	ULONG Count, Index;
	NTSTATUS ProtocolStatus;
	ULONGLONG Now, Delay = 1000000ULL; /* 100 ms watchdog */
	UCHAR ReadData = 0xEB;
	LARGE_INTEGER Due;

	IoAcquireCancelSpinLock(&CancelIrql);
	if (!Port->HighestDIRQLInterrupt)
		goto unlock;
	InterruptIrql = KeAcquireInterruptSpinLock(Port->HighestDIRQLInterrupt);

	if (Port->CurrentIrpDevice && !Port->PacketComplete &&
	    KeQueryInterruptTime() >= Port->PacketDeadline)
	{
		/* An acknowledged AT keyboard ID query may legitimately return
		 * no bytes. A partial ID or other truncated reply is an error. */
		if (Port->PacketReply == ReplyKeyboardId && Port->PacketResponseBytes &&
		    !Port->PacketResponseLength)
			i8042FinishPacket(Port, STATUS_SUCCESS);
		else
			i8042FinishPacket(Port, STATUS_IO_TIMEOUT);
	}
	if (Port->PacketComplete)
	{
		Completed = Port->CurrentIrp;
		Result = Port->PacketResult;
		if (Completed && NT_SUCCESS(Result))
		{
			i8042CacheCompletedCommand(Port);
			Command = Completed->Tail.Overlay.DriverContext[0];
			if (Port->PacketResponseLength > sizeof(Command->Reply) - Command->ReplyLength)
				Result = STATUS_BUFFER_TOO_SMALL;
			else
			{
				RtlCopyMemory(Command->Reply + Command->ReplyLength, Port->PacketResponse,
				              Port->PacketResponseLength);
				Command->ReplyLength += Port->PacketResponseLength;
			}
		}
		if (Port->PacketReply == ReplyMouseData)
		{
			if (Result == STATUS_IO_TIMEOUT)
				Port->MouseDrainUntil = KeQueryInterruptTime() + 500000ULL; /* 50 ms */
			i8042ScheduleRemotePoll(Port, NT_SUCCESS(Result));
		}
		else if (Port->PacketPort == CTRL_WRITE_MOUSE && NT_SUCCESS(Result))
		{
			/* Re-evaluate the rate/mode after an acknowledged configuration.
			 * Successful replay or a new confirmed mode clears an uncertain
			 * post-resume mode. Echo data must not alter configuration. */
			if (!Completed || (Port->PacketReply != ReplyMouseEcho &&
			    (Port->PacketBuffer[0] == 0xF0 || Port->PacketBuffer[0] == 0xEA ||
			     Port->PacketBuffer[0] == 0xE9 || Port->PacketBuffer[0] == 0xFF ||
			     Port->PacketBuffer[0] == 0xF6)))
				Port->RemotePollBlocked = FALSE;
			Port->NextRemotePoll = 0;
			Port->RemotePollFailures = 0;
		}
		else if (!Completed && !NT_SUCCESS(Result))
		{
			if (Port->PacketPort == CTRL_WRITE_MOUSE)
				Port->RemotePollBlocked = TRUE;
			WARN_(I8042PRT, "Configuration replay failed: %lx\n", Result);
		}
		else if (Completed && Port->PacketPort == CTRL_WRITE_MOUSE &&
		         Port->PacketReply != ReplyMouseEcho && Result == STATUS_IO_TIMEOUT &&
		         (Port->PacketBuffer[0] == 0xEA || Port->PacketBuffer[0] == 0xF0 ||
		          Port->PacketBuffer[0] == 0xF4 || Port->PacketBuffer[0] == 0xF5 ||
		          Port->PacketBuffer[0] == 0xEE || Port->PacketBuffer[0] == 0xEC ||
		          Port->PacketBuffer[0] == 0xF6 || Port->PacketBuffer[0] == 0xFF))
			Port->RemotePollBlocked = TRUE;
		if (Completed && Completed->Cancel)
			Result = STATUS_CANCELLED;
		Port->CurrentIrp = NULL;
		Port->CurrentIrpDevice = NULL;
		Port->PacketComplete = FALSE;
		Again = TRUE;
		if (Completed && NT_SUCCESS(Result) && Command->Raw && Command->Offset < Command->Count)
		{
			Result = i8042StartSequenceStep(Port, Command, Completed);
			if (Result == STATUS_PENDING)
			{
				Completed = NULL;
				Again = Port->PacketComplete;
			}
		}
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
				i8042BeginPacket(Port, Extension, Restore, Count, NULL, ReplyAck, FALSE);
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
				if (Candidate->Cancel)
				{
					Completed = Candidate;
					Result = STATUS_CANCELLED;
					Again = TRUE;
				}
				else if (Extension->Type == Mouse && !(Port->Flags & MOUSE_PRESENT))
				{
					Completed = Candidate;
					Result = STATUS_DEVICE_NOT_READY;
					Again = TRUE;
				}
				else if (Command->Controller)
				{
					Completed = Candidate;
					Result = i8042ControllerCommand(Port, Command);
					Again = TRUE;
				}
				else if (Command->Raw)
				{
					ProtocolStatus = i8042PreflightSequence(Port, Command);
					if (NT_SUCCESS(ProtocolStatus))
					{
						Command->SequenceDeadline = KeQueryInterruptTime() + 50000000ULL;
						ProtocolStatus = i8042StartSequenceStep(Port, Command, Candidate);
					}
					if (ProtocolStatus != STATUS_PENDING)
					{
						Completed = Candidate;
						Result = ProtocolStatus;
						Again = TRUE;
					}
				}
				else
					i8042BeginPacket(Port, Extension, Command->Bytes, Command->Count,
					                 Candidate, ReplyAck, FALSE);
				break;
			}
		}
	}
	/* Internal polls never allocate IRPs or bypass a queued request. */
	Now = KeQueryInterruptTime();
	if (!Port->CurrentIrpDevice && !Completed && i8042RemotePollingEnabled(Port) &&
	    Now >= Port->NextRemotePoll &&
	    Port->MouseExtension->MouseInBuffer < Port->Settings.MouseDataQueueSize &&
	    i8042CanSend(Port, &Port->MouseExtension->Common))
	{
		i8042BeginPacket(Port, &Port->MouseExtension->Common, &ReadData, 1,
		                 NULL, ReplyMouseData, TRUE);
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
	if (Port->CurrentIrpDevice && !Port->PacketComplete)
	{
		/* Earlier than the watchdog when a short reply deadline is near. */
		Now = KeQueryInterruptTime();
		if (Port->PacketDeadline <= Now)
			Delay = 1;
		else if (Port->PacketDeadline - Now < Delay)
			Delay = Port->PacketDeadline - Now;
	}
	else if (!Port->CurrentIrpDevice && i8042RemotePollingEnabled(Port))
	{
		Watch = TRUE;
		Now = KeQueryInterruptTime();
		/* If a report buffer is full or input is incomplete, try again
		 * at the normal sampling interval rather than spinning. */
		if (Port->NextRemotePoll <= Now)
			Delay = i8042RemoteInterval(Port->MouseExtension);
		else if (Port->NextRemotePoll - Now < Delay)
			Delay = Port->NextRemotePoll - Now;
	}
	Again |= Port->PacketComplete;
	KeReleaseInterruptSpinLock(Port->HighestDIRQLInterrupt, InterruptIrql);
unlock:
	if (Selected)
		IoSetCancelRoutine(Selected, NULL);
	if (Watch)
	{
		Due.QuadPart = -(LONGLONG)Delay;
		KeSetTimer(&Port->CommandTimer, Due, &Port->CommandDpc);
	}
	else
		KeCancelTimer(&Port->CommandTimer);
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
}

static VOID NTAPI
i8042CommandDpc(IN PKDPC Dpc, IN PVOID Context, IN PVOID Arg1, IN PVOID Arg2)
{
	UNREFERENCED_PARAMETER(Dpc);
	UNREFERENCED_PARAMETER(Arg1);
	UNREFERENCED_PARAMETER(Arg2);
	i8042PacketDpc(Context);
}

/* Clear the class callback under the ISR lock. The DPC takes a
 * CONNECT_DATA snapshot under the same lock; flush its old snapshots
 * before returning to a filter/class driver that may free its context. */
NTSTATUS
i8042DisconnectClass(IN PFDO_DEVICE_EXTENSION Extension)
{
    PPORT_DEVICE_EXTENSION Port = Extension->PortDeviceExtension;
    KIRQL CancelIrql, InterruptIrql = PASSIVE_LEVEL;
    PKINTERRUPT Interrupt;
    PCONNECT_DATA Data;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (Extension->Type != Keyboard && Extension->Type != Mouse)
        return STATUS_INVALID_DEVICE_REQUEST;
    Data = Extension->Type == Keyboard ? &((PI8042_KEYBOARD_EXTENSION)Extension)->KeyboardData :
                                         &((PI8042_MOUSE_EXTENSION)Extension)->MouseData;
    IoAcquireCancelSpinLock(&CancelIrql);
    Interrupt = Port->HighestDIRQLInterrupt;
    if (Interrupt)
        InterruptIrql = KeAcquireInterruptSpinLock(Interrupt);
    RtlZeroMemory(Data, sizeof(*Data));
    if (Interrupt)
        KeReleaseInterruptSpinLock(Interrupt, InterruptIrql);
    IoReleaseCancelSpinLock(CancelIrql);
    KeFlushQueuedDpcs();
    return STATUS_SUCCESS;
}

/* Abort device I/O for PnP stop/surprise removal without destroying
 * the connection or permanently closing its remove lock on a restart. */
VOID
i8042QuiesceCommands(IN PFDO_DEVICE_EXTENSION Extension, IN DEVICE_STATE State)
{
	PPORT_DEVICE_EXTENSION Port = Extension->PortDeviceExtension;
	KIRQL Irql, InterruptIrql;
	LIST_ENTRY Removed;
	PLIST_ENTRY Entry, Next;
	PIRP Irp, PowerIrp;
	PKINTERRUPT Interrupt = NULL, Highest;
	UCHAR Mode;
	BOOLEAN Final = State == dsRemoved;
	BOOLEAN TouchHardware;
	NTSTATUS AbortStatus = State == dsStopped ? STATUS_DEVICE_NOT_READY : STATUS_DEVICE_REMOVED;

	InitializeListHead(&Removed);
	IoAcquireCancelSpinLock(&Irql);
	TouchHardware = State != dsSurpriseRemoved && Extension->PnpState != dsSurpriseRemoved;
	Extension->Quiescing = TRUE;
	Extension->PnpState = State;
	PowerIrp = Extension->DeferredPowerIrp;
	Extension->DeferredPowerIrp = NULL;
	if (Extension->Type == Keyboard || Extension->Type == Mouse)
	{
		InterlockedAnd(&Port->RestorePowerPorts, ~i8042PortBit(Extension));
		InterlockedAnd(&Port->ActivePowerPorts, ~i8042PortBit(Extension));
		InterlockedAnd(&Port->PendingPowerPorts, ~i8042PortBit(Extension));
		if (Extension->Type == Mouse)
		{
			Port->NextRemotePoll = 0;
			Port->RemotePollFailures = 0;
			Port->RemotePollBlocked = FALSE;
		}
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
		if (Extension->Type == Mouse)
			Port->MouseDrainUntil = 0;
		if (Port->CurrentIrpDevice == Extension->Fdo)
		{
			if (Port->CurrentIrp)
				InsertTailList(&Removed, &Port->CurrentIrp->Tail.Overlay.ListEntry);
			Port->CurrentIrp = NULL;
			Port->CurrentIrpDevice = NULL;
			Port->Packet.State = Idle;
			Port->PacketComplete = FALSE;
			Port->PacketResponseBytes = 0;
			Port->PacketResponseLength = 0;
			Port->PacketAutoPoll = FALSE;
		}
		Mode = Port->ControllerMode;
		if (Extension->Type == Keyboard && Port->KeyboardExtension == (PI8042_KEYBOARD_EXTENSION)Extension)
		{
			Interrupt = Port->KeyboardInterrupt.Object;
			Mode = (Mode & ~CCB_KBD_INT_ENAB) | CCB_KBD_DISAB;
			Port->Flags &= ~(KEYBOARD_INITIALIZED | KEYBOARD_STARTED);
			Port->KeyboardInterrupt.Object = NULL;
		}
		else if (Extension->Type == Mouse && Port->MouseExtension == (PI8042_MOUSE_EXTENSION)Extension)
		{
			Interrupt = Port->MouseInterrupt.Object;
			Mode = (Mode & ~CCB_MOUSE_INT_ENAB) | CCB_MOUSE_DISAB;
			Port->Flags &= ~(MOUSE_INITIALIZED | MOUSE_STARTED);
			Port->MouseInterrupt.Object = NULL;
		}
		if (TouchHardware && Interrupt && i8042Write(Port, Port->ControlPort, KBD_WRITE_MODE) &&
		    i8042Write(Port, Port->DataPort, Mode))
			Port->ControllerMode = Mode;
		KeReleaseInterruptSpinLock(Highest, InterruptIrql);
		if (Interrupt && Highest == Interrupt)
			Port->HighestDIRQLInterrupt = Extension->Type == Keyboard ?
			                             Port->MouseInterrupt.Object : Port->KeyboardInterrupt.Object;
	}
	/* IRQ-only children can be stopped before an interrupt is connected. */
	if (Extension->Type == Keyboard && Port->KeyboardExtension == (PI8042_KEYBOARD_EXTENSION)Extension)
	{
		Port->Flags &= ~(KEYBOARD_STARTED | KEYBOARD_INITIALIZED);
		if (Final)
		{
			Port->Flags &= ~KEYBOARD_CONNECTED;
			Port->KeyboardExtension = NULL;
		}
	}
	else if (Extension->Type == Mouse && Port->MouseExtension == (PI8042_MOUSE_EXTENSION)Extension)
	{
		Port->Flags &= ~(MOUSE_STARTED | MOUSE_INITIALIZED);
		if (Final)
		{
			Port->Flags &= ~MOUSE_CONNECTED;
			Port->MouseExtension = NULL;
		}
	}
	if (!(Port->Flags & (KEYBOARD_INITIALIZED | MOUSE_INITIALIZED)))
        Port->Flags &= ~CONTROLLER_DETECTED;
	IoReleaseCancelSpinLock(Irql);
	if (Interrupt)
	{
		/* No new input DPCs are queued once Quiescing is set.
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
    /* Old ISR/DPC snapshots are now drained. Drop incomplete and
     * undelivered input so a subsequent start cannot replay stale keys. */
    if (Extension->Type == Keyboard)
    {
        PI8042_KEYBOARD_EXTENSION Kbd = (PI8042_KEYBOARD_EXTENSION)Extension;
        Kbd->KeysInBuffer = 0;
        Kbd->KeyComplete = FALSE;
        Kbd->KeyboardScanState = Normal;
        InterlockedExchange((PLONG)&Kbd->LastPowerKey, 0);
    }
    else if (Extension->Type == Mouse)
    {
        PI8042_MOUSE_EXTENSION Mou = (PI8042_MOUSE_EXTENSION)Extension;
        Mou->MouseInBuffer = 0;
        Mou->MouseComplete = FALSE;
        Mou->MouseState = MouseIdle;
        Mou->MouseTimeoutActive = FALSE;
        Mou->MouseTimeoutState = NoChange;
    }
    /* The last port's resources may be reassigned during a PnP stop. */
    if (!(Port->Flags & (KEYBOARD_STARTED | MOUSE_STARTED)))
    {
        Port->DataPort = NULL;
        Port->ControlPort = NULL;
    }
	if (PowerIrp)
	{
		PoStartNextPowerIrp(PowerIrp);
		PowerIrp->IoStatus.Status = AbortStatus;
		/* The completion routine is on the lower stack and was never called. */
		IoReleaseRemoveLock(&Extension->CommandRemoveLock, PowerIrp);
		IoCompleteRequest(PowerIrp, IO_NO_INCREMENT);
	}
	while (!IsListEmpty(&Removed))
	{
		Entry = RemoveHeadList(&Removed);
		i8042CompleteCommand(CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry), AbortStatus);
	}
	if (Extension->Type == Keyboard)
		i8042CancelPowerEvent((PI8042_KEYBOARD_EXTENSION)Extension, AbortStatus);
	if (Final)
	{
		IoAcquireRemoveLock(&Extension->CommandRemoveLock, Extension);
		IoReleaseRemoveLockAndWait(&Extension->CommandRemoveLock, Extension);
		if (Extension->Type == Keyboard)
			i8042FreeKeyboardResources((PI8042_KEYBOARD_EXTENSION)Extension);
		else if (Extension->Type == Mouse && ((PI8042_MOUSE_EXTENSION)Extension)->MouseBuffer)
		{
			ExFreePoolWithTag(((PI8042_MOUSE_EXTENSION)Extension)->MouseBuffer, I8042PRT_TAG);
			((PI8042_MOUSE_EXTENSION)Extension)->MouseBuffer = NULL;
		}
	}
	i8042KickCommands(Port);
}

VOID
i8042RemoveCommands(IN PFDO_DEVICE_EXTENSION Extension)
{
    i8042QuiesceCommands(Extension, dsRemoved);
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
					Status = STATUS_INVALID_DEVICE_REQUEST;
					Irp->IoStatus.Status = Status;
					Irp->IoStatus.Information = 0;
					IoCompleteRequest(Irp, IO_NO_INCREMENT);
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
		if ((Extension->Type == Keyboard || Extension->Type == Mouse) && Extension->PnpState == dsStarted)
		{
			PortBit = Extension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED;
			if (State.DeviceState == PowerDeviceD0)
			{
				i8042RestoreControllerMode(Extension->PortDeviceExtension);
				if (!(InterlockedOr(&Extension->PortDeviceExtension->ActivePowerPorts, PortBit) & PortBit))
				{
					InterlockedOr(&Extension->PortDeviceExtension->RestorePowerPorts, PortBit);
					if (Extension->Type == Mouse)
					{
						Extension->PortDeviceExtension->RemotePollBlocked = TRUE;
					}
				}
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
	KeInitializeMutex(&DriverExtension->Port.PnpMutex, 0);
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
