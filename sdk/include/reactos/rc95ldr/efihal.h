/*
 * PROJECT:    RC95-OS private HAL firmware interface
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    IA-32 NTOSKRNL to HAL runtime service contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95LDR_EFIHAL_H
#define RC95LDR_EFIHAL_H
/* NT types must be included first. These are RC95-private exports, not a
 * replacement for the public Windows HAL dispatch table. Firmware pointers,
 * calling convention, serialization and FPU state belong to NTOSKRNL. */
#ifdef _M_IX86
#ifdef RC95_EFIHAL_IMPLEMENTATION
#define RC95_EFIHAL_API
#else
#define RC95_EFIHAL_API NTSYSAPI
#endif
RC95_EFIHAL_API BOOLEAN NTAPI Rc95HalEfiIsNativeBoot(VOID);
RC95_EFIHAL_API NTSTATUS NTAPI Rc95HalEfiQueryTime(PTIME_FIELDS Time);
RC95_EFIHAL_API NTSTATUS NTAPI Rc95HalEfiSetTime(PTIME_FIELDS Time);
RC95_EFIHAL_API NTSTATUS NTAPI Rc95HalEfiSetWakeAlarm(PTIME_FIELDS Time OPTIONAL);
RC95_EFIHAL_API NTSTATUS NTAPI Rc95HalEfiSetWakeEnable(BOOLEAN Enable);
RC95_EFIHAL_API NTSTATUS NTAPI Rc95HalEfiReset(ULONG ResetType);
#undef RC95_EFIHAL_API
#endif
#define RC95_EFI_RESET_COLD 0u
#define RC95_EFI_RESET_WARM 1u
#define RC95_EFI_RESET_SHUTDOWN 2u
#endif
