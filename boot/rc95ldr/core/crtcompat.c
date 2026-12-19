/*
 * Bootloader-local implementations of the RTL Unicode conversion helpers
 * used by libcntpr's wcstombs_nt.c.
 *
 * The loader cannot depend on ntoskrnl.exe for these routines.  Keep this
 * implementation independent of the NT headers and runtime.
 *
 * The bootloader's multibyte environment is deliberately deterministic:
 * UTF-16 code units in the ASCII range are copied; all other code units are
 * represented by '?'.  This is sufficient for the loader's C-locale string
 * conversions and avoids depending on a machine-specific ANSI code page.
 */

#include <stddef.h>
#include <stdint.h>
#include "rc95ldr_rtlops.h"

/*
 * NTSTATUS
 * NTAPI
 * RtlUnicodeToMultiByteSize(
 *     PULONG BytesInMultiByteString,
 *     PCWCH UnicodeString,
 *     ULONG BytesInUnicodeString
 * );
 *
 * BytesInUnicodeString is a byte count, not a character count.
 */
RC95_NTSTATUS
RC95_NTAPI
RtlUnicodeToMultiByteSize(
    RC95_ULONG *BytesInMultiByteString,
    const RC95_WCHAR *UnicodeString,
    RC95_ULONG BytesInUnicodeString)
{
    RC95_ULONG CharacterCount;

    if (BytesInMultiByteString != NULL)
        *BytesInMultiByteString = 0;

    if (BytesInMultiByteString == NULL ||
        (UnicodeString == NULL && BytesInUnicodeString != 0) ||
        (BytesInUnicodeString & 1) != 0)
    {
        return RC95_STATUS_INVALID_PARAMETER;
    }

    CharacterCount = BytesInUnicodeString / sizeof(RC95_WCHAR);
    *BytesInMultiByteString = CharacterCount;

    return RC95_STATUS_SUCCESS;
}

/*
 * NTSTATUS
 * NTAPI
 * RtlUnicodeToMultiByteN(
 *     PCHAR MultiByteString,
 *     ULONG MaxBytesInMultiByteString,
 *     PULONG BytesInMultiByteString,
 *     PCWCH UnicodeString,
 *     ULONG BytesInUnicodeString
 * );
 *
 * Each UTF-16 code unit produces exactly one byte in this bootloader's
 * ASCII-compatible conversion environment.  The output is truncated at the
 * supplied byte limit; no terminator is appended.
 */
RC95_NTSTATUS
RC95_NTAPI
RtlUnicodeToMultiByteN(
    char *MultiByteString,
    RC95_ULONG MaxBytesInMultiByteString,
    RC95_ULONG *BytesInMultiByteString,
    const RC95_WCHAR *UnicodeString,
    RC95_ULONG BytesInUnicodeString)
{
    RC95_ULONG CharacterCount;
    RC95_ULONG BytesToConvert;
    RC95_ULONG Index;

    if ((UnicodeString == NULL && BytesInUnicodeString != 0) ||
        (MultiByteString == NULL && MaxBytesInMultiByteString != 0) ||
        (BytesInUnicodeString & 1) != 0)
    {
        if (BytesInMultiByteString != NULL)
            *BytesInMultiByteString = 0;

        return RC95_STATUS_INVALID_PARAMETER;
    }

    CharacterCount = BytesInUnicodeString / sizeof(RC95_WCHAR);
    BytesToConvert = CharacterCount;

    if (BytesToConvert > MaxBytesInMultiByteString)
        BytesToConvert = MaxBytesInMultiByteString;

    for (Index = 0; Index < BytesToConvert; ++Index)
    {
        RC95_WCHAR Character = UnicodeString[Index];

        MultiByteString[Index] =
            (Character <= 0x7F) ? (char)Character : '?';
    }

    if (BytesInMultiByteString != NULL)
        *BytesInMultiByteString = BytesToConvert;

    return RC95_STATUS_SUCCESS;
}
