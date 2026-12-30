/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         BSD - See COPYING.ARM in the top level directory
 * FILE:            ntoskrnl/mm/ARM3/session.c
 * PURPOSE:         Session support routines
 * PROGRAMMERS:     ReactOS Portable Systems Group
 *                  Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#include <reactos/session/win32kdispatch.h>
#include <reactos/session/sessionrundown.h>
#define NDEBUG
#include <debug.h>

#define MODULE_INVOLVED_IN_ARM3
#include <mm/ARM3/miarm.h>

/* GLOBALS ********************************************************************/

PMM_SESSION_SPACE MmSessionSpace;
PFN_NUMBER MiSessionDataPages, MiSessionTagPages, MiSessionTagSizePages;
PFN_NUMBER MiSessionBigPoolPages, MiSessionCreateCharge;
KGUARDED_MUTEX MiSessionIdMutex;
KGUARDED_MUTEX MiSessionImagePreparationMutex;
PETHREAD MiSessionImageInitializer;
LONG MmSessionDataPages;
PRTL_BITMAP MiSessionIdBitmap;
volatile LONG MiSessionLeaderExists;
#ifdef _M_AMD64
/* SMSS can detach its root on another CPU. Readers needing only the ID
 * must not walk the temporary leader mapping. */
static volatile LONG MiLeaderMappedSessionId = -1;
#endif

LIST_ENTRY MiSessionWsList;
LIST_ENTRY MmWorkingSetExpansionHead;

KSPIN_LOCK MmExpansionLock;
PETHREAD MiExpansionLockOwner;


/* PRIVATE FUNCTIONS **********************************************************/

VOID
NTAPI
MiInitializeSessionWsSupport(VOID)
{
    /* Initialize the list heads */
    InitializeListHead(&MiSessionWsList);
}

BOOLEAN
NTAPI
MmIsSessionAddress(IN PVOID Address)
{
    /* Check if it is in range */
    return MI_IS_SESSION_ADDRESS(Address) ? TRUE : FALSE;
}

LCID
NTAPI
MmGetSessionLocaleId(VOID)
{
    PEPROCESS Process;
    PAGED_CODE();

    //
    // Get the current process
    //
    Process = PsGetCurrentProcess();

    //
    // Check if it's NOT the Session Leader
    //
    if (!Process->Vm.Flags.SessionLeader)
    {
        //
        // Make sure it has a valid Session
        //
        if (Process->Session)
        {
            //
            // Get the Locale ID
            //
            return ((PMM_SESSION_SPACE)Process->Session)->LocaleId;
        }
    }

    //
    // Not a session leader, return the default
    //
    return PsDefaultThreadLocaleId;
}

_IRQL_requires_max_(APC_LEVEL)
VOID
NTAPI
MmSetSessionLocaleId(
    _In_ LCID LocaleId)
{
    PEPROCESS CurrentProcess;
    PAGED_CODE();

    /* Get the current process and check if it is in a session */
    CurrentProcess = PsGetCurrentProcess();
    if ((CurrentProcess->Vm.Flags.SessionLeader == 0) &&
        (CurrentProcess->Session != NULL))
    {
        /* Set the session locale Id */
        ((PMM_SESSION_SPACE)CurrentProcess->Session)->LocaleId = LocaleId;
    }
    else
    {
        /* Set the default locale */
        PsDefaultThreadLocaleId = LocaleId;
    }
}


VOID
NTAPI
MiInitializeSessionIds(VOID)
{
    ULONG Size, BitmapSize;
    PFN_NUMBER TotalPages;

    /* Setup the total number of data pages needed for the structure */
    TotalPages = MI_SESSION_DATA_PAGES_MAXIMUM;
    MiSessionDataPages = ROUND_TO_PAGES(sizeof(MM_SESSION_SPACE)) >> PAGE_SHIFT;
    ASSERT(MiSessionDataPages <= MI_SESSION_DATA_PAGES_MAXIMUM - 3);
    TotalPages -= MiSessionDataPages;

    /* Setup the number of pages needed for session pool tags */
    MiSessionTagSizePages = 2;
    MiSessionBigPoolPages = 1;
    MiSessionTagPages = MiSessionTagSizePages + MiSessionBigPoolPages;
    ASSERT(MiSessionTagPages <= TotalPages);
    ASSERT(MiSessionTagPages < MI_SESSION_TAG_PAGES_MAXIMUM);

    /* Total pages needed for a session (FIXME: Probably different on PAE/x64) */
    MiSessionCreateCharge = 1 + MiSessionDataPages + MiSessionTagPages;
#ifdef _M_AMD64
    MiSessionCreateCharge += 2; /* private PDPT and page directory */
#endif

    /* Initialize the lock */
    KeInitializeGuardedMutex(&MiSessionIdMutex);
    KeInitializeGuardedMutex(&MiSessionImagePreparationMutex);

    /* Allocate the bitmap */
    Size = MI_INITIAL_SESSION_IDS;
    BitmapSize = ((Size + 31) / 32) * sizeof(ULONG);
    MiSessionIdBitmap = ExAllocatePoolWithTag(PagedPool,
                                              sizeof(RTL_BITMAP) + BitmapSize,
                                              TAG_MM);
    if (MiSessionIdBitmap)
    {
        /* Free all the bits */
        RtlInitializeBitMap(MiSessionIdBitmap,
                            (PVOID)(MiSessionIdBitmap + 1),
                            Size);
        RtlClearAllBits(MiSessionIdBitmap);
    }
    else
    {
        /* Die if we couldn't allocate the bitmap */
        KeBugCheckEx(INSTALL_MORE_MEMORY,
                     MmNumberOfPhysicalPages,
                     MmLowestPhysicalPage,
                     MmHighestPhysicalPage,
                     0x200);
    }
}

VOID
NTAPI
MiSessionLeader(IN PEPROCESS Process)
{
    KIRQL OldIrql;

    /* Set the flag while under the expansion lock */
    OldIrql = MiAcquireExpansionLock();
    Process->Vm.Flags.SessionLeader = TRUE;
    MiReleaseExpansionLock(OldIrql);
}

/* The native session leader has no EPROCESS->Session pointer and its
 * public session ID is always zero, even while developing another session. */
static PMM_SESSION_SPACE
MiGetCurrentMappedSession(VOID)
{
    /* Only the initializer may borrow the leader mapping. Detach is
     * excluded until DriverEntry returns, even while the mutex is dropped. */
    if (PsGetCurrentProcess()->Vm.Flags.SessionLeader &&
        MiSessionImageInitializer != PsGetCurrentThread())
    {
#ifdef _M_AMD64
        return NULL;
#else
        if (MmIsAddressValid(MmSessionSpace) && MmSessionSpace->SessionId != 0)
            return NULL;
#endif
    }
    if (!PsGetCurrentProcess()->ProcessInSession ||
        !MmIsAddressValid(MmSessionSpace))
        return NULL;
    if (!PsGetCurrentProcess()->Vm.Flags.SessionLeader &&
        PsGetCurrentProcess()->Session != MmSessionSpace->GlobalVirtualAddress)
        return NULL;
    return MmSessionSpace->GlobalVirtualAddress;
}

ULONG
MmGetCurrentMappedSessionId(VOID)
{
    PMM_SESSION_SPACE Session;
#ifdef _M_AMD64
    if (PsGetCurrentProcess()->Vm.Flags.SessionLeader)
        return (ULONG)InterlockedCompareExchange(&MiLeaderMappedSessionId, 0, 0);
#endif
    Session = MiGetCurrentMappedSession();
    return Session ? Session->SessionId : MAXULONG;
}

BOOLEAN
MmIsCurrentSessionZero(VOID)
{
    return MmGetCurrentMappedSessionId() == 0;
}

/* The initializer alone may resolve the image before dispatch publication. */
BOOLEAN
MmIsPublishedSessionImageAddress(PVOID Address)
{
    PMM_SESSION_SPACE Session = MiGetCurrentMappedSession();
    if (!Session || Session->u.Flags.DeletePending ||
        !MI_IS_SESSION_IMAGE_ADDRESS(Address) ||
        !Rc95Win32kImageSpan((ULONG_PTR)Session->PublishedWin32kBase,
                             Session->PublishedWin32kSize,
                             (ULONG_PTR)Address, 1) ||
        (Session->Win32kImageState != RC95_WIN32K_IMAGE_READY &&
         (Session->Win32kImageState != RC95_WIN32K_IMAGE_INITIALIZING ||
          MiSessionImageInitializer != PsGetCurrentThread())))
        return FALSE;
    return MmIsAddressValid(Address);
}

PVOID
MmGetPublishedSessionWin32kBase(PVOID Address)
{
    if (!MmIsPublishedSessionImageAddress(Address))
        return NULL;
    return MiGetCurrentMappedSession()->PublishedWin32kBase;
}

/* Both resident private images have independent PE unwind tables. No
 * global LDR entry may describe a session-dependent virtual address. */
PVOID
MmGetSessionImageBase(PVOID Address)
{
    PMM_SESSION_SPACE Session;
    if (!MI_IS_SESSION_IMAGE_ADDRESS(Address))
        return NULL;
    Session = MiGetCurrentMappedSession();
    if (!Session ||
        (Session->Win32kImageState != RC95_WIN32K_IMAGE_READY &&
         (Session->Win32kImageState != RC95_WIN32K_IMAGE_INITIALIZING ||
          MiSessionImageInitializer != PsGetCurrentThread())))
        return NULL;
    if (Rc95Win32kImageSpan((ULONG_PTR)Session->StagedImageBase,
                           Session->StagedImageSize, (ULONG_PTR)Address, 1))
        return Session->StagedImageBase;
    if (Rc95Win32kImageSpan((ULONG_PTR)Session->StagedFontImageBase,
                           Session->StagedFontImageSize, (ULONG_PTR)Address, 1))
        return Session->StagedFontImageBase;
    return NULL;
}

BOOLEAN
MmIsSessionWin32kCode(PVOID Address)
{
    PVOID Base = MmGetPublishedSessionWin32kBase(Address);
    PIMAGE_NT_HEADERS Nt;
    PIMAGE_SECTION_HEADER Section;
    ULONG Index;
    ULONG_PTR Rva;
    if (!Base) return FALSE;
    Nt = RtlImageNtHeader(Base);
    if (!Nt) return FALSE;
    Rva = (ULONG_PTR)Address - (ULONG_PTR)Base;
    Section = IMAGE_FIRST_SECTION(Nt);
    for (Index = 0; Index < Nt->FileHeader.NumberOfSections; ++Index, ++Section)
        if ((Section->Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
            Rva >= Section->VirtualAddress &&
            Rva - Section->VirtualAddress < max(Section->Misc.VirtualSize, Section->SizeOfRawData))
            return TRUE;
    return FALSE;
}

#if defined(_M_IX86) || defined(_M_AMD64)
static BOOLEAN
MiIsPublishedWin32kRange(PVOID Address, SIZE_T Size)
{
    ULONG_PTR Start = (ULONG_PTR)Address, End;
    ULONG_PTR Page;

    if (!Size || Size - 1 > MAXULONG_PTR - Start)
        return FALSE;
    End = Start + Size - 1;
    if (!MmIsPublishedSessionImageAddress(Address) ||
        !MmIsPublishedSessionImageAddress((PVOID)End))
        return FALSE;

    /* Check every intervening page, not merely the first and last bytes. */
    for (Page = Start & ~(ULONG_PTR)(PAGE_SIZE - 1);
         Page < (End & ~(ULONG_PTR)(PAGE_SIZE - 1));)
    {
        Page += PAGE_SIZE;
        if (!MmIsPublishedSessionImageAddress((PVOID)Page))
            return FALSE;
    }
    return TRUE;
}
#endif

NTSTATUS
MmRegisterSessionWin32kDispatch(PULONG_PTR Base, ULONG Limit, PUCHAR Number,
                               const WIN32_CALLOUTS_FPNS *Callouts)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    PMM_SESSION_SPACE Session;
    ULONG Index;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    PAGED_CODE();
    /* The image initialization caller must not hold the preparation lock. */
    KeAcquireGuardedMutex(&MiSessionImagePreparationMutex);
    Session = MiGetCurrentMappedSession();
    if (!Session || !Session->SessionId || Session->u.Flags.DeletePending ||
        !Session->PublishedWin32kBase ||
        Session->Win32kImageState != RC95_WIN32K_IMAGE_INITIALIZING ||
        MiSessionImageInitializer != PsGetCurrentThread())
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }
    if (Session->Win32kDispatchReady)
    {
        Status = STATUS_ALREADY_REGISTERED;
        goto Exit;
    }

    if (!Callouts || !Rc95Win32kValidServiceCount(Limit) ||
        !MiIsPublishedWin32kRange(Base, (SIZE_T)Limit * sizeof(*Base)) ||
        !MiIsPublishedWin32kRange(Number, Limit))
        goto Exit;

    /* Every handler and argument size must be valid before publication. */
    for (Index = 0; Index < Limit; Index++)
    {
        if (!MmIsSessionWin32kCode((PVOID)Base[Index]) ||
            (Number[Index] & (sizeof(ULONG_PTR) - 1))
#ifdef _M_AMD64
            || Number[Index] > 16 * sizeof(ULONG_PTR)
#endif
            )
            goto Exit;
    }

#define CHECK_CALLOUT(Member) \
    if ((Callouts->Member) && !MmIsSessionWin32kCode((PVOID)Callouts->Member)) goto Exit;
    RC95_WIN32K_CALLOUT_MEMBERS(CHECK_CALLOUT)
#undef CHECK_CALLOUT
#if (NTDDI_VERSION >= NTDDI_LONGHORN)
    if (Callouts->Win32DataCollectionProcedure &&
        !MmIsSessionWin32kCode((PVOID)Callouts->Win32DataCollectionProcedure))
        goto Exit;
#endif

    RtlCopyMemory(Session->Win32kServices, KeServiceDescriptorTable,
                  sizeof(Session->Win32kServices));
    Session->Win32kServices[1].Base = Base;
    Session->Win32kServices[1].Limit = Limit;
    Session->Win32kServices[1].Number = Number;
    Session->Win32kServices[1].Count = NULL;
    Session->Win32kCallouts = *Callouts;

    /* One release publication for the descriptor and all callout pointers. */
    InterlockedExchange(&Session->Win32kDispatchReady, 1);
    Status = STATUS_SUCCESS;

Exit:
    KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
    return Status;
#else
    UNREFERENCED_PARAMETER(Base);
    UNREFERENCED_PARAMETER(Limit);
    UNREFERENCED_PARAMETER(Number);
    UNREFERENCED_PARAMETER(Callouts);
    return STATUS_NOT_SUPPORTED;
#endif
}

/* Callers must remain in this session (or hold an MmAttachSession reference)
 * through the invocation. The storage is immutable until final teardown. */
BOOLEAN
MmGetSessionWin32kDispatch(PKSERVICE_TABLE_DESCRIPTOR *Services,
                          PWIN32_CALLOUTS_FPNS *Callouts)
{
    PMM_SESSION_SPACE Session = MiGetCurrentMappedSession();

    if (!Session || !Session->SessionId || Session->u.Flags.DeletePending ||
        !Rc95Win32kDispatchPublished(
            InterlockedCompareExchange(&Session->Win32kImageState, 0, 0),
            InterlockedCompareExchange(&Session->Win32kDispatchReady, 0, 0)))
        return FALSE;
    if (Services) *Services = Session->Win32kServices;
    if (Callouts) *Callouts = &Session->Win32kCallouts;
    return TRUE;
}

/* Keep the numeric session ID and its data-page identity alive while
 * a window station/desktop object bearing that ID still exists. This is
 * not an address-space attach and does not prevent normal GUI rundown. */
PVOID
MmReferenceWin32kObjectSession(VOID)
{
    PMM_SESSION_SPACE Session = MiGetCurrentMappedSession();
    if (!Session || !Session->SessionId || Session->u.Flags.DeletePending)
        return NULL;
    InterlockedIncrement(&Session->ProcessReferenceToSession);
    return Session;
}

VOID
MmDereferenceWin32kObjectSession(PVOID SessionReference)
{
    MiReleaseProcessReferenceToSessionDataPage(SessionReference);
}

PRTL_ATOM_TABLE
MmGetSessionGlobalAtomTable(VOID)
{
    PMM_SESSION_SPACE Session = MiGetCurrentMappedSession();
    /* The native leader can detach its mapping concurrently. A normal
     * session member pins the session for the duration of its atom syscall. */
    if (!Session || !Session->SessionId || Session->u.Flags.DeletePending ||
        PsGetCurrentProcess()->Vm.Flags.SessionLeader)
        return NULL;
    return ExpGetOrCreateAtomTable(&Session->GlobalAtomTable);
}

ULONG
NTAPI
MmGetSessionId(IN PEPROCESS Process)
{
    PMM_SESSION_SPACE SessionGlobal;

    /* The session leader is always session zero */
    if (Process->Vm.Flags.SessionLeader == 1) return 0;

    /* Otherwise, get the session global, and read the session ID from it */
    SessionGlobal = (PMM_SESSION_SPACE)Process->Session;
    if (!SessionGlobal) return 0;
    return SessionGlobal->SessionId;
}

ULONG
NTAPI
MmGetSessionIdEx(IN PEPROCESS Process)
{
    PMM_SESSION_SPACE SessionGlobal;

    /* The session leader is always session zero */
    if (Process->Vm.Flags.SessionLeader == 1) return 0;

    /* Otherwise, get the session global, and read the session ID from it */
    SessionGlobal = (PMM_SESSION_SPACE)Process->Session;
    if (!SessionGlobal) return -1;
    return SessionGlobal->SessionId;
}

VOID
NTAPI
MiReleaseProcessReferenceToSessionDataPage(IN PMM_SESSION_SPACE SessionGlobal)
{
    ULONG i, SessionId;
    PMMPTE PointerPte;
    PFN_NUMBER PageFrameIndex[MI_SESSION_DATA_PAGES_MAXIMUM];
    PMMPFN Pfn1;
    KIRQL OldIrql;

    /* Is there more than just this reference? If so, bail out */
    if (InterlockedDecrement(&SessionGlobal->ProcessReferenceToSession)) return;

    /* Get the session ID */
    SessionId = SessionGlobal->SessionId;
    DPRINT1("Last process in session %lu going down!!!\n", SessionId);

    /* Free the session page tables */
#ifndef _M_AMD64
    ExFreePoolWithTag(SessionGlobal->PageTables, 'tHmM');
#endif
    ASSERT(!MI_IS_PHYSICAL_ADDRESS(SessionGlobal));

    /* Capture the data page PFNs */
    PointerPte = MiAddressToPte(SessionGlobal);
    for (i = 0; i < MiSessionDataPages; i++)
    {
        PageFrameIndex[i] = PFN_FROM_PTE(PointerPte + i);
    }

    /* Release them */
    MiReleaseSystemPtes(PointerPte, MiSessionDataPages, SystemPteSpace);

    /* Mark each frame deleted and drop its reference under the PFN lock. */
    OldIrql = MiAcquirePfnLock();
    for (i = 0; i < MiSessionDataPages; i++)
    {
        /* Sanity check that the page is correct, then decrement it */
        Pfn1 = MI_PFN_ELEMENT(PageFrameIndex[i]);
        ASSERT(Pfn1->u2.ShareCount == 1);
        ASSERT(Pfn1->u3.e2.ReferenceCount == 1);
        MI_SET_PFN_DELETED(Pfn1);
#ifdef _M_AMD64
        {
            PFN_NUMBER Parent = Pfn1->u4.PteFrame;
            MiDecrementShareCount(MiGetPfnEntry(Parent), Parent);
        }
#endif
        MiDecrementShareCount(Pfn1, PageFrameIndex[i]);
    }

    /* Done playing with pages, release the lock */
    MiReleasePfnLock(OldIrql);

    /* Decrement the number of data pages */
    InterlockedDecrement(&MmSessionDataPages);

    /* Free this session ID from the session bitmap */
    KeAcquireGuardedMutex(&MiSessionIdMutex);
    ASSERT(RtlCheckBit(MiSessionIdBitmap, SessionId));
    RtlClearBit(MiSessionIdBitmap, SessionId);
    KeReleaseGuardedMutex(&MiSessionIdMutex);
}

#ifdef _M_AMD64
/* The hierarchy owns one share per table, plus one for each valid child.
 * Session metadata has a second mapping in system PTE space. The session
 * pool and executable image loader are not active yet; unexpected PTEs
 * or externally pinned PFNs force quarantine rather than unsafe reuse. */
static BOOLEAN
MiSessionTableOwned(PFN_NUMBER Frame, PFN_NUMBER Parent, ULONG Shares)
{
    PMMPFN Pfn = MiGetPfnEntry(Frame);
    return Pfn && Pfn->u3.e1.PageLocation == ActiveAndValid &&
           !Pfn->u3.e1.PrototypePte && !MI_IS_ROS_PFN(Pfn) &&
           !MI_IS_PFN_DELETED(Pfn) && !Pfn->u3.e1.ReadInProgress &&
           !Pfn->u3.e1.WriteInProgress &&
           Rc95SessionPfnAccounted(Pfn->u3.e2.ReferenceCount, Pfn->u2.ShareCount,
                                   Shares, Pfn->u4.PteFrame, Parent);
}

static BOOLEAN
MiReclaimAmd64SessionTables(PMM_SESSION_SPACE Session)
{
    PMMPTE Pxe = MiAddressToPxe(MmSessionBase);
    PMMPTE Ppe = MiAddressToPpe(MmSessionBase);
    PMMPDE First = MiAddressToPde(MmSessionBase);
    PMMPDE Last = MiAddressToPde((PUCHAR)MiSessionSpaceEnd - 1);
    PMMPDE Pde, Directory;
    PMMPTE DataStart = MiAddressToPte(MmSessionSpace);
    PMMPTE DataGlobal = MiAddressToPte(Session);
    PMMPTE Pte, Table;
    PFN_NUMBER Root, Pd, Pt, Frame;
    ULONG Index, Tables = 0, Shares;
    KIRQL OldIrql;

    if (Session->StagedImageBase || Session->StagedFontImageBase ||
        Session->PublishedWin32kBase || Session->PagedPoolStart)
        return FALSE;

    OldIrql = MiAcquirePfnLock();
    if (!Pxe->u.Hard.Valid || Pxe->u.Hard.Global ||
        Pxe->u.Hard.PageFrameNumber != Session->PageDirectory.u.Hard.PageFrameNumber ||
        !Ppe->u.Hard.Valid || Ppe->u.Hard.LargePage || Ppe->u.Hard.Global ||
        Ppe->u.Hard.PageFrameNumber != Session->SessionPageDirectoryIndex)
        goto Invalid;
    Root = PFN_FROM_PTE(Pxe);
    Pd = PFN_FROM_PTE(Ppe);

    /* Check every entry, not just the currently committed image range. */
    Table = PAGE_ALIGN(Ppe);
    for (Index = 0; Index < PTE_PER_PAGE; ++Index)
        if (Table + Index != Ppe && Table[Index].u.Long)
            goto Invalid;
    Directory = PAGE_ALIGN(First);
    for (Index = 0; Index < PTE_PER_PAGE; ++Index)
    {
        Pde = Directory + Index;
        if (!Pde->u.Long) continue;
        if (Pde < First || Pde > Last || !Pde->u.Hard.Valid ||
            Pde->u.Hard.Global || Pde->u.Hard.LargePage)
            goto Invalid;
        Pt = PFN_FROM_PTE(Pde);
        ++Tables;
        Shares = 1;
        Table = MiAddressToPte(MiPdeToAddress(Pde));
        for (Pte = Table; Pte < Table + PTE_PER_PAGE; ++Pte)
        {
            PMMPFN Pfn;
            if (!Pte->u.Long) continue;
            if (!Pte->u.Hard.Valid || Pte->u.Hard.Global)
                goto Invalid;
            Frame = PFN_FROM_PTE(Pte);
            Pfn = MiGetPfnEntry(Frame);
            if (Pte >= DataStart && Pte < DataStart + MiSessionDataPages)
            {
                PMMPTE Alias = DataGlobal + (Pte - DataStart);
                if (!Alias->u.Hard.Valid || PFN_FROM_PTE(Alias) != Frame ||
                    !MiSessionTableOwned(Frame, PFN_FROM_PTE(MiPteToPde(Alias)), 2) ||
                    Pfn->PteAddress != Alias)
                    goto Invalid;
            }
            else
            {
                /* Only private, resident, unpinned leaves are reclaimable
                 * here. Section views and staged images were removed first. */
                if (!MiSessionTableOwned(Frame, Pt, 1) ||
                    Pfn->PteAddress != Pte || Pfn->u1.WsIndex)
                    goto Invalid;
            }
            ++Shares;
        }
        if (!MiSessionTableOwned(Pt, Pd, Shares) ||
            MiGetPfnEntry(Pt)->PteAddress != (PMMPTE)Pde)
            goto Invalid;
    }
    if (!MiSessionTableOwned(Pd, Root, Tables + 1) ||
        MiGetPfnEntry(Pd)->PteAddress != Ppe ||
        !MiSessionTableOwned(Root, 0, 2) ||
        MiGetPfnEntry(Root)->PteAddress != Pxe)
        goto Invalid;

    for (Index = 0; Index < MiSessionDataPages; ++Index)
    {
        Pte = DataStart + Index;
        if (!MiPteToPde(Pte)->u.Hard.Valid || !Pte->u.Hard.Valid ||
            !DataGlobal[Index].u.Hard.Valid ||
            PFN_FROM_PTE(Pte) != PFN_FROM_PTE(DataGlobal + Index))
            goto Invalid;
    }

    /* Preflight passed. Reclaim leaves in bounded batches, invalidating
     * translations before each frame can be returned to the free list. */
    for (Pde = First; Pde <= Last; ++Pde)
    {
        if (!Pde->u.Long) continue;
        Pt = PFN_FROM_PTE(Pde);
        Table = MiAddressToPte(MiPdeToAddress(Pde));
        for (Index = 0; Index < PTE_PER_PAGE; Index += 32)
        {
            MMPTE Old[32];
            ULONG Slot;
            BOOLEAN Valid = FALSE;
            for (Slot = 0; Slot < RTL_NUMBER_OF(Old); ++Slot)
            {
                Old[Slot].u.Long = InterlockedExchangePte(Table + Index + Slot, 0);
                if (Old[Slot].u.Long) Valid = TRUE;
            }
            if (!Valid) continue;
            KeFlushEntireTb(TRUE, TRUE);
            for (Slot = 0; Slot < RTL_NUMBER_OF(Old); ++Slot)
            {
                PMMPFN Pfn;
                if (!Old[Slot].u.Long) continue;
                Pte = Table + Index + Slot;
                Frame = PFN_FROM_PTE(&Old[Slot]);
                Pfn = MiGetPfnEntry(Frame);
                if (Pte < DataStart || Pte >= DataStart + MiSessionDataPages)
                    MI_SET_PFN_DELETED(Pfn);
                MiDecrementShareCount(Pfn, Frame);
                MiDecrementShareCount(MiGetPfnEntry(Pt), Pt);
            }
        }
        InterlockedExchangePte(Pde, 0);
        KeFlushEntireTb(TRUE, TRUE);
        MI_SET_PFN_DELETED(MiGetPfnEntry(Pt));
        MiDecrementShareCount(MiGetPfnEntry(Pt), Pt);
        MiDecrementShareCount(MiGetPfnEntry(Pd), Pd);
    }
    InterlockedExchangePte(Ppe, 0);
    InterlockedExchangePte(Pxe, 0);
    KeFlushEntireTb(TRUE, TRUE);
    MI_SET_PFN_DELETED(MiGetPfnEntry(Pd));
    MiDecrementShareCount(MiGetPfnEntry(Pd), Pd);
    MiDecrementShareCount(MiGetPfnEntry(Root), Root);
    MI_SET_PFN_DELETED(MiGetPfnEntry(Root));
    MiDecrementShareCount(MiGetPfnEntry(Root), Root);
    MiReleasePfnLock(OldIrql);

    Session->PageDirectory.u.Long = 0;
    Session->SessionPageDirectoryIndex = 0;
    Session->NonPageablePages = MiSessionDataPages;
    Session->CommittedPages = MiSessionDataPages;
    return TRUE;

Invalid:
    MiReleasePfnLock(OldIrql);
    return FALSE;
}
#endif

VOID
NTAPI
MiDereferenceSessionFinal(VOID)
{
    PMM_SESSION_SPACE SessionGlobal;
    KIRQL OldIrql;

    /* Get the pointer to the global session address */
    SessionGlobal = MmSessionSpace->GlobalVirtualAddress;

    /* Acquire the expansion lock */
    OldIrql = MiAcquireExpansionLock();

    /* Set delete pending flag, so that processes can no longer attach to this
       session and the last process that detaches sets the AttachEvent */
    ASSERT(SessionGlobal->u.Flags.DeletePending == 0);
    SessionGlobal->u.Flags.DeletePending = 1;

    /* Check if we have any attached processes */
    if (SessionGlobal->AttachCount)
    {
        /* Initialize the event (it's not in use yet!) */
        KeInitializeEvent(&SessionGlobal->AttachEvent, NotificationEvent, FALSE);

        /* Release the expansion lock for the wait */
        MiReleaseExpansionLock(OldIrql);

        /* Wait for the event to be set due to the last process detach */
        KeWaitForSingleObject(&SessionGlobal->AttachEvent, WrVirtualMemory, 0, 0, 0);

        /* Reacquire the expansion lock */
        OldIrql = MiAcquireExpansionLock();

        /* Makes sure we still have the delete flag and no attached processes */
        ASSERT(MmSessionSpace->u.Flags.DeletePending == 1);
        ASSERT(MmSessionSpace->AttachCount == 0);
    }

    /* Check if the session is in the workingset expansion list */
    if (SessionGlobal->Vm.WorkingSetExpansionLinks.Flink != NULL)
    {
        /* Remove the session from the list and zero the list entry */
        RemoveEntryList(&SessionGlobal->Vm.WorkingSetExpansionLinks);
        SessionGlobal->Vm.WorkingSetExpansionLinks.Flink = 0;
    }

    /* Check if the session is in the workingset list */
    if (SessionGlobal->WsListEntry.Flink)
    {
        /* Remove the session from the list and zero the list entry */
        RemoveEntryList(&SessionGlobal->WsListEntry);
        SessionGlobal->WsListEntry.Flink = NULL;
    }

    /* Release the expansion lock */
    MiReleaseExpansionLock(OldIrql);

    /* No processes or attaches remain. Withdraw both dispatch routes before
     * handing the still-mapped session to the image teardown callback. */
    InterlockedExchange(&SessionGlobal->Win32kDispatchReady, 0);

    /* Check for a win32k unload routine */
    if (SessionGlobal->Win32KDriverUnload)
    {
        /* Call it */
        SessionGlobal->Win32KDriverUnload(SessionGlobal->SessionWin32kDriver);
    }

    if (SessionGlobal->GlobalAtomTable)
    {
        RtlDestroyAtomTable(SessionGlobal->GlobalAtomTable);
        SessionGlobal->GlobalAtomTable = NULL;
    }
    RtlZeroMemory(&SessionGlobal->Win32kCallouts, sizeof(SessionGlobal->Win32kCallouts));
    RtlZeroMemory(SessionGlobal->Win32kServices, sizeof(SessionGlobal->Win32kServices));

    if (SessionGlobal->SessionWin32kDriver)
    {
        ExFreePoolWithTag(SessionGlobal->SessionWin32kDriver, 'dWcR');
        SessionGlobal->SessionWin32kDriver = NULL;
    }
    SessionGlobal->PublishedWin32kBase = NULL;
    SessionGlobal->PublishedWin32kSize = 0;
    /* Release private backing before the last session mapping goes away. */
    MiReleaseStagedSessionImage();
#ifdef _M_AMD64
    MiDestroySessionViewMap(&SessionGlobal->Session);
#endif
}


VOID
NTAPI
MiDereferenceSession(VOID)
{
    PMM_SESSION_SPACE SessionGlobal;
    PEPROCESS Process;
    ULONG SessionId;
#ifndef _M_AMD64
    ULONG ReferenceCount;
#endif

    /* Sanity checks */
    ASSERT(PsGetCurrentProcess()->ProcessInSession ||
           ((MmSessionSpace->u.Flags.Initialized == 0) &&
            (PsGetCurrentProcess()->Vm.Flags.SessionLeader == 1) &&
            (MmSessionSpace->ReferenceCount == 1)));

    /* The session bit must be set */
    SessionId = MmSessionSpace->SessionId;
    ASSERT(RtlCheckBit(MiSessionIdBitmap, SessionId));

    /* Get the current process */
    Process = PsGetCurrentProcess();

#ifdef _M_AMD64
    /* Preparation mutex serializes root inheritance and member release.
     * Other processes must have cleared their PXEs and completed their
     * shootdowns before the final member can free the shared hierarchy. */
    SessionGlobal = MmSessionSpace->GlobalVirtualAddress;
    if (Process->Vm.Flags.SessionLeader)
        InterlockedExchange(&MiLeaderMappedSessionId, -1);
    if (SessionGlobal->ReferenceCount == 1)
    {
        InterlockedDecrement(&SessionGlobal->ResidentProcessCount);
        InterlockedDecrement(&SessionGlobal->ReferenceCount);
        MiDereferenceSessionFinal();
        if (!MiReclaimAmd64SessionTables(SessionGlobal))
        {
            DPRINT1("Session %lu: unexpected PFN or PTE ownership; retaining hierarchy\n",
                    SessionId);
            InterlockedIncrement(&SessionGlobal->ProcessReferenceToSession);
        }
    }

    RtlInterlockedClearBits(&Process->Flags, PSF_PROCESS_IN_SESSION_BIT);
    if (MiAddressToPxe(MmSessionBase)->u.Long)
    {
        InterlockedExchangePte(MiAddressToPxe(MmSessionBase), 0);
        KeFlushEntireTb(TRUE, TRUE);
    }
    if (SessionGlobal->ReferenceCount)
    {
        InterlockedDecrement(&SessionGlobal->ResidentProcessCount);
        InterlockedDecrement(&SessionGlobal->ReferenceCount);
    }
    if (Process->Vm.Flags.SessionLeader)
        MiReleaseProcessReferenceToSessionDataPage(SessionGlobal);
    return;
#else
    /* Decrement the process count */
    InterlockedDecrement(&MmSessionSpace->ResidentProcessCount);

    /* Decrement the reference count and check if was the last reference */
    ReferenceCount = InterlockedDecrement(&MmSessionSpace->ReferenceCount);
    if (ReferenceCount == 0)
    {
        /* Keep the session mapped until its teardown callback has run. */
        MiDereferenceSessionFinal();
#if !defined(_M_IX86)
        RtlInterlockedClearBits(&Process->Flags, PSF_PROCESS_IN_SESSION_BIT);
        return;
#endif
    }

    /* Check if this is the session leader */
    if (Process->Vm.Flags.SessionLeader)
    {
        /* Get the global session address before we kill the session mapping */
        SessionGlobal = MmSessionSpace->GlobalVirtualAddress;

        /* Delete all session PDEs and flush the TB */
#if defined(_M_IX86)
        /* Clear PDEs, not one entry for every 4K page. The latter
         * would overwrite unrelated kernel mappings. */
        RtlZeroMemory(MiAddressToPde(MmSessionBase),
                      (MiAddressToPde((PUCHAR)MiSessionSpaceEnd - 1) -
                       MiAddressToPde(MmSessionBase) + 1) * sizeof(MMPDE));
        KeFlushEntireTb(TRUE, TRUE);
#else
        /* The other architecture session hierarchies are not detachable yet. */
        KeFlushEntireTb(FALSE, FALSE);
#endif

        /* Clean up the references here. */
        ASSERT(Process->Session == NULL);
        MiReleaseProcessReferenceToSessionDataPage(SessionGlobal);
    }

    /* Reset the current process' session flag */
    RtlInterlockedClearBits(&Process->Flags, PSF_PROCESS_IN_SESSION_BIT);
#endif
}

VOID
NTAPI
MiSessionRemoveProcess(VOID)
{
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    KIRQL OldIrql;

    /* If the process isn't already in a session, or if it's the leader... */
    if (!(CurrentProcess->Flags & PSF_PROCESS_IN_SESSION_BIT)
#ifndef _M_AMD64
        || CurrentProcess->Vm.Flags.SessionLeader
#endif
        )
    {
        /* Then there's nothing to do */
        return;
    }

#ifdef _M_AMD64
    /* MmAttachSession pins the target process's rundown until detach.
     * Drain those operations BEFORE clearing a process's own PML4 slot.
     * Do not hold the session mutex while waiting for a caller to detach. */
    ExWaitForRundownProtectionRelease(&CurrentProcess->RundownProtect);
    KeAcquireGuardedMutex(&MiSessionImagePreparationMutex);
    if (!CurrentProcess->ProcessInSession)
    {
        KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
        return;
    }
    if (CurrentProcess->Vm.Flags.SessionLeader)
    {
        MiDereferenceSession();
        KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
        return;
    }
#endif

    /* Sanity check */
    ASSERT(MmIsAddressValid(MmSessionSpace) == TRUE);

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    /* Remove the process from the list */
    RemoveEntryList(&CurrentProcess->SessionProcessLinks);

    /* Release the lock again */
    MiReleaseExpansionLock(OldIrql);

    /* Dereference the session */
    MiDereferenceSession();
#ifdef _M_AMD64
    KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
#endif
}

VOID
NTAPI
MiSessionAddProcess(IN PEPROCESS NewProcess)
{
    PMM_SESSION_SPACE SessionGlobal;
    KIRQL OldIrql;

    /* The current process must already be in a session */
    if (!(PsGetCurrentProcess()->Flags & PSF_PROCESS_IN_SESSION_BIT)) return;

    /* Sanity check */
    ASSERT(MmIsAddressValid(MmSessionSpace) == TRUE);

    /* Get the global session */
    SessionGlobal = MmSessionSpace->GlobalVirtualAddress;

    /* Increment counters */
    InterlockedIncrement((PLONG)&SessionGlobal->ReferenceCount);
    InterlockedIncrement(&SessionGlobal->ResidentProcessCount);
    InterlockedIncrement(&SessionGlobal->ProcessReferenceToSession);

    /* Set the session pointer */
    ASSERT(NewProcess->Session == NULL);
    NewProcess->Session = SessionGlobal;

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    /* Insert it into the process list */
    InsertTailList(&SessionGlobal->ProcessList, &NewProcess->SessionProcessLinks);

    /* Release the lock again */
    MiReleaseExpansionLock(OldIrql);

    /* Set the flag */
    PspSetProcessFlag(NewProcess, PSF_PROCESS_IN_SESSION_BIT);
}

NTSTATUS
NTAPI
MiSessionInitializeWorkingSetList(VOID)
{
    KIRQL OldIrql;
    PMMPTE PointerPte;
    PMMPDE PointerPde;
    MMPTE TempPte;
    MMPDE TempPde;
    ULONG Color;
#ifndef _M_AMD64
    ULONG Index;
#endif
    PFN_NUMBER PageFrameIndex;
    PMM_SESSION_SPACE SessionGlobal;
    BOOLEAN AllocatedPageTable;
    PMMWSL WorkingSetList;

    /* Get pointers to session global and the session working set list */
    SessionGlobal = MmSessionSpace->GlobalVirtualAddress;
    WorkingSetList = (PMMWSL)MiSessionSpaceWs;

    /* Fill out the two pointers */
    MmSessionSpace->Vm.VmWorkingSetList = WorkingSetList;
    MmSessionSpace->Wsle = (PMMWSLE)((&WorkingSetList->VadBitMapHint) + 1);

    /* Get the PDE for the working set, and check if it's already allocated */
    PointerPde = MiAddressToPde(WorkingSetList);
    if (PointerPde->u.Hard.Valid == 1)
    {
        /* Nope, we'll have to do it */
#ifndef _M_ARM
        ASSERT(PointerPde->u.Hard.Global == 0);
#endif
        AllocatedPageTable = FALSE;
    }
    else
    {
        /* Yep, that makes our job easier */
        AllocatedPageTable = TRUE;
    }

    /* Get the PTE for the working set */
    PointerPte = MiAddressToPte(WorkingSetList);

    /* Initialize the working set lock, and lock the PFN database */
    ExInitializePushLock(&SessionGlobal->Vm.WorkingSetMutex);
    //MmLockPageableSectionByHandle(ExPageLockHandle);
    OldIrql = MiAcquirePfnLock();

#ifdef _M_AMD64
    if (MmAvailablePages < 34 ||
        MmZeroedPageListHead.Total + MmFreePageListHead.Total < 1 + (AllocatedPageTable != FALSE))
    {
        MiReleasePfnLock(OldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
#endif

    /* Check if we need a page table */
    if (AllocatedPageTable != FALSE)
    {
        /* Get a zeroed colored zero page */
        MI_SET_USAGE(MI_USAGE_INIT_MEMORY);
        Color = MI_GET_NEXT_COLOR();
#ifdef _M_AMD64
        PageFrameIndex = MiRemoveZeroPage(Color);
#else
        PageFrameIndex = MiRemoveZeroPageSafe(Color);
        if (!PageFrameIndex)
        {
            /* No zero pages, grab a free one */
            PageFrameIndex = MiRemoveAnyPage(Color);

            /* Zero it outside the PFN lock */
            MiReleasePfnLock(OldIrql);
            MiZeroPhysicalPage(PageFrameIndex);
            OldIrql = MiAcquirePfnLock();
        }
#endif

        /* Write a valid PDE for it */
        TempPde = ValidKernelPdeLocal;
        TempPde.u.Hard.PageFrameNumber = PageFrameIndex;
        MI_WRITE_VALID_PDE(PointerPde, TempPde);

        /* Add this into the list */
#ifndef _M_AMD64
#ifdef _X86PAE_
        Index = MiAddressToPde(WorkingSetList) - MiAddressToPde(MmSessionBase);
#else
        Index = ((ULONG_PTR)WorkingSetList - (ULONG_PTR)MmSessionBase) >> 22;
#endif
        MmSessionSpace->PageTables[Index] = TempPde;
#endif
        /* Initialize the page directory page, and now zero the working set list itself */
        MiInitializePfnForOtherProcess(PageFrameIndex,
                                       PointerPde,
                                       MmSessionSpace->SessionPageDirectoryIndex);
        KeZeroPages(PointerPte, PAGE_SIZE);
    }

    /* Get a zeroed colored zero page */
    MI_SET_USAGE(MI_USAGE_INIT_MEMORY);
    Color = MI_GET_NEXT_COLOR();
#ifdef _M_AMD64
    PageFrameIndex = MiRemoveZeroPage(Color);
#else
    PageFrameIndex = MiRemoveZeroPageSafe(Color);
    if (!PageFrameIndex)
    {
        /* No zero pages, grab a free one */
        PageFrameIndex = MiRemoveAnyPage(Color);

        /* Zero it outside the PFN lock */
        MiReleasePfnLock(OldIrql);
        MiZeroPhysicalPage(PageFrameIndex);
        OldIrql = MiAcquirePfnLock();
    }
#endif

    /* Write a valid PTE for it */
    TempPte = ValidKernelPteLocal;
    MI_MAKE_DIRTY_PAGE(&TempPte);
    TempPte.u.Hard.PageFrameNumber = PageFrameIndex;

    /* Initialize the working set list page */
    MiInitializePfnAndMakePteValid(PageFrameIndex, PointerPte, TempPte);

    /* Now we can release the PFN database lock */
    MiReleasePfnLock(OldIrql);
#ifdef _M_AMD64
    InterlockedExchangeAddSizeT(&SessionGlobal->NonPageablePages, 1 + (AllocatedPageTable != FALSE));
    InterlockedExchangeAddSizeT(&SessionGlobal->CommittedPages, 1 + (AllocatedPageTable != FALSE));
#endif

    /* Fill out the working set structure */
    MmSessionSpace->Vm.Flags.SessionSpace = 1;
    MmSessionSpace->Vm.MinimumWorkingSetSize = 20;
    MmSessionSpace->Vm.MaximumWorkingSetSize = 384;
    WorkingSetList->LastEntry = 20;
    WorkingSetList->HashTable = NULL;
    WorkingSetList->HashTableSize = 0;
    WorkingSetList->Wsle = MmSessionSpace->Wsle;

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    /* Handle list insertions */
    ASSERT(SessionGlobal->WsListEntry.Flink == NULL);
    ASSERT(SessionGlobal->WsListEntry.Blink == NULL);
    InsertTailList(&MiSessionWsList, &SessionGlobal->WsListEntry);

    ASSERT(SessionGlobal->Vm.WorkingSetExpansionLinks.Flink == NULL);
    ASSERT(SessionGlobal->Vm.WorkingSetExpansionLinks.Blink == NULL);
    InsertTailList(&MmWorkingSetExpansionHead,
                   &SessionGlobal->Vm.WorkingSetExpansionLinks);

    /* Release the lock again */
    MiReleaseExpansionLock(OldIrql);

    /* All done, return */
    //MmUnlockPageableImageSection(ExPageLockHandle);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
MiSessionCreateInternal(OUT PULONG SessionId)
{
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG NewFlags, Flags, i, Color;
#if (_MI_PAGING_LEVELS < 3)
    ULONG Size;
#endif // (_MI_PAGING_LEVELS < 3)
    PMMPDE PageTables = NULL;
    KIRQL OldIrql;
    PMMPTE PointerPte, SessionPte;
    PMMPDE PointerPde;
    PMM_SESSION_SPACE SessionGlobal;
    MMPTE TempPte;
    MMPDE TempPde;
    MMSESSION ViewMap;
    PFN_NUMBER SessionPageDirIndex;
#ifdef _M_AMD64
    PFN_NUMBER RootFrame, DirectoryFrame;
    PMMPTE PointerPxe, PointerPpe;
#endif
    PFN_NUMBER TagPage[MI_SESSION_TAG_PAGES_MAXIMUM];
    PFN_NUMBER DataPage[MI_SESSION_DATA_PAGES_MAXIMUM];

#ifdef _M_AMD64
    /* Never overwrite a boot or stale per-process PML4 entry. */
    PointerPxe = MiAddressToPxe(MmSessionBase);
    if (PointerPxe->u.Long)
        return STATUS_CONFLICTING_ADDRESSES;
#endif
    /* A stale or unsupported session hierarchy must not be overwritten. */
    if (MmIsAddressValid(MmSessionSpace))
        return STATUS_ALREADY_COMMITTED;

    /* Loop so we can set the session-is-creating flag */
    Flags = Process->Flags;
    while (TRUE)
    {
        /* Check if it's already set */
        if (Flags & PSF_SESSION_CREATION_UNDERWAY_BIT)
        {
            /* Bail out */
            DPRINT1("Lost session race\n");
            return STATUS_ALREADY_COMMITTED;
        }

        /* Now try to set it */
        NewFlags = InterlockedCompareExchange((PLONG)&Process->Flags,
                                              Flags | PSF_SESSION_CREATION_UNDERWAY_BIT,
                                              Flags);
        if (NewFlags == Flags) break;

        /* It changed, try again */
        Flags = NewFlags;
    }

    /* Now we should own the flag */
    ASSERT(Process->Flags & PSF_SESSION_CREATION_UNDERWAY_BIT);

#if (_MI_PAGING_LEVELS < 3)
    /*
     * Session space covers everything from 0xA0000000 to 0xC0000000.
     * Allocate enough page tables to describe the entire region
     */
    Size = (0x20000000 / PDE_MAPPED_VA) * sizeof(MMPTE);
    PageTables = ExAllocatePoolWithTag(NonPagedPool, Size, 'tHmM');
    if (!PageTables)
    {
        PspClearProcessFlag(Process, PSF_SESSION_CREATION_UNDERWAY_BIT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(PageTables, Size);
#endif // (_MI_PAGING_LEVELS < 3)

    /* Lock the session ID creation mutex */
    KeAcquireGuardedMutex(&MiSessionIdMutex);

    /* Allocate a new Session ID */
    *SessionId = RtlFindClearBitsAndSet(MiSessionIdBitmap, 1, 0);
    if (*SessionId == 0xFFFFFFFF)
    {
        /* We ran out of session IDs, we should expand */
        DPRINT1("Too many sessions created. Expansion not yet supported\n");
        KeReleaseGuardedMutex(&MiSessionIdMutex);
        PspClearProcessFlag(Process, PSF_SESSION_CREATION_UNDERWAY_BIT);
#if (_MI_PAGING_LEVELS < 3)
        ExFreePoolWithTag(PageTables, 'tHmM');
#endif // (_MI_PAGING_LEVELS < 3)
        return STATUS_NO_MEMORY;
    }

    /* Unlock the session ID creation mutex */
    KeReleaseGuardedMutex(&MiSessionIdMutex);

    /* Allocate all fallible bookkeeping before publishing page tables. */
    SessionPte = MiReserveSystemPtes(MiSessionDataPages, SystemPteSpace);
    if (!SessionPte)
        goto FailId;
    RtlZeroMemory(&ViewMap, sizeof(ViewMap));
    if (!MiInitializeSystemSpaceMap(&ViewMap))
        goto FailPtes;

    OldIrql = MiAcquirePfnLock();
#ifdef _M_AMD64
    if (MmAvailablePages < MiSessionCreateCharge + 34 ||
        MmZeroedPageListHead.Total + MmFreePageListHead.Total < MiSessionCreateCharge + 2)
    {
        MiReleasePfnLock(OldIrql);
        ExFreePoolWithTag(ViewMap.SystemSpaceBitMap, TAG_MM);
        ExFreePoolWithTag(ViewMap.SystemSpaceViewTable, TAG_MM);
        goto FailPtes;
    }
    RootFrame = MiRemoveZeroPage(MI_GET_NEXT_COLOR());
    DirectoryFrame = MiRemoveZeroPage(MI_GET_NEXT_COLOR());
    TempPde = ValidKernelPdeLocal;
    TempPde.u.Hard.PageFrameNumber = RootFrame;
    MI_WRITE_VALID_PDE(PointerPxe, TempPde);
    MiInitializePfnForOtherProcess(RootFrame, PointerPxe, 0);

    PointerPpe = MiAddressToPpe(MmSessionBase);
    TempPde.u.Hard.PageFrameNumber = DirectoryFrame;
    MI_WRITE_VALID_PDE(PointerPpe, TempPde);
    MiInitializePfnForOtherProcess(DirectoryFrame, PointerPpe, RootFrame);
#endif

    /* Loop the global PTEs */
    TempPte = ValidKernelPte;
    for (i = 0; i < MiSessionDataPages; i++)
    {
        /* Get a zeroed colored zero page */
        MI_SET_USAGE(MI_USAGE_INIT_MEMORY);
        Color = MI_GET_NEXT_COLOR();

#ifdef _M_AMD64
        DataPage[i] = MiRemoveZeroPage(Color);
#else
        DataPage[i] = MiRemoveZeroPageSafe(Color);
        if (!DataPage[i])
        {
            /* No zero pages, grab a free one */
            DataPage[i] = MiRemoveAnyPage(Color);

            /* Zero it outside the PFN lock */
            MiReleasePfnLock(OldIrql);
            MiZeroPhysicalPage(DataPage[i]);
            OldIrql = MiAcquirePfnLock();
        }
#endif

        /* Fill the PTE out */
        TempPte.u.Hard.PageFrameNumber = DataPage[i];
#ifdef _M_AMD64
        MiInitializePfnAndMakePteValid(DataPage[i], SessionPte + i, TempPte);
#else
        MI_WRITE_VALID_PTE(SessionPte + i, TempPte);
#endif
    }

    /* Set the pointer to global space */
    SessionGlobal = MiPteToAddress(SessionPte);

    /* Get a zeroed colored zero page */
    MI_SET_USAGE(MI_USAGE_INIT_MEMORY);
    Color = MI_GET_NEXT_COLOR();

#ifdef _M_AMD64
        SessionPageDirIndex = MiRemoveZeroPage(Color);
#else
        SessionPageDirIndex = MiRemoveZeroPageSafe(Color);
    if (!SessionPageDirIndex)
    {
        /* No zero pages, grab a free one */
        SessionPageDirIndex = MiRemoveAnyPage(Color);

        /* Zero it outside the PFN lock */
        MiReleasePfnLock(OldIrql);
        MiZeroPhysicalPage(SessionPageDirIndex);
        OldIrql = MiAcquirePfnLock();
    }
#endif

    /* Fill the PTE out */
    TempPde = ValidKernelPdeLocal;
    TempPde.u.Hard.PageFrameNumber = SessionPageDirIndex;

    /* Setup, allocate, fill out the MmSessionSpace PTE */
    PointerPde = MiAddressToPde(MmSessionSpace);
    ASSERT(PointerPde->u.Long == 0);
    MI_WRITE_VALID_PDE(PointerPde, TempPde);
    MiInitializePfnForOtherProcess(SessionPageDirIndex,
                                   PointerPde,
#ifdef _M_AMD64
                                   DirectoryFrame);
#else
                                   SessionPageDirIndex);
#endif
    ASSERT(MI_PFN_ELEMENT(SessionPageDirIndex)->u1.WsIndex == 0);

     /* Loop all the local PTEs for it */
    TempPte = ValidKernelPteLocal;
    PointerPte = MiAddressToPte(MmSessionSpace);
    for (i = 0; i < MiSessionDataPages; i++)
    {
        /* And fill them out */
        TempPte.u.Hard.PageFrameNumber = DataPage[i];
#ifdef _M_AMD64
        /* The global alias owns the PFN entry; this local alias adds a share. */
        MI_WRITE_VALID_PTE(PointerPte + i, TempPte);
        MI_PFN_ELEMENT(DataPage[i])->u2.ShareCount++;
        MI_PFN_ELEMENT(SessionPageDirIndex)->u2.ShareCount++;
#else
        MiInitializePfnAndMakePteValid(DataPage[i], PointerPte + i, TempPte);
#endif
        ASSERT(MI_PFN_ELEMENT(DataPage[i])->u1.WsIndex == 0);
    }

     /* Finally loop all of the session pool tag pages */
    for (i = 0; i < MiSessionTagPages; i++)
    {
        /* Grab a zeroed colored page */
        MI_SET_USAGE(MI_USAGE_INIT_MEMORY);
        Color = MI_GET_NEXT_COLOR();

#ifdef _M_AMD64
        TagPage[i] = MiRemoveZeroPage(Color);
#else
        TagPage[i] = MiRemoveZeroPageSafe(Color);
        if (!TagPage[i])
        {
            /* No zero pages, grab a free one */
            TagPage[i] = MiRemoveAnyPage(Color);

            /* Zero it outside the PFN lock */
            MiReleasePfnLock(OldIrql);
            MiZeroPhysicalPage(TagPage[i]);
            OldIrql = MiAcquirePfnLock();
        }
#endif

        /* Fill the PTE out */
        TempPte.u.Hard.PageFrameNumber = TagPage[i];
        MiInitializePfnAndMakePteValid(TagPage[i],
                                       PointerPte + MiSessionDataPages + i,
                                       TempPte);
    }

    /* PTEs have been setup, release the PFN lock */
    MiReleasePfnLock(OldIrql);

    /* Fill out the session space structure now */
    MmSessionSpace->GlobalVirtualAddress = SessionGlobal;
    MmSessionSpace->ReferenceCount = 1;
    MmSessionSpace->ResidentProcessCount = 1;
    MmSessionSpace->u.LongFlags = 0;
    MmSessionSpace->SessionId = *SessionId;
    MmSessionSpace->LocaleId = PsDefaultSystemLocaleId;
#ifdef _M_AMD64
    MmSessionSpace->SessionPageDirectoryIndex = DirectoryFrame;
    MmSessionSpace->PageDirectory = *PointerPxe;
#else
    MmSessionSpace->SessionPageDirectoryIndex = SessionPageDirIndex;
#endif
    MmSessionSpace->Color = Color;
    MmSessionSpace->NonPageablePages = MiSessionCreateCharge;
    MmSessionSpace->CommittedPages = MiSessionCreateCharge;
#ifndef _M_AMD64
    MmSessionSpace->PageTables = PageTables;
    MmSessionSpace->PageTables[PointerPde - MiAddressToPde(MmSessionBase)] = *PointerPde;
#endif
    InitializeListHead(&MmSessionSpace->ImageList);

    DPRINT1("Session %lu is ready to go: 0x%p 0x%p, %lx 0x%p\n",
            *SessionId, MmSessionSpace, SessionGlobal, SessionPageDirIndex, PageTables);

    /* Move the preallocated system view map into its permanent global alias. */
    SessionGlobal->Session = ViewMap;
    SessionGlobal->Session.SystemSpaceViewLockPointer =
        &SessionGlobal->Session.SystemSpaceViewLock;
    KeInitializeGuardedMutex(SessionGlobal->Session.SystemSpaceViewLockPointer);

    /* Initialize the process list, make sure the workign set list is empty */
    ASSERT(SessionGlobal->WsListEntry.Flink == NULL);
    ASSERT(SessionGlobal->WsListEntry.Blink == NULL);
    InitializeListHead(&SessionGlobal->ProcessList);

    /* We're done, clear the flag */
    ASSERT(Process->Flags & PSF_SESSION_CREATION_UNDERWAY_BIT);
    PspClearProcessFlag(Process, PSF_SESSION_CREATION_UNDERWAY_BIT);

    /* Insert the process into the session  */
    ASSERT(Process->Session == NULL);
    ASSERT(SessionGlobal->ProcessReferenceToSession == 0);
    SessionGlobal->ProcessReferenceToSession = 1;

    /* We're done */
    InterlockedIncrement(&MmSessionDataPages);
    return STATUS_SUCCESS;

FailPtes:
    MiReleaseSystemPtes(SessionPte, MiSessionDataPages, SystemPteSpace);
FailId:
    KeAcquireGuardedMutex(&MiSessionIdMutex);
    RtlClearBit(MiSessionIdBitmap, *SessionId);
    KeReleaseGuardedMutex(&MiSessionIdMutex);
#if (_MI_PAGING_LEVELS < 3)
    ExFreePoolWithTag(PageTables, 'tHmM');
#endif
    PspClearProcessFlag(Process, PSF_SESSION_CREATION_UNDERWAY_BIT);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
NTAPI
MmSessionCreate(OUT PULONG SessionId)
{
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG SessionLeaderExists;
    BOOLEAN NewLeader = FALSE;
    NTSTATUS Status;

    /* Serializes leader admission, root creation and child inheritance on
     * both supported architectures. Recheck under the same mutex as detach. */
    KeAcquireGuardedMutex(&MiSessionImagePreparationMutex);

    /* Fail if the process is already in a session */
    if (Process->Flags & PSF_PROCESS_IN_SESSION_BIT)
    {
        DPRINT1("Process already in session\n");
        KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
        return STATUS_ALREADY_COMMITTED;
    }

    /* Check if the process is already the session leader */
    if (!Process->Vm.Flags.SessionLeader)
    {
        /* Atomically set it as the leader */
        SessionLeaderExists = InterlockedCompareExchange(&MiSessionLeaderExists, 1, 0);
        if (SessionLeaderExists)
        {
            DPRINT1("Session leader race\n");
            KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
            return STATUS_INVALID_SYSTEM_SERVICE;
        }

        /* Do the work required to upgrade him */
        MiSessionLeader(Process);
        NewLeader = TRUE;
    }

    KeEnterCriticalRegion();
    Status = MiSessionCreateInternal(SessionId);
    if (!NT_SUCCESS(Status))
    {
        if (NewLeader)
        {
            KIRQL OldIrql = MiAcquireExpansionLock();
            Process->Vm.Flags.SessionLeader = FALSE;
            MiReleaseExpansionLock(OldIrql);
            InterlockedExchange(&MiSessionLeaderExists, 0);
        }
        KeLeaveCriticalRegion();
        KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
        return Status;
    }

    /* Set up the session working set */
    Status = MiSessionInitializeWorkingSetList();
    if (!NT_SUCCESS(Status))
    {
        /* Fail */
#ifdef _M_AMD64
        MiDereferenceSession();
        if (NewLeader)
        {
            KIRQL OldIrql = MiAcquireExpansionLock();
            Process->Vm.Flags.SessionLeader = FALSE;
            MiReleaseExpansionLock(OldIrql);
            InterlockedExchange(&MiSessionLeaderExists, 0);
        }
#else
        ASSERT(FALSE);
#endif
        KeLeaveCriticalRegion();
        KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
        return Status;
    }

    /* All done */
    KeLeaveCriticalRegion();

    /* Set and assert the flags, and return */
#ifdef _M_AMD64
    /* Finish publication before another leader thread can inherit this root. */
    KeFlushEntireTb(TRUE, TRUE);
#endif
    MmSessionSpace->u.Flags.Initialized = 1;
    PspSetProcessFlag(Process, PSF_PROCESS_IN_SESSION_BIT);
#ifdef _M_AMD64
    InterlockedExchange(&MiLeaderMappedSessionId, (LONG)*SessionId);
#endif
    ASSERT(MiSessionLeaderExists == 1);
    KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
    return Status;
}

NTSTATUS
NTAPI
MmSessionDelete(IN ULONG SessionId)
{
    PEPROCESS Process = PsGetCurrentProcess();
    NTSTATUS Status;

    /* Pair preparation and detach cannot race in a multithreaded SMSS. */
    KeAcquireGuardedMutex(&MiSessionImagePreparationMutex);
    if (!Process->ProcessInSession || !Process->Vm.Flags.SessionLeader)
        Status = STATUS_UNABLE_TO_FREE_VM;
    else if (MmSessionSpace->SessionId != SessionId)
        Status = STATUS_INVALID_PARAMETER;
    else if (MiSessionImageInitializer)
        Status = STATUS_DEVICE_BUSY;
#ifdef _M_AMD64
    else if (Process->Win32Process)
        Status = STATUS_DEVICE_BUSY;
#endif
    else
    {
        MiDereferenceSession();
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&MiSessionImagePreparationMutex);
    return Status;
}

_IRQL_requires_max_(APC_LEVEL)
NTSTATUS
NTAPI
MmAttachSession(
    _Inout_ PVOID SessionEntry,
    _Out_ PKAPC_STATE ApcState)
{
    PEPROCESS EntryProcess;
    PMM_SESSION_SPACE EntrySession, CurrentSession;
    PEPROCESS CurrentProcess;
    KIRQL OldIrql;

    /* The parameter is the actual process! */
    EntryProcess = SessionEntry;
    if (!EntryProcess || !ApcState) return STATUS_INVALID_PARAMETER;

    /* Sanity checks */
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    if (EntryProcess->Vm.Flags.SessionLeader)
        return STATUS_INVALID_PARAMETER;

    /* A process object reference alone does not prevent address-space exit. */
    if (!ExAcquireRundownProtection(&EntryProcess->RundownProtect))
        return STATUS_PROCESS_IS_TERMINATING;

    /* Get the current process and it's session */
    CurrentProcess = PsGetCurrentProcess();
    CurrentSession = CurrentProcess->Session;

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    EntrySession = EntryProcess->Session;
    /* Check if the session is about to be deleted */
    if (!EntrySession || !EntryProcess->ProcessInSession ||
        EntryProcess->ProcessExiting || EntryProcess->ProcessDelete ||
        EntrySession->u.Flags.DeletePending)
    {
        /* We cannot attach to it, so unlock and fail */
        MiReleaseExpansionLock(OldIrql);
        ExReleaseRundownProtection(&EntryProcess->RundownProtect);
        return STATUS_PROCESS_IS_TERMINATING;
    }

    /* Count the number of attaches */
    EntrySession->AttachCount++;

    /* we can release the lock again */
    MiReleaseExpansionLock(OldIrql);

    /* Check if we are not the session leader and we are in a session */
    if (!CurrentProcess->Vm.Flags.SessionLeader && (CurrentSession != NULL))
    {
        /* Are we already in the right session? */
        if (CurrentSession == EntrySession)
        {
            /* We are, so "attach" to the current process */
#ifndef _M_AMD64
            EntryProcess = CurrentProcess;
#endif
        }
        else
        {
            /* We are not, the session id should better not match! */
            ASSERT(CurrentSession->SessionId != EntrySession->SessionId);
        }
    }

    /* Now attach to the process that we have */
    KeStackAttachProcess(&EntryProcess->Pcb, ApcState);

    /* Success! */
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(APC_LEVEL)
VOID
NTAPI
MmDetachSession(
    _Inout_ PVOID SessionEntry,
    _In_ PKAPC_STATE ApcState)
{
    PEPROCESS EntryProcess;
    PMM_SESSION_SPACE EntrySession;
    KIRQL OldIrql;

    /* The parameter is the actual process! */
    EntryProcess = SessionEntry;
    ASSERT(EntryProcess != NULL);

    /* Sanity checks */
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    ASSERT(EntryProcess->Vm.Flags.SessionLeader == 0);

    /* Get the session from the process that was passed in */
    EntrySession = EntryProcess->Session;
    ASSERT(EntrySession != NULL);

    /* Keep the attach count and process rundown until actually detached. */
    KeUnstackDetachProcess(ApcState);

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    /* Make sure we have at least one attach and decrement the count */
    ASSERT(EntrySession->AttachCount >= 1);
    EntrySession->AttachCount--;

    if (EntrySession->u.Flags.DeletePending && !EntrySession->AttachCount)
        KeSetEvent(&EntrySession->AttachEvent, IO_NO_INCREMENT, FALSE);

    MiReleaseExpansionLock(OldIrql);
    ExReleaseRundownProtection(&EntryProcess->RundownProtect);
}

VOID
NTAPI
MmQuitNextSession(
    _Inout_ PVOID SessionEntry)
{
    PEPROCESS EntryProcess;

    /* The parameter is the actual process! */
    EntryProcess = SessionEntry;
    ASSERT(EntryProcess != NULL);

    /* Sanity checks */
    ASSERT(KeGetCurrentIrql () <= APC_LEVEL);
    ASSERT(EntryProcess->Vm.Flags.SessionLeader == 0);

    /* Get rid of the reference we took */
    ObDereferenceObject(EntryProcess);
}

PVOID
NTAPI
MmGetSessionById(
    _In_ ULONG SessionId)
{
    PLIST_ENTRY ListEntry;
    PMM_SESSION_SPACE Session;
    PEPROCESS Process = NULL;
    KIRQL OldIrql;

    /* Acquire the expansion lock while touching the session */
    OldIrql = MiAcquireExpansionLock();

    /* Loop all entries in the session ws list */
    ListEntry = MiSessionWsList.Flink;
    while (ListEntry != &MiSessionWsList)
    {
        Session = CONTAINING_RECORD(ListEntry, MM_SESSION_SPACE, WsListEntry);
        ListEntry = ListEntry->Flink;

        /* Check if this is the session we are looking for */
        if (Session->SessionId == SessionId)
        {
            /* Check if we also have a process in the process list */
            PLIST_ENTRY ProcessEntry;
            if (Session->u.Flags.DeletePending)
                break;
            for (ProcessEntry = Session->ProcessList.Flink;
                 ProcessEntry != &Session->ProcessList;
                 ProcessEntry = ProcessEntry->Flink)
            {
                PEPROCESS Candidate = CONTAINING_RECORD(ProcessEntry,
                                                        EPROCESS,
                                                        SessionProcessLinks);
                if (Candidate->ProcessExiting || Candidate->ProcessDelete ||
                    !Candidate->ProcessInSession)
                    continue;
                Process = Candidate;
                ObReferenceObject(Process);
                break;
            }
            break;
        }
    }

    /* Release the lock again */
    MiReleaseExpansionLock(OldIrql);

    return Process;
}
