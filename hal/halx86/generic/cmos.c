/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         CMOS Access Routines (Real Time Clock and LastKnownGood)
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include <hal.h>

#define NDEBUG
#include <debug.h>
#ifdef RC95_HAL_NATIVE_EFI
#include <reactos/rc95ldr/efihal_policy.h>
#endif

/* GLOBALS *******************************************************************/

UCHAR HalpCmosCenturyOffset;

/* PRIVATE FUNCTIONS *********************************************************/

_Requires_lock_held_(HalpSystemHardwareLock)
UCHAR
NTAPI
HalpReadCmos(IN UCHAR Reg)
{
    /* Select the register (0x80 to disable NMIs) */
    WRITE_PORT_UCHAR(CMOS_CONTROL_PORT, 0x80 | Reg);

    /* Query the value */
    return READ_PORT_UCHAR(CMOS_DATA_PORT);
}

_Requires_lock_held_(HalpSystemHardwareLock)
VOID
NTAPI
HalpWriteCmos(IN UCHAR Reg,
              IN UCHAR Value)
{
    /* Select the register (0x80 to disable NMIs) */
    WRITE_PORT_UCHAR(CMOS_CONTROL_PORT, 0x80 | Reg);

    /* Write the value */
    WRITE_PORT_UCHAR(CMOS_DATA_PORT, Value);
}

ULONG
NTAPI
HalpGetCmosData(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PUCHAR Ptr = (PUCHAR)Buffer;
    ULONG Address = SlotNumber;
    ULONG Len = Length;

    /* Do nothing if we don't have a length */
    if (!Length) return 0;
#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot && !HalpEfiCmosAvailable) return 0;
#endif

    /* Acquire CMOS Lock */
    HalpAcquireCmosSpinLock();

    /* Check if this is simple CMOS */
    if (BusNumber == 0)
    {
        /* Loop the buffer up to 0xFF */
        while ((Len > 0) && (Address < 0x100))
        {
            /* Read the data */
            *Ptr = HalpReadCmos((UCHAR)Address);

            /* Update position and length */
            Ptr++;
            Address++;
            Len--;
        }
    }
    else if (BusNumber == 1)
    {
        /* Loop the buffer up to 0xFFFF */
        while ((Len > 0) && (Address < 0x10000))
        {
            /* Write the data */
            *Ptr = HalpReadCmos((UCHAR)Address);

            /* Update position and length */
            Ptr++;
            Address++;
            Len--;
        }
    }

    /* Release CMOS Lock */
    HalpReleaseCmosSpinLock();

    /* Return length read */
    return Length - Len;
}

ULONG
NTAPI
HalpSetCmosData(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PUCHAR Ptr = (PUCHAR)Buffer;
    ULONG Address = SlotNumber;
    ULONG Len = Length;

    /* Do nothing if we don't have a length */
    if (!Length) return 0;
#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot && !HalpEfiCmosAvailable) return 0;
#endif

    /* Acquire CMOS Lock */
    HalpAcquireCmosSpinLock();

    /* Check if this is simple CMOS */
    if (BusNumber == 0)
    {
        /* Loop the buffer up to 0xFF */
        while ((Len > 0) && (Address < 0x100))
        {
            /* Write the data */
            HalpWriteCmos((UCHAR)Address, *Ptr);

            /* Update position and length */
            Ptr++;
            Address++;
            Len--;
        }
    }
    else if (BusNumber == 1)
    {
        /* Loop the buffer up to 0xFFFF */
        while ((Len > 0) && (Address < 0x10000))
        {
            /* Write the data */
            HalpWriteCmos((UCHAR)Address, *Ptr);

            /* Update position and length */
            Ptr++;
            Address++;
            Len--;
        }
    }

    /* Release CMOS Lock */
    HalpReleaseCmosSpinLock();

    /* Return length read */
    return Length - Len;
}

CODE_SEG("INIT")
VOID
NTAPI
HalpInitializeCmos(VOID)
{
    /* Set default century offset byte */
    HalpCmosCenturyOffset = 50;

    /* No support for EISA or MCA */
    ASSERT(HalpBusType == MACHINE_TYPE_ISA);
}

#ifdef RC95_HAL_NATIVE_EFI
/* The FADT may permit a conventional RTC even when EFI rates/calendar
 * services are unsupported. Use a bounded, format-aware fallback only on
 * native IA-32 UEFI. Existing BIOS and AMD64 behavior is unchanged. */
#define RC95_RTC_BINARY 0x04u
#define RC95_RTC_24_HOUR 0x02u
#define RC95_RTC_SET 0x80u

static BOOLEAN
HalpEfiWaitCmosReady(VOID)
{
    ULONG Poll;
    for (Poll = 0; Poll < 2000u; ++Poll)
    {
        if (!(HalpReadCmos(RTC_REGISTER_A) & RTC_REG_A_UIP)) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static CSHORT
HalpEfiDecodeCmos(UCHAR Value, UCHAR Mode)
{
    if (Mode & RC95_RTC_BINARY) return Value;
    if ((Value & 0x0f) > 9 || (Value >> 4) > 9) return -1;
    return BCD_INT(Value);
}

static UCHAR
HalpEfiEncodeCmos(CSHORT Value, UCHAR Mode)
{
    return (UCHAR)((Mode & RC95_RTC_BINARY) ? Value : INT_BCD(Value));
}

static BOOLEAN
HalpEfiQueryCmos(PTIME_FIELDS Time)
{
    TIME_FIELDS Fields;
    LARGE_INTEGER Absolute;
    UCHAR Mode, RawHour, RawSecond;
    CSHORT Year, Century;
    ULONG Attempt;

    if (!Time || KeGetCurrentIrql() != PASSIVE_LEVEL) return FALSE;
    RtlZeroMemory(&Fields, sizeof(Fields));
    HalpAcquireCmosSpinLock();
    for (Attempt = 0; Attempt < 3u; ++Attempt)
    {
        if (!HalpEfiWaitCmosReady()) break;
        Mode = HalpReadCmos(RTC_REGISTER_B);
        RawSecond = HalpReadCmos(0);
        Fields.Second = HalpEfiDecodeCmos(RawSecond, Mode);
        Fields.Minute = HalpEfiDecodeCmos(HalpReadCmos(2), Mode);
        RawHour = HalpReadCmos(4);
        Fields.Hour = HalpEfiDecodeCmos((Mode & RC95_RTC_24_HOUR) ?
                                        RawHour : RawHour & 0x7f, Mode);
        if (!(Mode & RC95_RTC_24_HOUR) &&
            Fields.Hour >= 1 && Fields.Hour <= 12)
            Fields.Hour = Fields.Hour % 12 + ((RawHour & 0x80) ? 12 : 0);
        else if (!(Mode & RC95_RTC_24_HOUR))
            Fields.Hour = -1;
        Fields.Day = HalpEfiDecodeCmos(HalpReadCmos(7), Mode);
        Fields.Month = HalpEfiDecodeCmos(HalpReadCmos(8), Mode);
        Year = HalpEfiDecodeCmos(HalpReadCmos(9), Mode);
        Century = HalpEfiCmosCenturyRegister ?
            HalpEfiDecodeCmos(HalpReadCmos(HalpEfiCmosCenturyRegister), Mode) : -1;
        if (Year < 0 || Year > 99)
            Fields.Year = -1;
        else if (Century >= 19 && Century <= 99)
            Fields.Year = Century * 100 + Year;
        else
            Fields.Year = (Year > 80 ? 1900 : 2000) + Year;
        /* Detect a rollover or mode change during the multi-register read. */
        if (!(HalpReadCmos(RTC_REGISTER_A) & RTC_REG_A_UIP) &&
            HalpReadCmos(0) == RawSecond && HalpReadCmos(RTC_REGISTER_B) == Mode)
        {
            HalpReleaseCmosSpinLock();
            if (!Rc95EfiClockFieldsValid(Fields.Year, Fields.Month, Fields.Day,
                    Fields.Hour, Fields.Minute, Fields.Second, 0) ||
                !RtlTimeFieldsToTime(&Fields, &Absolute))
                return FALSE;
            RtlTimeToTimeFields(&Absolute, Time);
            return TRUE;
        }
    }
    HalpReleaseCmosSpinLock();
    return FALSE;
}

static BOOLEAN
HalpEfiSetCmos(PTIME_FIELDS Time)
{
    UCHAR Mode, Hour;
    TIME_FIELDS Fields;
    LARGE_INTEGER Absolute;

    if (!Time || KeGetCurrentIrql() != PASSIVE_LEVEL ||
        !Rc95EfiClockFieldsValid(Time->Year, Time->Month, Time->Day,
            Time->Hour, Time->Minute, Time->Second, 0) ||
        (!HalpEfiCmosCenturyRegister && (Time->Year < 1981 || Time->Year > 2080)) ||
        !RtlTimeFieldsToTime(Time, &Absolute))
        return FALSE;
    RtlTimeToTimeFields(&Absolute, &Fields);
    HalpAcquireCmosSpinLock();
    if (!HalpEfiWaitCmosReady())
    {
        HalpReleaseCmosSpinLock();
        return FALSE;
    }

    Mode = HalpReadCmos(RTC_REGISTER_B);
    HalpWriteCmos(RTC_REGISTER_B, Mode | RC95_RTC_SET);
    if (Mode & RC95_RTC_24_HOUR)
        Hour = HalpEfiEncodeCmos(Fields.Hour, Mode);
    else
        Hour = HalpEfiEncodeCmos(Fields.Hour % 12 ? Fields.Hour % 12 : 12, Mode) |
               (Fields.Hour >= 12 ? 0x80 : 0);
    HalpWriteCmos(0, HalpEfiEncodeCmos(Fields.Second, Mode));
    HalpWriteCmos(2, HalpEfiEncodeCmos(Fields.Minute, Mode));
    HalpWriteCmos(4, Hour);
    HalpWriteCmos(6, HalpEfiEncodeCmos(Fields.Weekday + 1, Mode));
    HalpWriteCmos(7, HalpEfiEncodeCmos(Fields.Day, Mode));
    HalpWriteCmos(8, HalpEfiEncodeCmos(Fields.Month, Mode));
    HalpWriteCmos(9, HalpEfiEncodeCmos(Fields.Year % 100, Mode));
    if (HalpEfiCmosCenturyRegister)
        HalpWriteCmos(HalpEfiCmosCenturyRegister,
                      HalpEfiEncodeCmos(Fields.Year / 100, Mode));
    HalpWriteCmos(RTC_REGISTER_B, Mode);
    HalpReleaseCmosSpinLock();
    return TRUE;
}
#endif

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
ARC_STATUS
NTAPI
HalGetEnvironmentVariable(
    _In_ PCH Name,
    _In_ USHORT ValueLength,
    _Out_writes_z_(ValueLength) PCH Value)
{
    UCHAR Val;

#ifdef RC95_HAL_NATIVE_EFI
    /* The ARC API supplies no vendor GUID. Do not invent an EFI namespace
     * or write a legacy CMOS boot flag on a native UEFI system. */
    if (HalpNativeEfiBoot) return ENOENT;
#endif
    /* Only variable supported on x86 */
    if (!Name || !Value || !ValueLength) return EINVAL;
    if (_stricmp(Name, "LastKnownGood")) return ENOENT;

    /* Acquire CMOS Lock */
    HalpAcquireCmosSpinLock();

    /* Query the current value */
    Val = HalpReadCmos(RTC_REGISTER_B) & 0x01;

    /* Release CMOS lock */
    HalpReleaseCmosSpinLock();

    /* Check the flag */
    if (Val)
    {
        /* Return false */
        if (ValueLength < sizeof("FALSE")) return ENOSPC;
        memcpy(Value, "FALSE", sizeof("FALSE"));
    }
    else
    {
        /* Return true */
        if (ValueLength < sizeof("TRUE")) return ENOSPC;
        memcpy(Value, "TRUE", sizeof("TRUE"));
    }

    /* Return success */
    return ESUCCESS;
}

/*
 * @implemented
 */
ARC_STATUS
NTAPI
HalSetEnvironmentVariable(IN PCH Name,
                          IN PCH Value)
{
    UCHAR Val;

#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot) return ENOENT;
#endif
    /* Only variable supported on x86 */
    if (!Name || !Value) return EINVAL;
    if (_stricmp(Name, "LastKnownGood")) return ENOMEM;

    /* Check if this is true or false */
    if (!_stricmp(Value, "TRUE"))
    {
        /* It's true, acquire CMOS lock */
        HalpAcquireCmosSpinLock();

        /* Read the current value and add the flag */
        Val = HalpReadCmos(RTC_REGISTER_B) | 1;
    }
    else if (!_stricmp(Value, "FALSE"))
    {
        /* It's false, acquire CMOS lock */
        HalpAcquireCmosSpinLock();

        /* Read the current value and mask out  the flag */
        Val = HalpReadCmos(RTC_REGISTER_B) & ~1;
    }
    else
    {
        /* Fail */
        return ENOMEM;
    }

    /* Write new value */
    HalpWriteCmos(RTC_REGISTER_B, Val);

    /* Release the lock and return success */
    HalpReleaseCmosSpinLock();
    return ESUCCESS;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
HalQueryRealTimeClock(OUT PTIME_FIELDS Time)
{
#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot)
    {
        NTSTATUS Status = Rc95HalEfiQueryTime(Time);
        if (NT_SUCCESS(Status)) return TRUE;
        /* Only an unsupported service permits the ACPI-declared CMOS
         * fallback; never bypass an active runtime call at elevated IRQL. */
        if (Status != STATUS_NOT_SUPPORTED || !HalpEfiCmosAvailable)
            return FALSE;
        return HalpEfiQueryCmos(Time);
    }
#endif
    /* Acquire CMOS Lock */
    HalpAcquireCmosSpinLock();

    /* Loop while update is in progress */
    while ((HalpReadCmos(RTC_REGISTER_A)) & RTC_REG_A_UIP);

    /* Set the time data */
    Time->Second = BCD_INT(HalpReadCmos(0));
    Time->Minute = BCD_INT(HalpReadCmos(2));
    Time->Hour = BCD_INT(HalpReadCmos(4));
    Time->Weekday = BCD_INT(HalpReadCmos(6));
    Time->Day = BCD_INT(HalpReadCmos(7));
    Time->Month = BCD_INT(HalpReadCmos(8));
    Time->Year = BCD_INT(HalpReadCmos(9));
    Time->Milliseconds = 0;

    /* FIXME: Check century byte */

    /* Compensate for the century field */
    Time->Year += (Time->Year > 80) ? 1900: 2000;

    /* Release CMOS lock */
    HalpReleaseCmosSpinLock();

    /* Always return TRUE */
    return TRUE;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
HalSetRealTimeClock(IN PTIME_FIELDS Time)
{
#ifdef RC95_HAL_NATIVE_EFI
    if (HalpNativeEfiBoot)
    {
        NTSTATUS Status = Rc95HalEfiSetTime(Time);
        if (NT_SUCCESS(Status)) return TRUE;
        if (Status != STATUS_NOT_SUPPORTED || !HalpEfiCmosAvailable)
            return FALSE;
        return HalpEfiSetCmos(Time);
    }
#endif
    /* Acquire CMOS Lock */
    HalpAcquireCmosSpinLock();

    /* Loop while update is in progress */
    while ((HalpReadCmos(RTC_REGISTER_A)) & RTC_REG_A_UIP);

    /* Write time fields to CMOS RTC */
    HalpWriteCmos(0, INT_BCD(Time->Second));
    HalpWriteCmos(2, INT_BCD(Time->Minute));
    HalpWriteCmos(4, INT_BCD(Time->Hour));
    HalpWriteCmos(6, INT_BCD(Time->Weekday));
    HalpWriteCmos(7, INT_BCD(Time->Day));
    HalpWriteCmos(8, INT_BCD(Time->Month));
    HalpWriteCmos(9, INT_BCD(Time->Year % 100));

    /* FIXME: Set the century byte */

    /* Release CMOS lock */
    HalpReleaseCmosSpinLock();

    /* Always return TRUE */
    return TRUE;
}
