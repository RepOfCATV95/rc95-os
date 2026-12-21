/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     i386 Application Processor (AP) spinup setup
 * COPYRIGHT:   Copyright 2021 Victor Perevertkin <victor.perevertkin@reactos.org>
 *              Copyright 2021-2023 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#include <smp.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

extern BOOLEAN HalpOnlyBootProcessor;

extern PHYSICAL_ADDRESS HalpLowStubPhysicalAddress;
extern PVOID HalpLowStub;

// The data necessary for a boot (stored inside HalpLowStub)
extern PVOID HalpAPEntry16;
extern PVOID HalpAPEntryData;
extern PVOID HalpAPEntry32;
extern PVOID HalpAPEntry16End;
extern HALP_APIC_INFO_TABLE HalpApicInfoTable;

ULONG HalpStartedProcessorCount = 1;

/*
 * An AP has to run through the kernel's startup code before it reports in,
 * which is slow on emulated or heavily loaded CPUs. Giving up early is worse
 * than waiting: the caller releases the AP's structures when we fail.
 */
#define HALP_AP_STARTUP_TIMEOUT_US  5000000
#define HALP_AP_POLL_INTERVAL_US    100

#ifndef Add2Ptr
#define Add2Ptr(P,I) ((PVOID)((PUCHAR)(P) + (I)))
#endif
#ifndef PtrOffset
#define PtrOffset(B,O) ((ULONG)((ULONG_PTR)(O) - (ULONG_PTR)(B)))
#endif

typedef struct _AP_ENTRY_DATA
{
    UINT32 Jump32Offset;
    ULONG Jump32Segment;
    PVOID SelfPtr;
    ULONG PageTableRoot;
    PKPROCESSOR_STATE ProcessorState;
    KDESCRIPTOR Gdtr;
    KDESCRIPTOR Idtr;
} AP_ENTRY_DATA, *PAP_ENTRY_DATA;

/* FUNCTIONS *****************************************************************/

static
ULONG
HalpSetupTemporaryMappings(
    _In_ PKPROCESSOR_STATE ProcessorState)
{
#ifdef _X86PAE_
    PULONGLONG Root = Add2Ptr(HalpLowStub, PAGE_SIZE);
    PULONGLONG LowDirectory = Add2Ptr(HalpLowStub, 2 * PAGE_SIZE);
    PULONGLONG LowTable = Add2Ptr(HalpLowStub, 3 * PAGE_SIZE);
    const ULONGLONG Base = HalpLowStubPhysicalAddress.QuadPart;
    ULONG Index = (ULONG)(Base >> PAGE_SHIFT);
    ULONG i;

    /* The contiguous SIPI allocation is below 1 MiB. All four temporary
       physical pages, including the PDPT, therefore satisfy CR3 limits. */
    if (!Base || (Base & (PAGE_SIZE - 1)) ||
        Base >= 0x100000 ||
        HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE > 0x100000 - Base ||
        Index + HALP_LOW_STUB_SIZE_IN_PAGES > PTE_PER_PAGE ||
        !(ProcessorState->SpecialRegisters.Cr4 & CR4_PAE) ||
        (ProcessorState->SpecialRegisters.Cr3 & 31))
        return 0;

    /* No guessed physical mappings: the low stub must consist of four
       contiguous pages, and hyperspace must expose the actual active root. */
    if (MmGetPhysicalAddress((PVOID)MI_PAE_PDPT_VA).QuadPart !=
        (ULONGLONG)ProcessorState->SpecialRegisters.Cr3)
        return 0;
    for (i = 0; i < HALP_LOW_STUB_SIZE_IN_PAGES; ++i)
        if (MmGetPhysicalAddress(Add2Ptr(HalpLowStub, i * PAGE_SIZE)).QuadPart !=
            Base + i * PAGE_SIZE)
            return 0;

    RtlZeroMemory(Root, 3 * PAGE_SIZE);
    /* Copy the active directories, not the recursive PDE array. The
       private PD0 replaces only the dormant lower 1 GiB. */
    RtlCopyMemory(Root, (PVOID)MI_PAE_PDPT_VA, 4 * sizeof(ULONGLONG));
    for (i = 0; i < 4; ++i)
        if (!(Root[i] & 1ULL) || (Root[i] & ~0x0000003ffffff019ULL) ||
            !(Root[i] & 0x0000003ffffff000ULL))
            return 0;
    Root[0] = (Base + 2 * PAGE_SIZE) | 1ULL;
    LowDirectory[0] = (Base + 3 * PAGE_SIZE) | 3ULL;
    for (i = 0; i < HALP_LOW_STUB_SIZE_IN_PAGES; ++i)
        LowTable[Index + i] = (Base + i * PAGE_SIZE) | 3ULL;

    return (ULONG)(Base + PAGE_SIZE);
#else
    PMMPDE RootPageTable = Add2Ptr(HalpLowStub, PAGE_SIZE);
    PMMPTE LowTable = Add2Ptr(HalpLowStub, 2 * PAGE_SIZE);
    ULONGLONG Base = HalpLowStubPhysicalAddress.QuadPart;
    ULONG StartPti, i;

    if (!Base || (Base & (PAGE_SIZE - 1)) || Base >= 0x100000 ||
        HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE > 0x100000 - Base ||
        (ProcessorState->SpecialRegisters.Cr4 & CR4_PAE) ||
        (ProcessorState->SpecialRegisters.Cr3 & (PAGE_SIZE - 1)) ||
        MmGetPhysicalAddress((PVOID)PDE_BASE).QuadPart !=
            (ULONGLONG)ProcessorState->SpecialRegisters.Cr3)
        return 0;

    StartPti = (ULONG)(Base >> PAGE_SHIFT);
    if (StartPti + HALP_LOW_STUB_SIZE_IN_PAGES > PTE_PER_PAGE)
        return 0;
    for (i = 0; i < HALP_LOW_STUB_SIZE_IN_PAGES; ++i)
        if (MmGetPhysicalAddress(Add2Ptr(HalpLowStub, i * PAGE_SIZE)).QuadPart !=
            Base + i * PAGE_SIZE)
            return 0;

    /* Retain the kernel mappings and install a clean supervisor-only
       identity table for the low trampoline. Do not copy stale PTEs. */
    RtlCopyMemory(RootPageTable, (PVOID)PDE_BASE, PAGE_SIZE);
    RtlZeroMemory(LowTable, PAGE_SIZE);
    RootPageTable[0].u.Long = (ULONG)(Base + 2 * PAGE_SIZE) | 3;
    for (i = 0; i < HALP_LOW_STUB_SIZE_IN_PAGES; ++i)
        LowTable[StartPti + i].u.Long = (ULONG)(Base + i * PAGE_SIZE) | 3;
    return (ULONG)(Base + PAGE_SIZE);
#endif
}

BOOLEAN
NTAPI
HalStartNextProcessor(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ PKPROCESSOR_STATE ProcessorState)
{
    /* Bail out if we only use the boot CPU */
    if (HalpOnlyBootProcessor || !HalpLowStub ||
        !HalpLowStubPhysicalAddress.QuadPart)
        return FALSE;

    /* Bail out if we have started all available CPUs */
    if (HalpStartedProcessorCount >= HalpApicInfoTable.ProcessorCount ||
        HalpStartedProcessorCount >= MAXIMUM_PROCESSORS)
        return FALSE;

#ifdef _X86PAE_
    if (!(ProcessorState->SpecialRegisters.Cr4 & CR4_PAE) ||
        !(__readmsr(0xC0000080) & (1ULL << 11)))
        return FALSE;
#else
    /* The temporary page tables are not PAE page tables */
    if (ProcessorState->SpecialRegisters.Cr4 & CR4_PAE)
    {
        DPRINT1("HAL: cannot start application processors with PAE enabled\n");
        return FALSE;
    }

#endif

    // Initalize the temporary page table
    // TODO: clean it up after an AP boots successfully
    ULONG initialCr3 = HalpSetupTemporaryMappings(ProcessorState);
    if (!initialCr3)
        return FALSE;

    // Put the bootstrap code into low memory
    RtlCopyMemory(HalpLowStub, &HalpAPEntry16, (ULONG_PTR)&HalpAPEntry16End - (ULONG_PTR)&HalpAPEntry16);

    // Get a pointer to apEntryData
    PAP_ENTRY_DATA apEntryData = (PVOID)((ULONG_PTR)HalpLowStub + ((ULONG_PTR)&HalpAPEntryData - (ULONG_PTR)&HalpAPEntry16));

    *apEntryData = (AP_ENTRY_DATA){
        .Jump32Offset = (ULONG)&HalpAPEntry32,
        .Jump32Segment = (ULONG)ProcessorState->ContextFrame.SegCs,
        .SelfPtr = (PVOID)apEntryData,
        .PageTableRoot = initialCr3,
        .ProcessorState = ProcessorState,
        .Gdtr = ProcessorState->SpecialRegisters.Gdtr,
        .Idtr = ProcessorState->SpecialRegisters.Idtr,
    };

    /* The AP marks its identity entry started from HalpSetupProcessorsTable. */
    if (HalpProcessorIdentity[HalpStartedProcessorCount].ProcessorStarted)
    {
        DPRINT1("HAL: refusing to restart already-started AP index %lu\n",
                HalpStartedProcessorCount);
        return FALSE;
    }

    HalpProcessorIdentity[HalpStartedProcessorCount].ProcessorStarted = FALSE;
    KeMemoryBarrier();
    ApicStartApplicationProcessor(HalpStartedProcessorCount, HalpLowStubPhysicalAddress);

    for (ULONG Wait = 0;
         Wait < HALP_AP_STARTUP_TIMEOUT_US / HALP_AP_POLL_INTERVAL_US;
         ++Wait)
    {
        if (HalpProcessorIdentity[HalpStartedProcessorCount].ProcessorStarted)
        {
            ++HalpStartedProcessorCount;
            return TRUE;
        }
        KeStallExecutionProcessor(HALP_AP_POLL_INTERVAL_US);
    }

    DPRINT1("HAL: AP %lu (APIC ID %lu) did not complete startup handshake\n",
            HalpStartedProcessorCount,
            HalpProcessorIdentity[HalpStartedProcessorCount].LapicId);

    /* Do not let it come up later on memory the caller is about to free */
    ApicStopApplicationProcessor(HalpStartedProcessorCount);
    return FALSE;
}
