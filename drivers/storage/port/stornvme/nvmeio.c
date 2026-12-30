/*
 * PROJECT:     ReactOS NVM Express Miniport Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Read, write and flush translation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "stornvme.h"
#include "nvmevalidate.h"

#define NDEBUG
#include <debug.h>


/* FUNCTIONS ******************************************************************/

/**
 * @brief Returns the page aligned page that follows the request context.
 *
 * Holds the PRP list of a transfer, or the data of an admin command issued for an SRB.
 */
PVOID
NvmpContextPage(
    _In_ PNVME_REQUEST_CONTEXT Context)
{
    ULONG_PTR Address = (ULONG_PTR)(Context + 1);

    return (PVOID)ROUND_TO_PAGES(Address);
}


/**
 * @brief Fills PRP1 and PRP2 from the scatter gather list, using a PRP list when needed.
 *
 * Only the first entry may have a page offset.
 */
static
BOOLEAN
NvmpBuildPrp(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PNVME_REQUEST_CONTEXT Context,
    _In_ PSTOR_SCATTER_GATHER_LIST ScatterGather,
    _In_ PNVME_COMMAND Command)
{
    PULONGLONG List = NvmpContextPage(Context);
    NVME_PRP_BUILDER Builder = {0};
    PHYSICAL_ADDRESS ListAddress;
    ULONG Element, Length;
    ULONG Total = SrbGetDataTransferLength(Context->Srb);

    for (Element = 0; Element < ScatterGather->NumberOfElements; Element++)
    {
        if (!NvmpAppendPrp(&Builder, List, NVME_MAX_PRP_ENTRIES,
                           Adapter->PageSize, Total,
                           ScatterGather->List[Element].PhysicalAddress.QuadPart,
                           ScatterGather->List[Element].Length))
            return FALSE;
    }

    if (!Total || Builder.Bytes != Total)
        return FALSE;

    Command->PRP1 = Builder.First;
    if (Builder.Count <= 1)
    {
        Command->PRP2 = Builder.Count ? List[0] : 0;
        return TRUE;
    }

    ListAddress = StorPortGetPhysicalAddress(Adapter, NULL, List, &Length);
    if ((ListAddress.QuadPart & (Adapter->PageSize - 1)) ||
        Length < Builder.Count * sizeof(*List))
        return FALSE;

    Command->PRP2 = ListAddress.QuadPart;

    return TRUE;
}


/**
 * @brief Builds an NVM Read or Write command from a SCSI READ or WRITE (10) or (16).
 *
 * The CDB block count must agree with the SRB transfer length and namespace range.
 *
 * @return TRUE if the request is ready to post, FALSE if it was already completed.
 */
BOOLEAN
NvmpBuildReadWrite(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PVOID Srb,
    _In_ PNVME_NAMESPACE Namespace,
    _In_ PNVME_REQUEST_CONTEXT Context,
    _In_ PCDB Cdb)
{
    PNVME_COMMAND Command = &Context->Command;
    PSTOR_SCATTER_GATHER_LIST ScatterGather;
    ULONGLONG BlockAddress;
    ULONG Length, Blocks, Flags;
    BOOLEAN Write, Verify;
    PUCHAR Bytes = (PUCHAR)Cdb;

    Length = SrbGetDataTransferLength(Srb);

    Write = (Bytes[0] == SCSIOP_WRITE || Bytes[0] == SCSIOP_WRITE16);
    Verify = (Bytes[0] == SCSIOP_VERIFY || Bytes[0] == SCSIOP_VERIFY16);
    Flags = SrbGetSrbFlags(Srb) & (SRB_FLAGS_DATA_IN | SRB_FLAGS_DATA_OUT);

    if (Bytes[0] == SCSIOP_READ16 || Bytes[0] == SCSIOP_WRITE16 || Bytes[0] == SCSIOP_VERIFY16)
    {
        REVERSE_BYTES_QUAD(&BlockAddress, &Cdb->CDB16.LogicalBlock);
        Blocks = ((ULONG)Bytes[10] << 24) | ((ULONG)Bytes[11] << 16) |
                 ((ULONG)Bytes[12] << 8) | Bytes[13];
    }
    else
    {
        ULONG Address;
        REVERSE_BYTES(&Address, &Cdb->CDB10.LogicalBlockByte0);
        BlockAddress = Address;
        Blocks = ((ULONG)Bytes[7] << 8) | Bytes[8];
    }

    if (Verify)
    {
        /* NVMe Verify is optional and does not implement SCSI BYTCHK. */
        if (!Adapter->VerifySupported || (Bytes[1] & 0x06) || Length ||
            Blocks > 65536 || BlockAddress > Namespace->BlockCount ||
            (ULONGLONG)Blocks > Namespace->BlockCount - BlockAddress)
        {
            NvmpCompleteIllegalRequest(Adapter, Srb, SRB_STATUS_INVALID_REQUEST,
                                       SCSI_ADSENSE_INVALID_CDB);
            return FALSE;
        }
    }
    else if (!NvmpValidBlockTransfer(BlockAddress, Blocks, Namespace->BlockCount,
                                Namespace->BlockSize, Length,
                                Adapter->MaximumTransferLength) ||
        (Blocks && Flags != (Write ? SRB_FLAGS_DATA_OUT : SRB_FLAGS_DATA_IN)))
    {
        NvmpCompleteIllegalRequest(Adapter, Srb, SRB_STATUS_INVALID_REQUEST,
                                   SCSI_ADSENSE_INVALID_CDB);
        return FALSE;
    }

    if (!Blocks)
    {
        NvmpCompleteRequest(Adapter, Srb, SRB_STATUS_SUCCESS);
        return FALSE;
    }

    Command->CDW0.OPC = Verify ? NVME_NVM_COMMAND_VERIFY :
                        (Write ? NVME_NVM_COMMAND_WRITE : NVME_NVM_COMMAND_READ);
    Command->NSID = Namespace->NamespaceId;
    Command->u.READWRITE.LBALOW = (ULONG)BlockAddress;
    Command->u.READWRITE.LBAHIGH = (ULONG)(BlockAddress >> 32);

    /* 0 based */
    Command->u.READWRITE.CDW12.NLB = Blocks - 1;

    if (Verify)
        return TRUE;

    /* Byte 1 bit 3 in both the 10 and 16 byte forms */
    Command->u.READWRITE.CDW12.FUA = Cdb->CDB10.ForceUnitAccess;

    ScatterGather = StorPortGetScatterGatherList(Adapter, Srb);
    if (ScatterGather == NULL)
    {
        DPRINT1("Request has no scatter gather list\n");
        NvmpCompleteRequest(Adapter, Srb, SRB_STATUS_ERROR);
        return FALSE;
    }

    if (!NvmpBuildPrp(Adapter, Context, ScatterGather, Command))
    {
        NvmpCompleteRequest(Adapter, Srb, SRB_STATUS_ERROR);
        return FALSE;
    }

    return TRUE;
}


/**
 * @brief Builds an NVM Flush for SYNCHRONIZE CACHE (10).
 *
 * @return TRUE if the request is ready to post, FALSE if it was already completed.
 */
BOOLEAN
NvmpBuildFlush(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PVOID Srb)
{
    PNVME_REQUEST_CONTEXT Context = SrbGetMiniportContext(Srb);
    UCHAR Lun = 0xff;
    PNVME_NAMESPACE Namespace;

    SrbGetPathTargetLun(Srb, NULL, NULL, &Lun);

    Namespace = NvmpNamespaceFromLun(Adapter, Lun);
    if (!Namespace)
    {
        NvmpCompleteRequest(Adapter, Srb, SRB_STATUS_NO_DEVICE);
        return FALSE;
    }
    /* No volatile cache, nothing to flush after validating the LUN. */
    if (!Adapter->VolatileWriteCache)
    {
        NvmpCompleteRequest(Adapter, Srb, SRB_STATUS_SUCCESS);
        return FALSE;
    }
    Context->Command.CDW0.OPC = NVME_NVM_COMMAND_FLUSH;
    Context->Command.NSID = Namespace->NamespaceId;

    return TRUE;
}


/**
 * @brief Fills the free command identifier stack.
 *
 * Holds depth - 1 identifiers, since a full queue keeps one slot empty.
 */
VOID
NvmpInitializeCommandIds(
    _In_ PNVME_ADAPTER_EXTENSION Adapter)
{
    ULONG Index;

    Adapter->FreeCommandCount = Adapter->IoQueueDepth - 1;

    for (Index = 0; Index < Adapter->FreeCommandCount; Index++)
        Adapter->FreeCommandIds[Index] = (USHORT)Index;
}


/**
 * @brief Submits a built command to the admin or IO queue.
 */
VOID
NvmpPostCommand(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PVOID Srb)
{
    PNVME_REQUEST_CONTEXT Context;
    NVME_QUEUE_LOCK Lock;
    USHORT CommandId;
    BOOLEAN Submitted = FALSE;

    Context = SrbGetMiniportContext(Srb);

    /* Serializes against the interrupt handler, which also uses the request tables */
    NvmpAcquireQueueLock(Adapter, &Lock);

    /* A reset in progress also empties the free identifier stack */
    if (Adapter->State == NvmeAdapterRunning)
    {
        if (Context->AdminCompletion != NULL)
        {
            Submitted = NvmpSubmitAdminRequest(Adapter, Context);
        }
        else if (Adapter->FreeCommandCount != 0)
        {
            CommandId = Adapter->FreeCommandIds[--Adapter->FreeCommandCount];
            Context->Command.CDW0.CID = CommandId;

            Adapter->Requests[CommandId] = Context;

            NvmpSubmitCommand(Adapter, &Adapter->IoQueue, &Context->Command);
            Submitted = TRUE;
        }
    }

    NvmpReleaseQueueLock(Adapter, &Lock);

    /* Storport will retry it */
    if (!Submitted)
        NvmpCompleteRequest(Adapter, Srb, Adapter->State == NvmeAdapterFailed ?
                            SRB_STATUS_NO_DEVICE : SRB_STATUS_BUSY);
}


/**
 * @brief Completes every outstanding request with SrbStatus.
 *
 * Reset path only, the caller already owns the queues.
 */
VOID
NvmpFailOutstandingRequests(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ UCHAR SrbStatus)
{
    PNVME_REQUEST_CONTEXT Context;
    ULONG CommandId;

    for (CommandId = 0; CommandId < Adapter->IoQueueDepth; CommandId++)
    {
        Context = Adapter->Requests[CommandId];
        if (Context == NULL)
            continue;

        Adapter->Requests[CommandId] = NULL;

        SrbSetDataTransferLength(Context->Srb, 0);
        NvmpCompleteRequest(Adapter, Context->Srb, SrbStatus);
    }

    for (CommandId = 0; CommandId < NVME_ADMIN_SLOTS; CommandId++)
    {
        Context = Adapter->AdminRequests[CommandId];
        if (Context == NULL)
            continue;

        Adapter->AdminRequests[CommandId] = NULL;

        SrbSetDataTransferLength(Context->Srb, 0);
        NvmpCompleteRequest(Adapter, Context->Srb, SrbStatus);
    }

    /* Rebuilt by NvmpInitializeCommandIds once the controller is back */
    Adapter->FreeCommandCount = 0;
}


/**
 * @brief Sense data that describes a failed NVMe command.
 */
typedef struct _NVME_STATUS_SENSE
{
    UCHAR ScsiStatus;
    UCHAR SenseKey;
    UCHAR AdditionalSenseCode;
    UCHAR AdditionalSenseCodeQualifier;
} NVME_STATUS_SENSE, *PNVME_STATUS_SENSE;


/**
 * @brief Maps a generic command status to sense data.
 *
 * @return FALSE if the status is reported without sense data.
 */
static
BOOLEAN
NvmpSenseForGenericStatus(
    _In_ NVME_COMMAND_STATUS Status,
    _Out_ PNVME_STATUS_SENSE Sense)
{
    switch (Status.SC)
    {
        case NVME_STATUS_INVALID_COMMAND_OPCODE:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_ILLEGAL_COMMAND;
            return TRUE;

        case NVME_STATUS_INVALID_FIELD_IN_COMMAND:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_INVALID_CDB;
            return TRUE;

        case NVME_STATUS_COMMAND_ID_CONFLICT:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_INVALID_TOKEN;
            return TRUE;

        case NVME_STATUS_DATA_TRANSFER_ERROR:
        case NVME_STATUS_NVM_CAPACITY_EXCEEDED:
            Sense->SenseKey = SCSI_SENSE_MEDIUM_ERROR;
            return TRUE;

        case NVME_STATUS_COMMAND_ABORTED_DUE_TO_POWER_LOSS_NOTIFICATION:
            Sense->ScsiStatus = SCSISTAT_COMMAND_TERMINATED;
            Sense->SenseKey = SCSI_SENSE_ABORTED_COMMAND;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_WARNING;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_POWER_LOSS_EXPECTED;
            return TRUE;

        case NVME_STATUS_INTERNAL_DEVICE_ERROR:
            Sense->SenseKey = SCSI_SENSE_HARDWARE_ERROR;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_INTERNAL_TARGET_FAILURE;
            return TRUE;

        case NVME_STATUS_COMMAND_ABORT_REQUESTED:
        case NVME_STATUS_COMMAND_ABORTED_DUE_TO_SQ_DELETION:
        case NVME_STATUS_COMMAND_ABORTED_DUE_TO_FAILED_FUSED_COMMAND:
        case NVME_STATUS_COMMAND_ABORTED_DUE_TO_FAILED_MISSING_COMMAND:
            Sense->ScsiStatus = SCSISTAT_COMMAND_TERMINATED;
            Sense->SenseKey = SCSI_SENSE_ABORTED_COMMAND;
            return TRUE;

        case NVME_STATUS_INVALID_NAMESPACE_OR_FORMAT:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_ACCESS_DENIED;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_INVALID_LU_ID;
            return TRUE;

        case NVME_STATUS_COMMAND_SEQUENCE_ERROR:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_COMMAND_SEQUENCE_ERROR;
            return TRUE;

        case NVME_STATUS_INVALID_SGL_LAST_SEGMENT_DESCR:
        case NVME_STATUS_INVALID_NUMBER_OF_SGL_DESCR:
        case NVME_STATUS_DATA_SGL_LENGTH_INVALID:
        case NVME_STATUS_METADATA_SGL_LENGTH_INVALID:
        case NVME_STATUS_SGL_DESCR_TYPE_INVALID:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            return TRUE;

        case NVME_STATUS_NVM_LBA_OUT_OF_RANGE:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_ILLEGAL_BLOCK;
            return TRUE;

        case NVME_STATUS_NVM_NAMESPACE_NOT_READY:
            /* Becoming ready unless the controller says a retry will not help */
            Sense->SenseKey = SCSI_SENSE_NOT_READY;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_LUN_NOT_READY;
            if (!Status.DNR)
                Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_BECOMING_READY;
            return TRUE;

        case NVME_STATUS_NVM_RESERVATION_CONFLICT:
            Sense->ScsiStatus = SCSISTAT_RESERVATION_CONFLICT;
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_COMMAND_SEQUENCE_ERROR;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_PREVIOUS_RESERVATION_CONFLICT;
            return TRUE;

        default:
            return FALSE;
    }
}


/**
 * @brief Maps a command specific status to sense data.
 *
 * @return FALSE if the status is reported without sense data.
 */
static
BOOLEAN
NvmpSenseForCommandSpecificStatus(
    _In_ NVME_COMMAND_STATUS Status,
    _Out_ PNVME_STATUS_SENSE Sense)
{
    switch (Status.SC)
    {
        case NVME_STATUS_COMPLETION_QUEUE_INVALID:
        case NVME_STATUS_INVALID_QUEUE_IDENTIFIER:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_INVALID_FIELD_PARAMETER_LIST;
            return TRUE;

        case NVME_STATUS_MAX_QUEUE_SIZE_EXCEEDED:
        case NVME_STATUS_ABORT_COMMAND_LIMIT_EXCEEDED:
        case NVME_STATUS_ASYNC_EVENT_REQUEST_LIMIT_EXCEEDED:
        case NVME_STATUS_INVALID_FIRMWARE_IMAGE:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            return TRUE;

        case NVME_STATUS_INVALID_FIRMWARE_SLOT:
        case NVME_STATUS_INVALID_INTERRUPT_VECTOR:
        case NVME_STATUS_INVALID_LOG_PAGE:
        case NVME_STATUS_INVALID_QUEUE_DELETION:
        case NVME_STATUS_FEATURE_ID_NOT_SAVEABLE:
        case NVME_STATUS_FEATURE_NOT_CHANGEABLE:
        case NVME_STATUS_FEATURE_NOT_NAMESPACE_SPECIFIC:
        case NVME_STATUS_NVM_CONFLICTING_ATTRIBUTES:
        case NVME_STATUS_NVM_INVALID_PROTECTION_INFORMATION:
        case NVME_STATUS_NVM_ATTEMPTED_WRITE_TO_READ_ONLY_RANGE:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_INVALID_CDB;
            return TRUE;

        case NVME_STATUS_INVALID_FORMAT:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_MEDIUM_FORMAT_CORRUPTED;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_FORMAT_COMMAND_FAILED;
            return TRUE;

        case NVME_STATUS_FIRMWARE_ACTIVATION_REQUIRES_CONVENTIONAL_RESET:
        case NVME_STATUS_FIRMWARE_ACTIVATION_REQUIRES_NVM_SUBSYSTEM_RESET:
            Sense->SenseKey = SCSI_SENSE_UNIT_ATTENTION;
            return TRUE;

        default:
            return FALSE;
    }
}


/**
 * @brief Maps a media and data integrity status to sense data.
 *
 * The application and reference tag errors report ASC 0x11 with ASCQ 2 and 3.
 *
 * @return FALSE if the status is reported without sense data.
 */
static
BOOLEAN
NvmpSenseForMediaStatus(
    _In_ NVME_COMMAND_STATUS Status,
    _Out_ PNVME_STATUS_SENSE Sense)
{
    Sense->SenseKey = SCSI_SENSE_MEDIUM_ERROR;

    switch (Status.SC)
    {
        case NVME_STATUS_NVM_WRITE_FAULT:
            Sense->AdditionalSenseCode = SCSI_ADSENSE_WRITE;
            return TRUE;

        case NVME_STATUS_NVM_UNRECOVERED_READ_ERROR:
            Sense->AdditionalSenseCode = SCSI_ADSENSE_UNRECOVERED_ERROR;
            return TRUE;

        case NVME_STATUS_NVM_END_TO_END_GUARD_CHECK_ERROR:
            Sense->AdditionalSenseCode = SCSI_ADSENSE_CRC_OR_ECC_ERROR;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_LOGICAL_BLOCK_GUARD_CHECK_FAILED;
            return TRUE;

        case NVME_STATUS_NVM_END_TO_END_APPLICATION_TAG_CHECK_ERROR:
            Sense->AdditionalSenseCode = SCSI_ADSENSE_UNRECOVERED_ERROR;
            Sense->AdditionalSenseCodeQualifier = NVME_SENSEQ_APPLICATION_TAG_CHECK_FAILED;
            return TRUE;

        case NVME_STATUS_NVM_END_TO_END_REFERENCE_TAG_CHECK_ERROR:
            Sense->AdditionalSenseCode = SCSI_ADSENSE_UNRECOVERED_ERROR;
            Sense->AdditionalSenseCodeQualifier = NVME_SENSEQ_REFERENCE_TAG_CHECK_FAILED;
            return TRUE;

        case NVME_STATUS_NVM_COMPARE_FAILURE:
            Sense->SenseKey = SCSI_SENSE_MISCOMPARE;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_MISCOMPARE_DURING_VERIFY_OPERATION;
            return TRUE;

        case NVME_STATUS_NVM_ACCESS_DENIED:
            Sense->SenseKey = SCSI_SENSE_ILLEGAL_REQUEST;
            Sense->AdditionalSenseCode = SCSI_ADSENSE_ACCESS_DENIED;
            Sense->AdditionalSenseCodeQualifier = SCSI_SENSEQ_INVALID_LU_ID;
            return TRUE;

        default:
            return FALSE;
    }
}


/**
 * @brief Completes a request whose NVMe command failed.
 *
 * Statuses with no SCSI equivalent complete with SRB_STATUS_ERROR and no sense data.
 */
VOID
NvmpCompleteWithStatus(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PVOID Srb,
    _In_ NVME_COMMAND_STATUS Status)
{
    NVME_STATUS_SENSE Sense;
    BOOLEAN HasSense;

    DPRINT1("Command failed, type %u code 0x%02x\n", Status.SCT, Status.SC);

    RtlZeroMemory(&Sense, sizeof(Sense));
    Sense.ScsiStatus = SCSISTAT_CHECK_CONDITION;

    switch (Status.SCT)
    {
        case NVME_STATUS_TYPE_GENERIC_COMMAND:
            HasSense = NvmpSenseForGenericStatus(Status, &Sense);
            break;

        case NVME_STATUS_TYPE_COMMAND_SPECIFIC:
            HasSense = NvmpSenseForCommandSpecificStatus(Status, &Sense);
            break;

        case NVME_STATUS_TYPE_MEDIA_ERROR:
            HasSense = NvmpSenseForMediaStatus(Status, &Sense);
            break;

        default:
            HasSense = FALSE;
            break;
    }

    SrbSetSrbStatus(Srb, SRB_STATUS_ERROR);

    if (HasSense)
    {
        NvmpSetSenseData(Srb,
                         Sense.ScsiStatus,
                         Sense.SenseKey,
                         Sense.AdditionalSenseCode,
                         Sense.AdditionalSenseCodeQualifier);
    }
    else
    {
        SrbSetScsiStatus(Srb, SCSISTAT_GOOD);
    }

    StorPortNotification(RequestComplete, Adapter, Srb);
}


/**
 * @brief Completes the IO request that a completion entry belongs to.
 */
VOID
NvmpCompleteFromEntry(
    _In_ PNVME_ADAPTER_EXTENSION Adapter,
    _In_ PNVME_COMPLETION_ENTRY Completion)
{
    PNVME_REQUEST_CONTEXT Context;
    USHORT CommandId = Completion->DW3.CID;

    if (Completion->DW2.SQID != Adapter->IoQueue.QueueId ||
        Completion->DW2.SQHD >= Adapter->IoQueue.Depth ||
        CommandId >= Adapter->IoQueueDepth - 1)
    {
        DPRINT1("Completion names command %u, out of range\n", CommandId);
        return;
    }

    Context = Adapter->Requests[CommandId];
    if (Context == NULL)
    {
        DPRINT1("Completion names command %u, which is not outstanding\n", CommandId);
        return;
    }

    Adapter->Requests[CommandId] = NULL;
    Adapter->FreeCommandIds[Adapter->FreeCommandCount++] = CommandId;

    if (Completion->DW3.Status.SC == NVME_STATUS_SUCCESS_COMPLETION &&
        Completion->DW3.Status.SCT == NVME_STATUS_TYPE_GENERIC_COMMAND)
    {
        NvmpCompleteRequest(Adapter, Context->Srb, SRB_STATUS_SUCCESS);
        return;
    }

    NvmpCompleteWithStatus(Adapter, Context->Srb, Completion->DW3.Status);
}
