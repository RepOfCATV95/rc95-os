/*
 * COPYRIGHT:       GPL, See COPYING in the top level directory
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/mm/amd64/init.c
 * PURPOSE:         Memory Manager Initialization for amd64
 *
 * PROGRAMMERS:     Timo kreuzer (timo.kreuzer@reactos.org)
 *                  ReactOS Portable Systems Group
 */

/* INCLUDES ***************************************************************/

#include <ntoskrnl.h>
//#define NDEBUG
#include <debug.h>

#include <mm/ARM3/miarm.h>
#include <fltkernel.h>

extern PMMPTE MmDebugPte;

/* Helper macros */
#define IS_PAGE_ALIGNED(addr) IS_ALIGNED(addr, PAGE_SIZE)

/* GLOBALS *****************************************************************/

/* Template PTE and PDE for a kernel page */
MMPTE ValidKernelPde = {{PTE_VALID|PTE_EXECUTE_READWRITE|PTE_DIRTY|PTE_ACCESSED}};
MMPTE ValidKernelPte = {{PTE_VALID|PTE_EXECUTE_READWRITE|PTE_DIRTY|PTE_ACCESSED}};

/* The same, but for local pages */
MMPTE ValidKernelPdeLocal = {{PTE_VALID|PTE_EXECUTE_READWRITE|PTE_DIRTY|PTE_ACCESSED}};
MMPTE ValidKernelPteLocal = {{PTE_VALID|PTE_EXECUTE_READWRITE|PTE_DIRTY|PTE_ACCESSED}};

/* Template PDE for a demand-zero page */
MMPDE DemandZeroPde  = {{MM_EXECUTE_READWRITE << MM_PTE_SOFTWARE_PROTECTION_BITS}};
MMPTE DemandZeroPte  = {{MM_READWRITE << MM_PTE_SOFTWARE_PROTECTION_BITS}};

/* Template PTE for prototype page */
MMPTE PrototypePte = {{(MM_EXECUTE_READWRITE << MM_PTE_SOFTWARE_PROTECTION_BITS) |
                      PTE_PROTOTYPE | (MI_PTE_LOOKUP_NEEDED << 32)}};

/* Template PTE for decommited page */
MMPTE MmDecommittedPte = {{MM_DECOMMIT << MM_PTE_SOFTWARE_PROTECTION_BITS}};

/* Address ranges */
PVOID MiSessionViewEnd;
PVOID MiSystemPteSpaceStart;
PVOID MiSystemPteSpaceEnd;

ULONG64 MxPfnSizeInBytes;
BOOLEAN MiIncludeType[LoaderMaximum];
PFN_NUMBER MxFreePageBase;
ULONG64 MxFreePageCount = 0;

BOOLEAN MiPfnsInitialized = FALSE;

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
MiInitializeSessionSpaceLayout(VOID)
{
    /* This is the entire size */
    MmSessionSize = MI_SESSION_SIZE;

    /* Start with session space end */
    MiSessionSpaceEnd = (PVOID)MI_SESSION_SPACE_END;

    /* The highest range is the session image range */
    MmSessionImageSize = MI_SESSION_IMAGE_SIZE;
    MiSessionImageEnd = MiSessionSpaceEnd;
    MiSessionImageStart = (PUCHAR)MiSessionImageEnd - MmSessionImageSize;
    ASSERT(IS_PAGE_ALIGNED(MiSessionImageStart));

    /* Session working set is below the session image range */
    MiSessionSpaceWs = (PUCHAR)MiSessionImageStart - MI_SESSION_WORKING_SET_SIZE;

    /* Session view is below the session working set */
    MmSessionViewSize = MI_SESSION_VIEW_SIZE;
    MiSessionViewEnd = MiSessionSpaceWs;
    MiSessionViewStart = (PUCHAR)MiSessionViewEnd - MmSessionViewSize;
    ASSERT(IS_PAGE_ALIGNED(MiSessionViewStart));

    /* Session pool is below session view */
    MmSessionPoolSize = MI_SESSION_POOL_SIZE;
    MiSessionPoolEnd = MiSessionViewStart;
    MiSessionPoolStart = (PUCHAR)MiSessionPoolEnd - MmSessionPoolSize;
    ASSERT(IS_PAGE_ALIGNED(MiSessionPoolStart));

    /* And it all begins here */
    MmSessionBase = MiSessionPoolStart;

    /* System view space ends at session space, so now that we know where
     * this is, we can compute the base address of system view space itself. */
    MmSystemViewSize = MI_SYSTEM_VIEW_SIZE;
    /* Reserve the entire session PML4 slot for per-session PDPTs. */
    MiSystemViewStart = (PVOID)(((ULONG_PTR)MmSessionBase & ~((1ULL << 39) - 1)) -
                                MmSystemViewSize);
    ASSERT(MiAddressToPxi(MiSystemViewStart) != MiAddressToPxi(MmSessionBase));
    ASSERT(MiAddressToPpe(MmSessionBase) ==
           MiAddressToPpe((PUCHAR)MiSessionSpaceEnd - 1));
    ASSERT(IS_PAGE_ALIGNED(MiSystemViewStart));

    /* Sanity checks */
    ASSERT(Add2Ptr(MmSessionBase, MmSessionSize) == MiSessionSpaceEnd);
    ASSERT(MiSessionViewEnd <= MiSessionImageStart);
    ASSERT(MmSessionBase <= MiSessionPoolStart);

    /* Compute the PTE addresses for all the addresses we carved out */
    MiSessionImagePteStart = MiAddressToPte(MiSessionImageStart);
    MiSessionImagePteEnd = MiAddressToPte(MiSessionImageEnd);
    MiSessionBasePte = MiAddressToPte(MmSessionBase);
    MiSessionLastPte = MiAddressToPte(MiSessionSpaceEnd);

    /* Initialize the pointer to the session space structure */
    MmSessionSpace = (PMM_SESSION_SPACE)((PUCHAR)MiSessionImageStart - MI_ALLOCATION_FRAGMENT);
}

VOID
NTAPI
MiMapPPEs(
    PVOID StartAddress,
    PVOID EndAddress)
{
    PMMPDE PointerPpe;
    MMPDE TmplPde = ValidKernelPde;

    /* Loop the PPEs */
    for (PointerPpe = MiAddressToPpe(StartAddress);
         PointerPpe <= MiAddressToPpe(EndAddress);
         PointerPpe++)
    {
        /* Check if its already mapped */
        if (!PointerPpe->u.Hard.Valid)
        {
            /* No, map it! */
            TmplPde.u.Hard.PageFrameNumber = MxGetNextPage(1);
            MI_WRITE_VALID_PTE(PointerPpe, TmplPde);

            /* Zero out the page table */
            RtlZeroMemory(MiPteToAddress(PointerPpe), PAGE_SIZE);
        }
    }
}

VOID
NTAPI
MiMapPDEs(
    PVOID StartAddress,
    PVOID EndAddress)
{
    PMMPDE PointerPde;
    MMPDE TmplPde = ValidKernelPde;

    /* Loop the PDEs */
    for (PointerPde = MiAddressToPde(StartAddress);
         PointerPde <= MiAddressToPde(EndAddress);
         PointerPde++)
    {
        /* Check if its already mapped */
        if (!PointerPde->u.Hard.Valid)
        {
            /* No, map it! */
            TmplPde.u.Hard.PageFrameNumber = MxGetNextPage(1);
            MI_WRITE_VALID_PTE(PointerPde, TmplPde);

            /* Zero out the page table */
            RtlZeroMemory(MiPteToAddress(PointerPde), PAGE_SIZE);
        }
    }
}

VOID
NTAPI
MiMapPTEs(
    PVOID StartAddress,
    PVOID EndAddress)
{
    PMMPTE PointerPte;
    MMPTE TmplPte = ValidKernelPte;

    /* Loop the PTEs */
    for (PointerPte = MiAddressToPte(StartAddress);
         PointerPte <= MiAddressToPte(EndAddress);
         PointerPte++)
    {
        /* Check if its already mapped */
        if (!PointerPte->u.Hard.Valid)
        {
            /* No, map it! */
            TmplPte.u.Hard.PageFrameNumber = MxGetNextPage(1);
            MI_WRITE_VALID_PTE(PointerPte, TmplPte);

            /* Zero out the page (FIXME: not always neccessary) */
            RtlZeroMemory(MiPteToAddress(PointerPte), PAGE_SIZE);
        }
    }
}

CODE_SEG("INIT")
VOID
NTAPI
MiInitializePageTable(VOID)
{
    ULONG64 PxePhysicalAddress;
    MMPTE TmplPte, *PointerPxe;
    PFN_NUMBER PxePfn;

    /* Get current directory base */
    PxePfn = ((PMMPTE)PXE_SELFMAP)->u.Hard.PageFrameNumber;
    PxePhysicalAddress = PxePfn << PAGE_SHIFT;
    ASSERT(PxePhysicalAddress == __readcr3());

    /* Set directory base for the system process */
    RC95_PROCESS_DIRECTORY_BASE(&PsGetCurrentProcess()->Pcb) = PxePhysicalAddress;

    /* Enable global pages */
    __writecr4(__readcr4() | CR4_PGE);
    ASSERT(__readcr4() & CR4_PGE);

    /* Loop the user mode PXEs */
    for (PointerPxe = MiAddressToPxe(0);
         PointerPxe <= MiAddressToPxe(MmHighestUserAddress);
         PointerPxe++)
    {
        /* Zero the PXE, clear all mappings */
        PointerPxe->u.Long = 0;
    }

    /* Flush the TLB */
    KeFlushCurrentTb();

    /* Set up a template PTE */
    TmplPte.u.Long = 0;
    TmplPte.u.Flush.Valid = 1;
    TmplPte.u.Flush.Write = 1;
    HyperTemplatePte = TmplPte;

    /* Create PDPTs (72 KB) for shared system address space,
     * skip page tables TODO: use global pages. */

    /* Loop the PXEs */
    for (PointerPxe = MiAddressToPxe((PVOID)HYPER_SPACE);
         PointerPxe <= MiAddressToPxe(MI_HIGHEST_SYSTEM_ADDRESS);
         PointerPxe++)
    {
        /* Session mappings must never be copied from a shared boot PDPT. */
        if (PointerPxe == MiAddressToPxe(MmSessionBase))
            continue;
        /* Is the PXE already valid? */
        if (!PointerPxe->u.Hard.Valid)
        {
            /* It's not Initialize it */
            TmplPte.u.Flush.PageFrameNumber = MxGetNextPage(1);
            *PointerPxe = TmplPte;

            /* Zero the page. The PXE is the PTE for the PDPT. */
            RtlZeroMemory(MiPteToAddress(PointerPxe), PAGE_SIZE);
        }
    }
    PxePfn = PFN_FROM_PXE(MiAddressToPxe((PVOID)HYPER_SPACE));
    RC95_PROCESS_HYPERSPACE_BASE(&PsGetCurrentProcess()->Pcb) = PxePfn << PAGE_SHIFT;

    /* Map PPEs for paged pool */
    MiMapPPEs(MmPagedPoolStart, MmPagedPoolEnd);

    /* Setup 1 PPE for hyper space */
    MiMapPPEs((PVOID)HYPER_SPACE, (PVOID)HYPER_SPACE_END);

    /* Setup PPEs for system space view */
    MiMapPPEs(MiSystemViewStart, (PCHAR)MiSystemViewStart + MmSystemViewSize - 1);

    /* Setup the mapping PDEs */
    MiMapPDEs((PVOID)MI_MAPPING_RANGE_START, (PVOID)MI_MAPPING_RANGE_END);

    /* Setup the mapping PTEs */
    MmFirstReservedMappingPte = MiAddressToPte((PVOID)MI_MAPPING_RANGE_START);
    MmLastReservedMappingPte = MiAddressToPte((PVOID)MI_MAPPING_RANGE_END);
    MmFirstReservedMappingPte->u.Hard.PageFrameNumber = MI_HYPERSPACE_PTES;

    /* Setup debug mapping PTE */
    MiMapPPEs((PVOID)MI_DEBUG_MAPPING, (PVOID)MI_DEBUG_MAPPING);
    MiMapPDEs((PVOID)MI_DEBUG_MAPPING, (PVOID)MI_DEBUG_MAPPING);
    MmDebugPte = MiAddressToPte((PVOID)MI_DEBUG_MAPPING);

    /* Setup PDE and PTEs for VAD bitmap and working set list */
    MiMapPDEs((PVOID)MI_VAD_BITMAP, (PVOID)(MI_WORKING_SET_LIST + PAGE_SIZE - 1));
    MiMapPTEs((PVOID)MI_VAD_BITMAP, (PVOID)(MI_WORKING_SET_LIST + PAGE_SIZE - 1));
}

CODE_SEG("INIT")
VOID
NTAPI
MiBuildNonPagedPool(VOID)
{
    /* Check if this is a machine with less than 256MB of RAM, and no overide */
    if ((MmNumberOfPhysicalPages <= MI_MIN_PAGES_FOR_NONPAGED_POOL_TUNING) &&
        !(MmSizeOfNonPagedPoolInBytes))
    {
        /* Force the non paged pool to be 2MB so we can reduce RAM usage */
        MmSizeOfNonPagedPoolInBytes = 2 * 1024 * 1024;
    }

    /* Check if the user gave a ridicuously large nonpaged pool RAM size */
    if ((MmSizeOfNonPagedPoolInBytes >> PAGE_SHIFT) >
        (MmNumberOfPhysicalPages * 7 / 8))
    {
        /* More than 7/8ths of RAM was dedicated to nonpaged pool, ignore! */
        MmSizeOfNonPagedPoolInBytes = 0;
    }

    /* Check if no registry setting was set, or if the setting was too low */
    if (MmSizeOfNonPagedPoolInBytes < MmMinimumNonPagedPoolSize)
    {
        /* Start with the minimum (256 KB) and add 32 KB for each MB above 4 */
        MmSizeOfNonPagedPoolInBytes = MmMinimumNonPagedPoolSize;
        MmSizeOfNonPagedPoolInBytes += (MmNumberOfPhysicalPages - 1024) /
                                       256 * MmMinAdditionNonPagedPoolPerMb;
    }

    /* Check if the registy setting or our dynamic calculation was too high */
    if (MmSizeOfNonPagedPoolInBytes > MI_MAX_INIT_NONPAGED_POOL_SIZE)
    {
        /* Set it to the maximum */
        MmSizeOfNonPagedPoolInBytes = MI_MAX_INIT_NONPAGED_POOL_SIZE;
    }

    /* Check if a percentage cap was set through the registry */
    if (MmMaximumNonPagedPoolPercent)
    {
        /* Don't feel like supporting this right now */
        UNIMPLEMENTED;
    }

    /* Page-align the nonpaged pool size */
    MmSizeOfNonPagedPoolInBytes &= ~(PAGE_SIZE - 1);

    /* Now, check if there was a registry size for the maximum size */
    if (!MmMaximumNonPagedPoolInBytes)
    {
        /* Start with the default (1MB) and add 400 KB for each MB above 4 */
        MmMaximumNonPagedPoolInBytes = MmDefaultMaximumNonPagedPool;
        MmMaximumNonPagedPoolInBytes += (MmNumberOfPhysicalPages - 1024) /
                                         256 * MmMaxAdditionNonPagedPoolPerMb;
    }

    /* Don't let the maximum go too high */
    if (MmMaximumNonPagedPoolInBytes > MI_MAX_NONPAGED_POOL_SIZE)
    {
        /* Set it to the upper limit */
        MmMaximumNonPagedPoolInBytes = MI_MAX_NONPAGED_POOL_SIZE;
    }

    /* Convert nonpaged pool size from bytes to pages */
    MmMaximumNonPagedPoolInPages = MmMaximumNonPagedPoolInBytes >> PAGE_SHIFT;

    /* Non paged pool starts after the PFN database */
    MmNonPagedPoolStart = (PUCHAR)MmPfnDatabase + (SIZE_T)MxPfnAllocation * PAGE_SIZE;

    /* Calculate the nonpaged pool expansion start region */
    MmNonPagedPoolExpansionStart = (PCHAR)MmNonPagedPoolStart +
                                          MmSizeOfNonPagedPoolInBytes;
    ASSERT(IS_PAGE_ALIGNED(MmNonPagedPoolExpansionStart));

    /* And this is where the none paged pool ends */
    MmNonPagedPoolEnd = (PCHAR)MmNonPagedPoolStart + MmMaximumNonPagedPoolInBytes;
    ASSERT(MmNonPagedPoolEnd < (PVOID)MM_HAL_VA_START);

    /* Map PPEs and PDEs for non paged pool (including expansion) */
    MiMapPPEs(MmNonPagedPoolStart, MmNonPagedPoolEnd);
    MiMapPDEs(MmNonPagedPoolStart, MmNonPagedPoolEnd);

    /* Map the nonpaged pool PTEs (without expansion) */
    MiMapPTEs(MmNonPagedPoolStart, (PCHAR)MmNonPagedPoolExpansionStart - 1);

    /* Initialize the ARM3 nonpaged pool */
    MiInitializeNonPagedPool();
    MiInitializeNonPagedPoolThresholds();

}

CODE_SEG("INIT")
VOID
NTAPI
MiBuildSystemPteSpace(VOID)
{
    PMMPTE PointerPte;
    SIZE_T NonPagedSystemSize;

    /* Use the default number of system PTEs */
    MmNumberOfSystemPtes = MI_NUMBER_SYSTEM_PTES;
    NonPagedSystemSize = (MmNumberOfSystemPtes + 1) * PAGE_SIZE;

    /* Put system PTEs at the start of the system VA space */
    MiSystemPteSpaceStart = MmNonPagedSystemStart;
    MiSystemPteSpaceEnd = (PUCHAR)MiSystemPteSpaceStart + NonPagedSystemSize;

    /* Map the PPEs and PDEs for the system PTEs */
    MiMapPPEs(MiSystemPteSpaceStart, MiSystemPteSpaceEnd);
    MiMapPDEs(MiSystemPteSpaceStart, MiSystemPteSpaceEnd);

    /* Initialize the system PTE space */
    PointerPte = MiAddressToPte(MiSystemPteSpaceStart);
    MiInitializeSystemPtes(PointerPte, MmNumberOfSystemPtes, SystemPteSpace);

    /* Reserve system PTEs for zeroing PTEs and clear them */
    MiFirstReservedZeroingPte = MiReserveSystemPtes(MI_ZERO_PTES + 1,
                                                    SystemPteSpace);
    RtlZeroMemory(MiFirstReservedZeroingPte, (MI_ZERO_PTES + 1) * sizeof(MMPTE));

    /* Set the counter to maximum */
    MiFirstReservedZeroingPte->u.Hard.PageFrameNumber = MI_ZERO_PTES;
}

/* Return only a complete, backed PFN entry. Firmware/MMIO mappings
 * can legitimately point beyond the database or into sparse holes. */
static PMMPFN
MiGetBootPfn(PFN_NUMBER PageFrameIndex)
{
    PMMPFN Pfn;
    if (PageFrameIndex > MmHighestPhysicalPage) return NULL;
    Pfn = &MmPfnDatabase[PageFrameIndex];
    if (!MmIsAddressValid(Pfn) ||
        !MmIsAddressValid((PUCHAR)Pfn + sizeof(*Pfn) - 1))
        return NULL;
    return Pfn;
}

static VOID
MiSetupPfnForPageTable(PFN_NUMBER PageFrameIndex,
                       PMMPTE PointerPte,
                       BOOLEAN IsTable)
{
    PMMPFN Pfn, Parent;
    PMMPTE ParentPte;
    PFN_NUMBER ParentFrame;

    /* The PTE which maps the page containing this entry identifies its
     * parent at every level, without reinterpreting a PXE as a leaf PTE. */
    ParentPte = MiAddressToPte(PointerPte);
    ParentFrame = PFN_FROM_PTE(ParentPte);
    Parent = MiGetBootPfn(ParentFrame);
    if (!Parent || Parent->u3.e1.PageLocation != ActiveAndValid)
        KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A1, ParentFrame,
                     (ULONG_PTR)PointerPte, PageFrameIndex);

    Pfn = MiGetBootPfn(PageFrameIndex);
    if (Pfn && (Pfn->u3.e1.PageLocation == ActiveAndValid ||
                Pfn->u3.e1.PageLocation == FreePageList))
    {
        /* Free candidates aren't on a list yet. Claim any still mapped
         * RAM before the allocator can hand it out. */
        if (Pfn->u3.e1.PageLocation == FreePageList)
        {
            Pfn->u2.ShareCount = 0;
            Pfn->u3.e1.PageLocation = ActiveAndValid;
        }
        if (!Pfn->u3.e2.ReferenceCount)
        {
            Pfn->u1.WsIndex = 0;
            Pfn->PteAddress = PointerPte;
            Pfn->OriginalPte = *PointerPte;
            Pfn->u3.e1.CacheAttribute = MiNonCached;
            Pfn->u3.e2.ReferenceCount = 1;
            Pfn->u4.PteFrame = ParentFrame;
        }
        Pfn->u2.ShareCount++;
    }
    else if (IsTable)
    {
        /* Every actual paging structure must be backed by owned RAM. */
        KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A2, PageFrameIndex,
                     (ULONG_PTR)PointerPte, ParentFrame);
    }

    /* MMIO leaves also occupy a slot in their parent page table. */
    Parent->u2.ShareCount++;
}

CODE_SEG("INIT")
static
VOID
MiBuildPfnDatabaseFromPageTables(VOID)
{
    PVOID Address;
    PVOID BootVga = KiRc95GetBootVgaAddress();
    PFN_NUMBER RootFrame, PageFrameIndex;
    PMMPTE PointerPxe, PointerPpe, PointerPde, PointerPte;
    PMMPFN Pfn;
    ULONG i, j, k, l;

    RootFrame = PFN_FROM_PTE(MiAddressToPte(PXE_BASE));
    Pfn = MiGetBootPfn(RootFrame);
    if (!Pfn || (Pfn->u3.e1.PageLocation != ActiveAndValid &&
                 Pfn->u3.e1.PageLocation != FreePageList))
        KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A3, RootFrame, 0, 0);

    /* The initial count includes the recursive PML4 entry. Do not walk
     * through that entry: it exposes the same tables at different levels,
     * resulting in duplicate references and incorrect owning PTEs. */
    Pfn->u1.WsIndex = 0;
    Pfn->u2.ShareCount = 1;
    Pfn->PteAddress = NULL;
    Pfn->u3.e1.PageLocation = ActiveAndValid;
    Pfn->u3.e1.CacheAttribute = MiNonCached;
    Pfn->u3.e2.ReferenceCount = 1;
    Pfn->u4.PteFrame = 0;

    PointerPxe = MiAddressToPxe(0);
    for (i = 0; i < PXE_PER_PAGE; i++, PointerPxe++)
    {
        if (!PointerPxe->u.Hard.Valid ||
            PointerPxe == (PMMPTE)PXE_SELFMAP) continue;

        PageFrameIndex = PFN_FROM_PXE(PointerPxe);
        MiSetupPfnForPageTable(PageFrameIndex, PointerPxe, TRUE);
        Address = MiPxeToAddress(PointerPxe);

        PointerPpe = MiAddressToPpe(Address);
        for (j = 0; j < PPE_PER_PAGE; j++, PointerPpe++)
        {
            if (!PointerPpe->u.Hard.Valid) continue;
            /* The AMD64 native kernel aperture and MM bootstrap use
             * 4-KiB mappings. A large leaf is not a child table. */
            if (PointerPpe->u.Hard.LargePage)
                KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A4,
                             (ULONG_PTR)PointerPpe, PointerPpe->u.Long, 3);
            PageFrameIndex = PFN_FROM_PPE(PointerPpe);
            MiSetupPfnForPageTable(PageFrameIndex, PointerPpe, TRUE);
            Address = MiPpeToAddress(PointerPpe);

            PointerPde = MiAddressToPde(Address);
            for (k = 0; k < PDE_PER_PAGE; k++, PointerPde++)
            {
                if (!PointerPde->u.Hard.Valid) continue;
                if (PointerPde->u.Hard.LargePage)
                    KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A4,
                                 (ULONG_PTR)PointerPde, PointerPde->u.Long, 2);
                PageFrameIndex = PFN_FROM_PDE(PointerPde);
                MiSetupPfnForPageTable(PageFrameIndex, PointerPde, TRUE);
                Address = MiPdeToAddress(PointerPde);

                PointerPte = MiAddressToPte(Address);
                for (l = 0; l < PTE_PER_PAGE; l++, PointerPte++)
                {
                    if (!PointerPte->u.Hard.Valid) continue;
                    /* This one leaf is removed before MM takes over.
                     * Leave it unaccounted so removal requires no PFN
                     * reference manipulation. */
                    if (BootVga && PointerPte == MiAddressToPte(BootVga))
                        continue;
                    PageFrameIndex = PFN_FROM_PTE(PointerPte);
                    MiSetupPfnForPageTable(PageFrameIndex, PointerPte, FALSE);
                }
            }
        }
    }
}

CODE_SEG("INIT")
static
VOID
MiAddDescriptorToDatabase(
    PFN_NUMBER BasePage,
    PFN_NUMBER PageCount,
    TYPE_OF_MEMORY MemoryType)
{
    PMMPFN Pfn;

    ASSERT(!MiIsMemoryTypeInvisible(MemoryType));
    if (!PageCount) return;

    /* Check if the memory is free */
    if (MiIsMemoryTypeFree(MemoryType))
    {
        /* Mark candidates without linking them. The page-table walk
         * may discover live mappings to some of these pages. */
        Pfn = &MmPfnDatabase[BasePage];
        while (PageCount--)
        {
            Pfn->u3.e1.CacheAttribute = MiNonCached;
            Pfn->u3.e1.PageLocation = BasePage ? FreePageList : ActiveAndValid;
            ++BasePage;
            ++Pfn;
        }
    }
    else if (MemoryType == LoaderXIPRom)
    {
        Pfn = &MmPfnDatabase[BasePage];
        while (PageCount--)
        {
            /* Make it a pseudo-I/O ROM mapping */
            Pfn->PteAddress = 0;
            Pfn->u1.Flink = 0;
            Pfn->u2.ShareCount = 0;
            Pfn->u3.e1.PageLocation = 0;
            Pfn->u3.e1.CacheAttribute = MiNonCached;
            Pfn->u3.e1.Rom = 1;
            Pfn->u3.e1.PrototypePte = 1;
            Pfn->u3.e2.ReferenceCount = 0;
            Pfn->u4.InPageError = 0;
            Pfn->u4.PteFrame = 0;

            /* Advance one */
            Pfn++;
        }
    }
    else if (MemoryType == LoaderBad)
    {
        /* Never publish damaged pages as allocatable RAM. */
        Pfn = &MmPfnDatabase[BasePage];
        while (PageCount--)
        {
            Pfn->u3.e1.PageLocation = BadPageList;
            ++Pfn;
        }
    }
    else
    {
        /* For now skip it */
        Pfn = &MmPfnDatabase[BasePage];
        while (PageCount--)
        {
            /* Make an active PFN */
            Pfn->u3.e1.PageLocation = ActiveAndValid;

            /* Advance one */
            Pfn++;
        }
    }
}

CODE_SEG("INIT")
VOID
NTAPI
MiBuildPfnDatabase(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PLIST_ENTRY ListEntry;
    PMEMORY_ALLOCATION_DESCRIPTOR Descriptor;
    PFN_NUMBER BasePage, PageCount;
    KIRQL OldIrql;

    /* Lock the PFN Database */
    OldIrql = MiAcquirePfnLock();

    KiRc95BootTrace("RC95: MM PFN; mapping database hierarchy");
    MiMapPPEs(MmPfnDatabase, (PUCHAR)MmPfnDatabase + (MxPfnAllocation * PAGE_SIZE) - 1);
    MiMapPDEs(MmPfnDatabase, (PUCHAR)MmPfnDatabase + (MxPfnAllocation * PAGE_SIZE) - 1);
    MiInitializeColorTables();

    /* Map all visible descriptor extents before making any pages free. */
    KiRc95BootTrace("RC95: MM PFN; backing sparse descriptors");
    for (ListEntry = LoaderBlock->MemoryDescriptorListHead.Flink;
         ListEntry != &LoaderBlock->MemoryDescriptorListHead;
         ListEntry = ListEntry->Flink)
    {
        Descriptor = CONTAINING_RECORD(ListEntry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
        if (MiIsMemoryTypeInvisible(Descriptor->MemoryType)) continue;
        if (Descriptor == MxFreeDescriptor) Descriptor = &MxOldFreeDescriptor;
        BasePage = Descriptor->BasePage;
        PageCount = Descriptor->PageCount;
        if (!PageCount) continue;
        if (BasePage > MmHighestPhysicalPage ||
            PageCount - 1 > MmHighestPhysicalPage - BasePage)
            KeBugCheckEx(MEMORY_MANAGEMENT, 0x95A5, BasePage, PageCount, MmHighestPhysicalPage);

        MiMapPTEs(&MmPfnDatabase[BasePage],
                  (PUCHAR)&MmPfnDatabase[BasePage + PageCount] - 1);
    }

    /* No further early page allocations after this point. Classify both
     * the surviving free extent and the pages consumed by MxGetNextPage. */
    KiRc95BootTrace("RC95: MM PFN; classifying physical pages");
    for (ListEntry = LoaderBlock->MemoryDescriptorListHead.Flink;
         ListEntry != &LoaderBlock->MemoryDescriptorListHead;
         ListEntry = ListEntry->Flink)
    {
        Descriptor = CONTAINING_RECORD(ListEntry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
        if (MiIsMemoryTypeInvisible(Descriptor->MemoryType)) continue;
        MiAddDescriptorToDatabase(Descriptor->BasePage, Descriptor->PageCount,
                                 Descriptor->MemoryType);
    }
    BasePage = MxOldFreeDescriptor.BasePage;
    PageCount = MxFreeDescriptor->BasePage - BasePage;
    MiAddDescriptorToDatabase(BasePage, PageCount, LoaderMemoryData);

    KiRc95BootTrace("RC95: MM PFN; accounting live page tables");
    MiBuildPfnDatabaseFromPageTables();

    /* Publish only unmapped free candidates. Mapped candidates were
     * claimed by the page-table walk and must not become allocator pages. */
    KiRc95BootTrace("RC95: MM PFN; publishing free pages");
    for (ListEntry = LoaderBlock->MemoryDescriptorListHead.Flink;
         ListEntry != &LoaderBlock->MemoryDescriptorListHead;
         ListEntry = ListEntry->Flink)
    {
        Descriptor = CONTAINING_RECORD(ListEntry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
        if (!MiIsMemoryTypeFree(Descriptor->MemoryType)) continue;
        BasePage = Descriptor->BasePage;
        PageCount = Descriptor->PageCount;
        while (PageCount--)
        {
            PFN_NUMBER Index = BasePage + PageCount;
            PMMPFN Pfn = &MmPfnDatabase[Index];
            if (Index && Pfn->u3.e1.PageLocation == FreePageList &&
                !Pfn->u3.e2.ReferenceCount)
                MiInsertPageInFreeList(Index);
        }
    }

    *MxFreeDescriptor = MxOldFreeDescriptor;

    /* PFNs are initialized now! */
    MiPfnsInitialized = TRUE;

    /* Release PFN database */
    MiReleasePfnLock(OldIrql);
}

/* The old native transition stack is already abandoned. MM considers
 * LoaderOsloaderStack free; it must not retain writable aliases to these
 * pages when they enter the free list. */
static CODE_SEG("INIT")
VOID
MiReleaseRc95TransitionStacks(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PLIST_ENTRY Entry;
    BOOLEAN Changed = FALSE;

    if (!KiRc95HasHighHalfBlock(LoaderBlock)) return;
    for (Entry = LoaderBlock->MemoryDescriptorListHead.Flink;
         Entry != &LoaderBlock->MemoryDescriptorListHead;
         Entry = Entry->Flink)
    {
        PMEMORY_ALLOCATION_DESCRIPTOR Descriptor =
            CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
        PFN_NUMBER Pfn, End;
        if (Descriptor->MemoryType != LoaderOsloaderStack ||
            Descriptor->BasePage >= LoaderBlock->Extension->LoaderPagesSpanned ||
            Descriptor->PageCount > LoaderBlock->Extension->LoaderPagesSpanned -
                                    Descriptor->BasePage)
            continue;
        End = Descriptor->BasePage + Descriptor->PageCount;
        for (Pfn = Descriptor->BasePage; Pfn < End; ++Pfn)
        {
            PVOID Va = (PVOID)(KSEG0_BASE + ((ULONG_PTR)Pfn << PAGE_SHIFT));
            PMMPTE Pte;
            if (!MiAddressToPxe(Va)->u.Hard.Valid ||
                !MiAddressToPpe(Va)->u.Hard.Valid ||
                MiAddressToPpe(Va)->u.Hard.LargePage ||
                !MiAddressToPde(Va)->u.Hard.Valid ||
                MiAddressToPde(Va)->u.Hard.LargePage)
                continue;
            Pte = MiAddressToPte(Va);
            if (Pte->u.Hard.Valid && PFN_FROM_PTE(Pte) == Pfn)
            {
                Pte->u.Long = 0;
                Changed = TRUE;
            }
        }
    }
    if (Changed) KeFlushCurrentTb();
}

CODE_SEG("INIT")
NTSTATUS
NTAPI
MiInitMachineDependent(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    NTSTATUS Status;
    ULONG Flags;

    ASSERT(MxPfnAllocation != 0);

    /* Set some hardcoded addresses */
    MmHyperSpaceEnd = (PVOID)HYPER_SPACE_END;
    MmNonPagedSystemStart = (PVOID)MM_SYSTEM_SPACE_START;
    MmPfnDatabase = (PVOID)MI_PFN_DATABASE;
    MmWorkingSetList = (PVOID)MI_WORKING_SET_LIST;


//    PrototypePte.u.Proto.Valid = 1
//    PrototypePte.u.ReadOnly
//    PrototypePte.u.Prototype
//    PrototypePte.u.Protection = MM_READWRITE;
//    PrototypePte.u.ProtoAddress
    PrototypePte.u.Soft.PageFileHigh = MI_PTE_LOOKUP_NEEDED;

    KiRc95BootTrace("RC95: MM phase zero; initializing kernel page tables");
    MiInitializePageTable();
    MiReleaseRc95TransitionStacks(LoaderBlock);

    KiRc95BootTrace("RC95: MM phase zero; building nonpaged pool and system PTEs");
    MiBuildNonPagedPool();

    MiBuildSystemPteSpace();

    /* Keep the diagnostic leaf until the bootstrap completes. The PFN
     * walker explicitly excludes it from permanent accounting. */
    KiRc95BootTrace("RC95: MM phase zero; constructing PFN database");

    /* Map the PFN database pages */
    MiBuildPfnDatabase(LoaderBlock);

    KiRc95BootTrace("RC95: MM PFN complete; preparing system process mappings");
    /* Reset the ref/share count so that MmInitializeProcessAddressSpace works */
    PMMPFN Pfn = MiGetPfnEntry(PFN_FROM_PTE((PMMPTE)PXE_SELFMAP));
    Pfn->u2.ShareCount = 0;
    Pfn->u3.e2.ReferenceCount = 0;

    Pfn = MiGetPfnEntry(PFN_FROM_PDE(MiAddressToPde((PVOID)HYPER_SPACE)));
    Pfn->u2.ShareCount = 0;
    Pfn->u3.e2.ReferenceCount = 0;

    Pfn = MiGetPfnEntry(PFN_FROM_PPE(MiAddressToPpe((PVOID)HYPER_SPACE)));
    Pfn->u2.ShareCount = 0;
    Pfn->u3.e2.ReferenceCount = 0;

    Pfn = MiGetPfnEntry(PFN_FROM_PXE(MiAddressToPxe((PVOID)HYPER_SPACE)));
    Pfn->u2.ShareCount = 0;
    Pfn->u3.e2.ReferenceCount = 0;

    Pfn = MiGetPfnEntry(PFN_FROM_PTE(MiAddressToPte(MmWorkingSetList)));
    Pfn->u2.ShareCount = 0;
    Pfn->u3.e2.ReferenceCount = 0;

    KiRc95BootTrace("RC95: MM phase zero; initializing pool allocator");
    /* Initialize the nonpaged pool */
    InitializePool(NonPagedPool, 0);

    KiRc95BootTrace("RC95: MM phase zero; initializing system process address space");
    /* Initialize the bogus address space */
    Flags = 0;
    Status = MmInitializeProcessAddressSpace(PsGetCurrentProcess(), NULL, NULL, &Flags, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("MmInitializeProcessAddressSpace(9 failed: 0x%lx\n", Status);
        return Status;
    }

    KiRc95BootTrace("RC95: MM phase zero; initializing memory balancer");
    /* Initialize the balancer */
    MmInitializeBalancer((ULONG)MmAvailablePages, 0);

    /* Make sure we have everything we need */
    ASSERT(MmPfnDatabase);
    ASSERT(MmNonPagedSystemStart);
    ASSERT(MmNonPagedPoolStart);
    ASSERT(MmSizeOfNonPagedPoolInBytes);
    ASSERT(MmMaximumNonPagedPoolInBytes);
    ASSERT(MmNonPagedPoolExpansionStart);
    ASSERT(MmHyperSpaceEnd);
    ASSERT(MmNumberOfSystemPtes);
    ASSERT(MiAddressToPde(MmNonPagedPoolStart)->u.Hard.Valid);
    ASSERT(MiAddressToPte(MmNonPagedPoolStart)->u.Hard.Valid);

    KiRc95BootTrace("RC95: MM machine-dependent phase zero complete");
    /* The architecture-independent phase still needs this diagnostic
     * mapping. It is excluded from PFN accounting until the executive
     * replaces it with a reserved system-PTE mapping. */
    return STATUS_SUCCESS;
}

