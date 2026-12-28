/*
 * PROJECT:    RC95-OS private HAL firmware policy
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate EFI clock fields and ACPI reset registers
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95LDR_EFIHAL_POLICY_H
#define RC95LDR_EFIHAL_POLICY_H
#include <stdint.h>

/* EFI_TIME calendar and time-zone bounds (UEFI 2.x). */
#define RC95_EFI_UNSPECIFIED_TIMEZONE 2047
static inline int
Rc95EfiClockFieldsValid(int Year, int Month, int Day, int Hour,
                        int Minute, int Second, uint32_t Nanosecond)
{
    static const unsigned Days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned MaximumDay;
    if (Year < 1900 || Year > 9999 || Month < 1 || Month > 12 ||
        Day < 1 || Hour < 0 || Hour > 23 || Minute < 0 || Minute > 59 ||
        Second < 0 || Second > 59 || Nanosecond >= 1000000000u)
        return 0;
    MaximumDay = Days[Month - 1];
    if (Month == 2 && Year % 4 == 0 &&
        (Year % 100 != 0 || Year % 400 == 0))
        ++MaximumDay;
    return (unsigned)Day <= MaximumDay;
}
static inline int
Rc95EfiClockMetadataValid(int TimeZone, unsigned Daylight)
{
    return (TimeZone == RC95_EFI_UNSPECIFIED_TIMEZONE ||
            (TimeZone >= -1440 && TimeZone <= 1440)) &&
           !(Daylight & ~3u);
}

/* ACPI FADT reset GAS: byte-sized, offset zero, system memory or I/O.
 * Access size zero is unspecified, one is byte access. */
static inline int
Rc95EfiResetAddressValid(unsigned Space, unsigned Width, unsigned Offset,
                         unsigned Access, uint64_t Address)
{
    return Width == 8 && Offset == 0 && Access <= 1 && Address != 0 &&
        ((Space == 1 && Address <= 0xffffu) ||
         (Space == 0 && Address < UINT64_C(0x8000000000000000)));
}
#endif
