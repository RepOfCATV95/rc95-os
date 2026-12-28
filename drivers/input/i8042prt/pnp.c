/*
 * PROJECT:     ReactOS i8042 (ps/2 keyboard-mouse controller) driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/input/i8042prt/pnp.c
 * PURPOSE:     IRP_MJ_PNP operations
 * PROGRAMMERS: Copyright 2006-2007 Hervé Poussineau (hpoussin@reactos.org)
 *              Copyright 2008 Colin Finck (mail@colinfinck.de)
 */

/* INCLUDES ******************************************************************/

#include "i8042prt.h"

#include <debug.h>

/* FUNCTIONS *****************************************************************/

/* This is all pretty confusing. There's more than one way to
 * disable/enable the keyboard. You can send KBD_ENABLE to the
 * keyboard, and it will start scanning keys. Sending KBD_DISABLE
 * will disable the key scanning but also reset the parameters to
 * defaults.
 *
 * You can also send 0xAE to the controller for enabling the
 * keyboard clock line and 0xAD for disabling it. Then it'll
 * automatically get turned on at the next command. The last
 * way is by modifying the bit that drives the clock line in the
 * 'command byte' of the controller. This is almost, but not quite,
 * the same as the AE/AD thing. The difference can be used to detect
 * some really old broken keyboard controllers which I hope won't be
 * necessary.
 *
 * We change the command byte, sending KBD_ENABLE/DISABLE seems to confuse
 * some kvm switches.
 */
BOOLEAN
i8042ChangeMode(
    IN PPORT_DEVICE_EXTENSION DeviceExtension,
    IN UCHAR FlagsToDisable,
    IN UCHAR FlagsToEnable)
{
    UCHAR Value;
    NTSTATUS Status;

    if (!i8042Write(DeviceExtension, DeviceExtension->ControlPort, KBD_READ_MODE))
    {
        WARN_(I8042PRT, "Can't read i8042 mode\n");
        return FALSE;
    }

    Status = i8042ReadDataWait(DeviceExtension, &Value);
    if (!NT_SUCCESS(Status))
    {
        WARN_(I8042PRT, "No response after read i8042 mode\n");
        return FALSE;
    }

    Value &= ~FlagsToDisable;
    Value |= FlagsToEnable;

    if (!i8042Write(DeviceExtension, DeviceExtension->ControlPort, KBD_WRITE_MODE))
    {
        WARN_(I8042PRT, "Can't set i8042 mode\n");
        return FALSE;
    }

    if (!i8042Write(DeviceExtension, DeviceExtension->DataPort, Value))
    {
        WARN_(I8042PRT, "Can't send i8042 mode\n");
        return FALSE;
    }

    DeviceExtension->ControllerMode = Value;
    return TRUE;
}

/* Once interrupts are connected, read-mode responses can race input.
 * Update the cached command byte instead, under the shared ISR lock. */
static BOOLEAN
i8042EnablePortInterrupt(PPORT_DEVICE_EXTENSION Port, UCHAR Disable, UCHAR Enable)
{
    KIRQL Irql = KeAcquireInterruptSpinLock(Port->HighestDIRQLInterrupt);
    UCHAR Mode = (Port->ControllerMode & ~Disable) | Enable;
    BOOLEAN Result = i8042Write(Port, Port->ControlPort, KBD_WRITE_MODE) &&
                     i8042Write(Port, Port->DataPort, Mode);
    if (Result)
        Port->ControllerMode = Mode;
    KeReleaseInterruptSpinLock(Port->HighestDIRQLInterrupt, Irql);
    return Result;
}

static NTSTATUS
i8042BasicDetect(
    IN PPORT_DEVICE_EXTENSION DeviceExtension)
{
    NTSTATUS Status;
    ULONG ResendIterations;
    UCHAR Value = 0;

    /* Don't enable keyboard and mouse interrupts, disable keyboard/mouse */
    i8042Flush(DeviceExtension);
    if (!i8042ChangeMode(DeviceExtension, CCB_KBD_INT_ENAB | CCB_MOUSE_INT_ENAB, CCB_KBD_DISAB | CCB_MOUSE_DISAB))
        return STATUS_IO_DEVICE_ERROR;

    i8042Flush(DeviceExtension);

    /* Issue a CTRL_SELF_TEST command to check if this is really an i8042 controller */
    ResendIterations = DeviceExtension->Settings.ResendIterations + 1;
    while (ResendIterations--)
    {
        if (!i8042Write(DeviceExtension, DeviceExtension->ControlPort, CTRL_SELF_TEST))
        {
            WARN_(I8042PRT, "Writing CTRL_SELF_TEST command failed\n");
            return STATUS_IO_TIMEOUT;
        }

        Status = i8042ReadDataWait(DeviceExtension, &Value);
        if (!NT_SUCCESS(Status))
        {
            WARN_(I8042PRT, "Failed to read CTRL_SELF_TEST response, status 0x%08lx\n", Status);
            return Status;
        }

        if (Value == KBD_SELF_TEST_OK)
        {
            INFO_(I8042PRT, "CTRL_SELF_TEST completed successfully!\n");
            break;
        }
        else if (Value == KBD_RESEND)
        {
            TRACE_(I8042PRT, "Resending...\n");
            KeStallExecutionProcessor(50);
        }
        else
        {
            WARN_(I8042PRT, "Got 0x%02x instead of 0x55\n", Value);
            return STATUS_IO_DEVICE_ERROR;
        }
    }

    return Value == KBD_SELF_TEST_OK ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static VOID
i8042DetectKeyboard(
    IN PPORT_DEVICE_EXTENSION DeviceExtension)
{
    NTSTATUS Status;

    /* Set LEDs (that is not fatal if some error occurs) */
    Status = i8042SynchWritePort(DeviceExtension, 0, KBD_CMD_SET_LEDS, TRUE);
    if (NT_SUCCESS(Status))
    {
        Status = i8042SynchWritePort(DeviceExtension, 0, 0, TRUE);
        if (!NT_SUCCESS(Status))
        {
            WARN_(I8042PRT, "Can't finish SET_LEDS (0x%08lx)\n", Status);
        }
    }
    else
    {
        WARN_(I8042PRT, "Warning: can't write SET_LEDS (0x%08lx)\n", Status);
    }

    /* Turn on translation and SF (Some machines don't reboot if SF is not set, see ReactOS bug CORE-1713) */
    if (!i8042ChangeMode(DeviceExtension, 0, CCB_TRANSLATE | CCB_SYSTEM_FLAG))
        return;

    /*
     * We used to send a KBD_LINE_TEST (0xAB) command, but on at least HP
     * Pavilion notebooks the response to that command was incorrect.
     * So now we just assume that a keyboard is attached.
     */
    DeviceExtension->Flags |= KEYBOARD_PRESENT;

    INFO_(I8042PRT, "Keyboard detected\n");
}

static VOID
i8042DetectMouse(
    IN PPORT_DEVICE_EXTENSION DeviceExtension)
{
    NTSTATUS Status;
    UCHAR Value;
    UCHAR ExpectedReply[] = { MOUSE_ACK, 0xAA };
    UCHAR ReplyByte;

    /* First do a mouse line test */
    if (i8042Write(DeviceExtension, DeviceExtension->ControlPort, MOUSE_LINE_TEST))
    {
        Status = i8042ReadDataWait(DeviceExtension, &Value);

        if (!NT_SUCCESS(Status) || Value != 0)
        {
            WARN_(I8042PRT, "Mouse line test failed\n");
            goto failure;
        }
    }

    /* Now reset the mouse */
    i8042Flush(DeviceExtension);

    if(!i8042IsrWritePort(DeviceExtension, MOU_CMD_RESET, CTRL_WRITE_MOUSE))
    {
        WARN_(I8042PRT, "Failed to write reset command to mouse\n");
        goto failure;
    }

    /* The implementation of the "Mouse Reset" command differs much from chip to chip.

       By default, the first byte is an ACK, when the mouse is plugged in and working and NACK when it's not.
       On success, the next bytes are 0xAA and 0x00.

       But on some systems (like ECS K7S5A Pro, SiS 735 chipset), we always get an ACK and 0xAA.
       Only the last byte indicates, whether a mouse is plugged in.
       It is either sent or not, so there is no byte, which indicates a failure here.

       After the Mouse Reset command was issued, it usually takes some time until we get a response.
       So get the first two bytes in a loop. */
    for (ReplyByte = 0;
         ReplyByte < sizeof(ExpectedReply) / sizeof(ExpectedReply[0]);
         ReplyByte++)
    {
        ULONG Counter = 500;

        do
        {
            Status = i8042ReadDataWait(DeviceExtension, &Value);

            if(!NT_SUCCESS(Status))
            {
                /* Wait some time before trying again */
                KeStallExecutionProcessor(50);
            }
        } while (Status == STATUS_IO_TIMEOUT && Counter--);

        if (!NT_SUCCESS(Status))
        {
            WARN_(I8042PRT, "No ACK after mouse reset, status 0x%08lx\n", Status);
            goto failure;
        }
        else if (Value != ExpectedReply[ReplyByte])
        {
            WARN_(I8042PRT, "Unexpected reply: 0x%02x (expected 0x%02x)\n", Value, ExpectedReply[ReplyByte]);
            goto failure;
        }
    }

    /* Finally get the third byte, but only try it one time (see above).
       Otherwise this takes around 45 seconds on a K7S5A Pro, when no mouse is plugged in. */
    Status = i8042ReadDataWait(DeviceExtension, &Value);

    if(!NT_SUCCESS(Status))
    {
        WARN_(I8042PRT, "Last byte was not transmitted after mouse reset, status 0x%08lx\n", Status);
        goto failure;
    }
    else if(Value != 0x00)
    {
        WARN_(I8042PRT, "Last byte after mouse reset was not 0x00, but 0x%02x\n", Value);
        goto failure;
    }

    DeviceExtension->Flags |= MOUSE_PRESENT;
    INFO_(I8042PRT, "Mouse detected\n");
    return;

failure:
    /* There is probably no mouse present. On some systems,
       the probe locks the entire keyboard controller. Let's
       try to get access to the keyboard again by sending a
       reset */
    i8042Flush(DeviceExtension);
    i8042Write(DeviceExtension, DeviceExtension->ControlPort, CTRL_SELF_TEST);
    i8042ReadDataWait(DeviceExtension, &Value);
    i8042Flush(DeviceExtension);

    INFO_(I8042PRT, "Mouse not detected\n");
}

static KIRQL
i8042GetSynchronizeIrql(
    IN PPORT_DEVICE_EXTENSION DeviceExtension)
{
    KIRQL Dirql = MAX(DeviceExtension->KeyboardInterrupt.Dirql,
                      DeviceExtension->MouseInterrupt.Dirql);
#if (defined(_M_AMD64) || defined(_M_IX86)) && defined(CLOCK_LEVEL)
    /* The HAL allocates device vectors below CLOCK_LEVEL. Both ISRs
     * share one controller lock, even when PnP starts them separately. */
    Dirql = MAX(Dirql, CLOCK_LEVEL - 1);
#endif
    return Dirql;
}

/* Serialize publication with the shared packet DPC and cancellation path. */
static VOID
i8042PublishHighestInterrupt(PPORT_DEVICE_EXTENSION Port)
{
    KIRQL Irql;
    IoAcquireCancelSpinLock(&Irql);
    if (!Port->MouseInterrupt.Object ||
        (Port->KeyboardInterrupt.Object &&
         Port->KeyboardInterrupt.Dirql >= Port->MouseInterrupt.Dirql))
        Port->HighestDIRQLInterrupt = Port->KeyboardInterrupt.Object;
    else
        Port->HighestDIRQLInterrupt = Port->MouseInterrupt.Object;
    IoReleaseCancelSpinLock(Irql);
}

static NTSTATUS
i8042ConnectKeyboardInterrupt(
    IN PI8042_KEYBOARD_EXTENSION DeviceExtension)
{
    PPORT_DEVICE_EXTENSION PortDeviceExtension;
    KIRQL DirqlMax;
    NTSTATUS Status;

    TRACE_(I8042PRT, "i8042ConnectKeyboardInterrupt()\n");

    PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;

    if (DeviceExtension->KeyboardHook.InitializationRoutine)
    {
        BOOLEAN Translation = TRUE;
        Status = DeviceExtension->KeyboardHook.InitializationRoutine(
            DeviceExtension->KeyboardHook.Context, PortDeviceExtension,
            i8042SynchReadPort, i8042SynchWritePortKbd, &Translation);
        if (!NT_SUCCESS(Status))
            return Status;
        /* Only a filter that owns scan-code interpretation may disable
         * translation. Change the cached command byte, not a live read. */
        if (!Translation && !DeviceExtension->KeyboardHook.IsrRoutine)
            return STATUS_NOT_SUPPORTED;
        if (PortDeviceExtension->HighestDIRQLInterrupt)
        {
            if (!i8042EnablePortInterrupt(PortDeviceExtension,
                    Translation ? 0 : CCB_TRANSLATE, Translation ? CCB_TRANSLATE : 0))
                return STATUS_IO_DEVICE_ERROR;
        }
        else if (!i8042ChangeMode(PortDeviceExtension,
                     Translation ? 0 : CCB_TRANSLATE, Translation ? CCB_TRANSLATE : 0))
            return STATUS_IO_DEVICE_ERROR;
    }

    DirqlMax = i8042GetSynchronizeIrql(PortDeviceExtension);

    INFO_(I8042PRT, "KeyboardInterrupt.Vector         %lu\n",
        PortDeviceExtension->KeyboardInterrupt.Vector);
    INFO_(I8042PRT, "KeyboardInterrupt.Dirql          %lu\n",
        PortDeviceExtension->KeyboardInterrupt.Dirql);
    INFO_(I8042PRT, "KeyboardInterrupt.DirqlMax       %lu\n",
        DirqlMax);
    INFO_(I8042PRT, "KeyboardInterrupt.InterruptMode  %s\n",
        PortDeviceExtension->KeyboardInterrupt.InterruptMode == LevelSensitive ? "LevelSensitive" : "Latched");
    INFO_(I8042PRT, "KeyboardInterrupt.ShareInterrupt %s\n",
        PortDeviceExtension->KeyboardInterrupt.ShareInterrupt ? "yes" : "no");
    INFO_(I8042PRT, "KeyboardInterrupt.Affinity       0x%lx\n",
        PortDeviceExtension->KeyboardInterrupt.Affinity);
    Status = IoConnectInterrupt(
        &PortDeviceExtension->KeyboardInterrupt.Object,
        i8042KbdInterruptService,
        DeviceExtension, &PortDeviceExtension->SpinLock,
        PortDeviceExtension->KeyboardInterrupt.Vector, PortDeviceExtension->KeyboardInterrupt.Dirql, DirqlMax,
        PortDeviceExtension->KeyboardInterrupt.InterruptMode, PortDeviceExtension->KeyboardInterrupt.ShareInterrupt,
        PortDeviceExtension->KeyboardInterrupt.Affinity, FALSE);
    if (!NT_SUCCESS(Status))
    {
        WARN_(I8042PRT, "IoConnectInterrupt() failed with status 0x%08x\n", Status);
        return Status;
    }

    i8042PublishHighestInterrupt(PortDeviceExtension);
    if (!i8042EnablePortInterrupt(PortDeviceExtension, CCB_KBD_DISAB, CCB_KBD_INT_ENAB))
    {
        i8042QuiesceCommands(&DeviceExtension->Common, dsStopped);
        return STATUS_IO_DEVICE_ERROR;
    }
    PortDeviceExtension->Flags |= KEYBOARD_INITIALIZED;
    i8042SendStartInformation(&DeviceExtension->Common);
    return STATUS_SUCCESS;
}

static NTSTATUS
i8042ConnectMouseInterrupt(
    IN PI8042_MOUSE_EXTENSION DeviceExtension)
{
    PPORT_DEVICE_EXTENSION PortDeviceExtension;
    KIRQL DirqlMax;
    NTSTATUS Status;

    TRACE_(I8042PRT, "i8042ConnectMouseInterrupt()\n");

    PortDeviceExtension = DeviceExtension->Common.PortDeviceExtension;
    /* The normal reset state machine enables reporting after negotiation.
     * Only the hardware workaround uses the synchronous enable path. */
    if (i8042HwFlags & FL_INITHACK)
    {
        Status = i8042MouInitialize(DeviceExtension);
        if (!NT_SUCCESS(Status))
            return Status;
        DeviceExtension->MouseState = MouseIdle;
        DeviceExtension->MouseType = GenericPS2;
        DeviceExtension->MouseAttributes.MouseIdentifier = MOUSE_I8042_HARDWARE;
        DeviceExtension->MouseAttributes.NumberOfButtons = 2;
        DeviceExtension->MouseAttributes.SampleRate = (USHORT)PortDeviceExtension->Settings.SampleRate;
    }
    else
    {
        DeviceExtension->MouseState = MouseResetting;
        DeviceExtension->MouseResetState = ExpectingReset;
    }
    DirqlMax = i8042GetSynchronizeIrql(PortDeviceExtension);

    INFO_(I8042PRT, "MouseInterrupt.Vector         %lu\n",
        PortDeviceExtension->MouseInterrupt.Vector);
    INFO_(I8042PRT, "MouseInterrupt.Dirql          %lu\n",
        PortDeviceExtension->MouseInterrupt.Dirql);
    INFO_(I8042PRT, "MouseInterrupt.DirqlMax       %lu\n",
        DirqlMax);
    INFO_(I8042PRT, "MouseInterrupt.InterruptMode  %s\n",
        PortDeviceExtension->MouseInterrupt.InterruptMode == LevelSensitive ? "LevelSensitive" : "Latched");
    INFO_(I8042PRT, "MouseInterrupt.ShareInterrupt %s\n",
        PortDeviceExtension->MouseInterrupt.ShareInterrupt ? "yes" : "no");
    INFO_(I8042PRT, "MouseInterrupt.Affinity       0x%lx\n",
        PortDeviceExtension->MouseInterrupt.Affinity);
    Status = IoConnectInterrupt(
        &PortDeviceExtension->MouseInterrupt.Object,
        i8042MouInterruptService,
        DeviceExtension, &PortDeviceExtension->SpinLock,
        PortDeviceExtension->MouseInterrupt.Vector, PortDeviceExtension->MouseInterrupt.Dirql, DirqlMax,
        PortDeviceExtension->MouseInterrupt.InterruptMode, PortDeviceExtension->MouseInterrupt.ShareInterrupt,
        PortDeviceExtension->MouseInterrupt.Affinity, FALSE);
    if (!NT_SUCCESS(Status))
    {
        WARN_(I8042PRT, "IoConnectInterrupt() failed with status 0x%08x\n", Status);
        goto cleanup;
    }

    i8042PublishHighestInterrupt(PortDeviceExtension);

    if (!i8042EnablePortInterrupt(PortDeviceExtension, CCB_MOUSE_DISAB, CCB_MOUSE_INT_ENAB))
    {
        Status = STATUS_IO_DEVICE_ERROR;
        goto cleanup;
    }
    PortDeviceExtension->Flags |= MOUSE_INITIALIZED;
    i8042SendStartInformation(&DeviceExtension->Common);
    Status = STATUS_SUCCESS;

cleanup:
    if (!NT_SUCCESS(Status))
    {
        PortDeviceExtension->Flags &= ~MOUSE_INITIALIZED;
        if (PortDeviceExtension->MouseInterrupt.Object)
            i8042QuiesceCommands(&DeviceExtension->Common, dsStopped);
    }
    return Status;
}

static NTSTATUS
StartProcedure(
    IN PPORT_DEVICE_EXTENSION DeviceExtension,
    IN I8042_DEVICE_TYPE StartingDevice)
{
    NTSTATUS Status;
    NTSTATUS StartStatus = STATUS_SUCCESS;
    KIRQL Irql;
    LARGE_INTEGER Timeout;

    if (!DeviceExtension->DataPort)
    {
        /* An IRQ-only mouse PDO may precede the keyboard's I/O ranges. */
        return StartingDevice == Mouse ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    }

    if (!(DeviceExtension->Flags & CONTROLLER_DETECTED))
    {
        Status = i8042BasicDetect(DeviceExtension);
        if (!NT_SUCCESS(Status))
            return Status;

        i8042DetectMouse(DeviceExtension);
        i8042DetectKeyboard(DeviceExtension);
        i8042Flush(DeviceExtension);

        /* Keep both clocks and IRQs disabled until the corresponding
         * handler is installed. Self-test/probing can change the byte. */
        if (!i8042ChangeMode(DeviceExtension,
                             CCB_KBD_INT_ENAB | CCB_MOUSE_INT_ENAB,
                             CCB_KBD_DISAB | CCB_MOUSE_DISAB))
        {
            DeviceExtension->Flags &= ~(KEYBOARD_PRESENT | MOUSE_PRESENT);
            return STATUS_IO_DEVICE_ERROR;
        }
        DeviceExtension->Flags |= CONTROLLER_DETECTED;
    }

    if ((DeviceExtension->Flags & (KEYBOARD_PRESENT | KEYBOARD_CONNECTED | KEYBOARD_STARTED | KEYBOARD_INITIALIZED)) ==
        (KEYBOARD_PRESENT | KEYBOARD_CONNECTED | KEYBOARD_STARTED))
    {
        Status = i8042ConnectKeyboardInterrupt(DeviceExtension->KeyboardExtension);
        if (!NT_SUCCESS(Status))
        {
            WARN_(I8042PRT, "Keyboard interrupt start failed: %lx\n", Status);
            if (StartingDevice == Keyboard)
                StartStatus = Status;
        }
    }

    if ((DeviceExtension->Flags & (MOUSE_PRESENT | MOUSE_CONNECTED | MOUSE_STARTED | MOUSE_INITIALIZED)) ==
        (MOUSE_PRESENT | MOUSE_CONNECTED | MOUSE_STARTED))
    {
        Status = i8042ConnectMouseInterrupt(DeviceExtension->MouseExtension);
        if (NT_SUCCESS(Status) && !(i8042HwFlags & FL_INITHACK))
        {
            PI8042_MOUSE_EXTENSION Mou = DeviceExtension->MouseExtension;
            /* Arm the timeout even if the mouse never returns the first ACK. */
            Irql = KeAcquireInterruptSpinLock(DeviceExtension->HighestDIRQLInterrupt);
            Mou->MouseState = MouseResetting;
            Mou->MouseResetState = ExpectingReset;
            Mou->MouseTimeoutState = NoChange;
            Mou->MouseTimeoutActive = TRUE;
            KeReleaseInterruptSpinLock(DeviceExtension->HighestDIRQLInterrupt, Irql);
            Timeout.QuadPart = -15000000;
            KeSetTimer(&Mou->TimerMouseTimeout, Timeout, &Mou->DpcMouseTimeout);
            Irql = KeAcquireInterruptSpinLock(DeviceExtension->HighestDIRQLInterrupt);
            if (!i8042IsrWritePort(DeviceExtension, MOU_CMD_RESET, CTRL_WRITE_MOUSE))
                Status = STATUS_IO_TIMEOUT;
            KeReleaseInterruptSpinLock(DeviceExtension->HighestDIRQLInterrupt, Irql);
            if (!NT_SUCCESS(Status))
                i8042QuiesceCommands(&Mou->Common, dsStopped);
        }
        if (!NT_SUCCESS(Status))
        {
            WARN_(I8042PRT, "Mouse interrupt start failed: %lx\n", Status);
            if (StartingDevice == Mouse)
                StartStatus = Status;
        }
    }

    if (NT_SUCCESS(StartStatus) &&
        ((StartingDevice == Keyboard && !(DeviceExtension->Flags & KEYBOARD_INITIALIZED)) ||
         (StartingDevice == Mouse && !(DeviceExtension->Flags & MOUSE_INITIALIZED))))
        StartStatus = STATUS_DEVICE_NOT_READY;

    return StartStatus;
}

static NTSTATUS
i8042PnpStartDevice(
    IN PDEVICE_OBJECT DeviceObject,
    IN PCM_RESOURCE_LIST AllocatedResources,
    IN PCM_RESOURCE_LIST AllocatedResourcesTranslated)
{
    PFDO_DEVICE_EXTENSION DeviceExtension;
    PPORT_DEVICE_EXTENSION PortDeviceExtension;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR ResourceDescriptor, ResourceDescriptorTranslated;
    INTERRUPT_DATA InterruptData = { NULL };
    BOOLEAN FoundDataPort = FALSE;
    BOOLEAN FoundControlPort = FALSE;
    BOOLEAN FoundIrq = FALSE;
    PUCHAR DataPort = NULL;
    PUCHAR ControlPort = NULL;
    ULONG i;
    NTSTATUS Status;
    BOOLEAN Restart;

    TRACE_(I8042PRT, "i8042PnpStartDevice(%p)\n", DeviceObject);
    DeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    PortDeviceExtension = DeviceExtension->PortDeviceExtension;

    ASSERT(DeviceExtension->PnpState == dsStopped);

    if (!AllocatedResources || !AllocatedResourcesTranslated)
    {
        WARN_(I8042PRT, "No allocated resources sent to driver\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (AllocatedResources->Count != 1 || AllocatedResourcesTranslated->Count != 1 ||
        AllocatedResources->List[0].PartialResourceList.Count !=
        AllocatedResourcesTranslated->List[0].PartialResourceList.Count)
    {
        WARN_(I8042PRT, "Wrong number of allocated resources sent to driver\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (AllocatedResources->List[0].PartialResourceList.Version != 1
     || AllocatedResources->List[0].PartialResourceList.Revision != 1
     || AllocatedResourcesTranslated->List[0].PartialResourceList.Version != 1
     || AllocatedResourcesTranslated->List[0].PartialResourceList.Revision != 1)
    {
        WARN_(I8042PRT, "Revision mismatch: %u.%u != 1.1 or %u.%u != 1.1\n",
            AllocatedResources->List[0].PartialResourceList.Version,
            AllocatedResources->List[0].PartialResourceList.Revision,
            AllocatedResourcesTranslated->List[0].PartialResourceList.Version,
            AllocatedResourcesTranslated->List[0].PartialResourceList.Revision);
        return STATUS_REVISION_MISMATCH;
    }

    /* Get Irq and optionally control port and data port */
    for (i = 0; i < AllocatedResources->List[0].PartialResourceList.Count; i++)
    {
        ResourceDescriptor = &AllocatedResources->List[0].PartialResourceList.PartialDescriptors[i];
        ResourceDescriptorTranslated = &AllocatedResourcesTranslated->List[0].PartialResourceList.PartialDescriptors[i];
        switch (ResourceDescriptor->Type)
        {
            case CmResourceTypePort:
            {
                if (ResourceDescriptor->u.Port.Length == 1 &&
                    ResourceDescriptorTranslated->Type == CmResourceTypePort &&
                    ResourceDescriptorTranslated->u.Port.Length == 1 &&
                    (ResourceDescriptorTranslated->Flags & CM_RESOURCE_PORT_IO) &&
                    ResourceDescriptorTranslated->u.Port.Start.QuadPart > 0 &&
                    ResourceDescriptorTranslated->u.Port.Start.QuadPart <= 0xFFFF)
                {
                    /* Conventional PS/2 ports can arrive in either order. */
                    if (!FoundDataPort && ResourceDescriptorTranslated->u.Port.Start.QuadPart != 0x64)
                    {
                        DataPort = ULongToPtr(ResourceDescriptorTranslated->u.Port.Start.u.LowPart);
                        INFO_(I8042PRT, "Found data port: %p\n", DataPort);
                        FoundDataPort = TRUE;
                    }
                    else if (!FoundControlPort && ResourceDescriptorTranslated->u.Port.Start.QuadPart != 0x60)
                    {
                        ControlPort = ULongToPtr(ResourceDescriptorTranslated->u.Port.Start.u.LowPart);
                        INFO_(I8042PRT, "Found control port: %p\n", ControlPort);
                        FoundControlPort = TRUE;
                    }
                    else
                    {
                        /* FIXME: implement PS/2 Active Multiplexing */
                        ERR_(I8042PRT, "Unhandled I/O ranges provided: 0x%lx\n", ResourceDescriptor->u.Port.Length);
                    }
                }
                else
                    WARN_(I8042PRT, "Invalid I/O range length: 0x%lx\n", ResourceDescriptor->u.Port.Length);
                break;
            }
            case CmResourceTypeInterrupt:
            {
                if (FoundIrq || ResourceDescriptorTranslated->Type != CmResourceTypeInterrupt ||
                    !ResourceDescriptorTranslated->u.Interrupt.Vector ||
                    !ResourceDescriptorTranslated->u.Interrupt.Affinity ||
                    ResourceDescriptorTranslated->u.Interrupt.Level <= DISPATCH_LEVEL ||
                    ResourceDescriptorTranslated->u.Interrupt.Level > HIGH_LEVEL)
                    return STATUS_INVALID_PARAMETER;
                InterruptData.Dirql = (KIRQL)ResourceDescriptorTranslated->u.Interrupt.Level;
                InterruptData.Vector = ResourceDescriptorTranslated->u.Interrupt.Vector;
                InterruptData.Affinity = ResourceDescriptorTranslated->u.Interrupt.Affinity;
                if (ResourceDescriptorTranslated->Flags & CM_RESOURCE_INTERRUPT_LATCHED)
                    InterruptData.InterruptMode = Latched;
                else
                    InterruptData.InterruptMode = LevelSensitive;
                InterruptData.ShareInterrupt = (ResourceDescriptorTranslated->ShareDisposition == CmResourceShareShared);
                INFO_(I8042PRT, "Found irq resource: %lu\n", ResourceDescriptor->u.Interrupt.Level);
                FoundIrq = TRUE;
                break;
            }
            default:
                WARN_(I8042PRT, "Unknown resource descriptor type 0x%x\n", ResourceDescriptor->Type);
        }
    }

    if (!FoundIrq)
    {
        WARN_(I8042PRT, "Interrupt resource was not found in allocated resources list\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    else if (DeviceExtension->Type == Keyboard && (!FoundDataPort || !FoundControlPort))
    {
        WARN_(I8042PRT, "Some required resources were not found in allocated resources list\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    else if (DeviceExtension->Type == Mouse && FoundDataPort != FoundControlPort)
    {
        WARN_(I8042PRT, "Mouse was given only one of the controller ports\n");
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&PortDeviceExtension->PnpMutex, Executive, KernelMode, FALSE, NULL);
    /* Do not reassign I/O ports while the other child is using them. */
    if (FoundDataPort && FoundControlPort &&
        (PortDeviceExtension->Flags & (KEYBOARD_INITIALIZED | MOUSE_INITIALIZED)) &&
        (PortDeviceExtension->DataPort != DataPort || PortDeviceExtension->ControlPort != ControlPort))
    {
        KeReleaseMutex(&PortDeviceExtension->PnpMutex, FALSE);
        return STATUS_CONFLICTING_ADDRESSES;
    }
    Restart = DeviceExtension->Quiescing;
    DeviceExtension->Quiescing = FALSE;

    /* Firmware gives the controller ports to the mouse when it reports no keyboard */
    if (FoundDataPort && FoundControlPort &&
        (DeviceExtension->Type == Keyboard || PortDeviceExtension->DataPort == NULL))
    {
        PortDeviceExtension->DataPort = DataPort;
        PortDeviceExtension->ControlPort = ControlPort;
    }

    switch (DeviceExtension->Type)
    {
        case Keyboard:
        {
            RtlCopyMemory(
                &PortDeviceExtension->KeyboardInterrupt,
                &InterruptData,
                sizeof(INTERRUPT_DATA));
            PortDeviceExtension->Flags |= KEYBOARD_STARTED;
            Status = StartProcedure(PortDeviceExtension, DeviceExtension->Type);
            break;
        }
        case Mouse:
        {
            RtlCopyMemory(
                &PortDeviceExtension->MouseInterrupt,
                &InterruptData,
                sizeof(INTERRUPT_DATA));
            PortDeviceExtension->Flags |= MOUSE_STARTED;
            Status = StartProcedure(PortDeviceExtension, DeviceExtension->Type);
            break;
        }
        default:
        {
            WARN_(I8042PRT, "Unknown FDO type %u\n", DeviceExtension->Type);
            ASSERT(!(PortDeviceExtension->Flags & KEYBOARD_CONNECTED) || !(PortDeviceExtension->Flags & MOUSE_CONNECTED));
            Status = STATUS_INVALID_DEVICE_REQUEST;
        }
    }

    if (NT_SUCCESS(Status))
    {
        POWER_STATE PowerState;

        DeviceExtension->PnpState = dsStarted;
        InterlockedOr(&PortDeviceExtension->ActivePowerPorts,
                      DeviceExtension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED);
        if (Restart)
            InterlockedOr(&PortDeviceExtension->RestorePowerPorts,
                          DeviceExtension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED);
        i8042KickCommands(PortDeviceExtension);
        PowerState.DeviceState = PowerDeviceD0;
        PoSetPowerState(DeviceObject, DevicePowerState, PowerState);
    }
    else if (DeviceExtension->Type == Keyboard)
        PortDeviceExtension->Flags &= ~KEYBOARD_STARTED;
    else if (DeviceExtension->Type == Mouse)
        PortDeviceExtension->Flags &= ~MOUSE_STARTED;

    if (!NT_SUCCESS(Status))
        DeviceExtension->Quiescing = Restart;
    KeReleaseMutex(&PortDeviceExtension->PnpMutex, FALSE);
    return Status;
}

static VOID
i8042RemoveDevice(
    IN PDEVICE_OBJECT DeviceObject)
{
    PI8042_DRIVER_EXTENSION DriverExtension;
    KIRQL OldIrql;
    PFDO_DEVICE_EXTENSION DeviceExtension;

    DriverExtension = (PI8042_DRIVER_EXTENSION)IoGetDriverObjectExtension(DeviceObject->DriverObject, DeviceObject->DriverObject);
    DeviceExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;

    KeAcquireSpinLock(&DriverExtension->DeviceListLock, &OldIrql);
    RemoveEntryList(&DeviceExtension->ListEntry);
    KeReleaseSpinLock(&DriverExtension->DeviceListLock, OldIrql);

    if (DeviceExtension->Type == Keyboard || DeviceExtension->Type == Mouse)
        InterlockedAnd(&DeviceExtension->PortDeviceExtension->ActivePowerPorts,
                       ~(LONG)(DeviceExtension->Type == Keyboard ? KEYBOARD_STARTED : MOUSE_STARTED));

    IoDetachDevice(DeviceExtension->LowerDevice);

    IoDeleteDevice(DeviceObject);
}

NTSTATUS NTAPI
i8042Pnp(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PFDO_DEVICE_EXTENSION FdoExtension;
    PIO_STACK_LOCATION Stack;
    ULONG MinorFunction;
    I8042_DEVICE_TYPE DeviceType;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    MinorFunction = Stack->MinorFunction;
    FdoExtension = DeviceObject->DeviceExtension;
    DeviceType = FdoExtension->Type;

    switch (MinorFunction)
    {
        case IRP_MN_START_DEVICE: /* 0x00 */
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_START_DEVICE\n");

            /* Call lower driver (if any) */
            if (DeviceType != PhysicalDeviceObject)
            {
                Status = STATUS_UNSUCCESSFUL;

                if (IoForwardIrpSynchronously(FdoExtension->LowerDevice, Irp))
                {
                    Status = Irp->IoStatus.Status;
                    if (NT_SUCCESS(Status))
                    {
                        Status = i8042PnpStartDevice(
                            DeviceObject,
                            Stack->Parameters.StartDevice.AllocatedResources,
                            Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
                    }
                }
            }
            else
                Status = STATUS_SUCCESS;
            break;
        }
        case IRP_MN_QUERY_DEVICE_RELATIONS: /* (optional) 0x07 */
        {
            switch (Stack->Parameters.QueryDeviceRelations.Type)
            {
                case BusRelations:
                {
                    TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_DEVICE_RELATIONS / BusRelations\n");
                    return ForwardIrpAndForget(DeviceObject, Irp);
                }
                case RemovalRelations:
                {
                    TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_DEVICE_RELATIONS / RemovalRelations\n");
                    return ForwardIrpAndForget(DeviceObject, Irp);
                }
                default:
                    ERR_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_DEVICE_RELATIONS / Unknown type 0x%lx\n",
                        Stack->Parameters.QueryDeviceRelations.Type);
                    return ForwardIrpAndForget(DeviceObject, Irp);
            }
            break;
        }
        case IRP_MN_QUERY_CAPABILITIES: /* (optional) 0x09 */
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_CAPABILITIES\n");
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_FILTER_RESOURCE_REQUIREMENTS: /* (optional) 0x0d */
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_FILTER_RESOURCE_REQUIREMENTS\n");
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_QUERY_PNP_DEVICE_STATE: /* (optional) 0x14 */
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_PNP_DEVICE_STATE\n");
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_QUERY_REMOVE_DEVICE:
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_QUERY_REMOVE_DEVICE\n");
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        {
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_CANCEL_REMOVE_DEVICE\n");
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
            return ForwardIrpAndForget(DeviceObject, Irp);
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        {
            PPORT_DEVICE_EXTENSION Port = FdoExtension->PortDeviceExtension;
            KeWaitForSingleObject(&Port->PnpMutex, Executive, KernelMode, FALSE, NULL);
            i8042QuiesceCommands(FdoExtension, MinorFunction == IRP_MN_STOP_DEVICE ?
                                 dsStopped : dsSurpriseRemoved);
            KeReleaseMutex(&Port->PnpMutex, FALSE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
        case IRP_MN_REMOVE_DEVICE:
        {
            PPORT_DEVICE_EXTENSION Port = FdoExtension->PortDeviceExtension;
            TRACE_(I8042PRT, "IRP_MJ_PNP / IRP_MN_REMOVE_DEVICE\n");
            KeWaitForSingleObject(&Port->PnpMutex, Executive, KernelMode, FALSE, NULL);
            i8042RemoveCommands(FdoExtension);
            KeReleaseMutex(&Port->PnpMutex, FALSE);
            Status = ForwardIrpAndForget(DeviceObject, Irp);
            i8042RemoveDevice(DeviceObject);
            return Status;
        }
        default:
        {
            ERR_(I8042PRT, "IRP_MJ_PNP / unknown minor function 0x%x\n", MinorFunction);
            return ForwardIrpAndForget(DeviceObject, Irp);
        }
    }

    Irp->IoStatus.Information = Information;
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}
