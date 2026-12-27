/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Bounded polled AHCI and NVMe hibernation command engines
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * AHCI 1.3.1 command header, H2D register FIS and PRDT; NVM Express
 * base specification submission/completion queues and NVM command set.
 * No probing, mode changes, reset, queue creation, or DMA allocation here.
 */

#pragma once

#include <reactos/drivers/hibdump/hibdumpif.h>

#define PO_DMA_READ    0
#define PO_DMA_WRITE   1
#define PO_DMA_FLUSH   2
#define PO_DMA_POLL_US 10
#define PO_DMA_IO_US   5000000
#define PO_DMA_FLUSH_US 30000000

typedef struct _PO_DUMP_DMA_STATE
{
    PO_HIBER_DMA_TARGET Target;
    ULONG NvmeCid;
    BOOLEAN Failed;
} PO_DUMP_DMA_STATE;

static
BOOLEAN
PopDumpDmaValidate(
    _In_ const PO_HIBER_DMA_TARGET *T)
{
    if (T->LogicalSectorSize != PO_HIBER_DMA_SECTOR || !T->SectorCount ||
        !T->Buffer || T->BufferBytes < PO_HIBER_DMA_BYTES ||
        ((ULONG_PTR)T->Buffer & (PO_HIBER_DMA_BYTES - 1)) ||
        !T->BufferBusAddress || (T->BufferBusAddress & (PO_HIBER_DMA_BYTES - 1)) ||
        T->BufferBusAddress > ~0ULL - PO_HIBER_DMA_BYTES)
        return FALSE;

    if (T->Type == PO_HIBER_DMA_AHCI)
    {
        if (!T->u.Ahci.PortRegisters || !T->u.Ahci.CommandHeader ||
            !T->u.Ahci.CommandTable || T->u.Ahci.Slot >= 32 ||
            !T->u.Ahci.CommandTableBusAddress ||
            ((ULONG_PTR)T->u.Ahci.CommandTable & 127) ||
            (T->u.Ahci.CommandTableBusAddress & 127) ||
            T->u.Ahci.CommandTableBusAddress > ~0ULL - 144 ||
            T->SectorCount > (1ULL << 48))
            return FALSE;

        if (!T->u.Ahci.Address64 &&
            (T->BufferBusAddress > 0xFFFFFFFFULL - (PO_HIBER_DMA_BYTES - 1) ||
             T->u.Ahci.CommandTableBusAddress > 0xFFFFFFFFULL - 143))
            return FALSE;
        return TRUE;
    }

    if (T->Type == PO_HIBER_DMA_NVME)
    {
        return T->u.Nvme.ControllerStatus && T->u.Nvme.SubmissionQueue &&
               T->u.Nvme.CompletionQueue && T->u.Nvme.SubmissionDoorbell &&
               T->u.Nvme.CompletionDoorbell &&
               T->u.Nvme.SubmissionDoorbell != T->u.Nvme.CompletionDoorbell &&
               T->u.Nvme.QueueId && T->u.Nvme.QueueId <= 0xFFFF &&
               T->u.Nvme.QueueDepth >= 2 && T->u.Nvme.QueueDepth <= 1024 &&
               T->u.Nvme.SubmissionTail < T->u.Nvme.QueueDepth &&
               T->u.Nvme.CompletionHead < T->u.Nvme.QueueDepth &&
               T->u.Nvme.CompletionPhase <= 1 &&
               T->u.Nvme.NamespaceId && T->u.Nvme.NamespaceId != MAXULONG;
    }

    return FALSE;
}

static
NTSTATUS
PopDumpAhciCommand(
    _Inout_ PO_DUMP_DMA_STATE *State,
    _In_ ULONG Operation,
    _In_ ULONGLONG Lba,
    _In_ ULONG Count)
{
    PPO_HIBER_DMA_TARGET T = &State->Target;
    volatile ULONG *Port = T->u.Ahci.PortRegisters;
    volatile ULONG *Header = T->u.Ahci.CommandHeader;
    PUCHAR Fis = T->u.Ahci.CommandTable;
    PULONG Prdt = (PULONG)(Fis + 128);
    ULONG Mask = 1UL << T->u.Ahci.Slot;
    ULONG Bytes = Count * PO_HIBER_DMA_SECTOR;
    ULONG Timeout = Operation == PO_DMA_FLUSH ? PO_DMA_FLUSH_US : PO_DMA_IO_US;
    ULONG Elapsed, Status;

    /* PxCMD.ST/FRE, PxCI/PxSACT empty and PxTFD not busy/DRQ. */
    if ((READ_REGISTER_ULONG((PULONG)&Port[6]) & 0x11) != 0x11 ||
        READ_REGISTER_ULONG((PULONG)&Port[14]) ||
        READ_REGISTER_ULONG((PULONG)&Port[13]) ||
        (READ_REGISTER_ULONG((PULONG)&Port[8]) & 0x89))
        return STATUS_DEVICE_BUSY;

    RtlZeroMemory(Fis, 144);
    Fis[0] = 0x27; /* Register host-to-device FIS */
    Fis[1] = 0x80; /* command, not control */
    Fis[2] = Operation == PO_DMA_FLUSH ? 0xEA :
             Operation == PO_DMA_WRITE ? 0x35 : 0x25;
    if (Operation != PO_DMA_FLUSH)
    {
        Fis[4] = (UCHAR)Lba;
        Fis[5] = (UCHAR)(Lba >> 8);
        Fis[6] = (UCHAR)(Lba >> 16);
        Fis[7] = 0x40; /* LBA */
        Fis[8] = (UCHAR)(Lba >> 24);
        Fis[9] = (UCHAR)(Lba >> 32);
        Fis[10] = (UCHAR)(Lba >> 40);
        Fis[12] = (UCHAR)Count;
        Fis[13] = (UCHAR)(Count >> 8);
        Prdt[0] = (ULONG)T->BufferBusAddress;
        Prdt[1] = (ULONG)(T->BufferBusAddress >> 32);
        Prdt[3] = Bytes - 1;
    }

    Header[0] = 5 | (Operation == PO_DMA_WRITE ? 0x40 : 0) |
                (Bytes ? 0x10000 : 0);
    Header[1] = 0;
    Header[2] = (ULONG)T->u.Ahci.CommandTableBusAddress;
    Header[3] = (ULONG)(T->u.Ahci.CommandTableBusAddress >> 32);
    Header[4] = Header[5] = Header[6] = Header[7] = 0;

    /* Exclusive port lease: clear stale W1C status before ringing PxCI. */
    WRITE_REGISTER_ULONG((PULONG)&Port[4], MAXULONG);
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG((PULONG)&Port[14], Mask);

    for (Elapsed = 0; Elapsed < Timeout; Elapsed += PO_DMA_POLL_US)
    {
        Status = READ_REGISTER_ULONG((PULONG)&Port[4]);
        if (Status & 0x7D000000)
            return STATUS_IO_DEVICE_ERROR;
        if (!(READ_REGISTER_ULONG((PULONG)&Port[14]) & Mask))
        {
            KeMemoryBarrier();
            Status |= READ_REGISTER_ULONG((PULONG)&Port[4]);
            if ((Status & 0x7D000000) ||
                (READ_REGISTER_ULONG((PULONG)&Port[8]) & 0xA9) ||
                Header[1] != Bytes)
                return STATUS_IO_DEVICE_ERROR;
            WRITE_REGISTER_ULONG((PULONG)&Port[4], Status);
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(PO_DMA_POLL_US);
    }

    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
PopDumpNvmeCommand(
    _Inout_ PO_DUMP_DMA_STATE *State,
    _In_ ULONG Operation,
    _In_ ULONGLONG Lba,
    _In_ ULONG Count)
{
    PPO_HIBER_DMA_TARGET T = &State->Target;
    volatile ULONG *Sq, *Cq;
    ULONG i, Cid, Next, Status, Completion, Elapsed;
    ULONG Timeout = Operation == PO_DMA_FLUSH ? PO_DMA_FLUSH_US : PO_DMA_IO_US;

    if ((READ_REGISTER_ULONG((PULONG)T->u.Nvme.ControllerStatus) & 3) != 1)
        return STATUS_DEVICE_NOT_READY;

    Sq = T->u.Nvme.SubmissionQueue + T->u.Nvme.SubmissionTail * 16;
    Cq = T->u.Nvme.CompletionQueue + T->u.Nvme.CompletionHead * 4;
    if (((Cq[3] >> 16) & 1) == T->u.Nvme.CompletionPhase)
        return STATUS_DEVICE_BUSY; /* dedicated queue was not empty */

    Cid = (++State->NvmeCid) & 0xFFFF;
    Next = (T->u.Nvme.SubmissionTail + 1) % T->u.Nvme.QueueDepth;
    for (i = 0; i < 16; ++i)
        Sq[i] = 0;
    Sq[0] = (Cid << 16) |
            (Operation == PO_DMA_FLUSH ? 0 : Operation == PO_DMA_WRITE ? 1 : 2);
    Sq[1] = T->u.Nvme.NamespaceId;
    if (Operation != PO_DMA_FLUSH)
    {
        Sq[6] = (ULONG)T->BufferBusAddress; /* PRP1: one aligned DMA page */
        Sq[7] = (ULONG)(T->BufferBusAddress >> 32);
        Sq[10] = (ULONG)Lba;
        Sq[11] = (ULONG)(Lba >> 32);
        Sq[12] = Count - 1; /* zero-based NLB */
    }

    KeMemoryBarrier();
    T->u.Nvme.SubmissionTail = Next;
    WRITE_REGISTER_ULONG((PULONG)T->u.Nvme.SubmissionDoorbell, Next);

    for (Elapsed = 0; Elapsed < Timeout; Elapsed += PO_DMA_POLL_US)
    {
        if ((READ_REGISTER_ULONG((PULONG)T->u.Nvme.ControllerStatus) & 3) != 1)
            return STATUS_IO_DEVICE_ERROR;

        Completion = Cq[3];
        if (((Completion >> 16) & 1) == T->u.Nvme.CompletionPhase)
        {
            KeMemoryBarrier();
            Status = Cq[2]; /* SQID [31:16], SQHD [15:0] */
            if ((Completion & 0xFFFF) != Cid ||
                (Status >> 16) != T->u.Nvme.QueueId ||
                (Status & 0xFFFF) != Next)
                return STATUS_DEVICE_DATA_ERROR;

            if (++T->u.Nvme.CompletionHead == T->u.Nvme.QueueDepth)
            {
                T->u.Nvme.CompletionHead = 0;
                T->u.Nvme.CompletionPhase ^= 1;
            }
            KeMemoryBarrier();
            WRITE_REGISTER_ULONG((PULONG)T->u.Nvme.CompletionDoorbell,
                                 T->u.Nvme.CompletionHead);
            return (Completion >> 17) ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(PO_DMA_POLL_US);
    }

    return STATUS_IO_TIMEOUT;
}

/* Fail closed after any command failure; only the provider may reclaim DMA. */
static
NTSTATUS
PopDumpDmaTransfer(
    _Inout_ PO_DUMP_DMA_STATE *State,
    _In_ ULONG Operation,
    _In_ ULONGLONG Lba,
    _In_ ULONG Count,
    _Inout_opt_ PVOID Buffer)
{
    PUCHAR Data = Buffer;
    ULONG Run, Bytes;
    NTSTATUS Status;

    if (State->Failed || !PopDumpDmaValidate(&State->Target))
        return STATUS_DEVICE_NOT_READY;

    if (Operation > PO_DMA_FLUSH ||
        (Operation == PO_DMA_FLUSH && (Count || Buffer)) ||
        (Operation != PO_DMA_FLUSH && (!Count || !Buffer ||
          Lba >= State->Target.SectorCount ||
          Count > State->Target.SectorCount - Lba)))
        return STATUS_INVALID_PARAMETER;

    do
    {
        Run = min(Count, PO_HIBER_DMA_BYTES / PO_HIBER_DMA_SECTOR);
        Bytes = Run * PO_HIBER_DMA_SECTOR;
        if (Operation == PO_DMA_WRITE)
            RtlCopyMemory(State->Target.Buffer, Data, Bytes);

        if (State->Target.Type == PO_HIBER_DMA_AHCI)
            Status = PopDumpAhciCommand(State, Operation, Lba, Run);
        else
            Status = PopDumpNvmeCommand(State, Operation, Lba, Run);

        if (!NT_SUCCESS(Status))
        {
            State->Failed = TRUE;
            return Status;
        }

        if (Operation == PO_DMA_READ)
            RtlCopyMemory(Data, State->Target.Buffer, Bytes);
        if (Bytes)
            Data += Bytes;
        Count -= Run;
        Lba += Run;
    } while (Count);

    return STATUS_SUCCESS;
}
