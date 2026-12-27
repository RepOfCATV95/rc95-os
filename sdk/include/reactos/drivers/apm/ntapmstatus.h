/*
 * PROJECT:    RC95-OS APM Drivers
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Read-only APM platform diagnostics interface
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include <apm/ntapmpolicy.h>

/* Private RC95-OS device interface; not a Windows ABI. */
DEFINE_GUID(GUID_DEVINTERFACE_NTAPM_STATUS,
            0x2f9b9f13, 0x31fa, 0x4b24, 0xa3, 0x25, 0x7f, 0x0d, 0xc1, 0x8e, 0x70, 0x64);

#define IOCTL_NTAPM_QUERY_STATUS CTL_CODE(FILE_DEVICE_BUS_EXTENDER, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define NTAPM_STATUS_VERSION 2

#define NTAPM_STATUS_STARTED      0x0001
#define NTAPM_STATUS_CONNECTED    0x0002
#define NTAPM_STATUS_MANAGEMENT   0x0004
#define NTAPM_STATUS_EVENTS       0x0008
#define NTAPM_STATUS_PAUSED       0x0010
#define NTAPM_STATUS_ALARM_OWNED  0x0020
#define NTAPM_STATUS_POWER_OFF    0x0040

/* Capabilities are the private NTAPM_CAP_* mask, not ACPI S-state values. */
#define NTAPM_STATUS_CAP_STANDBY     0x0001
#define NTAPM_STATUS_CAP_SUSPEND     0x0002
#define NTAPM_STATUS_CAP_HIBERNATE   0x0008
#define NTAPM_STATUS_CAP_RTC_STANDBY 0x0010
#define NTAPM_STATUS_CAP_RTC_SUSPEND 0x0020

typedef struct _NTAPM_PLATFORM_STATUS
{
    ULONG Size;
    ULONG Version;
    ULONG Flags;
    ULONG FirmwareVersion;
    ULONG Capabilities;
    ULONG BatteryPdoCount;
    ULONG Policy[NtApmPolicyCount]; /* policy sampled at last successful start */
} NTAPM_PLATFORM_STATUS, *PNTAPM_PLATFORM_STATUS;
