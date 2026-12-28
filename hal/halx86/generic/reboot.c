/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/generic/reboot.c
 * PURPOSE:         Reboot functions
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include <hal.h>

#ifdef RC95_HAL_NATIVE_EFI
#include <reactos/rc95ldr/efihal_policy.h>

static BOOLEAN HalpEfiResetValid;
static UCHAR HalpEfiResetSpace;
static UCHAR HalpEfiResetValue;
static PHYSICAL_ADDRESS HalpEfiResetAddress;
static PUCHAR HalpEfiResetMmio;

/* The reset GAS belongs to the validated ACPI FADT. Restrict this fallback
 * to the specified single-byte system-memory and system-I/O encodings. */
VOID
HalpConfigureEfiReset(const FADT *Fadt)
{
    const GEN_ADDR *Gas = &Fadt->reset_reg;
    if (Fadt->Header.Length < FIELD_OFFSET(FADT, reset_val) + sizeof(Fadt->reset_val) ||
        !(Fadt->flags & (1u << 10)) ||
        !Rc95EfiResetAddressValid(Gas->AddressSpaceID, Gas->BitWidth,
            Gas->BitOffset, Gas->Reserved, (ULONGLONG)Gas->Address.QuadPart))
        return;
    HalpEfiResetSpace = Gas->AddressSpaceID;
    HalpEfiResetAddress = Gas->Address;
    HalpEfiResetValue = Fadt->reset_val;
    HalpEfiResetValid = TRUE;
}

VOID
HalpMapEfiResetRegister(VOID)
{
    if (HalpEfiResetValid && HalpEfiResetSpace == 0 && !HalpEfiResetMmio)
        HalpEfiResetMmio = MmMapIoSpace(HalpEfiResetAddress, 1, MmNonCached);
}

static DECLSPEC_NORETURN VOID
HalpNativeEfiReentry(FIRMWARE_REENTRY Action)
{
    ULONG Type;
    NTSTATUS Status;

    if (Action != HalHaltRoutine)
    {
        Type = Action == HalPowerDownRoutine ? RC95_EFI_RESET_SHUTDOWN :
               Action == HalRestartRoutine ? RC95_EFI_RESET_WARM :
                                            RC95_EFI_RESET_COLD;
        /* Firmware calls use a kernel mutex and FP state. A bugcheck/high
         * IRQL reset must not block or call unprepared firmware code. */
        if (KeGetCurrentIrql() == PASSIVE_LEVEL && (__readeflags() & 0x200u))
        {
            Status = Rc95HalEfiReset(Type);
            DbgPrint("HAL: EFI ResetSystem returned 0x%08lx\n", Status);
        }

        /* Reset-register fallback is appropriate for reboot, not power-off.
         * ACPI S5 is handled by the power manager/ACPI driver. */
        if (Action != HalPowerDownRoutine && HalpEfiResetValid)
        {
            if (HalpEfiResetSpace == 1)
                WRITE_PORT_UCHAR((PUCHAR)(ULONG_PTR)HalpEfiResetAddress.QuadPart,
                                 HalpEfiResetValue);
            else if (HalpEfiResetMmio)
                WRITE_REGISTER_UCHAR(HalpEfiResetMmio, HalpEfiResetValue);
            KeStallExecutionProcessor(10000);
        }
    }

    /* Do not write the BIOS warm-boot vector or the 8042 reset port on EFI. */
    _disable();
    for (;;) __halt();
}
#endif

/* PRIVATE FUNCTIONS *********************************************************/

static VOID
HalpWriteResetCommand(VOID)
{
    /* Generate RESET signal via keyboard controller */
    WRITE_PORT_UCHAR((PUCHAR)0x64, 0xFE);
};

DECLSPEC_NORETURN
VOID
HalpReboot(VOID)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    UCHAR Data;
    PVOID ZeroPageMapping;

    /* Map the first physical page */
    PhysicalAddress.QuadPart = 0;
    ZeroPageMapping = HalpMapPhysicalMemory64(PhysicalAddress, 1);

    /* Enable warm reboot */
    ((PUSHORT)ZeroPageMapping)[0x239] = 0x1234;

    /* Lock CMOS Access (and disable interrupts) */
    HalpAcquireCmosSpinLock();

    /* Setup control register B */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0B);
    KeStallExecutionProcessor(1);

    /* Read periodic register and clear the interrupt enable */
    Data = READ_PORT_UCHAR((PUCHAR)0x71);
    WRITE_PORT_UCHAR((PUCHAR)0x71, Data & ~0x40);
    KeStallExecutionProcessor(1);

    /* Setup control register A */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0A);
    KeStallExecutionProcessor(1);

    /* Read divider rate and reset it */
    Data = READ_PORT_UCHAR((PUCHAR)0x71);
    WRITE_PORT_UCHAR((PUCHAR)0x71, (Data & ~0x9) | 0x06);
    KeStallExecutionProcessor(1);

    /* Reset neutral CMOS address */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x15);
    KeStallExecutionProcessor(1);

    /* Flush write buffers and send the reset command */
    KeFlushWriteBuffer();
    HalpWriteResetCommand();

    /* Halt the CPU */
    __halt();
    UNREACHABLE;
}

/* PUBLIC FUNCTIONS **********************************************************/

#ifndef _MINIHAL_
/*
 * @implemented
 */
VOID
NTAPI
HalReturnToFirmware(
    _In_ FIRMWARE_REENTRY Action)
{
    /* Check what kind of action this is */
    switch (Action)
    {
        /* All recognized actions */
        case HalHaltRoutine:
        case HalPowerDownRoutine:
        case HalRestartRoutine:
        case HalRebootRoutine:
        {
#ifdef RC95_HAL_NATIVE_EFI
            if (HalpNativeEfiBoot) HalpNativeEfiReentry(Action);
#endif
            /* Acquire the display */
            InbvAcquireDisplayOwnership();

            /* Call the internal reboot function */
            HalpReboot();
        }

        /* Anything else */
        default:
        {
            /* Print message and break */
            DbgPrint("HalReturnToFirmware called!\n");
            DbgBreakPoint();
        }
    }
}
#endif // _MINIHAL_

/* EOF */
