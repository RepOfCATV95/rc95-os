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
extern UCHAR HalpHiberAPEntry64[];

static ULONG HalpStartedProcessorCount = 1;

#define HALP_CR4_PAE  0x20ULL
#define HALP_CR4_LA57 0x1000ULL
#define HALP_AP_STARTUP_TIMEOUT_US 5000000
#define HALP_AP_POLL_INTERVAL_US   100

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
    ULONG BootstrapCr4;                 /* 14 */
    ULONG64 ProcessorState;             /* 18 */
    ULONG64 LoaderBlock;                /* 20 */
    ULONG64 PcrBase;                    /* 28 */
    ULONG64 Gdt[3];                     /* 30 */
    ULONG64 RestartEntry;               /* 48 */
} HALP_AP_ENTRY_DATA, *PHALP_AP_ENTRY_DATA;

C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, PageTableRoot) == 0x08);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, GdtrLimit) == 0x0E);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, GdtrBase) == 0x10);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, BootstrapCr4) == 0x14);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, ProcessorState) == 0x18);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, LoaderBlock) == 0x20);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, PcrBase) == 0x28);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, Gdt) == 0x30);
C_ASSERT(FIELD_OFFSET(HALP_AP_ENTRY_DATA, RestartEntry) == 0x48);

#ifndef Add2Ptr
#define Add2Ptr(P,I) ((PVOID)((PUCHAR)(P) + (I)))
#endif

/*
 * Build a temporary root table (PML5 for LA57 or PML4 for 4-level paging)
 * which retains all kernel mappings except the identity-mapped first region.
 * That region is replaced with a mapping of the low-stub pages, allowing the
 * AP to execute its trampoline while using the kernel's high-half mappings.
 *
 * Page-table pages occupy low-stub pages:
 *   4-level (5 pages): 1 PML4, 2 PDPT, 3 PD, 4 PT
 *   LA57    (6 pages): 1 PML5, 2 PML4, 3 PDPT, 4 PD, 5 PT
 */
static
ULONG
HalpSetupTemporaryMappings(
    _In_ BOOLEAN UseLa57)
{
    PHYSICAL_ADDRESS CurrentRootAddress;
    PHYSICAL_ADDRESS PhysicalAddress;
    PULONG64 CurrentRoot;
    PULONG64 Root;
    PULONG64 Pml4;
    PULONG64 Pdpt;
    PULONG64 Pd;
    PULONG64 Pt;
    ULONG RequiredPages;
    ULONG StartPti;
    ULONG i;

    RequiredPages = UseLa57 ? 6 : 5;
    if (HALP_LOW_STUB_SIZE_IN_PAGES < RequiredPages)
        return 0;

    if (HalpLowStub == NULL ||
        HalpLowStubPhysicalAddress.QuadPart == 0 ||
        HalpLowStubPhysicalAddress.QuadPart >= 0x100000 ||
        HalpLowStubPhysicalAddress.QuadPart +
            ((ULONG64)RequiredPages * PAGE_SIZE) > 0x100000 ||
        (HalpLowStubPhysicalAddress.QuadPart & (PAGE_SIZE - 1)) != 0)
    {
        return 0;
    }

    for (i = 0; i < RequiredPages; ++i)
    {
        if (MmGetPhysicalAddress(Add2Ptr(HalpLowStub, i * PAGE_SIZE)).QuadPart !=
            HalpLowStubPhysicalAddress.QuadPart + ((ULONG64)i * PAGE_SIZE))
        {
            return 0;
        }
    }

    Root = (PULONG64)Add2Ptr(HalpLowStub, PAGE_SIZE);
    if (UseLa57)
    {
        Pml4 = (PULONG64)Add2Ptr(HalpLowStub, 2 * PAGE_SIZE);
        Pdpt = (PULONG64)Add2Ptr(HalpLowStub, 3 * PAGE_SIZE);
        Pd = (PULONG64)Add2Ptr(HalpLowStub, 4 * PAGE_SIZE);
        Pt = (PULONG64)Add2Ptr(HalpLowStub, 5 * PAGE_SIZE);
    }
    else
    {
        Pml4 = Root;
        Pdpt = (PULONG64)Add2Ptr(HalpLowStub, 2 * PAGE_SIZE);
        Pd = (PULONG64)Add2Ptr(HalpLowStub, 3 * PAGE_SIZE);
        Pt = (PULONG64)Add2Ptr(HalpLowStub, 4 * PAGE_SIZE);
    }

    CurrentRootAddress.QuadPart = __readcr3() & ~(ULONG64)(PAGE_SIZE - 1);
    CurrentRoot = HalpMapPhysicalMemory64(CurrentRootAddress, 1);
    if (CurrentRoot == NULL)
        return 0;

    RtlCopyMemory(Root, CurrentRoot, PAGE_SIZE);
    HalpUnmapVirtualAddress(CurrentRoot, 1);

    if (UseLa57)
        RtlZeroMemory(Pml4, PAGE_SIZE);
    RtlZeroMemory(Pdpt, PAGE_SIZE);
    RtlZeroMemory(Pd, PAGE_SIZE);
    RtlZeroMemory(Pt, PAGE_SIZE);

    StartPti = (ULONG)(HalpLowStubPhysicalAddress.QuadPart >> PAGE_SHIFT);
    if (StartPti + RequiredPages > (PAGE_SIZE / sizeof(ULONG64)))
        return 0;

    for (i = 0; i < RequiredPages; ++i)
    {
        Pt[StartPti + i] =
            (HalpLowStubPhysicalAddress.QuadPart + ((ULONG64)i * PAGE_SIZE)) |
            0x3;
    }

    if (UseLa57)
    {
        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 5 * PAGE_SIZE;
        Pd[0] = PhysicalAddress.QuadPart | 0x3;

        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 4 * PAGE_SIZE;
        Pdpt[0] = PhysicalAddress.QuadPart | 0x3;

        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 3 * PAGE_SIZE;
        Pml4[0] = PhysicalAddress.QuadPart | 0x3;

        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 2 * PAGE_SIZE;
        Root[0] = PhysicalAddress.QuadPart | 0x3;
    }
    else
    {
        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 4 * PAGE_SIZE;
        Pd[0] = PhysicalAddress.QuadPart | 0x3;

        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 3 * PAGE_SIZE;
        Pdpt[0] = PhysicalAddress.QuadPart | 0x3;

        PhysicalAddress.QuadPart = HalpLowStubPhysicalAddress.QuadPart + 2 * PAGE_SIZE;
        Root[0] = PhysicalAddress.QuadPart | 0x3;
    }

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
    ULONG64 ActiveCr4;
    BOOLEAN UseLa57;
    ULONG PageTableRoot;
    ULONG ProcessorNumber;
    ULONG StubSize;
    ULONG_PTR DataOffset, EntryOffset;
    ULONG Wait;

    if (LoaderBlock == NULL || ProcessorState == NULL ||
        HalpOnlyBootProcessor || HalpLowStub == NULL ||
        HalpLowStubPhysicalAddress.QuadPart == 0)
    {
        return FALSE;
    }

    ActiveCr4 = __readcr4();
    UseLa57 = (ActiveCr4 & HALP_CR4_LA57) != 0;

#if defined(_AMD64_LA57_)
    if (!UseLa57)
    {
        DPRINT1("HAL: LA57 kernel requires active CR4.LA57 before AP startup\n");
        return FALSE;
    }
#endif

    if ((ProcessorState->SpecialRegisters.Cr4 & HALP_CR4_PAE) == 0 ||
        ((ProcessorState->SpecialRegisters.Cr4 & HALP_CR4_LA57) != 0) != UseLa57)
    {
        DPRINT1("HAL: AP CR4 (%I64x) disagrees with active paging mode (%I64x)\n",
                ProcessorState->SpecialRegisters.Cr4,
                ActiveCr4);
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
    DataOffset = (ULONG_PTR)HalpAPEntryData - (ULONG_PTR)HalpAPEntry16;
    EntryOffset = (ULONG_PTR)HalpAPEntry32 - (ULONG_PTR)HalpAPEntry16;
    if (StubSize == 0 || StubSize > PAGE_SIZE ||
        DataOffset > StubSize || sizeof(*EntryData) > StubSize - DataOffset ||
        EntryOffset < DataOffset + sizeof(*EntryData) || EntryOffset >= StubSize ||
        HalpLowStubPhysicalAddress.QuadPart +
            (HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE) > 0x100000)
    {
        DPRINT1("HAL: AMD64 AP trampoline does not fit in low memory\n");
        return FALSE;
    }

    PageTableRoot = HalpSetupTemporaryMappings(UseLa57);
    if (PageTableRoot == 0)
    {
        DPRINT1("HAL: failed to create AMD64%s AP temporary page tables\n",
                UseLa57 ? " LA57" : "");
        return FALSE;
    }

    RtlZeroMemory(HalpLowStub, PAGE_SIZE);
    RtlCopyMemory(HalpLowStub, HalpAPEntry16, StubSize);

    EntryData = (PHALP_AP_ENTRY_DATA)Add2Ptr(
        HalpLowStub,
        DataOffset);

    Prcb = CONTAINING_RECORD(ProcessorState, KPRCB, ProcessorState);
    if ((PKPRCB)LoaderBlock->Prcb != Prcb ||
        ProcessorState->ContextFrame.Rip == 0 ||
        ProcessorState->ContextFrame.Rsp == 0 ||
        (ProcessorState->ContextFrame.Rsp & 15) != 8 ||
        ProcessorState->SpecialRegisters.Cr3 != __readcr3())
    {
        DPRINT1("HAL: inconsistent AMD64 AP loader/processor state for CPU %lu\n",
                ProcessorNumber);
        return FALSE;
    }

    Pcr = CONTAINING_RECORD(Prcb, KIPCR, Prcb);
    if (Pcr->Self != (PKPCR)Pcr || Pcr->CurrentPrcb != Prcb)
    {
        DPRINT1("HAL: invalid AMD64 AP PCR/PRCB association for CPU %lu\n",
                ProcessorNumber);
        return FALSE;
    }

    EntryData->Jump64Offset =
        (ULONG)(HalpLowStubPhysicalAddress.QuadPart +
                EntryOffset);
    EntryData->Jump64Selector = 8;
    EntryData->PageTableRoot = PageTableRoot;
    EntryData->GdtrLimit = sizeof(EntryData->Gdt) - 1;
    EntryData->GdtrBase =
        (ULONG)(HalpLowStubPhysicalAddress.QuadPart +
                ((ULONG_PTR)EntryData->Gdt - (ULONG_PTR)HalpLowStub));
    EntryData->BootstrapCr4 =
        (ULONG)(HALP_CR4_PAE | (UseLa57 ? HALP_CR4_LA57 : 0));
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

    for (Wait = 0;
         Wait < HALP_AP_STARTUP_TIMEOUT_US / HALP_AP_POLL_INTERVAL_US;
         ++Wait)
    {
        KeMemoryBarrier();
        if (HalpProcessorIdentity[ProcessorNumber].ProcessorStarted)
        {
            ++HalpStartedProcessorCount;
            DPRINT("HAL: AMD64 AP %lu completed startup\n", ProcessorNumber);
            return TRUE;
        }

        KeStallExecutionProcessor(HALP_AP_POLL_INTERVAL_US);
    }

    DPRINT1("HAL: AMD64 AP %lu (APIC ID %lu) did not complete startup handshake\n",
            ProcessorNumber,
            HalpProcessorIdentity[ProcessorNumber].LapicId);

    /* A late AP might already be using its private PCR and stack. Never
     * return failure to the caller that would free these live objects. */
    ApicStopApplicationProcessor(ProcessorNumber);
    KeBugCheckEx(HAL_INITIALIZATION_FAILED, ProcessorNumber,
                 HalpProcessorIdentity[ProcessorNumber].LapicId,
                 PageTableRoot, 0);
    return FALSE;
}

/* Resume uses the saved nonpaged processor state, not a cold-start PRCB. */
NTSTATUS NTAPI
HalpRestartHiberProcessor(ULONG Number, ULONG ApicId,
    PKPROCESSOR_STATE State, volatile LONG *Phase, LONG Acknowledged)
{
    PHALP_AP_ENTRY_DATA Data;
    ULONG Root, Wait;
    ULONG_PTR Size = HalpAPEntry16End - HalpAPEntry16;
    ULONG_PTR Offset = HalpAPEntryData - HalpAPEntry16;
    ULONG_PTR Entry = HalpAPEntry32 - HalpAPEntry16;
    BOOLEAN La57 = !!(__readcr4() & HALP_CR4_LA57);
    if (!State || !Phase || !HalpLowStub || !Number ||
        Number >= HalpStartedProcessorCount ||
        HalpProcessorIdentity[Number].LapicId != ApicId ||
        !HalpProcessorIdentity[Number].ProcessorStarted ||
        State->SpecialRegisters.Cr3 != __readcr3() ||
        !(State->SpecialRegisters.Cr4 & HALP_CR4_PAE) ||
        !!(State->SpecialRegisters.Cr4 & HALP_CR4_LA57) != La57 ||
        (State->SpecialRegisters.Cr4 & ((1ULL << 17) | (1ULL << 18))) ||
        !State->SpecialRegisters.MsrGsBase ||
        !State->ContextFrame.Rip || !State->ContextFrame.Rsp ||
        (State->ContextFrame.EFlags & EFLAGS_INTERRUPT_MASK) ||
        (State->ContextFrame.SegCs & 3) ||
        (State->SpecialRegisters.Tr & 7) || !State->SpecialRegisters.Tr ||
        Size > PAGE_SIZE || Offset > Size || sizeof(*Data) > Size - Offset ||
        Entry >= Size || Entry < Offset + sizeof(*Data) ||
        HalpLowStubPhysicalAddress.QuadPart == 0 ||
        HalpLowStubPhysicalAddress.QuadPart +
        HALP_LOW_STUB_SIZE_IN_PAGES * PAGE_SIZE > 0x100000)
        return STATUS_NOT_SUPPORTED;
    Root = HalpSetupTemporaryMappings(La57);
    if (!Root) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(HalpLowStub, PAGE_SIZE);
    RtlCopyMemory(HalpLowStub, HalpAPEntry16, Size);
    Data = Add2Ptr(HalpLowStub, Offset);
    Data->Jump64Offset = HalpLowStubPhysicalAddress.LowPart + (ULONG)Entry;
    Data->Jump64Selector = 8;
    Data->PageTableRoot = Root;
    Data->GdtrLimit = sizeof(Data->Gdt) - 1;
    Data->GdtrBase = HalpLowStubPhysicalAddress.LowPart + (ULONG)Offset +
        FIELD_OFFSET(HALP_AP_ENTRY_DATA, Gdt);
    Data->BootstrapCr4 = HALP_CR4_PAE | (La57 ? HALP_CR4_LA57 : 0);
    Data->ProcessorState = (ULONG_PTR)State;
    Data->Gdt[1] = 0x00209A0000000000ULL;
    Data->Gdt[2] = 0x0000920000000000ULL;
    Data->RestartEntry = (ULONG_PTR)HalpHiberAPEntry64;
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
