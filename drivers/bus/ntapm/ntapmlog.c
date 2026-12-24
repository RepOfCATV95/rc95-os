/*
 * PROJECT:    RC95-OS NT APM Support Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Error logging
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "ntapm.h"
#include <ntiologc.h>

VOID
ApmLogError(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ NTSTATUS FinalStatus,
    _In_ ULONG UniqueValue)
{
    PIO_ERROR_LOG_PACKET Packet;

    DPRINT1("NTAPM: error 0x%08lx at point %lu\n", FinalStatus, UniqueValue);

    Packet = IoAllocateErrorLogEntry(DeviceObject, sizeof(*Packet));
    if (!Packet)
        return;

    RtlZeroMemory(Packet, sizeof(*Packet));
    Packet->ErrorCode = IO_ERR_DRIVER_ERROR;
    Packet->FinalStatus = FinalStatus;
    Packet->UniqueErrorValue = UniqueValue;
    IoWriteErrorLogEntry(Packet);
}
