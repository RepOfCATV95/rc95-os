/*
 * PROJECT:     ReactOS HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SMP specific APIC code
 * COPYRIGHT:   Copyright 2021 Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Copyright 2023 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <hal.h>
#include "apicp.h"
#include <smp.h>

/* Defined by the HAL's MPS/APIC discovery code. */
extern HALP_APIC_INFO_TABLE HalpApicInfoTable;

#define NDEBUG
#include <debug.h>

/* INTERNAL FUNCTIONS *********************************************************/

/*!
    \param Vector - Specifies the interrupt vector to be delivered.

    \param MessageType - Specifies the message type sent to the CPU core
        interrupt handler. This can be one of the following values:
        APIC_MT_Fixed - Delivers an interrupt to the target local APIC
            specified in Destination field.
        APIC_MT_LowestPriority - Delivers an interrupt to the local APIC
            executing at the lowest priority of all local APICs.
        APIC_MT_SMI - Delivers an SMI interrupt to target local APIC(s).
        APIC_MT_RemoteRead - Delivers a read request to read an APIC register
            in the target local APIC specified in Destination field.
        APIC_MT_NMI - Delivers a non-maskable interrupt to the target local
            APIC specified in the Destination field. Vector is ignored.
        APIC_MT_INIT - Delivers an INIT request to the target local APIC(s)
            specified in the Destination field. TriggerMode must be
            APIC_TGM_Edge, Vector must be 0.
        APIC_MT_Startup - Delivers a start-up request (SIPI) to the target
            local APIC(s) specified in Destination field. Vector specifies
            the startup address.
        APIC_MT_ExtInt - Delivers an external interrupt to the target local
            APIC specified in Destination field.

    \param TriggerMode - The trigger mode of the interrupt. Can be:
        APIC_TGM_Edge - The interrupt is edge triggered.
        APIC_TGM_Level - The interrupt is level triggered.

    \param DestinationShortHand - Specifies where to send the interrupt.
        APIC_DSH_Destination
        APIC_DSH_Self
        APIC_DSH_AllIncludingSelf
        APIC_DSH_AllExcludingSelf

    \see "AMD64 Architecture Programmer's Manual Volume 2 System Programming"
        Chapter 16 "Advanced Programmable Interrupt Controller (APIC)"
        16.5 "Interprocessor Interrupts (IPI)"

 */
FORCEINLINE
VOID
ApicRequestGlobalInterrupt(
    _In_ UCHAR DestinationProcessor,
    _In_ UCHAR Vector,
    _In_ APIC_MT MessageType,
    _In_ APIC_TGM TriggerMode,
    _In_ APIC_DSH DestinationShortHand,
    _In_ BOOLEAN Assert)
{
    ULONG Flags;
    ULONG Wait;
    APIC_INTERRUPT_COMMAND_REGISTER Icr;

    /* Disable interrupts so that we can change IRR without being interrupted */
    Flags = __readeflags();
    _disable();

    /* Never spin forever if the local APIC is wedged or disabled. */
    for (Wait = 0; Wait < 100000; ++Wait)
    {
        Icr.Long0 = ApicRead(APIC_ICR0);
        if (!Icr.DeliveryStatus)
            break;
    }
    if (Wait == 100000)
    {
        DPRINT1("HAL: Timed out waiting for APIC ICR to become idle\n");
        if (MessageType == APIC_MT_Fixed)
            KeBugCheckEx(HAL_INITIALIZATION_FAILED, DestinationProcessor, Vector, 1, 0);
        if (Flags & EFLAGS_INTERRUPT_MASK) _enable();
        return;
    }

    /* Setup the command register */
    Icr.LongLong = 0;
    Icr.Vector = Vector;
    Icr.MessageType = MessageType;
    Icr.DestinationMode = APIC_DM_Physical;
    Icr.DeliveryStatus = 0;
    /* INIT is level-triggered: Level=1 asserts INIT and Level=0 deasserts it.
     * Other message types always use Level=0. */
    Icr.Level = (MessageType == APIC_MT_INIT && Assert) ? 1 : 0;
    Icr.TriggerMode = (MessageType == APIC_MT_INIT) ? APIC_TGM_Level : TriggerMode;
    Icr.RemoteReadStatus = 0;
    Icr.DestinationShortHand = DestinationShortHand;
    Icr.Destination = DestinationProcessor;

    /* Write the low dword last to send the interrupt */
    ApicWrite(APIC_ICR1, Icr.Long1);
    ApicWrite(APIC_ICR0, Icr.Long0);

    /* Wait for delivery completion, with a bounded timeout. */
    for (Wait = 0; Wait < 100000; ++Wait)
    {
        if (!(ApicRead(APIC_ICR0) & (1u << 12)))
            break;
    }
    if (Wait == 100000)
    {
        DPRINT1("HAL: APIC IPI delivery timed out (destination %u, vector %u)\n",
                DestinationProcessor, Vector);
        if (MessageType == APIC_MT_Fixed)
            KeBugCheckEx(HAL_INITIALIZATION_FAILED, DestinationProcessor, Vector, 2, 0);
    }

    /* Finally, restore the original interrupt state */
    if (Flags & EFLAGS_INTERRUPT_MASK)
    {
        _enable();
    }
}


/* SMP SUPPORT FUNCTIONS ******************************************************/

static BOOLEAN
HalpSendStartup(ULONG NTProcessorNumber, PHYSICAL_ADDRESS StartupLoc, BOOLEAN Restart)
{
    APIC_VERSION_REGISTER ApicVersion;

    if (NTProcessorNumber == 0 ||
        NTProcessorNumber >= HalpApicInfoTable.ProcessorCount ||
        NTProcessorNumber >= MAXIMUM_PROCESSORS ||
        StartupLoc.HighPart != 0 ||
        StartupLoc.LowPart == 0 ||
        StartupLoc.LowPart > 0xFF000 ||
        (StartupLoc.LowPart & (PAGE_SIZE - 1)) != 0 ||
        HalpProcessorIdentity[NTProcessorNumber].ProcessorStarted != Restart)
    {
        DPRINT1("HAL: invalid AP startup request (processor %lu, address %08lx:%08lx)\n",
                NTProcessorNumber, (ULONG)StartupLoc.HighPart, StartupLoc.LowPart);
        return FALSE;
    }

    ApicVersion.Long = ApicRead(APIC_VER);
    if (Restart && ApicVersion.Version < 0x10) return FALSE;

    /* Init IPI */
    ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, 0,
        APIC_MT_INIT, APIC_TGM_Level, APIC_DSH_Destination, TRUE);

    /* De-assert INIT before sending a startup IPI. */
    ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, 0,
        APIC_MT_INIT, APIC_TGM_Level, APIC_DSH_Destination, FALSE);

    /* Give the APIC time to latch INIT before the first SIPI: MPS Spec - B.4 */
    KeStallExecutionProcessor(10000);

    /* 82489DX APICs don't support the STARTUP IPI: MPS Spec - B.4 */
    ApicVersion.Long = ApicRead(APIC_VER);
    if (ApicVersion.Version >= 0x10)
    {
        /* First Startup IPI */
        ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, (StartupLoc.LowPart) >> 12,
            APIC_MT_Startup, APIC_TGM_Edge, APIC_DSH_Destination, FALSE);

        /* Stall between SIPIs: MPS Spec - B.4 */
        KeStallExecutionProcessor(200);

        /* Second Startup IPI, required unconditionally by the MP Spec */
        ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, (StartupLoc.LowPart) >> 12,
            APIC_MT_Startup, APIC_TGM_Edge, APIC_DSH_Destination, FALSE);

        /* Give the AP time to come up before returning */
        KeStallExecutionProcessor(200);
    }
    return TRUE;
}

VOID ApicStartApplicationProcessor(ULONG Number, PHYSICAL_ADDRESS StartupLoc)
{
    (VOID)HalpSendStartup(Number, StartupLoc, FALSE);
}

BOOLEAN ApicRestartApplicationProcessor(ULONG Number, ULONG ApicId,
                                        PHYSICAL_ADDRESS StartupLoc)
{
    if (!Number || Number >= HalpApicInfoTable.ProcessorCount ||
        Number >= MAXIMUM_PROCESSORS ||
        HalpProcessorIdentity[Number].LapicId != ApicId)
        return FALSE;
    return HalpSendStartup(Number, StartupLoc, TRUE);
}

/*
 * Parks an application processor that did not finish its startup in time.
 * INIT puts it back into the wait-for-SIPI state, so it cannot start running
 * later on structures the caller already released.
 */
VOID
ApicStopApplicationProcessor(
    _In_ ULONG NTProcessorNumber)
{
    if (NTProcessorNumber == 0 ||
        NTProcessorNumber >= HalpApicInfoTable.ProcessorCount ||
        NTProcessorNumber >= MAXIMUM_PROCESSORS)
        return;

    ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, 0,
        APIC_MT_INIT, APIC_TGM_Level, APIC_DSH_Destination, TRUE);
    ApicRequestGlobalInterrupt(HalpProcessorIdentity[NTProcessorNumber].LapicId, 0,
        APIC_MT_INIT, APIC_TGM_Level, APIC_DSH_Destination, FALSE);
}

/* HAL IPI FUNCTIONS **********************************************************/

/*!
 *  \brief Broadcasts an IPI with a specified vector to all processors.
 *
 *  \param Vector - Specifies the interrupt vector to be delivered.
 *  \param IncludeSelf - Specifies whether to include the current processor.
 */
VOID
NTAPI
HalpBroadcastIpiSpecifyVector(
    _In_ UCHAR Vector,
    _In_ BOOLEAN IncludeSelf)
{
    KAFFINITY TargetSet = KeQueryActiveProcessors();

    if (!IncludeSelf)
        TargetSet &= ~KeGetCurrentPrcb()->SetMember;
    HalRequestIpiSpecifyVector(TargetSet, Vector);
}

/*!
 *  \brief Requests an IPI with a specified vector on the specified processors.
 *
 *  \param TargetSet - Specifies the set of processors to send the IPI to.
 *  \param Vector - Specifies the interrupt vector to be delivered.
 *
 *  \remarks This function is exported on Windows 10.
 */
VOID
NTAPI
HalRequestIpiSpecifyVector(
    _In_ KAFFINITY TargetSet,
    _In_ UCHAR Vector)
{
    KAFFINITY ActiveProcessors = KeQueryActiveProcessors() & HalpActiveProcessors;
    KAFFINITY RemainingSet, SetMember;
    ULONG ProcessorIndex;
    ULONG LApicId;

    /* Hardware broadcast shorthand also targets CPUs that are not online,
     * including APs still in the INIT/SIPI handshake. Address only the
     * active CPU snapshot, and never broadcast an empty affinity mask. */
    TargetSet &= ActiveProcessors;

    /* Loop while we have more processors */
    RemainingSet = TargetSet;
    while (RemainingSet != 0)
    {
        NT_VERIFY(BitScanForwardAffinity(&ProcessorIndex, RemainingSet) != 0);
        ASSERT(ProcessorIndex < MAXIMUM_PROCESSORS);
        SetMember = AFFINITY_MASK(ProcessorIndex);
        RemainingSet &= ~SetMember;

        /* Send the interrupt to the target processor */
        LApicId = HalpProcessorIdentity[ProcessorIndex].LapicId;
        if (LApicId >= 0xFF)
            KeBugCheckEx(HAL_INITIALIZATION_FAILED, ProcessorIndex, LApicId, Vector, 0);
        ApicRequestGlobalInterrupt((UCHAR)LApicId,
                                   Vector,
                                   APIC_MT_Fixed,
                                   APIC_TGM_Edge,
                                   APIC_DSH_Destination, FALSE);
    }
}

/*!
 *  \brief Requests an IPI interrupt on the specified processors.
 *
 *  \param TargetSet - Specifies the set of processors to send the IPI to.
 */
VOID
NTAPI
HalpRequestIpi(
    _In_ KAFFINITY TargetSet)
{
    /* Request the IPI vector */
    HalRequestIpiSpecifyVector(TargetSet, APIC_IPI_VECTOR);
}

#ifdef _M_AMD64

/*!
 *  \brief Requests a software interrupt on the specified processors.
 *
 *  \param TargetSet - Specifies the set of processors to send the IPI to.
 *  \param Irql - Specifies the IRQL of the software interrupt.
 */
VOID
NTAPI
HalpSendSoftwareInterrupt(
    _In_ KAFFINITY TargetSet,
    _In_ KIRQL Irql)
{
    UCHAR Vector;

    /* Get the vector for the requested IRQL */
    if (Irql == APC_LEVEL)
    {
        Vector = APC_VECTOR;
    }
    else if (Irql == DISPATCH_LEVEL)
    {
        Vector = DISPATCH_VECTOR;
    }
    else
    {
        ASSERT(FALSE);
        return;
    }

    /* Request the IPI with the specified vector */
    HalRequestIpiSpecifyVector(TargetSet, Vector);
}

/*!
 *  \brief Requests an NMI interrupt on the specified processors.
 *
 *  \param TargetSet - Specifies the set of processors to send the IPI to.
 */
VOID
NTAPI
HalpSendNMI(
    _In_ KAFFINITY TargetSet)
{
    KAFFINITY RemainingSet, SetMember;
    ULONG ProcessorIndex;
    ULONG LApicId;

    /* Make sure we do not send an NMI to ourselves */
    ASSERT((TargetSet & KeGetCurrentPrcb()->SetMember) == 0);

    /* Loop while we have more processors */
    RemainingSet = TargetSet;
    while (RemainingSet != 0)
    {
        NT_VERIFY(BitScanForwardAffinity(&ProcessorIndex, RemainingSet) != 0);
        ASSERT(ProcessorIndex < KeNumberProcessors);
        SetMember = AFFINITY_MASK(ProcessorIndex);
        RemainingSet &= ~SetMember;

        /* Send and NMI to the target processor */
        LApicId = HalpProcessorIdentity[ProcessorIndex].LapicId;
        ApicRequestGlobalInterrupt(LApicId,
                                   0,
                                   APIC_MT_NMI,
                                   APIC_TGM_Edge,
                                   APIC_DSH_Destination, FALSE);
    }
}

#endif // _M_AMD64
