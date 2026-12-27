/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Private storage-provider contract for polled hibernation I/O
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

/* Private RC95-OS interface, not a Windows storage DDI. */
static const GUID GUID_PO_HIBER_DMA_INTERFACE =
    {0x4fb1b726, 0xbd89, 0x4bc3, {0x8c, 0x33, 0xd1, 0x58, 0x3e, 0x01, 0xa4, 0xc7}};

#define PO_HIBER_DMA_VERSION 1
#define PO_HIBER_DMA_AHCI    1
#define PO_HIBER_DMA_NVME    2
#define PO_HIBER_DMA_BYTES   4096
#define PO_HIBER_DMA_SECTOR  512

/*
 * All pointer fields refer to nonpaged, CPU-accessible mappings owned by the
 * storage provider. Bus addresses are DMA addresses, not inferred physical
 * addresses. The provider supplies a coherent, page-aligned bounce buffer.
 * Buffers/queues and callbacks must remain resident until release; scratch
 * contents captured in the memory image are not authoritative on resume.
 * Only 512-byte logical sectors and a single pinned physical disk/namespace
 * are supported. No IOMMU mapping or controller reset is performed by PO.
 */
typedef struct _PO_HIBER_DMA_TARGET
{
    ULONG Type;
    ULONG LogicalSectorSize;
    ULONGLONG SectorCount;
    PUCHAR Buffer;
    ULONGLONG BufferBusAddress;
    ULONG BufferBytes;
    union
    {
        struct
        {
            volatile ULONG *PortRegisters;
            volatile ULONG *CommandHeader; /* one reserved 32-byte slot */
            PUCHAR CommandTable;           /* >= 144 bytes, 128-byte aligned */
            ULONGLONG CommandTableBusAddress;
            ULONG Slot;
            BOOLEAN Address64;
        } Ahci;
        struct
        {
            volatile ULONG *ControllerStatus;
            volatile ULONG *SubmissionQueue; /* 64-byte entries */
            volatile ULONG *CompletionQueue; /* 16-byte entries */
            volatile ULONG *SubmissionDoorbell;
            volatile ULONG *CompletionDoorbell;
            ULONG QueueId;
            ULONG QueueDepth;
            ULONG SubmissionTail;
            ULONG CompletionHead;
            ULONG CompletionPhase;
            ULONG NamespaceId;
        } Nvme;
    } u;
} PO_HIBER_DMA_TARGET, *PPO_HIBER_DMA_TARGET;

/*
 * Query on the exact partition's device stack at PASSIVE_LEVEL. The returned
 * interface reference pins the target and DMA resources. Acquire runs at
 * DISPATCH_LEVEL with interrupts disabled and must not wait for interrupts,
 * allocate, or call the regular I/O path. It succeeds ONLY with exclusive
 * access to an idle, enabled AHCI port (reserved slot, LBA48/flush supported)
 * or an empty, dedicated, initialized NVMe I/O queue for the exact namespace.
 * On failure Acquire must leave ordinary I/O usable.
 *
 * Release runs at the same IRQL. It must retire or isolate all outstanding
 * DMA (including on timeout), restore ordinary controller ownership or
 * isolate the controller before returning even on an error. It must never
 * return while DMA could still target memory that may be released. On image resume, Abandon is
 * called instead: the cold-boot hardware state is unrelated to the captured
 * lease. Abandon must clear software ownership without touching stale MMIO.
 * InterfaceDereference runs at PASSIVE_LEVEL after Release/Abandon.
 *
 * A provider unable to satisfy this contract must not expose the interface.
 */
typedef NTSTATUS
(NTAPI *PPO_HIBER_DMA_ACQUIRE)(
    _In_ PVOID Context,
    _Out_ PPO_HIBER_DMA_TARGET Target);

typedef NTSTATUS
(NTAPI *PPO_HIBER_DMA_RELEASE)(
    _In_ PVOID Context,
    _In_ const PO_HIBER_DMA_TARGET *Target,
    _In_ BOOLEAN CommandFailed);

typedef VOID
(NTAPI *PPO_HIBER_DMA_ABANDON)(
    _In_ PVOID Context);

typedef struct _PO_HIBER_DMA_INTERFACE
{
    INTERFACE Header;
    PPO_HIBER_DMA_ACQUIRE Acquire;
    PPO_HIBER_DMA_RELEASE Release;
    PPO_HIBER_DMA_ABANDON Abandon;
} PO_HIBER_DMA_INTERFACE, *PPO_HIBER_DMA_INTERFACE;
