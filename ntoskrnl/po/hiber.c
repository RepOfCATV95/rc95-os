/*
 * PROJECT:   CATV 95 Kernel
 * LICENSE:   GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * FILE:      ntoskrnl/po/hiber.c
 * PURPOSE:   Hibernation support
 * COPYRIGHT: Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntoskrnl.h>
#include <intrin.h>
#include <reactos/hibersmpformat.h>
#include <reactos/hiberapic.h>
#define NDEBUG
#include <debug.h>
#include "inbv/logo.h"

#define HIBER_MAIN_TAG 'bHoP'
#define HIBER_WAKE_TAG 'WbiH'
#define HIBER_MEMORY_CHUNK_SIZE (64 * 1024)
#define HIBER_LZ_HASH_SIZE 4096
#define HIBER_LZ_MAX_MATCH 18
#define HIBER_LZ_MIN_MATCH 3
#define HIBER_LZ_OFFSET_MASK 0x0FFF
#define HIBER_CHUNK_COMPRESSED 0x80000000UL
#define HIBER_CHUNK_LENGTH_MASK 0x7FFFFFFFUL
#define HIBER_MAX_ULONGLONG ((ULONGLONG)~0ULL)
#define HIBER_CR4_PAE 0x00000020

C_ASSERT(sizeof(KPROCESSOR_STATE) + 15 + 512 <= HIBERFILE_CPU_STATE_MAX_SIZE);

PPOP_HIBER_CONTEXT PopHiberContext;
/* Only the APIC HAL registers these operations. PIC, MPS/x2APIC and
 * alternative HALs leave the dispatch zero; the SMP writer fails closed. */
RC95_HIBER_APIC_OPS PopHiberApicOps;

NTSTATUS
NTAPI
Rc95PoRegisterHiberApic(const RC95_HIBER_APIC_OPS *Ops)
{
    if (!Ops || Ops->Version != RC95_HIBER_APIC_VERSION ||
        !Ops->CaptureLocal || !Ops->RestoreLocal || !Ops->CheckIo || !Ops->RestoreIo ||
        !Ops->RestartProcessor)
        return STATUS_INVALID_PARAMETER;
    if (PopHiberApicOps.Version)
        return STATUS_INVALID_DEVICE_STATE;
    PopHiberApicOps = *Ops;
    return STATUS_SUCCESS;
}

static KSPIN_LOCK PopHiberLock;
static BOOLEAN PopHiberInitialized;
extern PLOADER_PARAMETER_BLOCK KeLoaderBlock;
extern UNICODE_STRING IoArcBootDeviceName;

/* Polled disk writer for the image, see the file for details */
#include "hibdump.inc"

typedef struct _POP_HIBER_SERIALIZATION_CONTEXT
{
    PPOP_HIBER_CONTEXT HiberContext;
    PUCHAR Buffer;
    ULONGLONG TotalPages;       /* Pages that will be written, for progress */
    ULONG LastPercent;
} POP_HIBER_SERIALIZATION_CONTEXT, *PPOP_HIBER_SERIALIZATION_CONTEXT;

static
ULONG
PopHiberCalculateHeaderChecksum(
    _In_ const PO_HIBER_IMAGE_HEADER *Header
)
{
    const ULONG *Words = (const ULONG *)Header;
    ULONG CheckSum = 0;
    ULONG CheckSumIndex = FIELD_OFFSET(PO_HIBER_IMAGE_HEADER, CheckSum) /
                          sizeof(ULONG);
    ULONG Index;

    for (Index = 0; Index < sizeof(*Header) / sizeof(ULONG); Index++)
    {
        if (Index != CheckSumIndex)
            CheckSum ^= Words[Index];
    }

    return CheckSum;
}

static
ULONG
PopHiberCalculateMemoryChecksum(
    _In_reads_bytes_(Length) const VOID *Buffer,
    _In_ ULONG Length
)
{
    const ULONG *Words = Buffer;
    ULONG CheckSum = 0;
    ULONG Index;

    for (Index = 0; Index < Length / sizeof(ULONG); Index++)
        CheckSum ^= Words[Index];

    return CheckSum;
}

/*
 * Small bounded LZ codec used only for hibernation memory chunks. The stream
 * consists of groups of up to eight tokens, preceded by a control byte. A
 * set control bit denotes a two-byte (offset,length) back-reference; a clear
 * bit denotes one literal byte. The offset is 1..4096 and the match length is
 * 3..18. This deliberately avoids depending on pageable RTL compression
 * entry points while the hibernation path is running.
 */
#if defined(HIBERFILE_SUPPORTS_LZ_CHUNKS)
static
ULONG
PopHiberLzHash(
    _In_reads_bytes_(3) const UCHAR *Input)
{
    ULONG Hash = ((ULONG)Input[0] * 251u) ^
                 ((ULONG)Input[1] * 31u) ^ Input[2];
    return Hash & (HIBER_LZ_HASH_SIZE - 1);
}

static
BOOLEAN
PopHiberLzCompress(
    _In_reads_bytes_(InputLength) const UCHAR *Input,
    _In_ ULONG InputLength,
    _Inout_updates_(HIBER_LZ_HASH_SIZE) PULONG HashTable,
    _Out_writes_bytes_(OutputCapacity) PUCHAR Output,
    _In_ ULONG OutputCapacity,
    _Out_ PULONG OutputLength)
{
    ULONG InPos = 0, OutPos = 0;

    if (Input == NULL || Output == NULL || HashTable == NULL ||
        OutputLength == NULL || InputLength == 0)
        return FALSE;

    RtlFillMemory(HashTable,
                  HIBER_LZ_HASH_SIZE * sizeof(*HashTable),
                  0xFF);

    while (InPos < InputLength)
    {
        ULONG ControlPosition;
        UCHAR Control = 0;
        ULONG Token;

        if (OutPos >= OutputCapacity)
            return FALSE;
        ControlPosition = OutPos++;

        for (Token = 0; Token < 8 && InPos < InputLength; ++Token)
        {
            ULONG MatchPosition = 0xFFFFFFFFUL;
            ULONG MatchLength = 0;
            ULONG Hash = 0;

            if (InPos + HIBER_LZ_MIN_MATCH <= InputLength)
            {
                Hash = PopHiberLzHash(Input + InPos);
                MatchPosition = HashTable[Hash];
                HashTable[Hash] = InPos;

                if (MatchPosition != 0xFFFFFFFFUL &&
                    InPos > MatchPosition &&
                    InPos - MatchPosition <= 4096)
                {
                    ULONG Limit = InputLength - InPos;
                    if (Limit > HIBER_LZ_MAX_MATCH)
                        Limit = HIBER_LZ_MAX_MATCH;
                    while (MatchLength < Limit &&
                           Input[MatchPosition + MatchLength] ==
                           Input[InPos + MatchLength])
                    {
                        ++MatchLength;
                    }
                }
            }

            if (MatchLength >= HIBER_LZ_MIN_MATCH)
            {
                ULONG Offset = InPos - MatchPosition;
                USHORT Encoded;

                if (OutPos > OutputCapacity - 2)
                    return FALSE;
                Encoded = (USHORT)(((Offset - 1) & HIBER_LZ_OFFSET_MASK) |
                         ((MatchLength - HIBER_LZ_MIN_MATCH) << 12));
                Output[OutPos++] = (UCHAR)Encoded;
                Output[OutPos++] = (UCHAR)(Encoded >> 8);

                /* Seed hashes for positions skipped by this match. */
                {
                    ULONG Advance = MatchLength;
                    while (Advance > 1 &&
                           InPos + 1 + HIBER_LZ_MIN_MATCH <= InputLength)
                    {
                        ++InPos;
                        --Advance;
                        HashTable[PopHiberLzHash(Input + InPos)] = InPos;
                    }
                    InPos += Advance;
                }
                Control |= (UCHAR)(1u << Token);
            }
            else
            {
                if (OutPos >= OutputCapacity)
                    return FALSE;
                Output[OutPos++] = Input[InPos++];
            }
        }

        Output[ControlPosition] = Control;
    }

    *OutputLength = OutPos;
    return TRUE;
}

#endif /* HIBERFILE_SUPPORTS_LZ_CHUNKS */

static
BOOLEAN
PopHiberFatWriteFits(ULONGLONG Limit, ULONGLONG Offset, ULONG Length)
{
    return !Limit || (Offset <= Limit && (ULONGLONG)Length <= Limit - Offset);
}

static
NTSTATUS
PopHiberWriteAt(
    _In_ PPOP_HIBER_CONTEXT Context,
    _In_reads_bytes_(Length) const VOID *Buffer,
    _In_ ULONG Length,
    _In_ ULONGLONG Offset
)
{
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    NTSTATUS Status;

    if (Context == NULL || Context->LinkFileHandle == NULL ||
        (Length != 0 && Buffer == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Offset > 0x7FFFFFFFFFFFFFFFULL ||
        (ULONGLONG)Length > 0x7FFFFFFFFFFFFFFFULL - Offset)
    {
        return STATUS_INTEGER_OVERFLOW;
    }

    /* Ordinary file I/O can extend EOF; the dump writer must also respect
     * the same FAT ceiling even when a final chunk crosses it. */
    if (!PopHiberFatWriteFits(Context->FatFileLimit, Offset, Length))
        return STATUS_DISK_FULL;

    /* At DISPATCH_LEVEL with interrupts off: no file system, no I/O manager */
    if (Context->DumpStackActive)
        return PopDumpStackWrite(Context->DumpStack, Offset, Buffer, Length);

    FileOffset.QuadPart = (LONGLONG)Offset;
    Status = ZwWriteFile(Context->LinkFileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         (PVOID)Buffer,
                         Length,
                         &FileOffset,
                         NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (IoStatusBlock.Information != Length)
        return STATUS_DEVICE_DATA_ERROR;

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
PopHiberMapPhysicalChunk(
    _In_ PVOID Context,
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ ULONG Length,
    _Out_ PVOID *MappedAddress
)
{
    PPOP_HIBER_SERIALIZATION_CONTEXT Serialization = Context;
    PPOP_HIBER_CONTEXT HiberContext = Serialization->HiberContext;

    if (MappedAddress == NULL || Length == 0)
        return STATUS_INVALID_PARAMETER;

    *MappedAddress = NULL;
#if defined(_M_IX86) || defined(_M_AMD64)
    if (HiberContext->SnapshotWindow)
    {
        NTSTATUS Status = MiHiberMapWindow(HiberContext->SnapshotWindow,
                                           HIBER_MEMORY_CHUNK_SIZE,
                                           PhysicalAddress,
                                           Length);
        if (NT_SUCCESS(Status))
            *MappedAddress = HiberContext->SnapshotWindow;
        return Status;
    }
#else
    UNREFERENCED_PARAMETER(HiberContext);
#endif

    *MappedAddress = MmMapIoSpace(PhysicalAddress, Length, MmCached);
    return *MappedAddress ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
VOID
NTAPI
PopHiberUnmapPhysicalChunk(
    _In_ PVOID Context,
    _In_ PVOID MappedAddress,
    _In_ ULONG Length
)
{
    PPOP_HIBER_SERIALIZATION_CONTEXT Serialization = Context;

#if defined(_M_IX86) || defined(_M_AMD64)
    if (Serialization->HiberContext->SnapshotWindow)
    {
        ASSERT(MappedAddress == Serialization->HiberContext->SnapshotWindow);
        MiHiberClearWindow(MappedAddress, Length);
        return;
    }
#else
    UNREFERENCED_PARAMETER(Serialization);
#endif
    MmUnmapIoSpace(MappedAddress, Length);
}

static
NTSTATUS
NTAPI
PopHiberWriteMemoryChunk(
    _In_ PVOID Context,
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_reads_bytes_(Length) const VOID *MappedAddress,
    _In_ ULONG Length
)
{
    PPOP_HIBER_SERIALIZATION_CONTEXT SerializationContext = Context;
    PPOP_HIBER_CONTEXT HiberContext;
    PO_HIBER_MEMORY_CHUNK ChunkHeader;
    ULONGLONG PayloadSize;
    ULONGLONG ChunkPayloadSize;
    ULONGLONG FileOffset;
    ULONGLONG PageCount;
    ULONG StoredLength = Length;
    PUCHAR StoredBuffer;
    BOOLEAN Compressed = FALSE;
    NTSTATUS Status;

    if (SerializationContext == NULL ||
        SerializationContext->HiberContext == NULL ||
        SerializationContext->Buffer == NULL ||
        MappedAddress == NULL || Length == 0 ||
        Length > HIBER_MEMORY_CHUNK_SIZE ||
        (Length & (PAGE_SIZE - 1)) != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    HiberContext = SerializationContext->HiberContext;
    if (HiberContext->LinkFileHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(SerializationContext->Buffer, MappedAddress, Length);
    StoredBuffer = SerializationContext->Buffer;

#if defined(HIBERFILE_SUPPORTS_LZ_CHUNKS)
    /*
     * The on-disk chunk extension stores a 32-bit original length before the
     * LZ stream. The high bit of ChunkHeader.Length marks this representation;
     * the low 31 bits contain the stored payload length. The checksum always
     * covers the original uncompressed page bytes. Do not enable this define
     * until the boot/resume image reader understands this chunk encoding.
     */
    if (HiberContext->CompressionWorkspace != NULL &&
        HiberContext->CompressedWriteBuffer != NULL &&
        Length <= HIBER_MEMORY_CHUNK_SIZE)
    {
        ULONG EncodedLength = 0;
        PUCHAR Candidate = HiberContext->CompressedWriteBuffer + sizeof(ULONG);
        ULONG CandidateCapacity = HIBER_MEMORY_CHUNK_SIZE +
                                  (HIBER_MEMORY_CHUNK_SIZE / 8) + 16;

        if (PopHiberLzCompress(SerializationContext->Buffer,
                               Length,
                               (PULONG)HiberContext->CompressionWorkspace,
                               Candidate,
                               CandidateCapacity,
                               &EncodedLength) &&
            EncodedLength + sizeof(ULONG) + 8 < Length)
        {
            *(PULONG)HiberContext->CompressedWriteBuffer = Length;
            StoredBuffer = HiberContext->CompressedWriteBuffer;
            StoredLength = EncodedLength + sizeof(ULONG);
            Compressed = TRUE;
        }
    }
#endif /* HIBERFILE_SUPPORTS_LZ_CHUNKS */

    PageCount = Length >> PAGE_SHIFT;
    if (HiberContext->PagesOut > HIBER_MAX_ULONGLONG - PageCount)
        return STATUS_INTEGER_OVERFLOW;

    PayloadSize = ((ULONGLONG)HiberContext->ImageHeader.PayloadSizeHigh << 32) |
                  HiberContext->ImageHeader.PayloadSizeLow;
    ChunkPayloadSize = sizeof(ChunkHeader) + (ULONGLONG)StoredLength;
    if (PayloadSize > HIBER_MAX_ULONGLONG - ChunkPayloadSize ||
        PayloadSize + ChunkPayloadSize >
            0x7FFFFFFFFFFFFFFFULL - sizeof(HiberContext->ImageHeader))
    {
        return STATUS_INTEGER_OVERFLOW;
    }

    FileOffset = sizeof(HiberContext->ImageHeader) + PayloadSize;
    ChunkHeader.PhysicalAddress = (ULONGLONG)PhysicalAddress.QuadPart;
    ChunkHeader.Length = StoredLength |
                          (Compressed ? HIBER_CHUNK_COMPRESSED : 0);
    ChunkHeader.CheckSum =
        (ULONG)ChunkHeader.PhysicalAddress ^
        (ULONG)(ChunkHeader.PhysicalAddress >> 32) ^
        Length ^
        PopHiberCalculateMemoryChecksum(SerializationContext->Buffer, Length);

    Status = PopHiberWriteAt(HiberContext,
                             &ChunkHeader,
                             sizeof(ChunkHeader),
                             FileOffset);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PopHiberWriteAt(HiberContext,
                             StoredBuffer,
                             StoredLength,
                             FileOffset + sizeof(ChunkHeader));
    if (!NT_SUCCESS(Status))
        return Status;

    PayloadSize += ChunkPayloadSize;
    HiberContext->ImageHeader.PayloadSizeLow = (ULONG)PayloadSize;
    HiberContext->ImageHeader.PayloadSizeHigh = (ULONG)(PayloadSize >> 32);
    HiberContext->PagesOut += PageCount;

    /* Progress; 100% is reported once the image header is committed */
    /* Avoid display/driver locks while the other processors are parked. */
    if (SerializationContext->TotalPages != 0 &&
        !(HiberContext->ImageHeader.Flags & RC95_HIBER_SMP_FLAG))
    {
        ULONG Percent = (ULONG)((HiberContext->PagesOut * 100) /
                                SerializationContext->TotalPages);
        ULONG Step = InbvBootDriverInstalled ? 1 : 10;

        if (Percent > 99)
            Percent = 99;
        if (Percent >= SerializationContext->LastPercent + Step)
        {
            SerializationContext->LastPercent = Percent;
            PopHiberUpdateComplete(Percent);
        }
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
PopHiberBuildSerializableRanges(
    _Outptr_result_buffer_(*SerializableRangeCount) PPHYSICAL_MEMORY_RANGE *SerializableRanges,
    _Out_ PULONG SerializableRangeCount
)
{
    PPHYSICAL_MEMORY_RANGE PhysicalRanges;
    PPHYSICAL_MEMORY_RANGE FilteredRanges;
    PLIST_ENTRY Entry;
    ULONGLONG ExcludedCount = 0;
    ULONG PhysicalRangeCount = 0;
    ULONG FilteredRangeCount = 0;
    ULONG RangeIndex;
    ULONG Capacity;

    *SerializableRanges = NULL;
    *SerializableRangeCount = 0;

    PhysicalRanges = MmGetPhysicalMemoryRanges();
    if (PhysicalRanges == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (PhysicalRanges[PhysicalRangeCount].NumberOfBytes.QuadPart != 0)
    {
        if (PhysicalRangeCount == MAXULONG)
        {
            ExFreePool(PhysicalRanges);
            return STATUS_INTEGER_OVERFLOW;
        }
        PhysicalRangeCount++;
    }

    if (PhysicalRangeCount == 0)
    {
        ExFreePool(PhysicalRanges);
        return STATUS_DEVICE_DATA_ERROR;
    }

    if (KeLoaderBlock != NULL)
    {
        for (Entry = KeLoaderBlock->MemoryDescriptorListHead.Flink;
             Entry != &KeLoaderBlock->MemoryDescriptorListHead;
             Entry = Entry->Flink)
        {
            PMEMORY_ALLOCATION_DESCRIPTOR Descriptor =
                CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);

            if (Descriptor->MemoryType == LoaderFirmwarePermanent)
                ExcludedCount++;
        }
    }

    if (ExcludedCount >= MAXULONG ||
        PhysicalRangeCount > MAXULONG / (ULONG)(ExcludedCount + 1))
    {
        ExFreePool(PhysicalRanges);
        return STATUS_INTEGER_OVERFLOW;
    }
    Capacity = PhysicalRangeCount * (ULONG)(ExcludedCount + 1);
    if (Capacity >= MAXULONG / sizeof(*FilteredRanges))
    {
        ExFreePool(PhysicalRanges);
        return STATUS_INTEGER_OVERFLOW;
    }

    FilteredRanges = ExAllocatePoolWithTag(NonPagedPool,
                                           (Capacity + 1) * sizeof(*FilteredRanges),
                                           HIBER_MAIN_TAG);
    if (FilteredRanges == NULL)
    {
        ExFreePool(PhysicalRanges);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (RangeIndex = 0; RangeIndex < PhysicalRangeCount; RangeIndex++)
    {
        ULONGLONG Start = (ULONGLONG)PhysicalRanges[RangeIndex].BaseAddress.QuadPart;
        ULONGLONG End;
        ULONGLONG Cursor;

        if (PhysicalRanges[RangeIndex].NumberOfBytes.QuadPart <= 0 ||
            (ULONGLONG)PhysicalRanges[RangeIndex].NumberOfBytes.QuadPart >
                HIBER_MAX_ULONGLONG - Start)
        {
            ExFreePool(FilteredRanges);
            ExFreePool(PhysicalRanges);
            return STATUS_INTEGER_OVERFLOW;
        }

        End = Start + (ULONGLONG)PhysicalRanges[RangeIndex].NumberOfBytes.QuadPart;
        Cursor = Start;

        if (KeLoaderBlock != NULL)
        {
            for (Entry = KeLoaderBlock->MemoryDescriptorListHead.Flink;
                 Entry != &KeLoaderBlock->MemoryDescriptorListHead;
                 Entry = Entry->Flink)
            {
                PMEMORY_ALLOCATION_DESCRIPTOR Descriptor =
                    CONTAINING_RECORD(Entry, MEMORY_ALLOCATION_DESCRIPTOR, ListEntry);
                ULONGLONG ExcludedStart;
                ULONGLONG ExcludedEnd;

                if (Descriptor->MemoryType != LoaderFirmwarePermanent)
                    continue;

                ExcludedStart = (ULONGLONG)Descriptor->BasePage << PAGE_SHIFT;
                ExcludedEnd = ExcludedStart +
                              ((ULONGLONG)Descriptor->PageCount << PAGE_SHIFT);
                if (ExcludedEnd <= Cursor || ExcludedStart >= End)
                    continue;

                if (ExcludedStart > Cursor)
                {
                    FilteredRanges[FilteredRangeCount].BaseAddress.QuadPart = Cursor;
                    FilteredRanges[FilteredRangeCount].NumberOfBytes.QuadPart =
                        ExcludedStart - Cursor;
                    FilteredRangeCount++;
                }

                if (ExcludedEnd > Cursor)
                    Cursor = ExcludedEnd;
                if (Cursor >= End)
                    break;
            }
        }

        if (Cursor < End)
        {
            FilteredRanges[FilteredRangeCount].BaseAddress.QuadPart = Cursor;
            FilteredRanges[FilteredRangeCount].NumberOfBytes.QuadPart = End - Cursor;
            FilteredRangeCount++;
        }
    }

    ExFreePool(PhysicalRanges);
    if (FilteredRangeCount == 0)
    {
        ExFreePool(FilteredRanges);
        return STATUS_DEVICE_DATA_ERROR;
    }

    RtlZeroMemory(&FilteredRanges[FilteredRangeCount],
                  sizeof(*FilteredRanges));
    *SerializableRanges = FilteredRanges;
    *SerializableRangeCount = FilteredRangeCount;
    return STATUS_SUCCESS;
}

/*
 * Allocate and resolve the complete snapshot working set before capturing
 * processor state. Pool/PFN locks and the system-PTE allocator are not
 * available to a CPU that has parked its peers.
 */
#if defined(CONFIG_SMP) && (defined(_M_IX86) || defined(_M_AMD64))
static NTSTATUS PopHiberReserveRestoreIsland(PPOP_HIBER_CONTEXT Context)
{
    ULONGLONG Size;
    PHYSICAL_ADDRESS Low,High,Boundary;
    if (Context->RestoreIsland || Context->RestoreIslandBytes)
        return STATUS_INVALID_DEVICE_STATE;
    if ((ULONGLONG)MmNumberOfPhysicalPages >
        (HIBER_MAX_ULONGLONG-RC95_HIBER_RESTORE_RESERVED_BYTES-PAGE_SIZE)/
        RC95_HIBER_RESTORE_METADATA_PER_PAGE)
        return STATUS_INTEGER_OVERFLOW;
    Size=RC95_HIBER_RESTORE_RESERVED_BYTES+
        (ULONGLONG)MmNumberOfPhysicalPages*RC95_HIBER_RESTORE_METADATA_PER_PAGE;
    Size=(Size+PAGE_SIZE-1)&~((ULONGLONG)PAGE_SIZE-1);
    if (Size>(SIZE_T)-1 || Size>=RC95_HIBER_RESTORE_MAX_END-0x100000u)
        return STATUS_INSUFFICIENT_RESOURCES;
    Low.QuadPart=0x100000;
    High.QuadPart=RC95_HIBER_RESTORE_MAX_END-1;
    Boundary.QuadPart=0;
    Context->RestoreIsland=MmAllocateContiguousMemorySpecifyCache((SIZE_T)Size,
        Low,High,Boundary,MmCached);
    if (!Context->RestoreIsland)return STATUS_INSUFFICIENT_RESOURCES;
    Context->RestoreIslandPhysical=MmGetPhysicalAddress(Context->RestoreIsland);
    Context->RestoreIslandBytes=(SIZE_T)Size;
    return STATUS_SUCCESS;
}
#endif

static
VOID
PopHiberFreeSnapshot(
    _Inout_ PPOP_HIBER_CONTEXT Context)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

#if defined(_M_IX86) || defined(_M_AMD64)
    if (Context->SnapshotWindow)
    {
        MiHiberReleaseWindow(Context->SnapshotWindow);
        Context->SnapshotWindow = NULL;
    }
#endif
    if (Context->SnapshotBuffer)
    {
        ExFreePoolWithTag(Context->SnapshotBuffer, HIBER_MAIN_TAG);
        Context->SnapshotBuffer = NULL;
    }
    if (Context->SnapshotRanges)
    {
        ExFreePool(Context->SnapshotRanges);
        Context->SnapshotRanges = NULL;
    }
    Context->SnapshotRangeCount = 0;
    if (Context->RestoreIsland)
    {
        MmFreeContiguousMemory(Context->RestoreIsland);
        Context->RestoreIsland=NULL;
        Context->RestoreIslandBytes=0;
        Context->RestoreIslandPhysical.QuadPart=0;
    }
}

static
NTSTATUS
PopHiberPrepareSnapshot(
    _Inout_ PPOP_HIBER_CONTEXT Context,
    _In_ BOOLEAN Polled)
{
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Context->SnapshotRanges == NULL);
    ASSERT(Context->SnapshotBuffer == NULL);
    ASSERT(Context->SnapshotWindow == NULL);

    Status = PopHiberBuildSerializableRanges(&Context->SnapshotRanges,
                                             &Context->SnapshotRangeCount);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Status = PopHiberExcludeDiscardRanges(Context,
                                         &Context->SnapshotRanges,
                                         &Context->SnapshotRangeCount);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Context->SnapshotBuffer =
        ExAllocatePoolWithTag(NonPagedPool, HIBER_MEMORY_CHUNK_SIZE, HIBER_MAIN_TAG);
    if (!Context->SnapshotBuffer)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

#if defined(_M_IX86) || defined(_M_AMD64)
    if (Polled)
    {
        Context->SnapshotWindow = MiHiberReserveWindow(HIBER_MEMORY_CHUNK_SIZE);
        if (!Context->SnapshotWindow)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Failed;
        }
    }
#else
    UNREFERENCED_PARAMETER(Polled);
#endif

#if defined(HIBERFILE_SUPPORTS_LZ_CHUNKS)
    if (Context->CompressionWorkspace == NULL)
    {
        Context->CompressionWorkspace =
            ExAllocatePoolWithTag(NonPagedPool,
                                  HIBER_LZ_HASH_SIZE * sizeof(ULONG),
                                  HIBER_MAIN_TAG);
    }
    if (Context->CompressedWriteBuffer == NULL)
    {
        Context->CompressedWriteBuffer =
            ExAllocatePoolWithTag(NonPagedPool,
                                  HIBER_MEMORY_CHUNK_SIZE +
                                  (HIBER_MEMORY_CHUNK_SIZE / 8) +
                                  sizeof(ULONG) + 16,
                                  HIBER_MAIN_TAG);
    }
#endif
    return STATUS_SUCCESS;

Failed:
    PopHiberFreeSnapshot(Context);
    return Status;
}

static
NTSTATUS
PopHiberSerializeMemory(
    _Inout_ PPOP_HIBER_CONTEXT Context)
{
    PPHYSICAL_MEMORY_RANGE Ranges = Context->SnapshotRanges;
    ULONG RangeCount = Context->SnapshotRangeCount;
    POP_HIBER_SERIALIZATION_CONTEXT SerializationContext;
    ULONGLONG PagesSerialized;
    ULONGLONG BytesSerialized;
    ULONGLONG TotalBytes = 0;
    ULONG RangeIndex;
    NTSTATUS Status;

    if (!Ranges || !RangeCount || !Context->SnapshotBuffer)
        return STATUS_INVALID_DEVICE_STATE;

    for (RangeIndex = 0; RangeIndex < RangeCount; RangeIndex++)
    {
        ULONGLONG RangeBytes = Ranges[RangeIndex].NumberOfBytes.QuadPart;
        if (RangeBytes > HIBER_MAX_ULONGLONG - TotalBytes)
            return STATUS_INTEGER_OVERFLOW;
        TotalBytes += RangeBytes;
    }

    Context->NoRanges = RangeCount;
    Context->PagesOut = 0;
    SerializationContext.HiberContext = Context;
    SerializationContext.TotalPages = TotalBytes >> PAGE_SHIFT;
    SerializationContext.LastPercent = 0;
    SerializationContext.Buffer = Context->SnapshotBuffer;

    /* Compression allocation failure leaves raw chunk I/O valid. */
    Status = MiSerializePhysicalMemory(Ranges,
                                      RangeCount,
                                      HIBER_MEMORY_CHUNK_SIZE,
                                      PopHiberMapPhysicalChunk,
                                      PopHiberUnmapPhysicalChunk,
                                      PopHiberWriteMemoryChunk,
                                      &SerializationContext,
                                      &PagesSerialized,
                                      &BytesSerialized);
    if (!NT_SUCCESS(Status))
        return Status;

    if (PagesSerialized == 0 || PagesSerialized != Context->PagesOut)
        return STATUS_DEVICE_DATA_ERROR;

    Context->ImageHeader.PageCountLow = (ULONG)PagesSerialized;
    Context->ImageHeader.PageCountHigh = (ULONG)(PagesSerialized >> 32);
    /* A v5 commit is not published until all processor and RAM data has
     * reached stable storage. The caller owns final flush/invalidation. */
    if (Context->ImageHeader.Version == RC95_HIBER_SMP_VERSION)
    {
        Status = PopDumpStackFlush(Context->DumpStack);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Context->ImageHeader.Flags |= HIBERFILE_FLAG_IMAGE_COMPLETE;
    return PopHiberWriteImageHeader(Context);
}

#if defined(CONFIG_SMP) && (defined(_M_IX86) || defined(_M_AMD64))
/*
 * SMP image writer entry for the HAL resume coordinator. All allocations,
 * BSP capture, RTC metadata and dump-stack setup must have completed before
 * parking APs. The caller retains the rendezvous until either AP restart
 * succeeds or the image has been invalidated and the live CPUs thawed.
 * Do not invoke the ordinary filesystem writer with parked CPUs.
 */
NTSTATUS
NTAPI
PopHiberSerializeSmpSnapshot(
    _Inout_ PPOP_HIBER_CONTEXT Context,
    _In_ PPOP_HIBER_SMP_CONTEXT Rendezvous)
{
    RC95_HIBER_SMP_TABLE *Table;
    PVOID Buffer;
    ULONG Length;
    NTSTATUS Status;

    if (!Context || !Context->DumpStackActive || !Context->DumpStack ||
        !Context->SnapshotWindow || !Context->SnapshotRanges ||
        !Context->SnapshotBuffer || !Context->WakeState ||
        !Context->HiberMetadataSaved ||
        Context->ImageHeader.CpuStateVersion != HIBERFILE_CPU_STATE_VERSION ||
        Context->ImageHeader.CpuStateSize != sizeof(KPROCESSOR_STATE) ||
        Context->ImageHeader.FxStateOffset != sizeof(KPROCESSOR_STATE) ||
        Context->ImageHeader.FxStateSize != 512 ||
        !Context->ImageHeader.ResumeFlagPhysicalAddress ||
        (Context->ImageHeader.ResumeFlagPhysicalAddress & 3) ||
        (Context->ImageHeader.Flags & ~(HIBERFILE_FLAG_HAS_RTC_TIME |
            HIBERFILE_FLAG_HAS_CPU_STATE | HIBERFILE_FLAG_HAS_FPU_STATE |
            HIBERFILE_FLAG_HAS_FX_STATE | HIBERFILE_FLAG_UNIPROCESSOR)) ||
        (Context->WakeState->SpecialRegisters.Cr4 & (1u << 18)) ||
        (Context->ImageHeader.Flags & (HIBERFILE_FLAG_HAS_CPU_STATE |
                                       HIBERFILE_FLAG_HAS_FPU_STATE |
                                       HIBERFILE_FLAG_HAS_FX_STATE)) !=
                                      (HIBERFILE_FLAG_HAS_CPU_STATE |
                                       HIBERFILE_FLAG_HAS_FPU_STATE |
                                       HIBERFILE_FLAG_HAS_FX_STATE) ||
        Context->ImageHeader.PayloadSizeLow || Context->ImageHeader.PayloadSizeHigh ||
        Context->ImageHeader.PageCountLow || Context->ImageHeader.PageCountHigh)
        return STATUS_INVALID_DEVICE_STATE;

#if defined(_M_IX86)
    if (Context->WakeState->SpecialRegisters.Cr4 & HIBER_CR4_PAE)
        return STATUS_NOT_SUPPORTED;
#endif
    Status = PopHiberBuildProcessorTable(Rendezvous, &Buffer, &Length);
    if (!NT_SUCCESS(Status))
        return Status;
    Table = Buffer;

    Context->SmpRendezvous = Rendezvous;
    Context->ImageHeader.Version = RC95_HIBER_SMP_VERSION;
    Context->ImageHeader.ProcessorCount = Table->ProcessorCount;
    Context->ImageHeader.Reserved = Length;
    Context->ImageHeader.Flags &= ~(HIBERFILE_FLAG_UNIPROCESSOR |
                                    HIBERFILE_FLAG_IMAGE_COMPLETE);
    Context->ImageHeader.Flags |= RC95_HIBER_SMP_FLAG;

    /* Invalidate any previous commit before modifying the payload. */
    Status = PopHiberWriteImageHeader(Context);
    if (NT_SUCCESS(Status))
        Status = PopDumpStackFlush(Context->DumpStack);
    if (!NT_SUCCESS(Status))
    {
        Context->SmpRendezvous = NULL;
        return Status;
    }

    Status = PopHiberWriteAt(Context, Buffer, Length, sizeof(Context->ImageHeader));
    if (NT_SUCCESS(Status))
    {
        /* Existing chunk-offset arithmetic now starts after the CPU table.
         * PageCount excludes processor metadata; PayloadSize includes it. */
        Context->ImageHeader.PayloadSizeLow = Length;
        Status = PopHiberSerializeMemory(Context);
    }
    if (NT_SUCCESS(Status))
        Status = PopDumpStackFlush(Context->DumpStack);
    if (!NT_SUCCESS(Status))
    {
        /* A failed write/flush cannot be advertised as complete. Try to
         * durably revoke it while the polled stack and rendezvous are live. */
        Context->ImageHeader.Flags &= ~HIBERFILE_FLAG_IMAGE_COMPLETE;
        Context->SmpRendezvous = NULL;
        (VOID)PopHiberWriteImageHeader(Context);
        (VOID)PopDumpStackFlush(Context->DumpStack);
    }
    return Status;
}
#endif

static
VOID
PopInitializeHiberContext(
    _Inout_ PPOP_HIBER_CONTEXT Context)
{
    RtlZeroMemory(Context, sizeof(*Context));
    Context->Lock = &PopHiberLock;
    Context->WriteToFile = TRUE;
    InitializeListHead(&Context->ClonedRanges);
}

/* Initialize hibernation state during phase-0 power-manager startup. */
NTSTATUS
NTAPI
PopHiberInitSystem(
    VOID
)
{
    if (PopHiberInitialized)
        return STATUS_SUCCESS;

    KeInitializeSpinLock(&PopHiberLock);
    PopHiberInitialized = TRUE;

    PopHiberContext = ExAllocatePoolWithTag(NonPagedPool,
                                            sizeof(POP_HIBER_CONTEXT),
                                            HIBER_MAIN_TAG);
    if (PopHiberContext == NULL)
    {
        PopHiberInitialized = FALSE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PopInitializeHiberContext(PopHiberContext);
    PopCapabilities.HiberFilePresent = FALSE;

    return STATUS_SUCCESS;
}

#if defined(_M_IX86) || defined(_M_AMD64)
/*
 * Called on the resumed system, right after RtlCaptureContext returned for
 * the second time. The processor is in whatever state the resume stub left
 * it in. The state saved before hibernating is in the image header, which
 * comes back with the rest of memory. Put it back in the processor, including
 * the parts that are not in the saved context (MSRs, FPU/SSE state).
 */
static
NTSTATUS
PopHiberRestoreProcessorState(
    _Inout_ PPOP_HIBER_CONTEXT Context
)
{
    PO_HIBER_IMAGE_HEADER *Header = &Context->ImageHeader;
    DECLSPEC_ALIGN(16) UCHAR FxStateBuffer[512];
    BOOLEAN Interrupts;
    ULONG Cr0;

    if (!(Header->Flags & HIBERFILE_FLAG_HAS_CPU_STATE) ||
        Header->CpuStateVersion != HIBERFILE_CPU_STATE_VERSION ||
        Header->CpuStateSize != sizeof(*Context->WakeState) ||
        Context->WakeState == NULL)
    {
        return STATUS_DEVICE_DATA_ERROR;
    }

    if ((Header->Flags & HIBERFILE_FLAG_HAS_FX_STATE) &&
        (Header->FxStateSize != sizeof(FxStateBuffer) ||
         Header->FxStateOffset > HIBERFILE_CPU_STATE_MAX_SIZE ||
         Header->FxStateSize >
             HIBERFILE_CPU_STATE_MAX_SIZE - Header->FxStateOffset))
    {
        return STATUS_DEVICE_DATA_ERROR;
    }

    /* The header is not suitably aligned for a KPROCESSOR_STATE */
    RtlCopyMemory(Context->WakeState, Header->CpuState, sizeof(*Context->WakeState));

    Interrupts = KeDisableInterrupts();

    KiRestoreProcessorControlState(Context->WakeState);
    KiRestoreProcessorMsrState();

    if (Header->Flags & HIBERFILE_FLAG_HAS_FPU_STATE)
    {
        Cr0 = __readcr0();
        __writecr0(Cr0 & ~(CR0_MP | CR0_EM | CR0_TS));

        if (Header->Flags & HIBERFILE_FLAG_HAS_FX_STATE)
        {
            RtlCopyMemory(FxStateBuffer,
                          Header->CpuState + Header->FxStateOffset,
                          sizeof(FxStateBuffer));
#if defined(_M_AMD64)
            _fxrstor64(FxStateBuffer);
#else
            Ke386RestoreFpuState((PFX_SAVE_AREA)FxStateBuffer);
#endif
        }
#if defined(_M_IX86)
        else
        {
            /* Pre-FXSR CPUs: the FNSAVE image is in the saved context */
            Ke386RestoreFpuState(
                (PFX_SAVE_AREA)&Context->WakeState->ContextFrame.FloatSave);
        }
#endif

        __writecr0(Cr0);
    }

    KeRestoreInterrupts(Interrupts);
    return STATUS_SUCCESS;
}
#endif

NTSTATUS
NTAPI
PopHiberSystemHandlerEx(
    _In_ PVOID SystemContext,
    _In_ BOOLEAN RequireDumpStack,
    _In_opt_ PPOP_HIBER_ENTER_FINAL EnterFinal,
    _In_opt_ PVOID FinalContext
)
{
#if !defined(_M_IX86) && !defined(_M_AMD64)
    UNREFERENCED_PARAMETER(SystemContext);
    UNREFERENCED_PARAMETER(RequireDumpStack);
    UNREFERENCED_PARAMETER(EnterFinal);
    UNREFERENCED_PARAMETER(FinalContext);
    return STATUS_NOT_SUPPORTED;
#else
    PPOP_HIBER_CONTEXT Context = SystemContext;
    BOOLEAN Interrupts;
    BOOLEAN UseDumpStack;
    KIRQL OldIrql;
    NTSTATUS Status, FlushStatus, ReleaseStatus;
    IO_STATUS_BLOCK FlushIoStatus;
#if defined(CONFIG_SMP)
    PPOP_HIBER_SMP_CONTEXT Rendezvous = NULL;
#else
    UNREFERENCED_PARAMETER(EnterFinal);
    UNREFERENCED_PARAMETER(FinalContext);
#endif

    if (Context == NULL)
        return STATUS_INVALID_PARAMETER;

    Context->Status = STATUS_SUCCESS;
    RtlZeroMemory(&Context->ImageHeader, sizeof(Context->ImageHeader));
    Context->PagesOut = 0;
    Context->NoRanges = 0;
    Context->HiberMetadataSaved = FALSE;
    Context->HiberStatusScreenInitialized = FALSE;
    Context->ResumeFlag = 0;
    /* Production callers still have no certified final S4 backend.
     * An SMP transaction can only run with a prepared, nonblocking backend
     * and on an already pinned BSP. Never commit via the legacy UP path. */
    if (KeNumberProcessors != 1)
    {
#if defined(CONFIG_SMP)
        if (!EnterFinal || KeGetCurrentIrql()!=PASSIVE_LEVEL ||
            KeGetCurrentProcessorNumber()!=0 || KeGetCurrentThread()->Affinity!=1 ||
            PsGetCurrentProcess()!=PsInitialSystemProcess)
            return STATUS_NOT_SUPPORTED;
        RequireDumpStack=TRUE;
#else
        return STATUS_NOT_SUPPORTED;
#endif
    }

    if (Context->WakeState == NULL)
    {
        Context->WakeState = ExAllocatePoolWithTag(NonPagedPool,
                                                   sizeof(KPROCESSOR_STATE),
                                                   HIBER_WAKE_TAG);
        if (Context->WakeState == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Context->WakeState, sizeof(*Context->WakeState));

    /*
     * Try to get a dump stack for the hibernation file. With one, the whole
     * image is written at DISPATCH_LEVEL with interrupts off, so memory does
     * not change while it is saved. Without one (no legacy IDE disk, ...)
     * the image is written through the file system at PASSIVE_LEVEL, as
     * before. This has to be done now, it needs PASSIVE_LEVEL.
     */
    /*
     * PopDumpStackInitialize deliberately rejects Btrfs volumes with more
     * than one member.  The filesystem's GET_HIBER_MAPPING ABI describes
     * chunk stripes, but the legacy polled ATA writer below still has a
     * single-disk target and cannot safely emit RAID0/10 or parity writes.
     * On rejection, keep the ordinary filesystem-mediated write path; never
     * reinterpret a member-local LCN as a volume-wide physical address.
     */
    UseDumpStack = NT_SUCCESS(PopDumpStackInitialize(Context));
    if (RequireDumpStack && !UseDumpStack)
        return STATUS_NOT_SUPPORTED;

#if defined(CONFIG_SMP)
    if (KeNumberProcessors != 1)
    {
        Status=PopHiberReserveRestoreIsland(Context);
        if (!NT_SUCCESS(Status))
        {
            PopDumpStackFree(Context);
            return Status;
        }
    }
#endif
    Status = PopHiberPrepareSnapshot(Context, UseDumpStack);
    if (!NT_SUCCESS(Status))
    {
        PopDumpStackFree(Context);
        return Status;
    }

#if defined(CONFIG_SMP)
    if (KeNumberProcessors != 1)
    {
        Context->SmpRendezvous=NULL;
        Status=PopHiberPrepareProcessorRendezvous(&Rendezvous);
        if (NT_SUCCESS(Status))
            Status=PopSaveHiberContextState(Context);
        if (!NT_SUCCESS(Status))
        {
            PopHiberDestroyProcessorRendezvous(Rendezvous);
            PopDumpStackFree(Context);
            PopHiberFreeSnapshot(Context);
            return Status;
        }
    }
#endif

    /*
     * Capture the processor and FPU state at DISPATCH_LEVEL with interrupts
     * off: no thread switch, DPC or interrupt handler may change the
     * registers between the capture, the test of ResumeFlag below and the
     * copy into the image header. The IRQL is part of the captured state
     * (CR8 on amd64), so the resumed system comes back at DISPATCH_LEVEL too.
     *
     * With a dump stack IRQL and interrupts stay like this until the image
     * is written. Without one they are put back before, since ZwWriteFile
     * needs PASSIVE_LEVEL and working disk interrupts.
     *
     * The captured context has IF clear, so the resumed system also arrives
     * here with interrupts off and leaves at the same place.
     */
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    Interrupts = KeDisableInterrupts();

    if (UseDumpStack)
    {
        Status = PopDumpStackBegin(Context);
        if (!NT_SUCCESS(Status))
        {
            KeRestoreInterrupts(Interrupts);
            KeLowerIrql(OldIrql);
#if defined(CONFIG_SMP)
            PopHiberDestroyProcessorRendezvous(Rendezvous);
#endif
            PopDumpStackFree(Context);
            PopHiberFreeSnapshot(Context);
            return Status;
        }
    }
#if defined(CONFIG_SMP)
    if (Rendezvous)
    {
        Status=PopHiberParkProcessors(Rendezvous);
        if (!NT_SUCCESS(Status))
        {
            PopHiberThawProcessors(Rendezvous);
            (VOID)PopDumpStackEnd(Context,FALSE);
            KeRestoreInterrupts(Interrupts);
            KeLowerIrql(OldIrql);
            PopHiberDestroyProcessorRendezvous(Rendezvous);
            PopDumpStackFree(Context);
            PopHiberFreeSnapshot(Context);
            return Status;
        }
    }
#endif

    /*
     * The control state is saved once, before the context. The context is
     * captured here and not in a helper such as KeSaveStateForHibernate: the
     * resumed system continues right after the capture, and the frame of a
     * helper that has returned is long gone by the time the image is taken
     * (the calls below reuse that part of the stack), so returning from it
     * would use a clobbered return address. This frame is alive until the
     * function returns.
     */
    KiSaveProcessorControlState(Context->WakeState);
    RtlCaptureContext(&Context->WakeState->ContextFrame);

    /*
     * On the resumed system execution continues right here. Nothing below
     * may run again: it would overwrite the CPU state that was stored in the
     * image header before hibernating with the one of the resumed machine.
     */
    if (Context->ResumeFlag)
    {
        /*
         * The image was taken while the dump stack was active. On this
         * machine the disk is not in the state it expects, and the stack
         * (allocated before the image was taken) is no longer needed.
         */
        Context->DumpStackActive = FALSE;
        (VOID)PopDumpStackEnd(Context, TRUE);

        Status = PopHiberRestoreProcessorState(Context);

        /* The snapshot may contain a live mapping of the PTE page itself.
         * Clear every reserved slot before interrupts or other CPUs run. */
        if (Context->SnapshotWindow)
            MiHiberClearWindow(Context->SnapshotWindow, HIBER_MEMORY_CHUNK_SIZE);

#if defined(CONFIG_SMP)
        if (Context->ImageHeader.Version == RC95_HIBER_SMP_VERSION)
        {
            if (!NT_SUCCESS(Status) || !Context->SmpRendezvous)
                KeBugCheckEx(INTERNAL_POWER_ERROR, 0, Status, 0, 0);
            Status = PopHiberRestartProcessors(Context->SmpRendezvous);
            if (!NT_SUCCESS(Status))
                KeBugCheckEx(INTERNAL_POWER_ERROR, 0, Status, 0, 0);
        }
#endif
        KeRestoreInterrupts(Interrupts);
        KeLowerIrql(OldIrql);
#if defined(CONFIG_SMP)
        if (Context->ImageHeader.Version == RC95_HIBER_SMP_VERSION)
        {
            PopHiberDestroyProcessorRendezvous(Context->SmpRendezvous);
            Context->SmpRendezvous = NULL;
        }
#endif
        PopDumpStackFree(Context);
        PopHiberFreeSnapshot(Context);
        return Status;
    }

#if defined(_M_IX86)
    if (Context->WakeState->SpecialRegisters.Cr4 & HIBER_CR4_PAE)
    {
#if defined(CONFIG_SMP)
        PopHiberThawProcessors(Rendezvous);
#endif
        (VOID)PopDumpStackEnd(Context, FALSE);
        KeRestoreInterrupts(Interrupts);
        KeLowerIrql(OldIrql);
#if defined(CONFIG_SMP)
        PopHiberDestroyProcessorRendezvous(Rendezvous);
#endif
        PopDumpStackFree(Context);
        PopHiberFreeSnapshot(Context);
        return STATUS_NOT_SUPPORTED;
    }
#endif

    Context->ImageHeader.CpuStateVersion = HIBERFILE_CPU_STATE_VERSION;
    Context->ImageHeader.CpuStateSize = sizeof(*Context->WakeState);
    Context->ImageHeader.ProcessorCount = 1;
    Context->ImageHeader.Flags |= HIBERFILE_FLAG_HAS_CPU_STATE |
                                  HIBERFILE_FLAG_UNIPROCESSOR;
#if defined(_M_AMD64)
    if (KeI386NpxPresent)
    {
        ULONG Cr0;
        PUCHAR FxState;
        DECLSPEC_ALIGN(16) UCHAR FxStateBuffer[512];

        Context->ImageHeader.Flags |= HIBERFILE_FLAG_HAS_FPU_STATE |
                                      HIBERFILE_FLAG_HAS_FX_STATE;
        FxState = Context->ImageHeader.CpuState +
                  sizeof(*Context->WakeState);
        Context->ImageHeader.FxStateOffset =
            (ULONG)(FxState - Context->ImageHeader.CpuState);
        Context->ImageHeader.FxStateSize = sizeof(FxStateBuffer);

        Cr0 = __readcr0();
        __writecr0(Cr0 & ~(CR0_MP | CR0_EM | CR0_TS));
        _fxsave64(FxStateBuffer);
        __writecr0(Cr0);
        RtlCopyMemory(FxState, FxStateBuffer, sizeof(FxStateBuffer));
    }
#else
    if (KeI386NpxPresent)
    {
        ULONG Cr0;

        Context->ImageHeader.Flags |= HIBERFILE_FLAG_HAS_FPU_STATE;
        Cr0 = __readcr0();
        __writecr0(Cr0 & ~(CR0_MP | CR0_EM | CR0_TS));

        if (KeI386FxsrPresent)
        {
            PUCHAR FxState;
            DECLSPEC_ALIGN(16) UCHAR FxStateBuffer[512];

            FxState = Context->ImageHeader.CpuState +
                      sizeof(*Context->WakeState);
            Context->ImageHeader.FxStateOffset =
                (ULONG)(FxState - Context->ImageHeader.CpuState);
            Context->ImageHeader.FxStateSize = 512;
            Context->ImageHeader.Flags |= HIBERFILE_FLAG_HAS_FX_STATE;
            Ke386SaveFpuState((PFX_SAVE_AREA)FxStateBuffer);
            RtlCopyMemory(FxState, FxStateBuffer, sizeof(FxStateBuffer));
        }
        else
        {
            Ke386SaveFpuState(
                (PFX_SAVE_AREA)&Context->WakeState->ContextFrame.FloatSave);
            Ke386RestoreFpuState(
                (PFX_SAVE_AREA)&Context->WakeState->ContextFrame.FloatSave);
        }

        __writecr0(Cr0);
    }
#endif

    Context->ImageHeader.ResumeFlagPhysicalAddress =
        MmGetPhysicalAddress((PVOID)&Context->ResumeFlag).QuadPart;
    RtlCopyMemory(Context->ImageHeader.CpuState,
                  Context->WakeState,
                  sizeof(*Context->WakeState));

    if (UseDumpStack)
    {
        /* Everything from here on is written by polling, at this IRQL */
        Context->DumpStackActive = TRUE;
    }
    else
    {
        /* The state is complete; the rest is file I/O at PASSIVE_LEVEL */
        KeRestoreInterrupts(Interrupts);
        KeLowerIrql(OldIrql);
    }

    Status = PopSaveHiberContextState(Context);
#if defined(CONFIG_SMP)
    if (Rendezvous)
    {
        NTSTATUS RevokeStatus;
        if (NT_SUCCESS(Status))
            Status=PopHiberSerializeSmpSnapshot(Context,Rendezvous);
        if (NT_SUCCESS(Status))
        {
            /* This is the only allowed post-commit transition. Ordinary
             * power IRPs would require the parked processors to run. */
            Status=EnterFinal(FinalContext);
            if (NT_SUCCESS(Status)) Status=STATUS_UNSUCCESSFUL;
        }
        /* Every return is an abort, including a failed final commit.
         * Revoke while storage is polled and APs are still frozen. If
         * durable revocation is impossible, never resume live scheduling. */
        Context->ImageHeader.Flags&=~HIBERFILE_FLAG_IMAGE_COMPLETE;
        RevokeStatus=PopHiberWriteImageHeader(Context);
        if (NT_SUCCESS(RevokeStatus))
            RevokeStatus=PopDumpStackFlush(Context->DumpStack);
        if (!NT_SUCCESS(RevokeStatus))
            KeBugCheckEx(INTERNAL_POWER_ERROR,0,RevokeStatus,Status,0);
        Context->SmpRendezvous=NULL;
    }
    else
#endif
    if (NT_SUCCESS(Status))
        Status = PopHiberSerializeMemory(Context);

    /* Persist all payload bytes before publishing the complete header.
     * The final flush below makes that header durable as a separate commit. */
    if (NT_SUCCESS(Status))
    {
        if (UseDumpStack)
            Status = PopDumpStackFlush(Context->DumpStack);
        else
            Status = ZwFlushBuffersFile(Context->LinkFileHandle, &FlushIoStatus);
    }
    if (NT_SUCCESS(Status))
    {
        Context->ImageHeader.Flags |= HIBERFILE_FLAG_IMAGE_COMPLETE;
        Status = PopHiberWriteImageHeader(Context);
        if (!UseDumpStack && NT_SUCCESS(Status))
            Status = ZwFlushBuffersFile(Context->LinkFileHandle, &FlushIoStatus);
    }

    if (UseDumpStack)
    {
        FlushStatus = PopDumpStackFlush(Context->DumpStack);
        Context->DumpStackActive = FALSE;
        ReleaseStatus = PopDumpStackEnd(Context, FALSE);
#if defined(CONFIG_SMP)
        if (Rendezvous) PopHiberThawProcessors(Rendezvous);
#endif
        KeRestoreInterrupts(Interrupts);
        KeLowerIrql(OldIrql);
#if defined(CONFIG_SMP)
        PopHiberDestroyProcessorRendezvous(Rendezvous);
#endif
        PopDumpStackFree(Context);

        if (NT_SUCCESS(Status))
            Status = FlushStatus;
        if (NT_SUCCESS(Status))
            Status = ReleaseStatus;
    }

    PopHiberFreeSnapshot(Context);

    if (NT_SUCCESS(Status))
        PopHiberUpdateComplete(100);

    return Status;
#endif
}

NTSTATUS NTAPI
PopHiberSystemHandler(_In_ PVOID SystemContext,_In_ BOOLEAN RequireDumpStack)
{
    return PopHiberSystemHandlerEx(SystemContext,RequireDumpStack,NULL,NULL);
}

/*
 * Save the metadata required to identify and resume a hibernation image,
 * then initialize the progress display.  Commit the header before showing
 * the UI or starting memory serialization.
 */
NTSTATUS
NTAPI
PopSaveHiberContextState(
    _Inout_ PPOP_HIBER_CONTEXT Context
)
{
    TIME_FIELDS RtcTime;
    LARGE_INTEGER ValidatedTime;
    NTSTATUS Status;

    if (Context == NULL || Context->LinkFileHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!Context->HiberMetadataSaved)
    {
        RtlZeroMemory(&Context->ImageHeader.RtcTime,
                      sizeof(Context->ImageHeader.RtcTime));
        Context->ImageHeader.Flags &= ~HIBERFILE_FLAG_HAS_RTC_TIME;

        if (!HalQueryRealTimeClock(&RtcTime))
            return STATUS_UNSUCCESSFUL;

        if (!RtlTimeFieldsToTime(&RtcTime, &ValidatedTime))
            return STATUS_DEVICE_DATA_ERROR;

        Context->ImageHeader.RtcTime.Year = RtcTime.Year;
        Context->ImageHeader.RtcTime.Month = RtcTime.Month;
        Context->ImageHeader.RtcTime.Day = RtcTime.Day;
        Context->ImageHeader.RtcTime.Weekday = RtcTime.Weekday;
        Context->ImageHeader.RtcTime.Hour = RtcTime.Hour;
        Context->ImageHeader.RtcTime.Minute = RtcTime.Minute;
        Context->ImageHeader.RtcTime.Second = RtcTime.Second;
        Context->ImageHeader.RtcTime.Milliseconds = RtcTime.Milliseconds;
        Context->ImageHeader.Flags |= HIBERFILE_FLAG_HAS_RTC_TIME;

        Status = PopHiberWriteImageHeader(Context);
        if (!NT_SUCCESS(Status))
        {
            Context->ImageHeader.Flags &= ~HIBERFILE_FLAG_HAS_RTC_TIME;
            RtlZeroMemory(&Context->ImageHeader.RtcTime,
                          sizeof(Context->ImageHeader.RtcTime));
            return Status;
        }

        Context->HiberMetadataSaved = TRUE;
    }

    if (!Context->HiberStatusScreenInitialized)
    {
        DisplayHibernationScreen();
        Context->HiberStatusScreenInitialized = TRUE;
    }

    Context->HiberPercentComplete = 0;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PopHiberWriteImageHeader(
    _Inout_ PPOP_HIBER_CONTEXT Context
)
{
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    NTSTATUS Status;

    if (Context == NULL || Context->LinkFileHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    Context->ImageHeader.Signature = HIBERFILE_SIGNATURE;
    Context->ImageHeader.Version =
        (Context->ImageHeader.Flags & RC95_HIBER_SMP_FLAG) ?
        RC95_HIBER_SMP_VERSION : HIBERFILE_VERSION;
    Context->ImageHeader.HeaderSize = sizeof(Context->ImageHeader);
    Context->ImageHeader.MachineType = HIBERFILE_MACHINE_TYPE;
    Context->ImageHeader.PageSize = PAGE_SIZE;
    Context->ImageHeader.CheckSum = 0;
    Context->ImageHeader.CheckSum =
        PopHiberCalculateHeaderChecksum(&Context->ImageHeader);

    if (Context->DumpStackActive)
    {
        return PopDumpStackWrite(Context->DumpStack,
                                 0,
                                 &Context->ImageHeader,
                                 sizeof(Context->ImageHeader));
    }

    FileOffset.QuadPart = 0;
    Status = ZwWriteFile(Context->LinkFileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         &Context->ImageHeader,
                         sizeof(Context->ImageHeader),
                         &FileOffset,
                         NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (IoStatusBlock.Information != sizeof(Context->ImageHeader))
        return STATUS_DEVICE_DATA_ERROR;

    return STATUS_SUCCESS;
}

/* A failed or consumed image must not remain resumable on disk. */
NTSTATUS
PopHiberInvalidateCommittedImage(
    _Inout_ PPOP_HIBER_CONTEXT Context)
{
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status;

    if (Context == NULL || Context->LinkFileHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    Context->ImageHeader.Flags &= ~HIBERFILE_FLAG_IMAGE_COMPLETE;
    Status = PopHiberWriteImageHeader(Context);
    if (NT_SUCCESS(Status))
        Status = ZwFlushBuffersFile(Context->LinkFileHandle, &IoStatusBlock);
    return Status;
}

NTSTATUS
NTAPI
PopHiberFinished(
    _In_ NTSTATUS Status
)
{
    if (PopHiberContext)
        PopHiberContext->Status = Status;

    if (Status == STATUS_DEVICE_DOES_NOT_EXIST)
    {
        DPRINT1("Hibernation failed: power-off device does not exist (0x%08lx)\n",
                Status);
        if (InbvBootDriverInstalled)
        {
            PUCHAR Logo1,Logo2;
            /* Get safe to shutdown bitmap */
            Logo1 = InbvGetResourceAddress(IDB_SHUTDOWN_MSG);
            if (SharedUserData->NtProductType == NtProductWinNt)
            {
                /* Professional */
                Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_PRO);
            }
            else
            {
                /* Server */
                Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_SERVER);
            }
        
            if ((Logo1) && (Logo2))
            {
                InbvBitBlt(Logo1, VID_SHUTDOWN_MSG_LEFT, VID_SHUTDOWN_MSG_TOP);
                InbvBitBlt(Logo2, VID_SHUTDOWN_LOGO_LEFT, VID_SHUTDOWN_LOGO_TOP);
            }
        }
        else
        {
            InbvDisplayString("REPUBLIC OF CATV 95\r\n");
            InbvDisplayString("State saved, power off the system\r\n");
        }

        /* Wait for user to power off, without burning the CPU */
        KeRaiseIrqlToDpcLevel();
        _disable();
        for (;;)
        {
            HalHaltSystem();
        }
    }

    /* Continue with power-off operation */
    return Status;
}

VOID
NTAPI
PopHiberUpdateComplete(
    _In_ ULONG Percentage
)
{
    CHAR HiberBuf[64];

    if (PopHiberContext == NULL ||
        !PopHiberContext->HiberStatusScreenInitialized)
    {
        return;
    }

    if (Percentage > 100)
        Percentage = 100;

    PopHiberContext->HiberPercentComplete = Percentage;
    if (InbvBootDriverInstalled)
    {
        /* Update progress bar */
        InbvUpdateProgressBar(Percentage);
    }
    else
    {
        RtlStringCbPrintfA(HiberBuf,
                           sizeof(HiberBuf),
                           "REPUBLIC OF CATV 95\r\nPopSave: %lu%%\n",
                           (Percentage));
        InbvDisplayString(HiberBuf);
    }
}

/*
 * Upper bound for the size of the image: the header, all of physical memory,
 * and a chunk header for every page (a chunk is never smaller than a page).
 * The polled writer can't grow the file, so the size has to be right.
 */
static
NTSTATUS
PopHiberCalculateFileSize(
    _Out_ PULONG64 Size
)
{
    const ULONGLONG Slack = 1024ULL * 1024ULL;
    PPHYSICAL_MEMORY_RANGE Ranges;
    ULONGLONG Bytes = 0;
    ULONGLONG Total;
    ULONG Index = 0;

    *Size = 0;

    Ranges = MmGetPhysicalMemoryRanges();
    if (Ranges == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Ranges[Index].NumberOfBytes.QuadPart != 0)
    {
        LONGLONG RangeBytes = Ranges[Index].NumberOfBytes.QuadPart;

        if (RangeBytes < 0 ||
            (ULONGLONG)RangeBytes > 0x3FFFFFFFFFFFFFFFULL - Bytes ||
            Index == MAXULONG - 1)
        {
            ExFreePool(Ranges);
            return STATUS_INTEGER_OVERFLOW;
        }

        Bytes += (ULONGLONG)RangeBytes;
        Index++;
    }
    ExFreePool(Ranges);

    if (Bytes == 0)
        return STATUS_DEVICE_DATA_ERROR;

    Total = sizeof(PO_HIBER_IMAGE_HEADER) +
            Bytes +
            (Bytes >> PAGE_SHIFT) * sizeof(PO_HIBER_MEMORY_CHUNK) +
            RC95_HIBER_SMP_MAX_TABLE + Slack;

    /* Round up to 1 MiB */
    Total = (Total + Slack - 1) & ~(Slack - 1);
    if (Total > 0x7FFFFFFFFFFFFFFFULL)
        return STATUS_INTEGER_OVERFLOW;

    *Size = Total;
    return STATUS_SUCCESS;
}

/* FAT16 is restricted to the signed 32-bit file-size range; FAT32 has
 * a 32-bit unsigned directory-entry size. Round down to entire clusters so
 * the polled writer can allocate all extents without rounding over the cap.
 * The FAT name also covers FAT12, whose volume is already much smaller. */
static
NTSTATUS
PopHiberQueryFatLimit(
    _In_ HANDLE FileHandle,
    _Out_ PULONG64 Limit)
{
    union
    {
        ULONGLONG Alignment;
        UCHAR Bytes[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 32 * sizeof(WCHAR)];
    } Storage;
    PFILE_FS_ATTRIBUTE_INFORMATION Info = (PFILE_FS_ATTRIBUTE_INFORMATION)Storage.Bytes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Name;
    const UNICODE_STRING Fat = RTL_CONSTANT_STRING(L"FAT");
    const UNICODE_STRING Fat16 = RTL_CONSTANT_STRING(L"FAT16");
    const UNICODE_STRING Fat32 = RTL_CONSTANT_STRING(L"FAT32");
    FILE_FS_SIZE_INFORMATION SizeInfo;
    ULONGLONG Maximum, ClusterBytes;
    ULONG NameOffset = FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName);
    NTSTATUS Status;

    *Limit = 0;
    RtlZeroMemory(&Storage, sizeof(Storage));
    Status = ZwQueryVolumeInformationFile(FileHandle, &Iosb, Info,
                                         sizeof(Storage.Bytes),
                                         FileFsAttributeInformation);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Iosb.Information < NameOffset || Iosb.Information > sizeof(Storage.Bytes) ||
        !Info->FileSystemNameLength ||
        Info->FileSystemNameLength > Iosb.Information - NameOffset ||
        Info->FileSystemNameLength % sizeof(WCHAR))
        return STATUS_FILE_CORRUPT_ERROR;

    Name.Buffer = Info->FileSystemName;
    Name.Length = Name.MaximumLength = (USHORT)Info->FileSystemNameLength;
    if (RtlEqualUnicodeString(&Name, &Fat32, TRUE))
        Maximum = 0xffffffffULL;
    else if (RtlEqualUnicodeString(&Name, &Fat, TRUE) ||
             RtlEqualUnicodeString(&Name, &Fat16, TRUE))
        Maximum = 0x7fffffffULL;
    else
        return STATUS_SUCCESS;

    Status = ZwQueryVolumeInformationFile(FileHandle, &Iosb, &SizeInfo,
                                         sizeof(SizeInfo), FileFsSizeInformation);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Iosb.Information < sizeof(SizeInfo) || !SizeInfo.BytesPerSector ||
        !SizeInfo.SectorsPerAllocationUnit)
        return STATUS_FILE_CORRUPT_ERROR;

    ClusterBytes = (ULONGLONG)SizeInfo.BytesPerSector * SizeInfo.SectorsPerAllocationUnit;
    if (ClusterBytes > Maximum)
        return STATUS_NOT_SUPPORTED;
    *Limit = Maximum - Maximum % ClusterBytes;
    return STATUS_SUCCESS;
}

static
ULONGLONG
PopHiberSelectFileSize(ULONGLONG Requested, ULONGLONG Existing, ULONGLONG Limit)
{
    ULONGLONG Size = Requested > Existing ? Requested : Existing;
    return Limit && Size > Limit ? Limit : Size;
}

NTSTATUS
NTAPI
PopHiberOpenFile(
    _In_ ULONG64 Size
)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    WCHAR FileNameBuffer[256];
    UNICODE_STRING FileName;
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    FILE_STANDARD_INFORMATION StandardInfo;
    NTSTATUS Status;
    HANDLE FileHandle = NULL;
    BOOLEAN NewContext = FALSE;
    ULONGLONG FatLimit, ExistingSize;

    if (PopHiberContext != NULL && PopHiberContext->LinkFileHandle != NULL)
    {
        PopCapabilities.HiberFilePresent = TRUE;
        PopCapabilities.SystemS4 = PopHiberIsSupported();
        return STATUS_SUCCESS;
    }

    /* Do this first: nothing has been touched yet if it fails */
    if (Size == 0)
    {
        Status = PopHiberCalculateFileSize(&Size);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Size > 0x7FFFFFFFFFFFFFFFULL)
        return STATUS_INTEGER_OVERFLOW;

    /* Match WINLOAD's selected boot-volume root, not the object-manager root
     * or a drive letter that could change between boots. */
    if (!IoArcBootDeviceName.Buffer || !IoArcBootDeviceName.Length)
        return STATUS_DEVICE_NOT_READY;
    RtlInitEmptyUnicodeString(&FileName, FileNameBuffer, sizeof(FileNameBuffer));
    Status = RtlAppendUnicodeStringToString(&FileName, &IoArcBootDeviceName);
    if (NT_SUCCESS(Status))
        Status = RtlAppendUnicodeToString(&FileName, L"\\hiberfil.sys");
    if (!NT_SUCCESS(Status))
        return Status;

    if (PopHiberContext == NULL)
    {
        PopHiberContext = ExAllocatePoolWithTag(NonPagedPool,
                                                sizeof(POP_HIBER_CONTEXT),
                                                HIBER_MAIN_TAG);
        if (PopHiberContext == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (!PopHiberInitialized)
        {
            KeInitializeSpinLock(&PopHiberLock);
            PopHiberInitialized = TRUE;
        }
        PopInitializeHiberContext(PopHiberContext);
        NewContext = TRUE;
    }

    InitializeObjectAttributes(&ObjectAttributes,
                               &FileName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    /*
     * Keep an existing file: it is already allocated, and re-creating and
     * zero-filling a file of the size of the memory on every hibernation
     * would take very long. The header says which part of it is valid.
     */
    Status = ZwCreateFile(&FileHandle,
                          FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM,
                          FILE_SHARE_READ,
                          FILE_OPEN_IF,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
    {
        FileHandle = NULL;
        goto Fail;
    }

    Status = ZwQueryInformationFile(FileHandle,
                                    &IoStatusBlock,
                                    &StandardInfo,
                                    sizeof(StandardInfo),
                                    FileStandardInformation);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = PopHiberQueryFatLimit(FileHandle, &FatLimit);
    if (!NT_SUCCESS(Status))
        goto Fail;
    if (StandardInfo.EndOfFile.QuadPart < 0)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Fail;
    }
    ExistingSize = (ULONGLONG)StandardInfo.EndOfFile.QuadPart;

    /* Preserve the grow-only policy for NTFS/Btrfs. A legacy oversized
     * FAT hiberfile must also be shrunk to its filesystem ceiling. */
    Size = PopHiberSelectFileSize(Size, ExistingSize, FatLimit);
    if (ExistingSize != Size)
    {
        EndOfFile.EndOfFile.QuadPart = (LONGLONG)Size;
        Status = ZwSetInformationFile(FileHandle,
                                      &IoStatusBlock,
                                      &EndOfFile,
                                      sizeof(EndOfFile),
                                      FileEndOfFileInformation);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    PopHiberContext->FatFileLimit = FatLimit ? Size : 0;
    PopHiberContext->LinkFileHandle = FileHandle;
    PopCapabilities.HiberFilePresent = TRUE;
    PopCapabilities.SystemS4 = PopHiberIsSupported();
    return STATUS_SUCCESS;

Fail:
    if (FileHandle != NULL)
        ZwClose(FileHandle);

    if (NewContext)
    {
        ExFreePoolWithTag(PopHiberContext, HIBER_MAIN_TAG);
        PopHiberContext = NULL;
    }

    return Status;
}

VOID
NTAPI
PopHiberCloseFile(
    VOID
)
{
    if (PopHiberContext == NULL)
    {
        PopCapabilities.HiberFilePresent = FALSE;
        PopCapabilities.SystemS4 = FALSE;
        return;
    }

    if (PopHiberContext->LinkFileHandle)
    {
        ZwClose(PopHiberContext->LinkFileHandle);
        PopHiberContext->LinkFileHandle = NULL;
        PopHiberContext->FatFileLimit = 0;
    }

    /*
     * hiberfil.sys stays on disk when the handle is closed, so the
     * capabilities must not change: they would otherwise be wrong from the
     * first hibernation on.
     */
}

VOID
NTAPI
PopHiberReadPolicy(
    _Out_ PULONG Enabled,
    _Out_ PULONG Percent
)
{
    RTL_QUERY_REGISTRY_TABLE QueryTable[3];
    ULONG HiberEnabled = 1;
    ULONG HiberPercent = 40;

    RtlZeroMemory(QueryTable, sizeof(QueryTable));
    QueryTable[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[0].Name = L"HiberFileEnabled";
    QueryTable[0].EntryContext = &HiberEnabled;
    QueryTable[0].DefaultType = REG_DWORD;
    QueryTable[0].DefaultData = &HiberEnabled;
    QueryTable[0].DefaultLength = sizeof(HiberEnabled);
    QueryTable[1].Flags = RTL_QUERY_REGISTRY_DIRECT;
    QueryTable[1].Name = L"HiberFileSizePercent";
    QueryTable[1].EntryContext = &HiberPercent;
    QueryTable[1].DefaultType = REG_DWORD;
    QueryTable[1].DefaultData = &HiberPercent;
    QueryTable[1].DefaultLength = sizeof(HiberPercent);

    RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                           L"Session Manager\\Power",
                           QueryTable,
                           NULL,
                           NULL);

    *Enabled = HiberEnabled ? 1 : 0;
    *Percent = HiberPercent > 100 ? 100 : HiberPercent;
}

/*
 * Whether this kernel can hibernate the machine at all, and the policy allows
 * it. The hibernation file itself is created when it is needed.
 */
BOOLEAN
NTAPI
PopHiberIsSupported(
    VOID
)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    ULONG Enabled = 1;
    ULONG Percent;

    if (PopHiberContext == NULL || KeNumberProcessors != 1)
        return FALSE;

    /* The registry can only be queried at PASSIVE_LEVEL */
    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        PopHiberReadPolicy(&Enabled, &Percent);

    return Enabled != 0;
#else
    return FALSE;
#endif
}

VOID
NTAPI
PopHiberInvalidate(
    VOID
)
{
    if (PopHiberContext == NULL)
        return;

    if (PopHiberContext->MemoryImage)
        RtlZeroMemory(PopHiberContext->MemoryImage, sizeof(PO_MEMORY_IMAGE));

    if (PopHiberContext->CompressionWorkspace)
    {
        ExFreePool(PopHiberContext->CompressionWorkspace);
        PopHiberContext->CompressionWorkspace = NULL;
    }

    if (PopHiberContext->CompressedWriteBuffer)
    {
        ExFreePool(PopHiberContext->CompressedWriteBuffer);
        PopHiberContext->CompressedWriteBuffer = NULL;
    }

    PopHiberContext->Status = STATUS_UNSUCCESSFUL;
}

VOID
NTAPI
PopHiberRelease(
    VOID
)
{

    if (PopHiberContext == NULL)
        return;

    PopHiberInvalidate();

    /* The registered ranges are freed, not just unlinked */
    PopHiberFreeRanges(PopHiberContext);
    PopDumpStackFree(PopHiberContext);

    if (PopHiberContext->MemoryImage)
    {
        ExFreePool(PopHiberContext->MemoryImage);
        PopHiberContext->MemoryImage = NULL;
    }

    if (PopHiberContext->WakeState)
    {
        ExFreePool(PopHiberContext->WakeState);
        PopHiberContext->WakeState = NULL;
    }

    PopHiberCloseFile();
    ExFreePoolWithTag(PopHiberContext, HIBER_MAIN_TAG);
    PopHiberContext = NULL;
}

