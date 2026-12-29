/*
* PROJECT:         ReactOS Kernel
* LICENSE:         GPL - See COPYING in the top level directory
* FILE:            ntoskrnl/ke/i386/patpge.c
* PURPOSE:         Support for PAT and PGE (Large Pages)
* PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
*/

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
ULONG_PTR
NTAPI
Ki386EnableGlobalPage(IN ULONG_PTR Context)
{
    //PLONG Count;
#if defined(_GLOBAL_PAGES_ARE_AWESOME_)
    ULONG Cr4;
#endif
    BOOLEAN Enable;

    /* Disable interrupts */
    Enable = KeDisableInterrupts();

    /* Spin until other processors are ready */
    //Count = (PLONG)Context;
    //InterlockedDecrement(Count);
    //while (*Count) YieldProcessor();

#if defined(_GLOBAL_PAGES_ARE_AWESOME_)

    /* Get CR4 and ensure global pages are disabled */
    Cr4 = __readcr4();
    ASSERT(!(Cr4 & CR4_PGE));

    /* Reset CR3 to flush the TLB */
    __writecr3(__readcr3());

    /* Now enable PGE */
    __writecr4(Cr4 | CR4_PGE);

#endif

    /* Restore interrupts and return */
    KeRestoreInterrupts(Enable);
    return 0;
}

CODE_SEG("INIT")
static ULONG_PTR
NTAPI
Ki386InitializePATTarget(IN ULONG_PTR Context)
{
    ULONGLONG Pat;

    UNREFERENCED_PARAMETER(Context);

    /*
     * Keep PAT0 and PAT4 as WB and PAT2/PAT6 as UC-minus. Replace the
     * reset WT entries at PAT1 and PAT5 with WC. This is the same layout
     * used by the AMD64 kernel.
     */
    Pat = (PAT_WB << 0)  | (PAT_WC << 8) | (PAT_UCM << 16) | (PAT_UC << 24) |
          (PAT_WB << 32) | (PAT_WC << 40) | (PAT_UCM << 48) | (PAT_UC << 56);

    /* Invalidate cached translations and data before changing their types. */
    KeFlushCurrentTb();
    KeInvalidateAllCaches();
    __writemsr(MSR_PAT, Pat);
    KeFlushCurrentTb();

    return 0;
}

CODE_SEG("INIT")
VOID
NTAPI
KiInitializePAT(VOID)
{
    /* PAT values must be identical on every processor. */
    KeIpiGenericCall(Ki386InitializePATTarget, 0);
}

CODE_SEG("INIT")
ULONG_PTR
NTAPI
Ki386EnableTargetLargePage(IN ULONG_PTR Context)
{
    ULONG_PTR Cr4;
    BOOLEAN Enabled;

    UNREFERENCED_PARAMETER(Context);

    /*
     * CR4.PSE may be enabled with paging active.  Toggling it invalidates
     * translations; keep the current CR3 and its stack, IDT and PCR mapped.
     * In PAE mode the PS bit in a PDE is independent of CR4.PSE, and a
     * temporary two-level page directory would be interpreted as a PDPT.
     */
    Enabled = KeDisableInterrupts();
    Cr4 = __readcr4();
    if (!(Cr4 & CR4_PSE))
    {
        __writecr4(Cr4 | CR4_PSE);
        KeFlushCurrentTb();
    }
    KeRestoreInterrupts(Enabled);
    return 0;
}
