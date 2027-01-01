/*
 * PROJECT:         CATV 95 Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/po/hibersup.c
 * PURPOSE:         Hibernation support
 * COPYRIGHT:       Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

#define HIBER_RANGE_TAG     'RbiH'

/* Upper bound for the nonpaged memory a (misbehaving) driver can pin here */
#define HIBER_MAX_RANGES    0x10000

typedef struct _POP_HIBER_SPAN
{
    ULONGLONG Start;    /* Byte address, inclusive */
    ULONGLONG End;      /* Byte address, exclusive */
} POP_HIBER_SPAN, *PPOP_HIBER_SPAN;

/* PRIVATE FUNCTIONS *********************************************************/

/*
 * Remember a range of physical pages. Safe up to DISPATCH_LEVEL. A range that
 * can't be remembered is dropped: for PO_MEM_DISCARD that only makes the
 * image bigger, which is always safe.
 */
static
VOID
PopHiberRecordRange(
    _Inout_ PPOP_HIBER_CONTEXT Context,
    _In_ ULONGLONG StartPage,
    _In_ ULONGLONG PageCount,
    _In_ ULONG Flags,
    _In_ ULONG PageTag)
{
    PPOP_HIBER_RANGE Range;
    PPOP_HIBER_RANGE Tail;
    KIRQL OldIrql;

    if (PageCount == 0 || StartPage > (~0ULL) - PageCount)
        return;

    Range = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Range), HIBER_RANGE_TAG);
    if (Range == NULL)
    {
        DPRINT1("PoSetHiberRange: out of memory, range %I64x dropped\n",
                StartPage);
        return;
    }

    Range->StartPage = StartPage;
    Range->PageCount = PageCount;
    Range->Flags = Flags;
    Range->PageTag = PageTag;

    KeAcquireSpinLock(Context->Lock, &OldIrql);

    /* Callers typically register runs of adjacent pages: merge them */
    if (!IsListEmpty(&Context->ClonedRanges))
    {
        Tail = CONTAINING_RECORD(Context->ClonedRanges.Blink,
                                 POP_HIBER_RANGE,
                                 Link);
        if (Tail->Flags == Flags &&
            Tail->PageTag == PageTag &&
            Tail->StartPage + Tail->PageCount == StartPage)
        {
            Tail->PageCount += PageCount;
            KeReleaseSpinLock(Context->Lock, OldIrql);
            ExFreePoolWithTag(Range, HIBER_RANGE_TAG);
            return;
        }
    }

    if (Context->ClonedRangeCount >= HIBER_MAX_RANGES)
    {
        KeReleaseSpinLock(Context->Lock, OldIrql);
        ExFreePoolWithTag(Range, HIBER_RANGE_TAG);
        DPRINT1("PoSetHiberRange: too many ranges, range %I64x dropped\n",
                StartPage);
        return;
    }

    InsertTailList(&Context->ClonedRanges, &Range->Link);
    Context->ClonedRangeCount++;
    KeReleaseSpinLock(Context->Lock, OldIrql);

    DPRINT("PoSetHiberRange: pages %I64x-%I64x flags %lx tag %lx\n",
           StartPage,
           StartPage + PageCount,
           Flags,
           PageTag);
}

/*
 * Forget all ranges. Ranges are only meaningful for the hibernation that
 * follows their registration.
 */
VOID
NTAPI
PopHiberFreeRanges(
    _Inout_ PPOP_HIBER_CONTEXT Context)
{
    LIST_ENTRY Local;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    if (Context == NULL || Context->Lock == NULL)
        return;

    InitializeListHead(&Local);

    KeAcquireSpinLock(Context->Lock, &OldIrql);
    while (!IsListEmpty(&Context->ClonedRanges))
    {
        Entry = RemoveHeadList(&Context->ClonedRanges);
        InsertTailList(&Local, Entry);
    }
    Context->ClonedRangeCount = 0;
    KeReleaseSpinLock(Context->Lock, OldIrql);

    while (!IsListEmpty(&Local))
    {
        Entry = RemoveHeadList(&Local);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, POP_HIBER_RANGE, Link),
                          HIBER_RANGE_TAG);
    }
}

/*
 * Remove the PO_MEM_DISCARD ranges from a list of physical memory ranges
 * (the list is terminated by an entry with NumberOfBytes == 0, as returned
 * by MmGetPhysicalMemoryRanges). On success *Ranges is replaced by a new list
 * and the old one is freed; on failure *Ranges is left alone.
 */
NTSTATUS
NTAPI
PopHiberExcludeDiscardRanges(
    _Inout_ PPOP_HIBER_CONTEXT Context,
    _Inout_ PPHYSICAL_MEMORY_RANGE *Ranges,
    _Inout_ PULONG RangeCount)
{
    PPOP_HIBER_SPAN Spans;
    PPHYSICAL_MEMORY_RANGE Input;
    PPHYSICAL_MEMORY_RANGE Output;
    PLIST_ENTRY Entry;
    PPOP_HIBER_RANGE Range;
    ULONG SpanCapacity;
    ULONG SpanCount = 0;
    ULONG InputCount;
    ULONG OutputCount;
    ULONG OutputCapacity;
    ULONG SpanIndex;
    ULONG Index;
    ULONG Kept;
    KIRQL OldIrql;

    if (Context == NULL || Context->Lock == NULL ||
        Ranges == NULL || *Ranges == NULL || RangeCount == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Input = *Ranges;
    InputCount = *RangeCount;

    /*
     * Allocate outside the spin lock, then verify that the registration list
     * did not grow before taking the snapshot. Silently truncating this list
     * could serialize pages that a driver explicitly asked us to discard.
     */
    for (;;)
    {
        KeAcquireSpinLock(Context->Lock, &OldIrql);
        SpanCapacity = Context->ClonedRangeCount + !!Context->RestoreIslandBytes;
        KeReleaseSpinLock(Context->Lock, OldIrql);

        if (SpanCapacity == 0)
            return STATUS_SUCCESS;

        if (SpanCapacity > MAXULONG / sizeof(*Spans))
            return STATUS_INTEGER_OVERFLOW;

        Spans = ExAllocatePoolWithTag(NonPagedPool,
                                      SpanCapacity * sizeof(*Spans),
                                      HIBER_RANGE_TAG);
        if (Spans == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        KeAcquireSpinLock(Context->Lock, &OldIrql);
        if (Context->ClonedRangeCount + !!Context->RestoreIslandBytes > SpanCapacity)
        {
            KeReleaseSpinLock(Context->Lock, OldIrql);
            ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);
            Spans = NULL;
            continue;
        }

        for (Entry = Context->ClonedRanges.Flink;
             Entry != &Context->ClonedRanges;
             Entry = Entry->Flink)
        {
            Range = CONTAINING_RECORD(Entry, POP_HIBER_RANGE, Link);
            if (!(Range->Flags & PO_MEM_DISCARD))
                continue;

            /* Must be representable as byte addresses */
            if (Range->StartPage > (~0ULL >> PAGE_SHIFT) ||
                Range->PageCount > (~0ULL >> PAGE_SHIFT) - Range->StartPage)
            {
                continue;
            }

            Spans[SpanCount].Start = Range->StartPage << PAGE_SHIFT;
            Spans[SpanCount].End =
                (Range->StartPage + Range->PageCount) << PAGE_SHIFT;
            SpanCount++;
        }
        /* This is an internal owned allocation, not a best-effort
         * driver registration. Include it independently of ClonedRanges. */
        if (Context->RestoreIslandBytes)
        {
            Spans[SpanCount].Start=Context->RestoreIslandPhysical.QuadPart;
            Spans[SpanCount].End=Spans[SpanCount].Start+Context->RestoreIslandBytes;
            SpanCount++;
        }
        KeReleaseSpinLock(Context->Lock, OldIrql);
        break;
    }

    if (SpanCount == 0)
    {
        ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);
        return STATUS_SUCCESS;
    }

    /*
     * The input ranges don't overlap, so one discarded span can split at most
     * one of them in two: room for SpanCount more entries (and the terminator)
     * is enough. Splitting is still checked against the capacity below.
     */
    if (InputCount == MAXULONG ||
        SpanCount > MAXULONG - InputCount - 1 ||
        (SIZE_T)InputCount + (SIZE_T)SpanCount + 1 >
            ((SIZE_T)-1) / sizeof(*Output))
    {
        ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);
        return STATUS_INTEGER_OVERFLOW;
    }

    OutputCapacity = InputCount + SpanCount;
    Output = ExAllocatePoolWithTag(NonPagedPool,
                                   ((SIZE_T)OutputCapacity + 1) * sizeof(*Output),
                                   HIBER_RANGE_TAG);
    if (Output == NULL)
    {
        ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Output, Input, InputCount * sizeof(*Output));
    OutputCount = InputCount;

    for (SpanIndex = 0; SpanIndex < SpanCount; SpanIndex++)
    {
        ULONGLONG DiscardStart = Spans[SpanIndex].Start;
        ULONGLONG DiscardEnd = Spans[SpanIndex].End;

        for (Index = 0; Index < OutputCount; Index++)
        {
            ULONGLONG Start;
            ULONGLONG End;

            if (Output[Index].NumberOfBytes.QuadPart <= 0)
                continue;

            Start = (ULONGLONG)Output[Index].BaseAddress.QuadPart;
            if ((ULONGLONG)Output[Index].NumberOfBytes.QuadPart > (~0ULL) - Start)
                continue;
            End = Start + (ULONGLONG)Output[Index].NumberOfBytes.QuadPart;

            if (DiscardEnd <= Start || DiscardStart >= End)
                continue;

            if (DiscardStart <= Start && DiscardEnd >= End)
            {
                /* Completely discarded; removed when compacting */
                Output[Index].NumberOfBytes.QuadPart = 0;
            }
            else if (DiscardStart <= Start)
            {
                /* The head is discarded */
                Output[Index].BaseAddress.QuadPart = (LONGLONG)DiscardEnd;
                Output[Index].NumberOfBytes.QuadPart = (LONGLONG)(End - DiscardEnd);
            }
            else if (DiscardEnd >= End)
            {
                /* The tail is discarded */
                Output[Index].NumberOfBytes.QuadPart = (LONGLONG)(DiscardStart - Start);
            }
            else
            {
                /* The middle is discarded: keep the head, append the tail */
                if (OutputCount >= OutputCapacity)
                {
                    ExFreePoolWithTag(Output, HIBER_RANGE_TAG);
                    ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);
                    return STATUS_INTEGER_OVERFLOW;
                }

                Output[OutputCount].BaseAddress.QuadPart = (LONGLONG)DiscardEnd;
                Output[OutputCount].NumberOfBytes.QuadPart = (LONGLONG)(End - DiscardEnd);
                OutputCount++;
                Output[Index].NumberOfBytes.QuadPart = (LONGLONG)(DiscardStart - Start);
            }
        }
    }

    ExFreePoolWithTag(Spans, HIBER_RANGE_TAG);

    /* Compact: drop the emptied entries and terminate the list */
    for (Index = 0, Kept = 0; Index < OutputCount; Index++)
    {
        if (Output[Index].NumberOfBytes.QuadPart > 0)
            Output[Kept++] = Output[Index];
    }
    RtlZeroMemory(&Output[Kept], sizeof(*Output));

    if (Kept == 0)
    {
        /* Nothing would be saved: refuse rather than write an empty image */
        ExFreePoolWithTag(Output, HIBER_RANGE_TAG);
        return STATUS_DEVICE_DATA_ERROR;
    }

    ExFreePool(Input);
    *Ranges = Output;
    *RangeCount = Kept;
    return STATUS_SUCCESS;
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * Tell the power manager that a range of memory has to be treated specially
 * when the system hibernates. Called by drivers, normally at DISPATCH_LEVEL
 * from their hibernation power IRP; HiberContext is NULL for them.
 *
 * Without PO_MEM_PAGE_ADDRESS, StartPage is a system virtual address and
 * Length a number of bytes; with it, StartPage is a page frame number and
 * Length a number of pages.
 *
 * Only PO_MEM_DISCARD is acted upon at the moment (the pages are left out of
 * the image); the other flags are remembered with the range.
 *
 * @implemented
 */
VOID
NTAPI
PoSetHiberRange(IN PVOID HiberContext,
                IN ULONG Flags,
                IN OUT PVOID StartPage,
                IN ULONG Length,
                IN ULONG PageTag)
{
    PPOP_HIBER_CONTEXT Context = HiberContext;
    ULONG_PTR Page;
    ULONG_PTR LastPage;
    ULONGLONG RunStart = 0;
    ULONGLONG RunCount = 0;
    ULONGLONG Pfn;

    if (Context == NULL)
        Context = PopHiberContext;

    if (Context == NULL || Context->Lock == NULL || Length == 0)
        return;

    if (Flags & PO_MEM_PAGE_ADDRESS)
    {
        PopHiberRecordRange(Context,
                            (ULONGLONG)(ULONG_PTR)StartPage,
                            Length,
                            Flags,
                            PageTag);
        return;
    }

    /* Only system space can be translated here */
    if (StartPage == NULL ||
        (ULONG_PTR)StartPage < (ULONG_PTR)MmSystemRangeStart ||
        (ULONG_PTR)(Length - 1) > (~(ULONG_PTR)0) - (ULONG_PTR)StartPage)
    {
        return;
    }

    Page = (ULONG_PTR)StartPage & ~((ULONG_PTR)PAGE_SIZE - 1);
    LastPage = ((ULONG_PTR)StartPage + (Length - 1)) & ~((ULONG_PTR)PAGE_SIZE - 1);

    /* Virtually contiguous memory is not always physically contiguous */
    for (;;)
    {
        if (MmIsAddressValid((PVOID)Page))
        {
            Pfn = (ULONGLONG)MmGetPhysicalAddress((PVOID)Page).QuadPart >> PAGE_SHIFT;
            if (RunCount != 0 && RunStart + RunCount == Pfn)
            {
                RunCount++;
            }
            else
            {
                if (RunCount != 0)
                    PopHiberRecordRange(Context, RunStart, RunCount, Flags, PageTag);
                RunStart = Pfn;
                RunCount = 1;
            }
        }
        else if (RunCount != 0)
        {
            /* A hole: nothing to save there */
            PopHiberRecordRange(Context, RunStart, RunCount, Flags, PageTag);
            RunCount = 0;
        }

        if (Page == LastPage)
            break;
        Page += PAGE_SIZE;
    }

    if (RunCount != 0)
        PopHiberRecordRange(Context, RunStart, RunCount, Flags, PageTag);
}
