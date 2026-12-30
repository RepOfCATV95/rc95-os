/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Session-local Win32k dispatch selection and validation policy
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>

#define RC95_WIN32K_NO_MAPPING UINT32_C(0xffffffff)
#define RC95_WIN32K_IMAGE_INITIALIZING 1
#define RC95_WIN32K_IMAGE_READY 2
#define RC95_WIN32K_IMAGE_FAILED 3

static __inline int
Rc95Win32kDispatchPublished(int State, int Registered)
{
    return State == RC95_WIN32K_IMAGE_READY && Registered;
}

enum RC95_WIN32K_CONTEXT
{
    Rc95Win32kUnavailable,
    Rc95Win32kLegacy,
    Rc95Win32kPrivate
};

/* The mapped ID takes priority: the native SMSS session leader reports a
 * public session ID of zero while its address space maps a different session. */
static __inline enum RC95_WIN32K_CONTEXT
Rc95Win32kContext(uint32_t MappedId, uint32_t ProcessId, int InSession)
{
    if (MappedId != RC95_WIN32K_NO_MAPPING)
        return MappedId == 0 ? Rc95Win32kLegacy : Rc95Win32kPrivate;
    return !InSession && ProcessId == 0 ? Rc95Win32kLegacy : Rc95Win32kUnavailable;
}

static __inline int
Rc95Win32kValidServiceCount(uint32_t Count)
{
    return Count != 0 && Count <= 4096; /* twelve service-number bits */
}

static __inline int
Rc95Win32kImageSpan(uintptr_t Base, uintptr_t ImageSize,
                   uintptr_t Address, uintptr_t Size)
{
    uintptr_t Offset;

    if (!Base || !ImageSize || !Size || Address < Base ||
        ImageSize - 1 > UINTPTR_MAX - Base)
        return 0;
    Offset = Address - Base;
    return Offset < ImageSize && Size <= ImageSize - Offset;
}

static __inline int
Rc95Win32kCanDispatch(uintptr_t ThreadTable, uintptr_t SessionTable, int OwnProcess)
{
    return OwnProcess && SessionTable != 0 && ThreadTable == SessionTable;
}

/* The Vista-specific data collection pointer is checked separately because
 * the field is not present in all build configurations. */
#define RC95_WIN32K_CALLOUT_MEMBERS(X) \
    X(ProcessCallout) \
    X(ThreadCallout) \
    X(GlobalAtomTableCallout) \
    X(PowerEventCallout) \
    X(PowerStateCallout) \
    X(JobCallout) \
    X(BatchFlushRoutine) \
    X(DesktopOpenProcedure) \
    X(DesktopOkToCloseProcedure) \
    X(DesktopCloseProcedure) \
    X(DesktopDeleteProcedure) \
    X(WindowStationOkToCloseProcedure) \
    X(WindowStationCloseProcedure) \
    X(WindowStationDeleteProcedure) \
    X(WindowStationParseProcedure) \
    X(WindowStationOpenProcedure)
