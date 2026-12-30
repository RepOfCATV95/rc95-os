/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD-3-Clause (https://spdx.org/licenses/BSD-3-Clause)
 * FILE:            ntoskrnl/mm/i386/procsup.c
 * PURPOSE:         Process handling for i386 architecture
 * PROGRAMMERS:     Jérôme Gardou
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

BOOLEAN
MiArchCreateProcessAddressSpace(
    _In_ PEPROCESS Process,
    _In_ PULONG_PTR DirectoryTableBase)
{
#ifdef _X86PAE_
    PFN_NUMBER Directories[PD_COUNT], Root = DirectoryTableBase[0] >> PAGE_SHIFT;
    PMMPTE Mapping, Pd[PD_COUNT], Hyper;
    PULONGLONG Pdpt;
    MMPTE Entry = ValidKernelPteLocal;
    KIRQL OldIrql;
    ULONG i, j;

    Mapping = MiReserveSystemPtes(PD_COUNT + 2, SystemPteSpace);
    if (!Mapping) return FALSE;
    OldIrql = MiAcquirePfnLock();
    for (i = 0; i < PD_COUNT; ++i)
    {
        MI_SET_USAGE(MI_USAGE_PAGE_DIRECTORY);
        Directories[i] = MiRemovePaePageBelow((PFN_NUMBER)-1);
        if (!Directories[i])
        {
            while (i) MiInsertPageInFreeList(Directories[--i]);
            MiReleasePfnLock(OldIrql);
            MiReleaseSystemPtes(Mapping, PD_COUNT + 2, SystemPteSpace);
            return FALSE;
        }
    }
    MiReleasePfnLock(OldIrql);
    for (i = 0; i < PD_COUNT; ++i)
    {
        Entry.u.Hard.PageFrameNumber = Directories[i];
        MI_WRITE_VALID_PTE(Mapping + i, Entry);
        Pd[i] = MiPteToAddress(Mapping + i);
        RtlZeroMemory(Pd[i], PAGE_SIZE);
    }
    Entry.u.Hard.PageFrameNumber = Root;
    MI_WRITE_VALID_PTE(Mapping + PD_COUNT, Entry);
    Pdpt = MiPteToAddress(Mapping + PD_COUNT);
    RtlZeroMemory(Pdpt, PAGE_SIZE);
    Entry.u.Hard.PageFrameNumber = DirectoryTableBase[1] >> PAGE_SHIFT;
    MI_WRITE_VALID_PTE(Mapping + PD_COUNT + 1, Entry);
    Hyper = MiPteToAddress(Mapping + PD_COUNT + 1);
    RtlZeroMemory(Hyper, PAGE_SIZE);

    /* Copy system PDEs, then replace the private recursive and hyper aliases.
     * Serialize the snapshot with master PDE allocation and initialization. */
    OldIrql = MiAcquirePfnLock();
    for (i = MiGetPdeOffset(MmSystemRangeStart); i < PDE_PER_SYSTEM; ++i)
    {
        if (MmSessionBase && MiSessionSpaceEnd &&
            i >= MiGetPdeOffset(MmSessionBase) &&
            i <= MiGetPdeOffset((PUCHAR)MiSessionSpaceEnd - 1))
        {
            /* Only inherit the current session, never the master PDEs. */
            if (PsGetCurrentProcess()->ProcessInSession)
                Pd[i / PDE_PER_PAGE][i % PDE_PER_PAGE] =
                    MiPaeReadPte(&MmSessionSpace->PageTables[i - MiGetPdeOffset(MmSessionBase)]);
        }
        else
        {
            Pd[i / PDE_PER_PAGE][i % PDE_PER_PAGE] =
                MiPaeReadPte(MmSystemPagePtes ? &MmSystemPagePtes[i] :
                             &((PMMPDE)PDE_BASE)[i]);
        }
    }
    MiReleasePfnLock(OldIrql);

    for (i = 0; i < PD_COUNT; ++i)
    {
        Pdpt[i] = ((ULONGLONG)Directories[i] << PAGE_SHIFT) | 1;
        Entry.u.Hard.PageFrameNumber = Directories[i];
        Pd[3][i] = Entry;
    }
    Entry.u.Hard.PageFrameNumber = DirectoryTableBase[1] >> PAGE_SHIFT;
    Pd[3][4] = Entry;
    /* Do not inherit a second, process-private hyperspace PDE. */
    Pd[3][5].u.Long = 0;
    Entry.u.Hard.PageFrameNumber = Process->WorkingSetPage;
    j = MiAddressToPteOffset(MmWorkingSetList);
    Hyper[j] = Entry;
    Entry.u.Hard.PageFrameNumber = Root;
    Hyper[MiAddressToPteOffset(MI_PAE_PDPT_VA)] = Entry;
    MiReleaseSystemPtes(Mapping, PD_COUNT + 2, SystemPteSpace);

    OldIrql = MiAcquireExpansionLock();
    InsertTailList(&MmProcessList, &Process->MmProcessLinks);
    MiReleaseExpansionLock(OldIrql);
    return TRUE;
#else
    PFN_NUMBER PdeIndex = DirectoryTableBase[0] >> PAGE_SHIFT;
    PFN_NUMBER HyperIndex = DirectoryTableBase[1] >> PAGE_SHIFT;
    PMMPTE PointerPte;
    MMPTE PdePte, TempPte;
    PMMPTE PteTable;
    ULONG PdeOffset;
    KIRQL OldIrql;

    /* Get a PTE  */
    PointerPte = MiReserveSystemPtes(1, SystemPteSpace);
    if (!PointerPte)
        return FALSE;
    PteTable = MiPteToAddress(PointerPte);

    /* Build a page table for hyper space */
    MI_MAKE_HARDWARE_PTE_KERNEL(&PdePte,
                                PointerPte,
                                MM_READWRITE,
                                HyperIndex);

    /* Set it dirty and map it */
    MI_MAKE_DIRTY_PAGE(&PdePte);
    MI_WRITE_VALID_PTE(PointerPte, PdePte);

    /* Now write the PTE/PDE entry for the working set list index itself */
    TempPte = ValidKernelPteLocal;
    TempPte.u.Hard.PageFrameNumber = Process->WorkingSetPage;
    PdeOffset = MiAddressToPteOffset(MmWorkingSetList);
    PteTable[PdeOffset] = TempPte;

    /* Now we map the page directory */
    MI_MAKE_HARDWARE_PTE_KERNEL(&PdePte,
                                PointerPte,
                                MM_READWRITE,
                                PdeIndex);

    /* Set it dirty and map it */
    MI_MAKE_DIRTY_PAGE(&PdePte);
    *PointerPte = PdePte;
    /* We changed the page! */
    __invlpg(PteTable);

    /* Now get the page directory (which we'll double map, so call it a page table) */
    PteTable = MiPteToAddress(PointerPte);

    /* Copy all the kernel mappings */
    PdeOffset = MiGetPdeOffset(MmSystemRangeStart);
    RtlCopyMemory(&PteTable[PdeOffset],
                  MiAddressToPde(MmSystemRangeStart),
                  PAGE_SIZE - PdeOffset * sizeof(MMPTE));

    /* Session PDEs are not system-global. Explicitly copy the selected
     * session's page tables (or leave the region empty for native processes). */
    if (MmSessionBase && MiSessionSpaceEnd)
    {
        ULONG First = MiGetPdeOffset(MmSessionBase);
        ULONG Count = MiGetPdeOffset((PUCHAR)MiSessionSpaceEnd - 1) - First + 1;
        OldIrql = MiAcquirePfnLock();
        if (PsGetCurrentProcess()->ProcessInSession)
            RtlCopyMemory(&PteTable[First], MmSessionSpace->PageTables,
                          Count * sizeof(MMPDE));
        else
            RtlZeroMemory(&PteTable[First], Count * sizeof(MMPDE));
        MiReleasePfnLock(OldIrql);
    }

    /* Now write the PTE/PDE entry for hyperspace itself */
    TempPte = ValidKernelPteLocal;
    TempPte.u.Hard.PageFrameNumber = HyperIndex;
    PdeOffset = MiGetPdeOffset(HYPER_SPACE);
    PteTable[PdeOffset] = TempPte;

    /* Sanity check */
    PdeOffset++;
    ASSERT(MiGetPdeOffset(MmHyperSpaceEnd) >= PdeOffset);

    /* Now do the x86 trick of making the PDE a page table itself */
    PdeOffset = MiGetPdeOffset(PTE_BASE);
    TempPte.u.Hard.PageFrameNumber = PdeIndex;
    PteTable[PdeOffset] = TempPte;

    /* Let go of the system PTE */
    MiReleaseSystemPtes(PointerPte, 1, SystemPteSpace);

    /* Insert us into the Mm process list */
    OldIrql = MiAcquireExpansionLock();
    InsertTailList(&MmProcessList, &Process->MmProcessLinks);
    MiReleaseExpansionLock(OldIrql);

    return TRUE;
#endif
}
