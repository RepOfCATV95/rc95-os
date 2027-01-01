/*
 * PROJECT:    RC95-OS Kernel and HAL
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Private xAPIC hibernation controller interface
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once

/* Resident state restored with the RAM image, not a Windows DDK ABI. */
#define RC95_HIBER_APIC_VERSION 2
typedef struct _RC95_HIBER_LOCAL_APIC
{
    ULONGLONG Base;
    ULONG Id, Version, Tpr, Ldr, Dfr, Sivr;
    ULONG Timer, InitialCount, CurrentCount, Divide;
    ULONG Lint0, Lint1, Error, Performance, Thermal;
} RC95_HIBER_LOCAL_APIC, *PRC95_HIBER_LOCAL_APIC;

typedef struct _RC95_HIBER_APIC_OPS
{
    ULONG Version;
    NTSTATUS (NTAPI *CaptureLocal)(PRC95_HIBER_LOCAL_APIC);
    NTSTATUS (NTAPI *RestoreLocal)(const RC95_HIBER_LOCAL_APIC *, BOOLEAN);
    NTSTATUS (NTAPI *CheckIo)(VOID);
    NTSTATUS (NTAPI *RestoreIo)(BOOLEAN);
    NTSTATUS (NTAPI *RestartProcessor)(ULONG, ULONG, PKPROCESSOR_STATE,
                                      volatile LONG *, LONG);
} RC95_HIBER_APIC_OPS;

/* HAL registration at boot, separate from the public HAL dispatch ABI. */
NTSTATUS NTAPI Rc95PoRegisterHiberApic(const RC95_HIBER_APIC_OPS *Ops);
