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
VOID HalpRegisterHiberApic(VOID);

/* FUNCTIONS ****************************************************************/

/* Native RC95LDR reserves the HAL page-table hierarchy on x86 and AMD64.
 * Install the fixed supervisor-only, uncached APIC leaf before MMIO.
 * Publish PAE PTEs atomically, not through compiler-dependent bitfields. */
VOID
HalpMapApicPage(_In_ ULONG_PTR VirtualBase, _In_ ULONG64 PhysicalBase)
{
    PHARDWARE_PTE Pte = HalAddressToPte(VirtualBase);
#if defined(_M_AMD64) || defined(_X86PAE_)
    ULONG64 Value = (PhysicalBase & 0x000ffffffffff000ULL) | 0x1bULL;
    if (__readmsr(0xc0000080) & (1ULL << 11))
        Value |= (1ULL << 63);
#ifdef _M_AMD64
    *(volatile ULONG64 *)Pte = Value;
#else
    LONG64 Old, Observed;
    Old = InterlockedCompareExchange64((PLONG64)Pte, 0, 0);
    do
    {
        Observed = InterlockedCompareExchange64((PLONG64)Pte, Value, Old);
        if (Observed == Old) break;
        Old = Observed;
    } while (TRUE);
#endif
#else
    *(volatile ULONG *)Pte = (ULONG)PhysicalBase | 0x1b;
#endif
    __invlpg((PVOID)VirtualBase);
}

static VOID
HalpMapBootLocalApic(VOID)
{
    ULONG64 Base = __readmsr(MSR_APIC_BASE);
    ULONG64 PhysicalBase = Base & 0x000ffffffffff000ULL;
    /* This HAL uses the xAPIC MMIO interface, not x2APIC MSRs. */
    if (!PhysicalBase || (Base & (1ULL << 10)))
        KeBugCheckEx(MISMATCHED_HAL, 4, (ULONG_PTR)Base, 0, 0);

#ifndef _M_AMD64
    /* The legacy HAL cannot address APIC MMIO above 4 GiB. */
    if (PhysicalBase > MAXULONG)
        KeBugCheckEx(MISMATCHED_HAL, 4, (ULONG_PTR)Base, 0, 0);
#endif
    HalpMapApicPage(LOCAL_APIC_BASE, PhysicalBase);

    /* CPU table setup can read the local ID before ApicInitializeLocalApic. */
    if (!(Base & (1ULL << 11)))
        __writemsr(MSR_APIC_BASE, Base | (1ULL << 11));
}

VOID
NTAPI
HalpInitProcessor(
    IN ULONG ProcessorNumber,
    IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    if (ProcessorNumber == 0)
    {
        HalpMapBootLocalApic();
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
    HalpRegisterHiberApic();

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

