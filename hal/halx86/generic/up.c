/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Core source file for Uniprocessor (UP) alternative functions
 * COPYRIGHT:   Copyright 2021 Justin Miller <justinmiller100@gmail.com>
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#include <smp.h>

#define NDEBUG
#include <debug.h>

/* UP HALs do not allocate or start an AP trampoline. */
BOOLEAN
NTAPI
HalpInitializeLowStub(_In_ PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    UNREFERENCED_PARAMETER(LoaderBlock);
    return FALSE;
}

/* FUNCTIONS *****************************************************************/

VOID
NTAPI
HalRequestIpi(
    _In_ KAFFINITY TargetProcessors)
{
    /* This should never be called in UP mode */
    __debugbreak();
}

BOOLEAN
NTAPI
HalStartNextProcessor(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ PKPROCESSOR_STATE ProcessorState)
{
    /* Always return false on UP systems */
    return FALSE;
}

VOID
HalpSetupProcessorsTable(
    _In_ UINT32 NTProcessorNumber)
{
    NOTHING;
}

VOID
FASTCALL
HalpBroadcastClockIpi(
    _In_ UCHAR Vector)
{
    NOTHING;
}

#ifdef _M_AMD64

VOID
NTAPI
HalSendNMI(
    _In_ KAFFINITY TargetSet)
{
    NOTHING;
}

VOID
NTAPI
HalSendSoftwareInterrupt(
    _In_ KAFFINITY TargetSet,
    _In_ KIRQL Irql)
{
    NOTHING;
}

#endif // _M_AMD64

/* UP HALs have no SIPI implementation. */
NTSTATUS NTAPI HalpRestartHiberProcessor(ULONG Number, ULONG ApicId,
    PKPROCESSOR_STATE State, volatile LONG *Phase, LONG Acknowledged)
{
    UNREFERENCED_PARAMETER(Number);
    UNREFERENCED_PARAMETER(ApicId);
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Phase);
    UNREFERENCED_PARAMETER(Acknowledged);
    return STATUS_NOT_SUPPORTED;
}
