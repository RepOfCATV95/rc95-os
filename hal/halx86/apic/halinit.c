/*
 * PROJECT:     ReactOS Hardware Abstraction Layer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Initialize the APIC HAL
 * COPYRIGHT:   Copyright 2011 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include <hal.h>
#include "apicp.h"
#include <smp.h>
#define NDEBUG
#include <debug.h>

VOID
NTAPI
ApicInitializeLocalApic(ULONG Cpu);

/* FUNCTIONS ****************************************************************/

#ifdef _M_AMD64
/* Native RC95LDR provides the HAL's page-table hierarchy, not a fabricated
 * LAPIC mapping. Map the real xAPIC base before any APIC MMIO access. */
static VOID
HalpMapBootLocalApic(VOID)
{
    ULONG64 Base = __readmsr(MSR_APIC_BASE);
    ULONG64 PhysicalBase = Base & 0x000ffffffffff000ULL;
    PHARDWARE_PTE Pte;

    /* This HAL uses the xAPIC MMIO interface, not x2APIC MSRs. */
    if (!PhysicalBase || (Base & (1ULL << 10)))
        KeBugCheckEx(MISMATCHED_HAL, 4, (ULONG_PTR)Base, 0, 0);

    Pte = HalAddressToPte(LOCAL_APIC_BASE);
    /* Supervisor RW, PWT + PCD (uncached MMIO), execute disabled.
       Write all 64 bits so stale software/PFN bits cannot survive. */
    *(volatile ULONG64 *)Pte = PhysicalBase | 0x1bULL |
        ((__readmsr(0xc0000080) & (1ULL << 11)) ? (1ULL << 63) : 0);
    __invlpg((PVOID)LOCAL_APIC_BASE);

    /* CPU table setup can read the local ID before ApicInitializeLocalApic. */
    if (!(Base & (1ULL << 11)))
        __writemsr(MSR_APIC_BASE, Base | (1ULL << 11));
}
#endif

VOID
NTAPI
HalpInitProcessor(
    IN ULONG ProcessorNumber,
    IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    if (ProcessorNumber == 0)
    {
#ifdef _M_AMD64
        HalpMapBootLocalApic();
#endif
        HalpParseApicTables(LoaderBlock);
        if (!(HalpBuildType & PRCB_BUILD_UNIPROCESSOR) &&
            !HalpInitializeLowStub(LoaderBlock))
            DPRINT1("HAL: Failed to allocate/map shared low-memory AP startup stub; SMP startup disabled\n");
    }

    HalpSetupProcessorsTable(ProcessorNumber);

    /* Initialize the local APIC for this cpu */
    ApicInitializeLocalApic(ProcessorNumber);

    /* Initialize profiling data (but don't start it) */
    HalInitializeProfiling();

    /* Initialize the timer */
    //ApicInitializeTimer(ProcessorNumber);
}

VOID
HalpInitPhase0(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    DPRINT1("Using HAL: APIC %s %s\n",
            (HalpBuildType & PRCB_BUILD_UNIPROCESSOR) ? "UP" : "SMP",
            (HalpBuildType & PRCB_BUILD_DEBUG) ? "DBG" : "REL");

    HalpPrintApicTables();

    /* Enable clock interrupt handler */
    HalpEnableInterruptHandler(IDT_INTERNAL,
                               0,
                               APIC_CLOCK_VECTOR,
                               CLOCK2_LEVEL,
                               HalpClockInterrupt,
                               Latched);

    /* Enable profile interrupt handler */
    HalpEnableInterruptHandler(IDT_DEVICE,
                               0,
                               APIC_PROFILE_VECTOR,
                               APIC_PROFILE_LEVEL,
                               HalpProfileInterrupt,
                               Latched);
}

VOID
HalpInitPhase1(VOID)
{
    /* Initialize DMA. NT does this in Phase 0 */
    HalpInitDma();
}

/* EOF */

