/*
 * PROJECT:    RC95-OS APM Drivers
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Shared registry policy definitions
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#define NTAPM_SERVICE_KEY L"SYSTEM\\CurrentControlSet\\Services\\ntapm"
#define NTAPM_PARAMETERS_KEY NTAPM_SERVICE_KEY L"\\Parameters"
#define NTAPM_NATIVE_PARAMETERS_KEY L"\\Registry\\Machine\\" NTAPM_PARAMETERS_KEY
#define NTAPM_MAX_RESUME_ALARM_SECONDS 86400UL

/*
 * One shared list for the firmware worker and Control Panel applet.
 * Missing master value preserves legacy battery/shutdown behavior.
 * Other values are opt-in; malformed or out-of-range values become zero.
 * All entries are independent except the master gate.
 */
#define NTAPM_POLICY_TABLE(X) \
    X(NtApmEnabled,              L"EnableAdvancedPowerManagement", 1, 1) \
    X(NtApmLegacySleep,          L"EnableLegacySleep",              0, 1) \
    X(NtApmLegacyHibernation,    L"EnableLegacyHibernation",        0, 1) \
    X(NtApmDisableSleepTimer,    L"DisableFirmwareSleepTimer",      0, 1) \
    X(NtApmWakeOnRing,           L"EnableFirmwareWakeOnRing",       0, 1) \
    X(NtApmRecoverManagement,    L"RecoverFirmwareManagement",      0, 1) \
    X(NtApmRecoverConnection,    L"RecoverFirmwareConnection",      0, 1) \
    X(NtApmIndividualBatteries,  L"EnumerateIndividualBatteries",   0, 1) \
    X(NtApmResumeAlarm,          L"ResumeAlarmSeconds",             0, NTAPM_MAX_RESUME_ALARM_SECONDS) \
    X(NtApmCpuIdleHints,         L"EnableCpuIdleHints",             0, 1)

typedef enum _NTAPM_POLICY_INDEX
{
#define NTAPM_POLICY_ENUM(Index, Name, Default, Maximum) Index,
    NTAPM_POLICY_TABLE(NTAPM_POLICY_ENUM)
#undef NTAPM_POLICY_ENUM
    NtApmPolicyCount
} NTAPM_POLICY_INDEX;

typedef struct _NTAPM_POLICY_DEFINITION
{
    const WCHAR *Name;
    ULONG DefaultValue;
    ULONG MaximumValue;
} NTAPM_POLICY_DEFINITION;

#define NTAPM_POLICY_ENTRY(Index, Name, Default, Maximum) { Name, Default, Maximum },

/* The caller supplies zero for a malformed value and the default for absence. */
static __inline ULONG
NtApmNormalizePolicyValue(ULONG Value, ULONG Maximum)
{
    return Value <= Maximum ? Value : 0;
}
