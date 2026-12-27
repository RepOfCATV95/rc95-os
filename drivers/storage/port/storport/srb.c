/*
 * PROJECT:     ReactOS Storport Driver
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Storport SRB I/O code
 * COPYRIGHT:   Copyright 2017 Eric Kohl (eric.kohl@reactos.org)
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"
#include "inline.h"
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug/driverdbg.h>
#include <debug.h>


/* FUNCTIONS ******************************************************************/

static VOID PortUpdateDrainedLocked(_In_ PFDO_DEVICE_EXTENSION Fdo);
static VOID PortCompleteRequest(_In_ PQUEUED_REQUEST_REFERENCE RequestReference);

/**
 * @brief Initializes a request reference and sets the SRB => ReqRef link.
 */
static
VOID
StorpSrbInitRequestReference(
    _In_ PQUEUED_REQUEST_REFERENCE RequestReference,
    _In_ PSCSI_REQUEST_BLOCK Srb,
    _In_ PIRP Irp,
    _In_ PPDO_DEVICE_EXTENSION PdoExtension)
{
    /* Both the lookaside entries and the reserve are recycled, so they need zeroing */
    RtlZeroMemory(RequestReference, FIELD_OFFSET(QUEUED_REQUEST_REFERENCE, Ex));

    Srb->OriginalRequest = (PVOID)RequestReference;
    RequestReference->Irp = Irp;
    RequestReference->Srb = Srb;
    RequestReference->TimeoutCounter = Srb->TimeOutValue;

    RequestReference->PdoExtension = PdoExtension;

    if (PdoExtension->FdoExtension->Miniport.PortConfig.SrbType == SRB_TYPE_STORAGE_REQUEST_BLOCK)
    {
        RequestReference->ExtendedRequest = &RequestReference->Ex;
        RtlZeroMemory(RequestReference->ExtendedRequest, sizeof(*RequestReference->ExtendedRequest));
    }
}

/**
 * @brief Allocates QUEUED_REQUEST_REFERENCE for an SRB that is going to be processed.
 *
 * @param Srb
 * @param Irp
 * @return PQUEUED_REQUEST_REFERENCE RequestReference structure allocated, or NULL on failure.
 */
static
PQUEUED_REQUEST_REFERENCE
StorpSrbAllocateRequestReference(
    _In_ PSCSI_REQUEST_BLOCK Srb,
    _In_ PIRP Irp,
    _In_ PPDO_DEVICE_EXTENSION PdoExtension)
{
    PQUEUED_REQUEST_REFERENCE RequestReference;

    RequestReference =
        ExAllocateFromNPagedLookasideList(&PdoExtension->FdoExtension->RequestReferenceLookaside);
    if (RequestReference == NULL)
    {
        return NULL;
    }

    StorpSrbInitRequestReference(RequestReference, Srb, Irp, PdoExtension);

    return RequestReference;
}

/**
 * @brief Takes the adapter reserve, if it is there and nobody else holds it.
 *
 * @return PQUEUED_REQUEST_REFERENCE The reserved reference, or NULL if unavailable.
 */
static
PQUEUED_REQUEST_REFERENCE
StorpSrbAcquireReservedRequestReference(
    _In_ PSCSI_REQUEST_BLOCK Srb,
    _In_ PIRP Irp,
    _In_ PPDO_DEVICE_EXTENSION PdoExtension)
{
    PFDO_DEVICE_EXTENSION FdoExtension = PdoExtension->FdoExtension;
    PQUEUED_REQUEST_REFERENCE RequestReference;

    if (FdoExtension->ReservedRequestReference == NULL ||
        InterlockedCompareExchange(&FdoExtension->ReserveInUse, 1, 0) != 0)
    {
        return NULL;
    }

    RequestReference = FdoExtension->ReservedRequestReference;
    StorpSrbInitRequestReference(RequestReference, Srb, Irp, PdoExtension);
    RequestReference->FromReserve = TRUE;

    return RequestReference;
}

/**
 * @brief Frees an SRB's Request Reference and restore Srb->OriginalRequest field to IRP.
 * This function does not check if Srb->OriginalRequest is actually an request reference, and you
 * must determine it by other means.
 *
 * @param Srb
 */
VOID
StorpSrbFreeRequestReference(
    _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PQUEUED_REQUEST_REFERENCE RequestReference;
    PFDO_DEVICE_EXTENSION FdoExtension;

    RequestReference = (PQUEUED_REQUEST_REFERENCE)Srb->OriginalRequest;
    Srb->OriginalRequest = RequestReference->Irp;
    FdoExtension = RequestReference->PdoExtension->FdoExtension;

    if (RequestReference->FromReserve)
    {
        InterlockedExchange(&FdoExtension->ReserveInUse, 0);
    }
    else
    {
        ExFreeToNPagedLookasideList(&FdoExtension->RequestReferenceLookaside, RequestReference);
    }
}


/**
 * @brief Assigns a queue tag to a request if it stated it supports one.
 *
 * @param PdoExtension PDO Device extension
 * @param Srb SRB that represents this request
 * @return BOOLEAN Whether the request was assigned a tag at last.
 */
FORCEINLINE
BOOLEAN
StorpAssignTagToSrb(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PSCSI_REQUEST_BLOCK Srb
)
{
    ULONG NewTag;

    /* Bail out if the request is untagged */
    if (!TEST_FLAG(Srb->SrbFlags, SRB_FLAGS_QUEUE_ACTION_ENABLE))
    {
        return FALSE;
    }

    /* FIXME: What if the counter overflows? */
    NewTag = InterlockedIncrement(&PdoExtension->TagCounter);

    /*
     * We use ULONG for tag counter, and here seems to do a stupid truncation by casting to UCHAR;
     * But since Storport has a default maximum 254 requests/LUN limitation, this is actually OK for
     * our use case. If a miniport needs to support more than 254 tags it must use
     * STORAGE_REQUEST_BLOCK which we don't support yet :D
     */
    Srb->QueueTag = (UCHAR)(NewTag % PdoExtension->OutstandingRequestMax);

    DPRINT("StorpAssignTagToSrb: Assigned Tag %x, TagCounter was %x\n", Srb->QueueTag, NewTag);

    return TRUE;
}


VOID
NTAPI
PortPdoAfterBuildingScatterGatherList(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PSCATTER_GATHER_LIST ScatterGatherList,
    _In_ PVOID Context)
{
    PFDO_DEVICE_EXTENSION FdoExtension;
    PVOID MiniportExtension;
    PHW_INITIALIZATION_DATA HwInitData;
    PQUEUED_REQUEST_REFERENCE RequestReference;
    PSCSI_REQUEST_BLOCK MiniportSrb;
    BOOLEAN CanStartIo = TRUE;
    KIRQL OldIrql;
    KLOCK_QUEUE_HANDLE FlowLock;

    RequestReference = (PQUEUED_REQUEST_REFERENCE)Context;
    FdoExtension = (PFDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    MiniportExtension = &FdoExtension->Miniport.MiniportExtension->HwDeviceExtension;
    HwInitData = FdoExtension->HwInitData;

    /* Save our SG List */
    RequestReference->ScatterGatherList = (PSTOR_SCATTER_GATHER_LIST)ScatterGatherList;

    /* Translate last, once the tag and SRB extension are final */
    if (RequestReference->ExtendedRequest != NULL)
    {
        StorpBuildExtendedSrb(RequestReference->Srb, RequestReference->ExtendedRequest);
        MiniportSrb = (PSCSI_REQUEST_BLOCK)RequestReference->ExtendedRequest;
    }
    else
    {
        MiniportSrb = RequestReference->Srb;
    }

    /* BuildIo and StartIo are called on DISPATCH_LEVEL, outside the queue lock. */
    OldIrql = KfRaiseIrql(DISPATCH_LEVEL);
    KeAcquireInStackQueuedSpinLock(&FdoExtension->FlowControl.Lock, &FlowLock);
    ++FdoExtension->FlowControl.SubmissionCallbacks;
    PortUpdateDrainedLocked(FdoExtension);
    KeReleaseInStackQueuedSpinLock(&FlowLock);

    do {
        /* Call BuildIo, if one is provided */
        if (HwInitData->HwBuildIo)
        {
            CanStartIo = HwInitData->HwBuildIo(MiniportExtension, MiniportSrb);
        }

        /* If BuildIo says the request processing shall stop here, no more processing is needed */
        if (!CanStartIo)
        {
            break;
        }

        HwInitData->HwStartIo(MiniportExtension, MiniportSrb);
    }
    while (0);

    KeAcquireInStackQueuedSpinLock(&FdoExtension->FlowControl.Lock, &FlowLock);
    --FdoExtension->FlowControl.SubmissionCallbacks;
    PortUpdateDrainedLocked(FdoExtension);
    KeReleaseInStackQueuedSpinLock(&FlowLock);
    KeLowerIrql(OldIrql);
}


/**
 * @brief Parks a request that is out of memory, or fails it if there is no reserve to wait for.
 * Either way the IRP is no longer ours, hence STATUS_PENDING.
 */
static
NTSTATUS
PortPdoStarveRequest(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PSCSI_REQUEST_BLOCK Srb,
    _In_ PIRP Irp)
{
    /* Without a reserve nothing guarantees a completion that would retry the request */
    if (FdoExtension->ReservedRequestReference == NULL)
    {
        Srb->InternalStatus = STATUS_INSUFFICIENT_RESOURCES;
        StorpCompleteRequest(Irp, SRB_STATUS_INTERNAL_ERROR, STATUS_INSUFFICIENT_RESOURCES);
    }
    else
    {
        PortQueueStarvedRequest(FdoExtension, Irp);
    }

    return STATUS_PENDING;
}

NTSTATUS
PortPdoSrbAllocatePrivateContexts(
    _In_ PSCSI_REQUEST_BLOCK Srb,
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PFDO_DEVICE_EXTENSION FdoExtension)
{
    PQUEUED_REQUEST_REFERENCE RequestReference;
    ULONG SrbExtensionSize = FdoExtension->Miniport.PortConfig.SrbExtensionSize;
    PIRP Irp;

    Irp = (PIRP)Srb->OriginalRequest;

    /* Allocate our private data area, falling back on the reserve when pool is exhausted */
    RequestReference = StorpSrbAllocateRequestReference(Srb, Irp, PdoExtension);
    if (RequestReference == NULL)
    {
        RequestReference = StorpSrbAcquireReservedRequestReference(Srb, Irp, PdoExtension);
        if (RequestReference == NULL)
        {
            return PortPdoStarveRequest(FdoExtension, Srb, Irp);
        }
    }

    /* Allocate SRB extension */
    if (SrbExtensionSize == 0)
    {
        Srb->SrbExtension = NULL;
        return STATUS_SUCCESS;
    }

    if (RequestReference->FromReserve)
    {
        NT_ASSERT(FdoExtension->ReservedSrbExtension != NULL);
        Srb->SrbExtension = FdoExtension->ReservedSrbExtension;
        RtlZeroMemory(Srb->SrbExtension, SrbExtensionSize);
        return STATUS_SUCCESS;
    }

    Srb->SrbExtension = ExAllocatePoolWithTag(NonPagedPool,
                                              SrbExtensionSize,
                                              TAG_SRB_EXTENSION);
    if (Srb->SrbExtension == NULL)
    {
        StorpSrbFreeRequestReference(Srb);
        return PortPdoStarveRequest(FdoExtension, Srb, Irp);
    }

    RtlZeroMemory(Srb->SrbExtension, SrbExtensionSize);

    return STATUS_SUCCESS;
}


NTSTATUS
PortPdoIssueRequest(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PQUEUED_REQUEST_REFERENCE RequestReference)
{
    PIRP Irp;
    NTSTATUS Status;
    PFDO_DEVICE_EXTENSION FdoExtension;
    PHW_INITIALIZATION_DATA HwInitData;
    KIRQL OldIrql;

    Irp = RequestReference->Irp;
    FdoExtension = PdoExtension->FdoExtension;
    HwInitData = FdoExtension->Miniport.InitData;

    NT_ASSERT(HwInitData);

    /* Fill in SCSI address data */
    /* FIXME: Not sure if this is the best place for it. */
    RequestReference->Srb->PathId = PdoExtension->Bus;
    RequestReference->Srb->TargetId = PdoExtension->Target;
    RequestReference->Srb->Lun = PdoExtension->Lun;

    /* FIXME: Delete after debug */
    // PSCSI_REQUEST_BLOCK Srb = RequestReference->Srb;
    // if (Srb->Function == SRB_FUNCTION_EXECUTE_SCSI &&
    //     (Srb->Cdb[0] == SCSIOP_GET_EVENT_STATUS || Srb->Cdb[0] == SCSIOP_TEST_UNIT_READY))
    // {
    //     RequestReference->DumpSpecialRequest = TRUE;
    //     StorpDumpRequest(RequestReference);
    // }

    /* Start an DMA if IO subsystem allocated an MDL for us */
    /* FIXME: Does this strategy work? */
    if (RequestReference->Irp->MdlAddress)
    {
        RequestReference->WriteToDevice =
            TEST_FLAG(RequestReference->Srb->SrbFlags, SRB_FLAGS_DATA_OUT);

        /* A virtual miniport has no DMA adapter and moves the buffer itself through the MDL */
        if (FdoExtension->Miniport.IsVirtual)
        {
            PortPdoAfterBuildingScatterGatherList(FdoExtension->Device,
                                                  RequestReference->Irp,
                                                  NULL,
                                                  RequestReference);
            return STATUS_PENDING;
        }

        /* Following call requires DISPATCH_LEVEL. */
        OldIrql = KfRaiseIrql(DISPATCH_LEVEL);

        /* Make up the scatter gather list */
        /* FIXME: I don't know if we actually hit it */
        NT_ASSERT((RequestReference->Srb->SrbFlags & SRB_FLAGS_UNSPECIFIED_DIRECTION) !=
                  SRB_FLAGS_UNSPECIFIED_DIRECTION);

        Status = FdoExtension->DmaAdapter->DmaOperations->
            GetScatterGatherList(FdoExtension->DmaAdapter,
                                 FdoExtension->Device,
                                 RequestReference->Irp->MdlAddress,
                                 MmGetMdlVirtualAddress(RequestReference->Irp->MdlAddress),
                                 RequestReference->Srb->DataTransferLength,
                                 PortPdoAfterBuildingScatterGatherList,
                                 (PVOID)RequestReference,
                                 RequestReference->WriteToDevice);

        if (!NT_SUCCESS(Status))
        {
            RequestReference->Srb->SrbStatus = SRB_STATUS_INTERNAL_ERROR;
            RequestReference->Srb->DataTransferLength = 0;
            PortCompleteRequest(RequestReference);
        }
        KeLowerIrql(OldIrql);
    } else {
        /* Otherwise just start the IO with a NULL scatter gather list */
        PortPdoAfterBuildingScatterGatherList(FdoExtension->Device,
                                              RequestReference->Irp,
                                              NULL,
                                              RequestReference);
    }

    /* FIXME: Is this correct? */
    Status = STATUS_PENDING;

    return Status;
}


/*
 * One cancellable adapter queue, with per-LUN FIFO links. Admission and
 * completion accounting share the flow lock; no miniport is called under it.
 * Cancel spin lock precedes the flow lock whenever both are required.
 */
static
VOID
PortUpdateDrainedLocked(_In_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;

    if (!Flow->OutstandingRequestCount && !Flow->SubmissionCallbacks &&
        (!Flow->Stopping || !Flow->AdmissionCount) && !Flow->PumpRunning)
        KeSetEvent(&Flow->DrainedEvent, IO_NO_INCREMENT, FALSE);
    else
        KeClearEvent(&Flow->DrainedEvent);
}

static
VOID
PortKickQueueLocked(_In_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;

    if (!Flow->Stopping && !Flow->IsPaused && !Flow->DrainHeld && !Flow->IsBusy &&
        !IsListEmpty(&Flow->FdoBlockedRequestsListHead))
        KeInsertQueueDpc(&Flow->QueueDpc, NULL, NULL);
}

static
VOID
PortFinishAdmission(_In_ PFDO_DEVICE_EXTENSION Fdo)
{
    KLOCK_QUEUE_HANDLE Lock;

    KeAcquireInStackQueuedSpinLock(&Fdo->FlowControl.Lock, &Lock);
    NT_ASSERT(Fdo->FlowControl.AdmissionCount);
    --Fdo->FlowControl.AdmissionCount;
    PortUpdateDrainedLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);
}

static
VOID
PortFreeUnissuedRequest(
    _In_ PQUEUED_REQUEST_REFERENCE Request,
    _In_ UCHAR SrbStatus,
    _In_ NTSTATUS Status,
    _In_ BOOLEAN ReleaseAdmission)
{
    PIRP Irp = Request->Irp;
    PSCSI_REQUEST_BLOCK Srb = Request->Srb;
    PFDO_DEVICE_EXTENSION Fdo = Request->PdoExtension->FdoExtension;

    if (Request->MappedSystemVa)
        MmUnlockPages(Irp->MdlAddress);

    if (Srb->SrbExtension && !Request->FromReserve)
        ExFreePoolWithTag(Srb->SrbExtension, TAG_SRB_EXTENSION);
    Srb->SrbExtension = NULL;
    StorpSrbFreeRequestReference(Srb);
    if (!Fdo->FlowControl.Stopping)
        PortRetryStarvedRequest(Fdo);

    if (ReleaseAdmission)
        PortFinishAdmission(Fdo);
    Srb->DataTransferLength = 0;
    StorpCompleteRequest(Irp, SrbStatus, Status);
}

/* Called by IoCancelIrp with the cancel spin lock held. */
static
VOID
NTAPI
PortCancelQueuedRequest(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PSCSI_REQUEST_BLOCK Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
    PQUEUED_REQUEST_REFERENCE Request = Srb->OriginalRequest;
    PFDO_DEVICE_EXTENSION Fdo = Request->PdoExtension->FdoExtension;
    KLOCK_QUEUE_HANDLE Lock;

    UNREFERENCED_PARAMETER(DeviceObject);
    KeAcquireInStackQueuedSpinLock(&Fdo->FlowControl.Lock, &Lock);
    RemoveEntryList(&Request->FdoEntry);
    RemoveEntryList(&Request->PdoEntry);
    ++Fdo->FlowControl.AdmissionCount;
    PortUpdateDrainedLocked(Fdo);
    PortKickQueueLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    PortFreeUnissuedRequest(Request, SRB_STATUS_ABORTED, STATUS_CANCELLED, TRUE);
}

static
VOID
PortQueueAdapterRequest(
    _In_ PFDO_DEVICE_EXTENSION Fdo,
    _In_ PQUEUED_REQUEST_REFERENCE Request)
{
    PIRP Irp = Request->Irp;
    KLOCK_QUEUE_HANDLE Lock;
    KIRQL CancelIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    /* The later queue pump runs at DISPATCH_LEVEL, so pin unlocked MDLs now. */
    if (Irp->MdlAddress &&
        !(Irp->MdlAddress->MdlFlags & (MDL_SOURCE_IS_NONPAGED_POOL |
          MDL_MAPPED_TO_SYSTEM_VA | MDL_PAGES_LOCKED | MDL_PARTIAL)))
    {
        if (KeGetCurrentIrql() > APC_LEVEL)
            Status = STATUS_INVALID_DEVICE_STATE;
        else
        {
            _SEH2_TRY
            {
                MmProbeAndLockPages(Irp->MdlAddress, KernelMode, IoModifyAccess);
                Request->MappedSystemVa = (PVOID)1;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
        }
    }
    if (!NT_SUCCESS(Status))
    {
        PortFreeUnissuedRequest(Request, SRB_STATUS_INTERNAL_ERROR, Status, FALSE);
        return;
    }

    IoAcquireCancelSpinLock(&CancelIrql);
    KeAcquireInStackQueuedSpinLock(&Fdo->FlowControl.Lock, &Lock);
    if (Irp->Cancel)
        Status = STATUS_CANCELLED;
    else if (Fdo->FlowControl.Stopping ||
             Request->PdoExtension->PnpState == dsRemoved ||
             Request->PdoExtension->PnpState == dsSurpriseRemoved)
        Status = STATUS_NO_SUCH_DEVICE;
    else
    {
        InsertHeadList(&Fdo->FlowControl.FdoBlockedRequestsListHead, &Request->FdoEntry);
        InsertHeadList(&Request->PdoExtension->FlowControl.AwaitingRequestsListHead,
                       &Request->PdoEntry);
        IoSetCancelRoutine(Irp, PortCancelQueuedRequest);
        PortKickQueueLocked(Fdo);
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
    IoReleaseCancelSpinLock(CancelIrql);

    if (!NT_SUCCESS(Status))
        PortFreeUnissuedRequest(Request, Status == STATUS_CANCELLED ?
                                SRB_STATUS_ABORTED : SRB_STATUS_NO_DEVICE, Status, FALSE);
}

static
PQUEUED_REQUEST_REFERENCE
PortSelectRequestLocked(_In_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    PLIST_ENTRY Entry;
    PQUEUED_REQUEST_REFERENCE Request;
    PPDO_IO_FLOW_CONTROL Unit;
    PSCSI_REQUEST_BLOCK Srb;
    BOOLEAN StrongOrdered;

    if (Flow->Stopping || Flow->IsPaused || Flow->DrainHeld || Flow->IsBusy ||
        Flow->OutstandingRequestCount >= Fdo->OutstandingRequestMax)
        return NULL;

    for (Entry = Flow->FdoBlockedRequestsListHead.Blink;
         Entry != &Flow->FdoBlockedRequestsListHead; Entry = Entry->Blink)
    {
        Request = CONTAINING_RECORD(Entry, QUEUED_REQUEST_REFERENCE, FdoEntry);
        Unit = &Request->PdoExtension->FlowControl;
        Srb = Request->Srb;
        StrongOrdered = Srb->Function == SRB_FUNCTION_FLUSH ||
                        Srb->Function == SRB_FUNCTION_SHUTDOWN ||
                        !TEST_FLAG(Srb->SrbFlags, SRB_FLAGS_QUEUE_ACTION_ENABLE) ||
                        Srb->QueueAction == SRB_ORDERED_QUEUE_TAG_REQUEST;

        /* Other LUNs may progress while an earlier request waits on its LUN. */
        if (Unit->AwaitingRequestsListHead.Blink != &Request->PdoEntry ||
            Request->PdoExtension->PnpState == dsRemoved ||
            Request->PdoExtension->PnpState == dsSurpriseRemoved ||
            Unit->IsBusy || Unit->IsPaused ||
            Unit->StrongOrderedCount ||
            (Unit->IsFrozen && !TEST_FLAG(Srb->SrbFlags, SRB_FLAGS_BYPASS_FROZEN_QUEUE)) ||
            (Unit->IsLocked && !TEST_FLAG(Srb->SrbFlags, SRB_FLAGS_BYPASS_LOCKED_QUEUE)) ||
            Unit->OutstandingRequestCount >= Request->PdoExtension->OutstandingRequestMax ||
            (StrongOrdered && Unit->OutstandingRequestCount))
            continue;

        IoSetCancelRoutine(Request->Irp, NULL);
        RemoveEntryList(&Request->FdoEntry);
        RemoveEntryList(&Request->PdoEntry);
        InsertHeadList(&Unit->ActiveRequestsListHead, &Request->PdoEntry);
        Request->IsOutstanding = TRUE;
        Request->StrongOrdered = StrongOrdered;
        if (StrongOrdered)
            ++Unit->StrongOrderedCount;
        ++Unit->OutstandingRequestCount;
        ++Flow->OutstandingRequestCount;
        PortUpdateDrainedLocked(Fdo);
        return Request;
    }
    return NULL;
}

static
VOID
NTAPI
PortQueueDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2)
{
    PFDO_DEVICE_EXTENSION Fdo = Context;
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    KIRQL CancelIrql;
    PQUEUED_REQUEST_REFERENCE Request;
    ULONG Count;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (Flow->PumpRunning || Flow->Stopping || Flow->IsPaused ||
        Flow->DrainHeld || Flow->IsBusy)
    {
        KeReleaseInStackQueuedSpinLock(&Lock);
        return;
    }
    Flow->PumpRunning = TRUE;
    PortUpdateDrainedLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);

    for (Count = 0; Count < 32; ++Count)
    {
        IoAcquireCancelSpinLock(&CancelIrql);
        KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
        Request = PortSelectRequestLocked(Fdo);
        if (!Request)
        {
            /* Clear running under the same lock as the empty-queue decision. */
            Flow->PumpRunning = FALSE;
            PortUpdateDrainedLocked(Fdo);
        }
        KeReleaseInStackQueuedSpinLock(&Lock);
        IoReleaseCancelSpinLock(CancelIrql);
        if (!Request)
            return;

        /* A pause can race this call, but the already admitted request
         * remains counted until its DMA mappings are released. */
        PortPdoIssueRequest(Request->PdoExtension, Request);
    }

    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    Flow->PumpRunning = FALSE;
    PortUpdateDrainedLocked(Fdo);
    PortKickQueueLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);
}

static
VOID
NTAPI
PortPauseDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2)
{
    PFDO_DEVICE_EXTENSION Fdo = Context;
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    ULONGLONG Now;
    LARGE_INTEGER DueTime;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (!Flow->Stopping && Flow->IsPaused && Flow->PauseDeadline)
    {
        Now = KeQueryInterruptTime();
        if (Now >= Flow->PauseDeadline)
        {
            Flow->IsPaused = FALSE;
            Flow->PauseDeadline = 0;
            PortKickQueueLocked(Fdo);
        }
        else
        {
            /* An old DPC cannot expire a newer pause. */
            DueTime.QuadPart = -(LONGLONG)(Flow->PauseDeadline - Now);
            KeSetTimer(&Flow->PauseTimer, DueTime, &Flow->PauseDpc);
        }
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
}

VOID
PortInitializeAdapterDispatch(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    KeInitializeEvent(&Fdo->FlowControl.DrainedEvent, NotificationEvent, TRUE);
    KeInitializeTimer(&Fdo->FlowControl.PauseTimer);
    KeInitializeDpc(&Fdo->FlowControl.PauseDpc, PortPauseDpc, Fdo);
    KeInitializeDpc(&Fdo->FlowControl.QueueDpc, PortQueueDpc, Fdo);
}

BOOLEAN
PortPauseAdapter(_Inout_ PFDO_DEVICE_EXTENSION Fdo, _In_ ULONG Seconds)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    LARGE_INTEGER DueTime;
    BOOLEAN Success = FALSE;

    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (!Flow->Stopping)
    {
        Flow->IsPaused = TRUE;
        KeCancelTimer(&Flow->PauseTimer);
        Flow->PauseDeadline = 0;
        if (Seconds)
        {
            DueTime.QuadPart = -((LONGLONG)Seconds * 10000000);
            Flow->PauseDeadline = KeQueryInterruptTime() + (ULONGLONG)(-DueTime.QuadPart);
            KeSetTimer(&Flow->PauseTimer, DueTime, &Flow->PauseDpc);
        }
        Success = TRUE;
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
    return Success;
}

BOOLEAN
PortResumeAdapter(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    BOOLEAN Success = FALSE;

    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (!Flow->Stopping)
    {
        Flow->IsPaused = FALSE;
        Flow->PauseDeadline = 0;
        KeCancelTimer(&Flow->PauseTimer);
        PortKickQueueLocked(Fdo);
        Success = TRUE;
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
    return Success;
}

/* A separate lease gate cannot be reopened by StorPortResume or timeout. */
NTSTATUS
PortTryDrainAdapter(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    NTSTATUS Status = STATUS_DEVICE_BUSY;

    if (KeGetCurrentIrql() > DISPATCH_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;

    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (Flow->Stopping)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (!Flow->DrainHeld && !Flow->OutstandingRequestCount &&
             !Flow->SubmissionCallbacks && !Flow->PumpRunning)
    {
        Flow->DrainHeld = TRUE;
        Status = STATUS_SUCCESS;
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
    return Status;
}

NTSTATUS
PortDrainAdapter(_Inout_ PFDO_DEVICE_EXTENSION Fdo, _In_ ULONG Milliseconds)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (Flow->Stopping || Flow->DrainHeld)
    {
        Status = Flow->Stopping ? STATUS_DEVICE_NOT_CONNECTED : STATUS_DEVICE_BUSY;
        KeReleaseInStackQueuedSpinLock(&Lock);
        return Status;
    }
    Flow->DrainHeld = TRUE;
    PortUpdateDrainedLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);

    Timeout.QuadPart = -((LONGLONG)Milliseconds * 10000);
    Status = KeWaitForSingleObject(&Flow->DrainedEvent, Executive, KernelMode, FALSE, &Timeout);
    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (Flow->Stopping)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (Status == STATUS_SUCCESS &&
             (Flow->OutstandingRequestCount || Flow->SubmissionCallbacks || Flow->PumpRunning))
        Status = STATUS_DEVICE_BUSY;
    if (Status != STATUS_SUCCESS)
    {
        Flow->DrainHeld = FALSE;
        PortKickQueueLocked(Fdo);
        if (Status == STATUS_TIMEOUT)
            Status = STATUS_IO_TIMEOUT;
    }
    KeReleaseInStackQueuedSpinLock(&Lock);
    return Status;
}

VOID
PortReleaseAdapterDrain(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    KLOCK_QUEUE_HANDLE Lock;

    KeAcquireInStackQueuedSpinLock(&Fdo->FlowControl.Lock, &Lock);
    Fdo->FlowControl.DrainHeld = FALSE;
    PortKickQueueLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);
}

/* Caller has stopped new admissions to the target unit or adapter. */
static
VOID
PortCancelPending(
    _In_ PFDO_DEVICE_EXTENSION Fdo,
    _In_opt_ PPDO_DEVICE_EXTENSION Unit)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    KIRQL CancelIrql;
    PLIST_ENTRY Entry;
    PQUEUED_REQUEST_REFERENCE Request;

    for (;;)
    {
        Request = NULL;
        IoAcquireCancelSpinLock(&CancelIrql);
        KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
        for (Entry = Flow->FdoBlockedRequestsListHead.Flink;
             Entry != &Flow->FdoBlockedRequestsListHead; Entry = Entry->Flink)
        {
            Request = CONTAINING_RECORD(Entry, QUEUED_REQUEST_REFERENCE, FdoEntry);
            if (!Unit || Request->PdoExtension == Unit)
                break;
            Request = NULL;
        }
        if (Request)
        {
            IoSetCancelRoutine(Request->Irp, NULL);
            RemoveEntryList(&Request->FdoEntry);
            RemoveEntryList(&Request->PdoEntry);
            ++Flow->AdmissionCount;
            PortUpdateDrainedLocked(Fdo);
        }
        KeReleaseInStackQueuedSpinLock(&Lock);
        IoReleaseCancelSpinLock(CancelIrql);
        if (!Request)
            break;
        PortFreeUnissuedRequest(Request, SRB_STATUS_NO_DEVICE, STATUS_NO_SUCH_DEVICE, TRUE);
    }
}

VOID
PortCancelUnitRequests(_Inout_ PPDO_DEVICE_EXTENSION Unit)
{
    PortCancelPending(Unit->FdoExtension, Unit);
}

VOID
PortStartAdapterDispatch(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    KLOCK_QUEUE_HANDLE Lock;

    KeAcquireInStackQueuedSpinLock(&Fdo->FlowControl.Lock, &Lock);
    Fdo->FlowControl.Stopping = FALSE;
    Fdo->FlowControl.IsPaused = FALSE;
    Fdo->FlowControl.PauseDeadline = 0;
    PortKickQueueLocked(Fdo);
    KeReleaseInStackQueuedSpinLock(&Lock);
}

NTSTATUS
PortStopAdapterDispatch(_Inout_ PFDO_DEVICE_EXTENSION Fdo)
{
    PFDO_IO_FLOW_CONTROL Flow = &Fdo->FlowControl;
    KLOCK_QUEUE_HANDLE Lock;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    KeAcquireInStackQueuedSpinLock(&Flow->Lock, &Lock);
    if (Flow->DrainHeld)
    {
        KeReleaseInStackQueuedSpinLock(&Lock);
        return STATUS_DEVICE_BUSY;
    }
    Flow->Stopping = TRUE;
    PortUpdateDrainedLocked(Fdo);
    Flow->PauseDeadline = 0;
    KeCancelTimer(&Flow->PauseTimer);
    KeReleaseInStackQueuedSpinLock(&Lock);

    KeRemoveQueueDpc(&Flow->PauseDpc);
    KeRemoveQueueDpc(&Flow->QueueDpc);
    PortCancelPending(Fdo, NULL);
    PortFlushStarvedRequests(Fdo);

    Timeout.QuadPart = -50000000LL;
    Status = KeWaitForSingleObject(&Flow->DrainedEvent, Executive, KernelMode, FALSE, &Timeout);
    KeFlushQueuedDpcs();
    PortFlushStarvedRequests(Fdo);
    return Status == STATUS_TIMEOUT ? STATUS_IO_TIMEOUT : Status;
}

NTSTATUS
NTAPI
PortPdoScsi(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION Stack;
    PSCSI_REQUEST_BLOCK Srb;
    PPDO_DEVICE_EXTENSION PdoExtension;
    PFDO_DEVICE_EXTENSION FdoExtension;
    DPRINT("PortPdoScsi(%p %p)\n", DeviceObject, Irp);

    Stack = IoGetCurrentIrpStackLocation(Irp);
    Srb = Stack->Parameters.Scsi.Srb;

    if (Srb == NULL) {
        DPRINT1("Srb is NULL!");
        DbgBreakPoint();
        Status = STATUS_UNSUCCESSFUL;

        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = Status;

        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    PdoExtension = (PPDO_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    NT_ASSERT(PdoExtension);
    FdoExtension = PdoExtension->FdoExtension;
    NT_ASSERT(FdoExtension);
    switch (Srb->Function) {
        /* Every SRB reaching the miniport participates in adapter admission. */
        case SRB_FUNCTION_IO_CONTROL:
        case SRB_FUNCTION_EXECUTE_SCSI:
        case SRB_FUNCTION_FLUSH:
        case SRB_FUNCTION_SHUTDOWN:
        {
            KLOCK_QUEUE_HANDLE Lock;
            PQUEUED_REQUEST_REFERENCE RequestReference;

            KeAcquireInStackQueuedSpinLock(&FdoExtension->FlowControl.Lock, &Lock);
            if (FdoExtension->FlowControl.Stopping ||
                PdoExtension->PnpState == dsRemoved ||
                PdoExtension->PnpState == dsSurpriseRemoved)
            {
                KeReleaseInStackQueuedSpinLock(&Lock);
                Status = STATUS_NO_SUCH_DEVICE;
                StorpCompleteRequest(Irp, SRB_STATUS_NO_DEVICE, Status);
                break;
            }
            ++FdoExtension->FlowControl.AdmissionCount;
            PortUpdateDrainedLocked(FdoExtension);
            KeReleaseInStackQueuedSpinLock(&Lock);

            IoMarkIrpPending(Irp);
            Status = PortPdoSrbAllocatePrivateContexts(Srb, PdoExtension, FdoExtension);
            if (Status == STATUS_SUCCESS)
            {
                RequestReference = (PQUEUED_REQUEST_REFERENCE)Srb->OriginalRequest;
                StorpAssignTagToSrb(PdoExtension, Srb);
                PortQueueAdapterRequest(FdoExtension, RequestReference);
            }
            PortFinishAdmission(FdoExtension);
            Status = STATUS_PENDING;
            break;
        }

        case SRB_FUNCTION_CLAIM_DEVICE:
        {
            if (InterlockedCompareExchange(&PdoExtension->IsClaimed, 1, 0))
            {
                Status = STATUS_DEVICE_BUSY;
                StorpCompleteRequest(Irp, SRB_STATUS_BUSY, Status);
                break;
            }

            /* The claimed device object is handed back to the class driver here */
            Srb->DataBuffer = PdoExtension->Device;
            Status = STATUS_SUCCESS;
            StorpCompleteRequest(Irp, SRB_STATUS_SUCCESS, Status);
            break;
        }

        case SRB_FUNCTION_RELEASE_DEVICE:
        {
            InterlockedExchange(&PdoExtension->IsClaimed, 0);

            Status = STATUS_SUCCESS;
            StorpCompleteRequest(Irp, SRB_STATUS_SUCCESS, Status);
            break;
        }

        default:
            DPRINT1("Unsupported Srb Function %02X!", Srb->Function);
            // DbgBreakPoint();
            Status = STATUS_NOT_IMPLEMENTED;
            StorpCompleteRequest(Irp, SRB_STATUS_INVALID_REQUEST, Status);
            break;
    }

    return Status;
}


static
VOID
PortCompleteRequest(
    _In_ PQUEUED_REQUEST_REFERENCE RequestReference)
{
    PSCSI_REQUEST_BLOCK Srb;
    PIRP Irp;
    PFDO_DEVICE_EXTENSION FdoExtension;
    PPDO_DEVICE_EXTENSION PdoExtension;
    KLOCK_QUEUE_HANDLE LockHandle;
    NTSTATUS IoStatus;
    BOOLEAN FromReserve;

    /* Take out our information */
    Srb = RequestReference->Srb;
    Irp = RequestReference->Irp;
    PdoExtension = RequestReference->PdoExtension;
    FdoExtension = PdoExtension->FdoExtension;

    /* The reference is released further down, so remember this while it is still valid */
    FromReserve = RequestReference->FromReserve;

    /* FIXME: DELETE AFTER DEBUG */
    // if (RequestReference->DumpSpecialRequest)
    // {
    //     StorpDumpRequestResponse(RequestReference);
    // }

    DPRINT("Completing request: (%d:%d:%d) ReqRef %p Srb %p Irp %p Tag %x\n",
            Srb->PathId, Srb->TargetId, Srb->Lun, RequestReference, Srb, RequestReference->Irp, Srb->QueueTag);

    /* Return SG list resources back to system */
    if (RequestReference->ScatterGatherList)
    {
        FdoExtension->DmaAdapter->DmaOperations->
            PutScatterGatherList(FdoExtension->DmaAdapter,
                                 (PSCATTER_GATHER_LIST)RequestReference->ScatterGatherList,
                                 RequestReference->WriteToDevice);
        RequestReference->ScatterGatherList = NULL;
    }

    /* A virtual miniport never built a list, so this cannot hang off one */
    if (RequestReference->MappedSystemVa)
    {
        MmUnlockPages(RequestReference->Irp->MdlAddress);
        RequestReference->MappedSystemVa = NULL;
    }

    /* Return the SRB extension before releasing the reserve reference. */
    if (Srb->SrbExtension && !FromReserve)
        ExFreePoolWithTag(Srb->SrbExtension, TAG_SRB_EXTENSION);
    Srb->SrbExtension = NULL;

    KeAcquireInStackQueuedSpinLock(&FdoExtension->FlowControl.Lock, &LockHandle);
    NT_ASSERT(RequestReference->IsOutstanding);
    NT_ASSERT(FdoExtension->FlowControl.OutstandingRequestCount &&
              PdoExtension->FlowControl.OutstandingRequestCount);
    --FdoExtension->FlowControl.OutstandingRequestCount;
    --PdoExtension->FlowControl.OutstandingRequestCount;
    RemoveEntryList(&RequestReference->PdoEntry);
    if (RequestReference->StrongOrdered)
        --PdoExtension->FlowControl.StrongOrderedCount;

    if (FdoExtension->FlowControl.RemainingBusyRequests)
    {
        if (--FdoExtension->FlowControl.RemainingBusyRequests == 0 ||
            !FdoExtension->FlowControl.OutstandingRequestCount)
            FdoExtension->FlowControl.IsBusy = FALSE;
    }
    if (PdoExtension->FlowControl.RemainingBusyRequests)
    {
        if (--PdoExtension->FlowControl.RemainingBusyRequests == 0 ||
            !PdoExtension->FlowControl.OutstandingRequestCount)
            PdoExtension->FlowControl.IsBusy = FALSE;
    }

    /* Keep stop teardown from freeing the adapter while retrying starved IO. */
    ++FdoExtension->FlowControl.AdmissionCount;
    StorpSrbFreeRequestReference(Srb);
    PortUpdateDrainedLocked(FdoExtension);
    PortKickQueueLocked(FdoExtension);
    KeReleaseInStackQueuedSpinLock(&LockHandle);

    switch (SRB_STATUS(Srb->SrbStatus))
    {
        case SRB_STATUS_SUCCESS:
            IoStatus = STATUS_SUCCESS;
            break;

        case SRB_STATUS_BUSY:
            IoStatus = STATUS_DEVICE_BUSY;
            break;

        default:
            IoStatus = STATUS_UNSUCCESSFUL; // FIXME:
            break;
    }
    Irp->IoStatus.Status = IoStatus;
    Irp->IoStatus.Information = Srb->DataTransferLength; /* FIXME: hopefully this is correct */

    /* We just gave memory back, so let one request that ran out of it through */
    if (!FdoExtension->FlowControl.Stopping)
        PortRetryStarvedRequest(FdoExtension);
    PortFinishAdmission(FdoExtension);

    DPRINT("Calling IoCompleteRequest\n");
    IoCompleteRequest(Irp, IO_DISK_INCREMENT);
}


VOID
NTAPI
PortCompletionDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_ PVOID SystemArgument1,
    _In_ PVOID SystemArgument2)
{
    PQUEUED_REQUEST_REFERENCE RequestReference;
    PFDO_DEVICE_EXTENSION FdoExtension;
    PSLIST_ENTRY Entry;
    PSLIST_ENTRY Next;
    ULONG Count = 0;

    DPRINT("PortCompletionDpc(%p %p %p %p)\n", Dpc, Context, SystemArgument1, SystemArgument2);

    /* Take context pointer as FDO extension */
    FdoExtension = (PFDO_DEVICE_EXTENSION)Context;

    /* Flush all entries in the list and complete all requests */
    Entry = InterlockedFlushSList(&FdoExtension->CompletionList);
    while (Entry)
    {
        /* Prepare Next pointer first (Completion routine will free the memory that contains it) */
        Next = Entry->Next;

        /* Get original request */
        RequestReference = CONTAINING_RECORD(Entry, QUEUED_REQUEST_REFERENCE, CompletionEntry);

        /* Call real completion routine */
        PortCompleteRequest(RequestReference);

        /* Move on to next one */
        Entry = Next;
        ++Count;
    }

    DPRINT("Completed %d requests\n", Count);
}


/* EOF */
