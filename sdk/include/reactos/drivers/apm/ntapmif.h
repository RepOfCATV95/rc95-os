/*
 * PROJECT:    RC95-OS APM Drivers
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Private interface between ntapm.sys and apmbatt.sys
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

/* {6E2B6C4A-9D1F-4F0B-8E57-3A1C5D7B9E24} */
DEFINE_GUID(GUID_NTAPM_INTERFACE,
            0x6e2b6c4a, 0x9d1f, 0x4f0b, 0x8e, 0x57, 0x3a, 0x1c, 0x5d, 0x7b, 0x9e, 0x24);

#define NTAPM_INTERFACE_VERSION 1

typedef struct _NTAPM_POWER_STATUS
{
    BOOLEAN Valid;          /* The last BIOS query succeeded */
    BOOLEAN BatteryPresent;
    BOOLEAN AcOnline;
    BOOLEAN Discharging;
    BOOLEAN Charging;
    BOOLEAN Critical;
    ULONG BatteryTag;       /* Changes each time a battery appears */
    ULONG Percent;          /* 0-100, or 0xFFFFFFFF if unknown */
    ULONG SecondsRemaining; /* 0xFFFFFFFF if unknown */
} NTAPM_POWER_STATUS, *PNTAPM_POWER_STATUS;

typedef VOID
(NTAPI *PNTAPM_STATUS_CALLBACK)(
    _In_ PVOID Context);

typedef VOID
(NTAPI *PNTAPM_GET_STATUS)(
    _In_ PVOID Context,
    _Out_ PNTAPM_POWER_STATUS Status);

/* A NULL callback unregisters. No callback is running once this returns. PASSIVE_LEVEL. */
typedef NTSTATUS
(NTAPI *PNTAPM_SET_CALLBACK)(
    _In_ PVOID Context,
    _In_opt_ PNTAPM_STATUS_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext);

typedef struct _NTAPM_INTERFACE
{
    INTERFACE Header;
    PNTAPM_GET_STATUS GetStatus;
    PNTAPM_SET_CALLBACK SetCallback;
} NTAPM_INTERFACE, *PNTAPM_INTERFACE;
