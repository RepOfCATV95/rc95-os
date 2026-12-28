/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/iosup.c
 * PURPOSE:         ARM Memory Manager I/O Mapping Functionality
 * PROGRAMMERS:     ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* GLOBALS ********************************************************************/

//
// Each architecture has its own caching attributes for both I/O and Physical
// memory mappings.
//
// This describes the attributes for the x86 architecture. It eventually needs
// to go in the appropriate i386 directory.
//
MI_PFN_CACHE_ATTRIBUTE MiPlatformCacheAttributes[2][MmMaximumCacheType] =
{
    //
    // RAM
    //
    {MiNonCached,MiCached,MiWriteCombined,MiCached,MiNonCached,MiWriteCombined},

    //
    // Device Memory
    //
    {MiNonCached,MiCached,MiWriteCombined,MiCached,MiNonCached,MiWriteCombined},
};

/* Track page-rounded aliases created by this mapper, including mappings
 * being installed or removed. Zero-initialized spin lock and records.
 * Exhaustion fails closed rather than admitting an untracked alias. */
#define MI_IO_ALIAS_LIMIT 512
typedef struct _MI_IO_ALIAS {
    ULONGLONG First, End;
    PVOID Address;
    SIZE_T Bytes;
    MI_PFN_CACHE_ATTRIBUTE Cache;
    BOOLEAN Removing;
} MI_IO_ALIAS;
static KSPIN_LOCK MiIoAliasLock;
static MI_IO_ALIAS MiIoAliases[MI_IO_ALIAS_LIMIT];

static BOOLEAN
MiClaimIoAlias(ULONGLONG First, ULONGLONG End, PVOID Address,
               SIZE_T Bytes, MI_PFN_CACHE_ATTRIBUTE Cache)
{
    KIRQL Irql;
    ULONG i, Free = MI_IO_ALIAS_LIMIT;
    BOOLEAN Ok = FALSE;
    KeAcquireSpinLock(&MiIoAliasLock, &Irql);
    for (i=0; i<MI_IO_ALIAS_LIMIT; ++i)
    {
        MI_IO_ALIAS *A = &MiIoAliases[i];
        if (!A->Address) { if (Free == MI_IO_ALIAS_LIMIT) Free=i; continue; }
        if (First < A->End && A->First < End && A->Cache != Cache)
            goto Done;
    }
    if (Free != MI_IO_ALIAS_LIMIT)
    {
        MI_IO_ALIAS *A = &MiIoAliases[Free];
        A->First=First; A->End=End; A->Address=Address;
        A->Bytes=Bytes; A->Cache=Cache; A->Removing=FALSE;
        Ok=TRUE;
    }
Done:
    KeReleaseSpinLock(&MiIoAliasLock, Irql);
    return Ok;
}

static ULONG
MiBeginIoAliasRemoval(PVOID Address, SIZE_T Bytes)
{
    KIRQL Irql;
    ULONG i;
    KeAcquireSpinLock(&MiIoAliasLock, &Irql);
    for(i=0;i<MI_IO_ALIAS_LIMIT;++i)
        if(MiIoAliases[i].Address==Address && MiIoAliases[i].Bytes==Bytes &&
           !MiIoAliases[i].Removing)
        { MiIoAliases[i].Removing=TRUE; break; }
    KeReleaseSpinLock(&MiIoAliasLock, Irql);
    return i;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/*
 * @implemented
 */
PVOID
NTAPI
MmMapIoSpace(IN PHYSICAL_ADDRESS PhysicalAddress,
             IN SIZE_T NumberOfBytes,
             IN MEMORY_CACHING_TYPE CacheType)
{

    PFN_NUMBER Pfn;
    PFN_COUNT PageCount;
    PMMPTE PointerPte;
    PVOID BaseAddress;
    MMPTE TempPte;
    PMMPFN Pfn1 = NULL;
    MI_PFN_CACHE_ATTRIBUTE CacheAttribute;
    BOOLEAN IsIoMapping;

    //
    // Must be called with a non-zero count
    //
    if (!NumberOfBytes || PhysicalAddress.QuadPart < 0 ||
        (ULONGLONG)NumberOfBytes > 0x7fffffffffffffffULL - (ULONGLONG)PhysicalAddress.QuadPart)
        return NULL;

    //
    // Make sure the upper bits are 0 if this system
    // can't describe more than 4 GB of physical memory.
    // PAE permits high MMIO/RAM within the implemented physical width.
    //
#if defined(_X86PAE_)
    {
        ULONGLONG Limit = MiPaeGetPhysicalAddressLimit();
        if ((ULONGLONG)PhysicalAddress.QuadPart >= Limit ||
            NumberOfBytes > Limit - (ULONGLONG)PhysicalAddress.QuadPart)
            return NULL;
    }
#elif !defined(_M_AMD64)
    if ((ULONGLONG)PhysicalAddress.QuadPart + NumberOfBytes > 0x100000000ULL)
        return NULL;
#endif

    //
    // Normalize and validate the caching attributes
    //
    CacheType &= 0xFF;
    if (CacheType >= MmMaximumCacheType) return NULL;

    //
    // Calculate page count
    //
    {
        ULONGLONG Span = (ULONGLONG)NumberOfBytes +
                         BYTE_OFFSET(PhysicalAddress.LowPart);
        ULONGLONG Pages = (Span + PAGE_SIZE - 1) >> PAGE_SHIFT;
        PageCount = (PFN_COUNT)Pages;
        if (!PageCount || (ULONGLONG)PageCount != Pages)
            return NULL;
    }

    //
    // Compute the PFN and check if it's a known I/O mapping
    // Also translate the cache attribute
    //
    Pfn = (PFN_NUMBER)(PhysicalAddress.QuadPart >> PAGE_SHIFT);
    Pfn1 = MiGetPfnEntry(Pfn);
    IsIoMapping = (Pfn1 == NULL) ? TRUE : FALSE;
    CacheAttribute = MiPlatformCacheAttributes[IsIoMapping][CacheType];

    //
    // Now allocate system PTEs for the mapping, and get the VA
    //
    PointerPte = MiReserveSystemPtes(PageCount, SystemPteSpace);
    if (!PointerPte) return NULL;
    BaseAddress = MiPteToAddress(PointerPte);

    //
    // Check if this is uncached
    //
    if (CacheAttribute != MiCached)
    {
        //
        // Flush all caches
        //
        KeFlushEntireTb(TRUE, TRUE);
        KeInvalidateAllCaches();
    }

    //
    // Now compute the VA offset
    //
    BaseAddress = (PVOID)((ULONG_PTR)BaseAddress +
                          BYTE_OFFSET(PhysicalAddress.LowPart));

    //
    // Get the template and configure caching
    //
    TempPte = ValidKernelPte;
    switch (CacheAttribute)
    {
        case MiNonCached:

            //
            // Disable the cache
            //
            MI_MAKE_PTE_NON_CACHED(&TempPte);
            break;

        case MiCached:

            //
            // Enable caching
            //
            MI_MAKE_PTE_CACHED(&TempPte);
            break;

        case MiWriteCombined:

            //
            // Enable write combining
            //
            MI_MAKE_PTE_WRITE_COMBINE(&TempPte);
            break;

        default:

            //
            // Should never happen
            //
            ASSERT(FALSE);
            break;
    }

    //
    // Sanity check and re-flush
    //
    Pfn = (PFN_NUMBER)(PhysicalAddress.QuadPart >> PAGE_SHIFT);
    ASSERT((Pfn1 == MiGetPfnEntry(Pfn)) || (Pfn1 == NULL));
    KeFlushEntireTb(TRUE, TRUE);
    KeInvalidateAllCaches();

    //
    // Do the mapping
    //
    if (!MiClaimIoAlias((ULONGLONG)Pfn, (ULONGLONG)Pfn + PageCount,
                        BaseAddress, NumberOfBytes, CacheAttribute))
    {
        MiReleaseSystemPtes(PointerPte, PageCount, 0);
        return NULL;
    }
    do
    {
        //
        // Write the PFN
        //
        TempPte.u.Hard.PageFrameNumber = Pfn++;
        MI_WRITE_VALID_PTE(PointerPte++, TempPte);
    } while (--PageCount);

    //
    // We're done!
    //
    return BaseAddress;
}

/*
 * @implemented
 */
VOID
NTAPI
MmUnmapIoSpace(IN PVOID BaseAddress,
               IN SIZE_T NumberOfBytes)
{
    PFN_NUMBER Pfn;
    PFN_COUNT PageCount;
    PMMPTE PointerPte;

    //
    ULONG Alias;
    KIRQL Irql;
    if (!BaseAddress || !NumberOfBytes) return;
    Alias=MiBeginIoAliasRemoval(BaseAddress,NumberOfBytes);
    if (Alias==MI_IO_ALIAS_LIMIT) return;

    //
    // Get the page count
    //
    PageCount = ADDRESS_AND_SIZE_TO_SPAN_PAGES(BaseAddress, NumberOfBytes);

    //
    // Get the PTE and PFN
    //
    PointerPte = MiAddressToPte(BaseAddress);
    Pfn = PFN_FROM_PTE(PointerPte);

    //
    // Is this an I/O mapping?
    //
    if (!MiGetPfnEntry(Pfn))
    {
        //
        // Destroy the PTE
        //
        RtlZeroMemory(PointerPte, PageCount * sizeof(MMPTE));

        //
        // Blow the TLB
        //
        KeFlushEntireTb(TRUE, TRUE);
    }

    //
    // Release the PTEs
    //
    MiReleaseSystemPtes(PointerPte, PageCount, 0);
    KeFlushEntireTb(TRUE, TRUE);
    KeAcquireSpinLock(&MiIoAliasLock, &Irql);
    RtlZeroMemory(&MiIoAliases[Alias], sizeof(MiIoAliases[Alias]));
    KeReleaseSpinLock(&MiIoAliasLock, Irql);
}

/*
 * @implemented
 */
PVOID
NTAPI
MmMapVideoDisplay(IN PHYSICAL_ADDRESS PhysicalAddress,
                  IN SIZE_T NumberOfBytes,
                  IN MEMORY_CACHING_TYPE CacheType)
{
    PAGED_CODE();

    //
    // Call the real function
    //
    return MmMapIoSpace(PhysicalAddress, NumberOfBytes, CacheType);
}

/*
 * @implemented
 */
VOID
NTAPI
MmUnmapVideoDisplay(IN PVOID BaseAddress,
                    IN SIZE_T NumberOfBytes)
{
    //
    // Call the real function
    //
    MmUnmapIoSpace(BaseAddress, NumberOfBytes);
}

LOGICAL
NTAPI
MmIsIoSpaceActive(IN PHYSICAL_ADDRESS StartAddress,
                  IN SIZE_T NumberOfBytes)
{
    ULONGLONG First, End;
    KIRQL Irql;
    ULONG i;
    LOGICAL Active=FALSE;
    if (!NumberOfBytes || StartAddress.QuadPart<0 ||
        (ULONGLONG)NumberOfBytes>0x7fffffffffffffffULL-(ULONGLONG)StartAddress.QuadPart)
        return FALSE;
    First=(ULONGLONG)StartAddress.QuadPart >> PAGE_SHIFT;
    End=((ULONGLONG)StartAddress.QuadPart+NumberOfBytes+PAGE_SIZE-1)>>PAGE_SHIFT;
    KeAcquireSpinLock(&MiIoAliasLock,&Irql);
    for(i=0;i<MI_IO_ALIAS_LIMIT;++i)
        if(MiIoAliases[i].Address && First<MiIoAliases[i].End &&
           MiIoAliases[i].First<End) { Active=TRUE; break; }
    KeReleaseSpinLock(&MiIoAliasLock,Irql);
    return Active;
}

/* EOF */
