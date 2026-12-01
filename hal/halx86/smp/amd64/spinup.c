/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AMD64 Application Processor (AP) spinup setup
 * COPYRIGHT:   Copyright 2023 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#include <smp.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

extern BOOLEAN HalpOnlyBootProcessor;
extern HALP_APIC_INFO_TABLE HalpApicInfoTable;

extern UCHAR HalpAPEntry16[];
extern UCHAR HalpAPEntryData[];
extern UCHAR HalpAPEntry32[];
extern UCHAR HalpAPEntry16End[];

static ULONG HalpStartedProcessorCount = 1;

/* The data layout is shared with HalpAPEntry16 in apentry.S. */
typedef struct _HALP_AP_ENTRY_DATA
{
    ULONG Jump64Offset;                 /* 00 */
    USHORT Jump64Selector;              /* 04 */
    USHORT Reserved0;                   /* 06 */
    ULONG PageTableRoot;                /* 08 */
    USHORT GdtrPad;                     /* 0C */
    USHORT GdtrLimit;                   /* 0E */
    ULONG GdtrBase;                     /* 10 */
    ULONG Reserved1;                    /* 14 */
    ULONG64 ProcessorState;             /* 18 */
    ULONG64 LoaderBlock;                /* 20 */
    ULONG64 PcrBase;                    /* 28 */
    ULONG64 Gdt[3];                     /* 30 */
} HALP_AP_ENTRY_DATA, *PHALP_AP_ENTRY_DATA;

C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, PageTableRoot) == 0x08);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, GdtrLimit) == 0x0E);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, GdtrBase) == 0x10);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, ProcessorState) == 0x18);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, LoaderBlock) == 0x20);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, PcrBase) == 0x28);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, Gdt) == 0x30);

#ifndef Add2Ptr
#define Add2Ptr(P,I) ((PVOID)((PUCHAR)(P) + (I)))
#endif

/*
 * Build a temporary PML4 which retains all kernel mappings except the
 * identity-mapped first 512-GiB region. That region is replaced with a
 * four-level mapping of the five low-stub pages, allowing the AP to execute
 * its trampoline while using the kernel's high-half mappings.
 *
 * The page-table pages occupy low-stub pages 1 through 4:
 *   1 PML4, 2 PDPT, 3 PD, 4 PT.
 */
static
ULONG
HalpSetupTemporaryMappings(VOID)
{
    PHYSICAL_ADDRESS CurrentRootAddress;
    PHYSICAL_ADDRESS PhysicalAddress;
    PULONG64 CurrentRoot;
    PULONG64 Pml4;
    PULONG64 Pdpt;
    PULONG64 Pd;
    PULONG64 Pt;
    ULONG StartPti;
    ULONG i;

    if (HalpLowStub == NULL ||
        HalpLowStubPhysicalAddress.QuadPart == 0 ||
        HalpLowStubPhysicalAddress.QuadPart >= 0x100000 ||
        (HalpLowStubPhysicalAddress.QuadPart & (PAGE_SIZE - 1)) != 0)
    {
        return 0;
    }

    Pml4 = (PULONG64)Add2Ptr(HalpLowStub, PAGE_SIZE);
    Pdpt = (PULONG64)Add2Ptr(HalpLowStub, 2 * PAGE_SIZE);
    Pd = (PULONG64)Add2Ptr(HalpLowStub, 3 * PAGE_SIZE);
    Pt = (PULONG64)Add2Ptr(HalpLowStub, 4 * PAGE_SIZE);

    CurrentRootAddress.QuadPart = __readcr3() & ~(ULONG64)(PAGE_SIZE - 1);
    CurrentRoot = HalpMapPhysicalMemory64(CurrentRootAddress, 1);
    if (CurrentRoot == NULL)
        return 0;

    RtlCopyMemory(Pml4, CurrentRoot, PAGE_SIZE);
    HalpUnmapVirtualAddress(CurrentRoot, 1);

    RtlZeroMemory(Pdpt, PAGE_SIZE);
    RtlZeroMemory(Pd, PAGE_SIZE);
    RtlZeroMemory(Pt, PAGE_SIZE);

    StartPti = (ULONG)(HalpLowStubPhysicalAddress.QuadPart >> PAGE_SHIFT);
    if (StartPti + HALP_LOW_STUB_SIZE_IN_PAGES > (PAGE_SIZE / sizeof(ULONG64)))
        return 0;

    for (i = 0; i < HALP_LOW_STUB_SIZE_IN_PAGES; ++i)
    {
        Pt[StartPti + i] =
            (HalpLowStubPhysicalAddress.QuadPart + ((ULONG64)i * PAGE_SIZE)) |
            0x3;
    }

    PhysicalAddress = HalpLowStubPhysicalAddress;
    PhysicalAddress.QuadPart += 4 * PAGE_SIZE;
    Pd[0] = PhysicalAddress.QuadPart | 0x3;

    PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 3 * PAGE_SIZE;
    Pdpt[0] = PhysicalAddress.QuadPart | 0x3;

    PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 2 * PAGE_SIZE;
    Pml4[0] = PhysicalAddress.QuadPart | 0x3;

    PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + PAGE_SIZE;
    if (PhysicalAddress.QuadPart >= 0x100000000ULL)
        return 0;

    return (ULONG)PhysicalAddress.QuadPart;
}

/* FUNCTIONS *****************************************************************/

BOOLEAN
NTAPI
HalStartNextProcessor(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ PKPROCESSOR_STATE ProcessorState)
{
    PHALP_AP_ENTRY_DATA EntryData;
    PKPRCB Prcb;
    PKIPCR Pcr;
    PHYSICAL_ADDRESS StartupAddress;
    ULONG PageTableRoot;
    ULONG ProcessorNumber;
    ULONG StubSize;
    ULONG Wait;

    if (LoaderBlock == NULL || ProcessorState == NULL ||
        HalpOnlyBootProcessor || HalpLowStub == NULL ||
        HalpLowStubPhysicalAddress.QuadPart == 0)
    {
        return FALSE;
    }

    ProcessorNumber = HalpStartedProcessorCount;
    if (ProcessorNumber == 0 ||
        ProcessorNumber >= HalpApicInfoTable.ProcessorCount ||
        ProcessorNumber >= MAXIMUM_PROCESSORS ||
        HalpProcessorIdentity[ProcessorNumber].ProcessorStarted)
    {
        return FALSE;
    }

    /* The trampoline and its page tables must fit in the reserved low pages. */
    StubSize = (ULONG)((ULONG_PTR)HalpAPEntry16End -
                       (ULONG_PTR)HalpAPEntry16);
    if (StubSize == 0 || StubSize > PAGE_SIZE ||
        HalpLowStubPhysicalAddress.QuadPart +
            (HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE) > 0x100000)
    {
        DPRINT1("HAL: AMD64 AP trampoline does not fit in low memory\n");
        return FALSE;
    }

    PageTableRoot = HalpSetupTemporaryMappings();
    if (PageTableRoot == 0)
    {
        DPRINT1("HAL: failed to create AMD64 AP temporary page tables\n");
        return FALSE;
    }

    RtlZeroMemory(HalpLowStub, PAGE_SIZE);
    RtlCopyMemory(HalpLowStub, HalpAPEntry16, StubSize);

    EntryData = (PHALP_AP_ENTRY_DATA)Add2Ptr(
        HalpLowStub,
        (ULONG_PTR)HalpAPEntryData - (ULONG_PTR)HalpAPEntry16);

    Prcb = CONTAINING_RECORD(ProcessorState, KPRCB, ProcessorState);
    if ((PKPRCB)LoaderBlock->Prcb != Prcb ||
        ProcessorState->ContextFrame.Rip == 0)
    {
        DPRINT1("HAL: inconsistent AMD64 AP loader/processor state for CPU %lu\\n",
                ProcessorNumber);
        return FALSE;
    }

    Pcr = CONTAINING_RECORD(Prcb, KIPCR, Prcb);
    if (Pcr->Self != (PKPCR)Pcr || Pcr->CurrentPrcb != Prcb)
    {
        DPRINT1("HAL: invalid AMD64 AP PCR/PRCB association for CPU %lu\\n",
                ProcessorNumber);
        return FALSE;
    }

    EntryData->Jump64Offset =
        (ULONG)(HalpLowStubPhysicalAddress.QuadPart +
                ((ULONG_PTR)HalpAPEntry32 - (ULONG_PTR)HalpAPEntry16));
    EntryData->Jump64Selector = 8;
    EntryData->PageTableRoot = PageTableRoot;
    EntryData->GdtrLimit = sizeof(EntryData->Gdt) - 1;
    EntryData->GdtrBase =
        (ULONG)(HalpLowStubPhysicalAddress.QuadPart +
                ((ULONG_PTR)EntryData->Gdt - (ULONG_PTR)HalpLowStub));
    EntryData->ProcessorState = (ULONG64)(ULONG_PTR)ProcessorState;
    EntryData->LoaderBlock = (ULONG64)(ULONG_PTR)LoaderBlock;
    EntryData->PcrBase = (ULONG64)(ULONG_PTR)Pcr;
    EntryData->Gdt[0] = 0;
    EntryData->Gdt[1] = 0x00209A0000000000ULL;
    EntryData->Gdt[2] = 0x0000920000000000ULL;

    /* The AP sets ProcessorStarted from HalpSetupProcessorsTable once its
     * PCR/PRCB has been installed by the kernel startup path.
     */
    HalpProcessorIdentity[ProcessorNumber].ProcessorStarted = FALSE;
    KeMemoryBarrier();

    StartupAddress = HalpLowStubPhysicalAddress;
    DPRINT("HAL: starting AMD64 AP %lu (APIC ID %lu) at %08lx\n",
           ProcessorNumber,
           HalpProcessorIdentity[ProcessorNumber].LapicId,
           StartupAddress.LowPart);

    ApicStartApplicationProcessor(ProcessorNumber, StartupAddress);

    for (Wait = 0; Wait < 1000; ++Wait)
    {
        KeMemoryBarrier();
        if (HalpProcessorIdentity[ProcessorNumber].ProcessorStarted)
        {
            ++HalpStartedProcessorCount;
            DPRINT("HAL: AMD64 AP %lu completed startup\n", ProcessorNumber);
            return TRUE;
        }

        KeStallExecutionProcessor(100);
    }

    DPRINT1("HAL: AMD64 AP %lu (APIC ID %lu) did not complete startup handshake\n",
            ProcessorNumber,
            HalpProcessorIdentity[ProcessorNumber].LapicId);
    return FALSE;
}
