/*
* PROJECT:         ReactOS Kernel
* LICENSE:         GPL - See COPYING in the top level directory
* FILE:            drivers/battery/battc/battc.h
* PURPOSE:         Battery Class Driver
* PROGRAMMERS:     Cameron Gutman (cameron.gutman@reactos.org)
*/

#pragma once

#include <ntddk.h>
#include <wmilib.h>
#include <initguid.h>
#include <batclass.h>

typedef struct _BATTERY_CLASS_DATA
{
    BATTERY_MINIPORT_INFO MiniportInfo;
    LIST_ENTRY Waiters;
    FAST_MUTEX Mutex; /* Protects waiter registration and notification */
    KMUTEX NotifyMutex; /* Serializes miniport notify arm/disarm */
    ULONG StatusWaiters;
    UNICODE_STRING InterfaceName;
} BATTERY_CLASS_DATA, *PBATTERY_CLASS_DATA;

/* Memory tags */
#define BATTERY_CLASS_DATA_TAG 'CtaB'

