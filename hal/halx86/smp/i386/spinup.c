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
extern UCHAR HalpHiberAPEntry32[];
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
    ULONG BootstrapCr4;
    PKPROCESSOR_STATE ProcessorState;
    KDESCRIPTOR Gdtr;
    KDESCRIPTOR Idtr;
} AP_ENTRY_DATA, *PAP_ENTRY_DATA;

/* The real-mode far jump uses a 32-bit offset, a 16-bit selector and
 * two bytes of padding. Keep the C and assembler layouts in lockstep. */
C_ASSERT(FIELD_OFFSET(AP_ENTRY_DATA, PageTableRoot) == 12);
C_ASSERT(FIELD_OFFSET(AP_ENTRY_DATA, BootstrapCr4) == 16);
C_ASSERT(FIELD_OFFSET(AP_ENTRY_DATA, ProcessorState) == 20);
C_ASSERT(FIELD_OFFSET(AP_ENTRY_DATA, Gdtr) == 24);
C_ASSERT(FIELD_OFFSET(AP_ENTRY_DATA, Idtr) == 32);
C_ASSERT(sizeof(AP_ENTRY_DATA) == 40);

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
    ULONG i, j;
    const ULONGLONG AddressMask = MiPaeGetPhysicalAddressLimit() - PAGE_SIZE;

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
    {
        ULONGLONG Directory = Root[i] & AddressMask;
        /* PDPTEs allow Present, PWT and PCD, not the normal PDE flags.
         * Validate the recursive alias against each actual directory. */
        if (!(Root[i] & 1ULL) || (Root[i] & ~(AddressMask | 0x19ULL)) ||
            !Directory || Directory == ProcessorState->SpecialRegisters.Cr3 ||
            (ULONGLONG)MmGetPhysicalAddress((PVOID)(PDE_BASE + i * PAGE_SIZE)).QuadPart != Directory)
            return 0;
        for (j = 0; j < i; ++j)
            if ((Root[j] & AddressMask) == Directory)
                return 0;
    }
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

    const ULONG_PTR StubSize = (ULONG_PTR)&HalpAPEntry16End - (ULONG_PTR)&HalpAPEntry16;
    const ULONG_PTR DataOffset = (ULONG_PTR)&HalpAPEntryData - (ULONG_PTR)&HalpAPEntry16;
    ULONG initialCr3;
    PAP_ENTRY_DATA apEntryData;

    if (StubSize > PAGE_SIZE || DataOffset > StubSize ||
        sizeof(AP_ENTRY_DATA) > StubSize - DataOffset)
        return FALSE;

    /* The temporary mappings are private to this serialized SIPI. */
    initialCr3 = HalpSetupTemporaryMappings(ProcessorState);
    if (!initialCr3)
        return FALSE;

    // Put the bootstrap code into low memory
    RtlZeroMemory(HalpLowStub, PAGE_SIZE);
    RtlCopyMemory(HalpLowStub, &HalpAPEntry16, StubSize);

    // Get a pointer to apEntryData
    apEntryData = Add2Ptr(HalpLowStub, DataOffset);
    apEntryData->Jump32Offset = (ULONG)&HalpAPEntry32;
    apEntryData->Jump32Segment = (ULONG)ProcessorState->ContextFrame.SegCs;
    apEntryData->SelfPtr = apEntryData;
    apEntryData->PageTableRoot = initialCr3;
    /* PSE must be in place before walking any shared large-page PDE.
     * Do not enable unrelated CR4 features until protected mode. */
    apEntryData->BootstrapCr4 = ProcessorState->SpecialRegisters.Cr4 &
                               (CR4_PAE | CR4_PSE);
    apEntryData->ProcessorState = ProcessorState;
    apEntryData->Gdtr = ProcessorState->SpecialRegisters.Gdtr;
    apEntryData->Idtr = ProcessorState->SpecialRegisters.Idtr;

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
        KeMemoryBarrier();
        if (HalpProcessorIdentity[HalpStartedProcessorCount].ProcessorStarted)
        {
            KeMemoryBarrier();
            ++HalpStartedProcessorCount;
            return TRUE;
        }
        KeStallExecutionProcessor(HALP_AP_POLL_INTERVAL_US);
    }

    DPRINT1("HAL: AP %lu (APIC ID %lu) did not complete startup handshake\n",
            HalpStartedProcessorCount,
            HalpProcessorIdentity[HalpStartedProcessorCount].LapicId);

    /* INIT cannot undo kernel state an AP may already have published.
     * Do not return to the caller which would free its PCR and stack. */
    ApicStopApplicationProcessor(HalpStartedProcessorCount);
    KeBugCheckEx(HAL_INITIALIZATION_FAILED, HalpStartedProcessorCount,
                 HalpProcessorIdentity[HalpStartedProcessorCount].LapicId,
                 initialCr3, 0);
    return FALSE;
}

NTSTATUS NTAPI
HalpRestartHiberProcessor(ULONG Number, ULONG ApicId,
    PKPROCESSOR_STATE State, volatile LONG *Phase, LONG Acknowledged)
{
    ULONG Root, Wait;
    ULONG_PTR Size = (ULONG_PTR)&HalpAPEntry16End - (ULONG_PTR)&HalpAPEntry16;
    ULONG_PTR Offset = (ULONG_PTR)&HalpAPEntryData - (ULONG_PTR)&HalpAPEntry16;
    PAP_ENTRY_DATA Data;
    if (!State || !Phase || !HalpLowStub || !Number ||
        Number >= HalpStartedProcessorCount ||
        HalpProcessorIdentity[Number].LapicId != ApicId ||
        !HalpProcessorIdentity[Number].ProcessorStarted ||
        State->SpecialRegisters.Cr3 != __readcr3() ||
        ((State->SpecialRegisters.Cr4 ^ __readcr4()) & CR4_PAE) ||
        (State->SpecialRegisters.Cr4 & (1UL << 18)) ||
        !State->ContextFrame.Eip || !State->ContextFrame.Esp ||
        (State->ContextFrame.EFlags & EFLAGS_INTERRUPT_MASK) ||
        (State->ContextFrame.SegCs & 3) ||
        (State->SpecialRegisters.Tr & 7) || !State->SpecialRegisters.Tr ||
        Size > PAGE_SIZE || Offset > Size || sizeof(*Data) > Size - Offset ||
        !HalpLowStubPhysicalAddress.QuadPart ||
        HalpLowStubPhysicalAddress.QuadPart +
        HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE > 0x100000)
        return STATUS_NOT_SUPPORTED;
    Root = HalpSetupTemporaryMappings(State);
    if (!Root) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(HalpLowStub, PAGE_SIZE);
    RtlCopyMemory(HalpLowStub, &HalpAPEntry16, Size);
    Data = Add2Ptr(HalpLowStub, Offset);
    Data->Jump32Offset = (ULONG_PTR)HalpHiberAPEntry32;
    Data->Jump32Segment = State->ContextFrame.SegCs;
    Data->SelfPtr = Data;
    Data->PageTableRoot = Root;
    Data->BootstrapCr4 = State->SpecialRegisters.Cr4 & (CR4_PAE | CR4_PSE);
    Data->ProcessorState = State;
    Data->Gdtr = State->SpecialRegisters.Gdtr;
    Data->Idtr = State->SpecialRegisters.Idtr;
    KeMemoryBarrier();
    if (!ApicRestartApplicationProcessor(Number, ApicId, HalpLowStubPhysicalAddress))
        return STATUS_NOT_SUPPORTED;
    for (Wait = 0; Wait < HALP_AP_STARTUP_TIMEOUT_US / HALP_AP_POLL_INTERVAL_US; ++Wait)
    {
        if (InterlockedCompareExchange(Phase, Acknowledged, Acknowledged) == Acknowledged)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(HALP_AP_POLL_INTERVAL_US);
    }
    ApicStopApplicationProcessor(Number);
    KeBugCheckEx(HAL_INITIALIZATION_FAILED, Number, ApicId, Root, 1);
    return STATUS_IO_TIMEOUT;
}
