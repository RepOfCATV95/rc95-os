/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         RC95-OS kernel
 * FILE:            ntoskrnl/cc/fs.c
 * PURPOSE:         Implements cache managers functions useful for File Systems
 *
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS *****************************************************************/

/*
 * @unimplemented
 */
LARGE_INTEGER
NTAPI
CcGetDirtyPages (
    IN PVOID LogHandle,
    IN PDIRTY_PAGE_ROUTINE DirtyPageRoutine,
    IN PVOID Context1,
    IN PVOID Context2)
{
    LARGE_INTEGER i;

    CCTRACE(CC_API_DEBUG, "LogHandle=%p DirtyPageRoutine=%p Context1=%p Context2=%p\n",
        LogHandle, DirtyPageRoutine, Context1, Context2);

    UNIMPLEMENTED;
    i.QuadPart = 0;
    return i;
}

/*
 * @implemented
 */
PFILE_OBJECT
NTAPI
CcGetFileObjectFromBcb (
    IN PVOID Bcb)
{
    PINTERNAL_BCB iBcb = CONTAINING_RECORD(Bcb, INTERNAL_BCB, PFCB);

    CCTRACE(CC_API_DEBUG, "Bcb=%p\n", Bcb);

    return iBcb->Vacb->SharedCacheMap->FileObject;
}

/*
 * @unimplemented
 */
LARGE_INTEGER
NTAPI
CcGetLsnForFileObject (
    IN PFILE_OBJECT FileObject,
    OUT PLARGE_INTEGER OldestLsn OPTIONAL)
{
    LARGE_INTEGER i;

    CCTRACE(CC_API_DEBUG, "FileObject=%p\n", FileObject);

    UNIMPLEMENTED;
    i.QuadPart = 0;
    if (OldestLsn) OldestLsn->QuadPart = 0;
    return i;
}

/*
 * @unimplemented
 */
VOID
NTAPI
CcInitializeCacheMap (
    IN PFILE_OBJECT FileObject,
    IN PCC_FILE_SIZES FileSizes,
    IN BOOLEAN PinAccess,
    IN PCACHE_MANAGER_CALLBACKS CallBacks,
    IN PVOID LazyWriterContext)
{
    NTSTATUS Status;

    ASSERT(FileObject);
    ASSERT(FileSizes);

    CCTRACE(CC_API_DEBUG, "FileObject=%p FileSizes=%p PinAccess=%d CallBacks=%p LazyWriterContext=%p\n",
        FileObject, FileSizes, PinAccess, CallBacks, LazyWriterContext);

    /* Call old ROS cache init function */
    Status = CcRosInitializeFileCache(FileObject,
                                      FileSizes,
                                      PinAccess,
                                      CallBacks,
                                      LazyWriterContext);
    if (!NT_SUCCESS(Status))
        ExRaiseStatus(Status);
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
CcIsThereDirtyData (
    IN PVPB Vpb)
{
    PROS_VACB Vacb;
    PLIST_ENTRY Entry;
    KIRQL oldIrql;
    /* Assume no dirty data */
    BOOLEAN Dirty = FALSE;

    CCTRACE(CC_API_DEBUG, "Vpb=%p\n", Vpb);

    oldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);

    /* Browse dirty VACBs */
    for (Entry = DirtyVacbListHead.Flink; Entry != &DirtyVacbListHead; Entry = Entry->Flink)
    {
        Vacb = CONTAINING_RECORD(Entry, ROS_VACB, DirtyVacbListEntry);
        /* Look for these associated with our volume */
        if (Vacb->SharedCacheMap->FileObject->Vpb != Vpb)
        {
            continue;
        }

        /* From now on, we are associated with our VPB */

        /* Temporary files are not counted as dirty */
        if (BooleanFlagOn(Vacb->SharedCacheMap->FileObject->Flags, FO_TEMPORARY_FILE))
        {
            continue;
        }

        /* A single dirty VACB is enough to have dirty data */
        if (Vacb->Dirty)
        {
            Dirty = TRUE;
            break;
        }
    }

    KeReleaseQueuedSpinLock(LockQueueMasterLock, oldIrql);

    return Dirty;
}

/* Normalize the half-open byte interval before referencing a cache map. */
static BOOLEAN
CcpGetPurgeRange(PLARGE_INTEGER FileOffset, ULONG Length,
                 LONGLONG *StartOffset, LONGLONG *EndOffset)
{
    *StartOffset = FileOffset ? FileOffset->QuadPart : 0;
    if (*StartOffset < 0 ||
        (FileOffset && Length && *StartOffset > MAXLONGLONG - Length))
        return FALSE;
    *EndOffset = (!FileOffset || !Length) ? MAXLONGLONG : *StartOffset + Length;
    return TRUE;
}

/*
 * @unimplemented
 */
BOOLEAN
NTAPI
CcPurgeCacheSection (
    IN PSECTION_OBJECT_POINTERS SectionObjectPointer,
    IN PLARGE_INTEGER FileOffset OPTIONAL,
    IN ULONG Length,
#if (NTDDI_VERSION >= NTDDI_VISTA)
    IN ULONG Flags)
{
    BOOLEAN UninitializeCacheMaps = BooleanFlagOn(Flags, 1);
#else
    IN BOOLEAN UninitializeCacheMaps)
{
#endif
    PROS_SHARED_CACHE_MAP SharedCacheMap;
    PPRIVATE_CACHE_MAP PrivateCacheMap;
    LONGLONG StartOffset;
    LONGLONG EndOffset;
    LIST_ENTRY FreeList;
    KIRQL OldIrql;
    PLIST_ENTRY ListEntry;
    PROS_VACB Vacb;
    LONGLONG ViewEnd;
    BOOLEAN Success;

    CCTRACE(CC_API_DEBUG, "SectionObjectPointer=%p\n FileOffset=%p Length=%lu UninitializeCacheMaps=%d",
        SectionObjectPointer, FileOffset, Length, UninitializeCacheMaps);

    if (!SectionObjectPointer)
        return FALSE;

    if (!CcpGetPurgeRange(FileOffset, Length, &StartOffset, &EndOffset))
        return FALSE;

    /* Pin the shared map across private-map teardown and MM purge. The
     * master lock serializes this reference with final cache-map deletion. */
    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    SharedCacheMap = SectionObjectPointer->SharedCacheMap;
    if (SharedCacheMap)
        ++SharedCacheMap->OpenCount;
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
    if (!SharedCacheMap)
        return MmPurgeSegment(SectionObjectPointer, FileOffset, Length);

    if (UninitializeCacheMaps)
    {
        /*
         * We have gotten the acknowledgement that
         * the caller wants to unintialize the private
         * cache maps so let's do this. Since we already
         * have the shared cache map from above, iterate
         * over that cache's private lists.
         */
        for (;;)
        {
            PFILE_OBJECT FileObject;

            OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
            KeAcquireSpinLockAtDpcLevel(&SharedCacheMap->CacheMapLock);
            if (IsListEmpty(&SharedCacheMap->PrivateList))
            {
                KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
                KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
                break;
            }
            PrivateCacheMap = CONTAINING_RECORD(SharedCacheMap->PrivateList.Flink,
                                                PRIVATE_CACHE_MAP, PrivateLinks);
            FileObject = PrivateCacheMap->FileObject;
            ObReferenceObject(FileObject);
            KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
            KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);

            CcUninitializeCacheMap(FileObject, NULL, NULL);
            ObDereferenceObject(FileObject);
        }
    }

    InitializeListHead(&FreeList);

    /* Assume success */
    Success = TRUE;

    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    KeAcquireSpinLockAtDpcLevel(&SharedCacheMap->CacheMapLock);
    ListEntry = SharedCacheMap->CacheMapVacbListHead.Flink;
    while (ListEntry != &SharedCacheMap->CacheMapVacbListHead)
    {
        ULONG Refs;

        Vacb = CONTAINING_RECORD(ListEntry, ROS_VACB, CacheMapVacbListEntry);
        ListEntry = ListEntry->Flink;

        /* Skip VACBs outside the range, or only partially in range */
        if (Vacb->FileOffset.QuadPart < StartOffset)
        {
            continue;
        }
        /* Avoid overflowing on a final view near the signed offset limit.
         * A view ending exactly at EndOffset lies wholly in the purge range. */
        ViewEnd = Vacb->FileOffset.QuadPart +
                  min((LONGLONG)VACB_MAPPING_GRANULARITY,
                      MAXLONGLONG - Vacb->FileOffset.QuadPart);
        ViewEnd = min(ViewEnd, SharedCacheMap->SectionSize.QuadPart);
        if (ViewEnd > EndOffset)
        {
            break;
        }

        /* Still in use, it cannot be purged, fail
         * Allow one ref: VACB is supposed to be always 1-referenced
         */
        Refs = CcRosVacbGetRefCount(Vacb);
        if ((Refs > 1 && !Vacb->Dirty) ||
            (Refs > 2 && Vacb->Dirty))
        {
            Success = FALSE;
            break;
        }

        /* This VACB is in range, so unlink it and mark for free */
        ASSERT(Refs == 1 || Vacb->Dirty);
        RemoveEntryList(&Vacb->VacbLruListEntry);
        InitializeListHead(&Vacb->VacbLruListEntry);
        if (Vacb->Dirty)
        {
            CcRosUnmarkDirtyVacb(Vacb, FALSE);
        }
        RemoveEntryList(&Vacb->CacheMapVacbListEntry);
        InsertHeadList(&FreeList, &Vacb->CacheMapVacbListEntry);
    }
    KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);

    while (!IsListEmpty(&FreeList))
    {
        ULONG Refs;

        Vacb = CONTAINING_RECORD(RemoveHeadList(&FreeList),
                                 ROS_VACB,
                                 CacheMapVacbListEntry);
        InitializeListHead(&Vacb->CacheMapVacbListEntry);
        Refs = CcRosVacbDecRefCount(Vacb);
        ASSERT(Refs == 0);
    }

    /* Now make sure that Mm doesn't hold some pages here. */
    if (Success)
        Success = MmPurgeSegment(SectionObjectPointer, FileOffset, Length);

    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    CcRosReleaseCacheMapReference(SharedCacheMap, &OldIrql);
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
    return Success;
}


/*
 * @implemented
 */
VOID NTAPI
CcSetFileSizes (
    IN PFILE_OBJECT FileObject,
    IN PCC_FILE_SIZES FileSizes)
{
    KIRQL OldIrql;
    PROS_SHARED_CACHE_MAP SharedCacheMap;
    LARGE_INTEGER OldSectionSize;

    CCTRACE(CC_API_DEBUG, "FileObject=%p FileSizes=%p\n",
        FileObject, FileSizes);

    DPRINT("CcSetFileSizes(FileObject 0x%p, FileSizes 0x%p)\n",
           FileObject, FileSizes);
    DPRINT("AllocationSize %I64d, FileSize %I64d, ValidDataLength %I64d\n",
           FileSizes->AllocationSize.QuadPart,
           FileSizes->FileSize.QuadPart,
           FileSizes->ValidDataLength.QuadPart);

    /*
     * It is valid to call this function on file objects that weren't
     * initialized for caching. In this case it's a no-op.
     */
    if (!FileObject->SectionObjectPointer)
        return;

    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    SharedCacheMap = FileObject->SectionObjectPointer->SharedCacheMap;
    if (SharedCacheMap == NULL)
    {
        KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
        return;
    }
    ++SharedCacheMap->OpenCount;

    /* Update the relevant fields */
    KeAcquireSpinLockAtDpcLevel(&SharedCacheMap->CacheMapLock);
    OldSectionSize = SharedCacheMap->SectionSize;
    SharedCacheMap->SectionSize = FileSizes->AllocationSize;
    SharedCacheMap->FileSize = FileSizes->FileSize;
    SharedCacheMap->ValidDataLength = FileSizes->ValidDataLength;
    KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);

    if (FileSizes->AllocationSize.QuadPart < OldSectionSize.QuadPart)
    {
        CcPurgeCacheSection(FileObject->SectionObjectPointer,
                            &FileSizes->AllocationSize,
                            0,
                            FALSE);
    }
    else if (FileSizes->AllocationSize.QuadPart > OldSectionSize.QuadPart)
    {
        /* Extend our section object only when the allocation size grows. */
        MmExtendSection(SharedCacheMap->Section, &SharedCacheMap->SectionSize);
    }

    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    CcRosReleaseCacheMapReference(SharedCacheMap, &OldIrql);
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
}

/*
 * @unimplemented
 */
VOID
NTAPI
CcSetLogHandleForFile (
    IN PFILE_OBJECT FileObject,
    IN PVOID LogHandle,
    IN PFLUSH_TO_LSN FlushToLsnRoutine)
{
    CCTRACE(CC_API_DEBUG, "FileObject=%p LogHandle=%p FlushToLsnRoutine=%p\n",
        FileObject, LogHandle, FlushToLsnRoutine);

    UNIMPLEMENTED;
}

/*
 * @unimplemented
 */
BOOLEAN
NTAPI
CcUninitializeCacheMap (
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER TruncateSize OPTIONAL,
    IN PCACHE_UNINITIALIZE_EVENT UninitializeCompleteEvent OPTIONAL)
{
    NTSTATUS Status;
    PROS_SHARED_CACHE_MAP SharedCacheMap;
    KIRQL OldIrql;

    CCTRACE(CC_API_DEBUG, "FileObject=%p TruncateSize=%p UninitializeCompleteEvent=%p\n",
        FileObject, TruncateSize, UninitializeCompleteEvent);

    if (TruncateSize && FileObject->SectionObjectPointer)
    {
        OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
        SharedCacheMap = FileObject->SectionObjectPointer->SharedCacheMap;
        if (SharedCacheMap)
        {
            ++SharedCacheMap->OpenCount;
            KeAcquireSpinLockAtDpcLevel(&SharedCacheMap->CacheMapLock);
            if (SharedCacheMap->FileSize.QuadPart > TruncateSize->QuadPart)
                SharedCacheMap->FileSize = *TruncateSize;
            KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
        }
        KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);

        if (SharedCacheMap)
        {
            CcPurgeCacheSection(FileObject->SectionObjectPointer, TruncateSize, 0, FALSE);
            OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
            CcRosReleaseCacheMapReference(SharedCacheMap, &OldIrql);
            KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
        }
    }

    Status = FileObject->SectionObjectPointer ?
             CcRosReleaseFileCache(FileObject) : STATUS_SUCCESS;
    if (UninitializeCompleteEvent)
    {
        KeSetEvent(&UninitializeCompleteEvent->Event, IO_NO_INCREMENT, FALSE);
    }
    return NT_SUCCESS(Status);
}

BOOLEAN
NTAPI
CcGetFileSizes (
    IN PFILE_OBJECT FileObject,
    IN PCC_FILE_SIZES FileSizes)
{
    PROS_SHARED_CACHE_MAP SharedCacheMap;
    KIRQL OldIrql;

    if (!FileObject || !FileSizes || !FileObject->SectionObjectPointer)
        return FALSE;

    OldIrql = KeAcquireQueuedSpinLock(LockQueueMasterLock);
    SharedCacheMap = FileObject->SectionObjectPointer->SharedCacheMap;
    if (!SharedCacheMap)
    {
        KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
        return FALSE;
    }

    KeAcquireSpinLockAtDpcLevel(&SharedCacheMap->CacheMapLock);
    FileSizes->AllocationSize = SharedCacheMap->SectionSize;
    FileSizes->FileSize = SharedCacheMap->FileSize;
    FileSizes->ValidDataLength = SharedCacheMap->ValidDataLength;
    KeReleaseSpinLockFromDpcLevel(&SharedCacheMap->CacheMapLock);
    KeReleaseQueuedSpinLock(LockQueueMasterLock, OldIrql);
    return TRUE;
}
