/*
 * PROJECT:    RC95-OS WIM filesystem
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Archive mounting, verification and range reads
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include "wimfs.h"

#define WIMFS_TAG 'miWR'
#define WIMFS_VERIFY_SIZE 65536u
#define WIMFS_SCRATCH_LIMIT (64UL * 1024 * 1024)

/* Conservative provider budgets, subject to codec stress validation. */
static SIZE_T WimFsScratchSize(const WIM_READER *Reader)
{
    SIZE_T Chunk = Reader->Header.ChunkSize, Extra;
    switch (Reader->Header.Flags & WIM_HEADER_FLAG_COMPRESSION_MASK) {
    case 0: return 0;
    case WIM_HEADER_FLAG_COMPRESS_XPRESS:
    case WIM_HEADER_FLAG_COMPRESS_XPRESS_2:
        /* Both WIM XPRESS flags use the Huffman provider. Reserve two
         * complete header-sized chunks, not two fixed 64 KiB blocks. */
        Extra = 256 * 1024;
        break;
    case WIM_HEADER_FLAG_COMPRESS_LZX: Extra = 512 * 1024; break;
    case WIM_HEADER_FLAG_COMPRESS_LZMS: Extra = 2 * 1024 * 1024; break;
    default: return 0;
    }
    if (!Chunk || Chunk > (WIMFS_SCRATCH_LIMIT - Extra) / 2) return 0;
    return 2 * Chunk + Extra;
}

typedef struct _WIMFS_SCRATCH_BLOCK {
    SIZE_T Span; /* Header plus payload, aligned to 16 bytes. */
    BOOLEAN Freed;
} WIMFS_SCRATCH_BLOCK;
#define WIMFS_SCRATCH_HEADER ((sizeof(WIMFS_SCRATCH_BLOCK) + 15) & ~(SIZE_T)15)
#define WIMFS_SCRATCH_MIN (WIMFS_SCRATCH_HEADER + 16)

/* The volume lock serializes arena operations. No pool allocations or waits
 * occur in the arena allocator. Blocks are walked in physical address order. */
static BOOLEAN WimFsScratchValid(WIMFS_MOUNT *Mount, SIZE_T Offset,
                                 WIMFS_SCRATCH_BLOCK *Block)
{
    return Offset <= Mount->ScratchSize &&
           Mount->ScratchSize - Offset >= WIMFS_SCRATCH_HEADER &&
           Block->Span >= WIMFS_SCRATCH_MIN &&
           !(Block->Span & 15) &&
           Block->Span <= Mount->ScratchSize - Offset;
}

static VOID WimFsScratchReset(WIMFS_MOUNT *Mount)
{
    WIMFS_SCRATCH_BLOCK *Block = Mount->Scratch;
    Mount->ScratchUsed = 0;
    if (Block) {
        Block->Span = Mount->ScratchSize;
        Block->Freed = TRUE;
    }
}

static void *WimFsAllocate(void *Context, size_t Size)
{
    WIMFS_MOUNT *Mount = Context;
    SIZE_T Need, Offset, Remaining;
    WIMFS_SCRATCH_BLOCK *Block, *Tail;
    if (Mount && Mount->ScratchActive) {
        if (!Mount->Scratch || !Size ||
            Size > MAXULONG_PTR - 15 - WIMFS_SCRATCH_HEADER)
            return NULL;
        Need = ((Size + 15) & ~(SIZE_T)15) + WIMFS_SCRATCH_HEADER;
        for (Offset = 0; Offset < Mount->ScratchSize; Offset += Block->Span) {
            Block = (WIMFS_SCRATCH_BLOCK *)((PUCHAR)Mount->Scratch + Offset);
            if (!WimFsScratchValid(Mount, Offset, Block)) return NULL;
            if (!Block->Freed || Block->Span < Need) continue;
            Remaining = Block->Span - Need;
            if (Remaining >= WIMFS_SCRATCH_MIN) {
                Tail = (WIMFS_SCRATCH_BLOCK *)((PUCHAR)Block + Need);
                Tail->Span = Remaining;
                Tail->Freed = TRUE;
                Block->Span = Need;
            }
            Block->Freed = FALSE;
            Mount->ScratchUsed += Block->Span;
            return (PUCHAR)Block + WIMFS_SCRATCH_HEADER;
        }
        return NULL;
    }
    return Size ? ExAllocatePoolWithTag(NonPagedPool, Size, WIMFS_TAG) : NULL;
}

static void WimFsFree(void *Context, void *Allocation)
{
    WIMFS_MOUNT *Mount = Context;
    SIZE_T Offset, NextOffset;
    WIMFS_SCRATCH_BLOCK *Block, *Previous = NULL, *Next;
    if (!Allocation) return;
    if (Mount && Mount->Scratch &&
        (ULONG_PTR)Allocation >= (ULONG_PTR)Mount->Scratch &&
        (ULONG_PTR)Allocation - (ULONG_PTR)Mount->Scratch < Mount->ScratchSize) {
        /* Locate the exact payload start; never trust an interior pointer
         * as a block header. Invalid or duplicate frees leave the arena intact. */
        for (Offset = 0; Offset < Mount->ScratchSize; Offset += Block->Span) {
            Block = (WIMFS_SCRATCH_BLOCK *)((PUCHAR)Mount->Scratch + Offset);
            if (!WimFsScratchValid(Mount, Offset, Block)) return;
            if ((PUCHAR)Block + WIMFS_SCRATCH_HEADER == Allocation) {
                if (Block->Freed || Mount->ScratchUsed < Block->Span) return;
                Mount->ScratchUsed -= Block->Span;
                Block->Freed = TRUE;
                if (Previous && Previous->Freed) {
                    Previous->Span += Block->Span;
                    Offset -= Previous->Span - Block->Span;
                    Block = Previous;
                }
                /* Merge every adjacent free successor, not just the tail. */
                while ((NextOffset = Offset + Block->Span) < Mount->ScratchSize) {
                    Next = (WIMFS_SCRATCH_BLOCK *)((PUCHAR)Mount->Scratch + NextOffset);
                    if (!WimFsScratchValid(Mount, NextOffset, Next) || !Next->Freed)
                        break;
                    Block->Span += Next->Span;
                }
                return;
            }
            Previous = Block;
        }
        return;
    }
    ExFreePoolWithTag(Allocation, WIMFS_TAG);
}

/* Caller serializes mount/unmount and holds the backing reservation until
 * unmount. All reader operations must run at PASSIVE_LEVEL. */
VOID WimFsUnmountArchive(WIMFS_MOUNT *Mount)
{
    PAGED_CODE();
    if (Mount->Reader) WimImageFreeFileIndex(Mount->Reader, &Mount->FileIndex);
    if (Mount->VerifyBuffer) ExFreePoolWithTag(Mount->VerifyBuffer, WIMFS_TAG);
    if (Mount->Root) WimImageDirectoryTreeFree(Mount->Reader, Mount->Root);
    if (Mount->Reader) WimReaderClose(Mount->Reader);
    if (Mount->Mapping) {
        if (Mount->FileBacked) WimFsFree(NULL, Mount->Mapping);
        else MmUnmapIoSpace(Mount->Mapping, Mount->Length);
    }
    if (Mount->Scratch) ExFreePoolWithTag(Mount->Scratch, WIMFS_TAG);
    RtlZeroMemory(Mount, sizeof(*Mount));
}

static NTSTATUS WimFsOpenSourceInternal(WIMFS_MOUNT *Mount, ULONG ImageIndex, WIM_READ_AT ReadAt, void *Context)
{
    WIM_READER_OPTIONS Options;
    WIM_READER_STATUS Result;
    NTSTATUS Status;
    SIZE_T Length = Mount->Length;
    RtlZeroMemory(&Options, sizeof(Options));
    Options.StructureSize = sizeof(Options);
    Options.MaximumResourceSize = 512UL * 1024 * 1024;
    Options.Allocator.Context = Mount;
    Options.Allocator.Allocate = WimFsAllocate;
    Options.Allocator.Free = WimFsFree;
    Result = ReadAt ? WimReaderOpenSource(&Mount->Reader, Length, ReadAt, Context, &Options) :
        WimReaderOpenMemory(&Mount->Reader, Mount->Mapping, Length, &Options);
    if (Result == WIM_READER_OK)
    {
        if (Mount->Reader->Header.TotalParts != 1)
            Result = WIM_READER_UNSUPPORTED;
        else
            /* The ramdisk IOCTL and BCD supply a one-based WIM image number. */
            Result = WimReaderLoadImageDirectoryTreeByNumber(Mount->Reader,
                                                              ImageIndex, &Mount->Root);
    }
    if (Result == WIM_READER_OK && Mount->Root && Mount->Root->IsDirectory) {
        Result = WimImageBuildFileIndex(Mount->Reader, Mount->Root, &Mount->FileIndex);
        if (Result == WIM_READER_OK) {
            Mount->VerifyBuffer = ExAllocatePoolWithTag(NonPagedPool, WIMFS_VERIFY_SIZE, WIMFS_TAG);
            if (!Mount->VerifyBuffer) Result = WIM_READER_OUT_OF_MEMORY;
            else Result = WimReaderHashMetadata(Mount->Reader, Mount->VerifyBuffer,
                                                WIMFS_VERIFY_SIZE, Mount->MetadataDigest);
        }
        if (Result == WIM_READER_OK) {
            Mount->ImageIndex = ImageIndex;
            /* Bounded arena: no fallback to pool during a stream read. */
            Mount->ScratchSize = WimFsScratchSize(Mount->Reader);
            if (!(Mount->Reader->Header.Flags & WIM_HEADER_FLAG_COMPRESSION_MASK))
                return STATUS_SUCCESS;
            if (!Mount->ScratchSize) Result = WIM_READER_UNSUPPORTED;
            else {
                Mount->Scratch = ExAllocatePoolWithTag(NonPagedPool, Mount->ScratchSize, WIMFS_TAG);
                if (Mount->Scratch) return STATUS_SUCCESS;
                Result = WIM_READER_OUT_OF_MEMORY;
            }
        }
    }
    DbgPrint("WIMFS: mount image %lu failed (reader status %u)\n",
             ImageIndex, (ULONG)Result);
    Status = Result == WIM_READER_OUT_OF_MEMORY ? STATUS_INSUFFICIENT_RESOURCES :
             Result == WIM_READER_UNSUPPORTED ? STATUS_NOT_SUPPORTED :
             Result == WIM_READER_INVALID_ARGUMENT ? STATUS_INVALID_PARAMETER :
             STATUS_FILE_CORRUPT_ERROR;
    WimFsUnmountArchive(Mount);
    return Status;
}

NTSTATUS WimFsOpenArchive(WIMFS_MOUNT *Mount, ULONG ImageIndex)
{
    return WimFsOpenSourceInternal(Mount, ImageIndex, NULL, NULL);
}

NTSTATUS WimFsOpenDiskSource(WIMFS_MOUNT *Mount, ULONG ImageIndex, WIM_READ_AT ReadAt, void *Context)
{
    return WimFsOpenSourceInternal(Mount, ImageIndex, ReadAt, Context);
}

NTSTATUS WimFsMountArchive(WIMFS_MOUNT *Mount, PHYSICAL_ADDRESS Base,
                           SIZE_T Length, ULONG ImageIndex)
{
    PAGED_CODE();
    if (!Mount || Mount->Mapping || Mount->Reader || Mount->Root ||
        Base.QuadPart <= 0 || (Base.QuadPart & (PAGE_SIZE - 1)) ||
        Length < 208 || Length > 1024UL * 1024 * 1024 ||
        Base.QuadPart > MAXLONGLONG - (LONGLONG)Length || !ImageIndex)
        return STATUS_INVALID_PARAMETER;
    Mount->Mapping = MmMapIoSpace(Base, Length, MmCached);
    if (!Mount->Mapping) return STATUS_INSUFFICIENT_RESOURCES;
    Mount->Length = Length;
    return WimFsOpenArchive(Mount, ImageIndex);
}

/* Open a WIM on an already mounted FAT32, NTFS or other local filesystem.
 * Path is a trusted absolute NT object path; no dependency on SystemRoot.
 * The caller owns the mount context and serializes its lifetime. */
NTSTATUS WimFsMountFile(WIMFS_MOUNT *Mount, PUNICODE_STRING Path, ULONG ImageIndex)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_STANDARD_INFORMATION Info;
    HANDLE File;
    NTSTATUS Status;
    LARGE_INTEGER Offset;
    SIZE_T Done = 0;
    ULONG Chunk;
    PAGED_CODE();
    if (!Mount || Mount->Mapping || Mount->Reader || Mount->Root ||
        !Path || !Path->Buffer || !Path->Length || !ImageIndex)
        return STATUS_INVALID_PARAMETER;
    InitializeObjectAttributes(&Attributes, Path,
        OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&File, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
        FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
        NULL, 0);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ZwQueryInformationFile(File, &Io, &Info, sizeof(Info),
                                    FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Exit;
    if (Info.EndOfFile.QuadPart < 208 ||
        Info.EndOfFile.QuadPart > 1024LL * 1024 * 1024) {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Exit;
    }
    Mount->Length = (SIZE_T)Info.EndOfFile.QuadPart;
    Mount->FileBacked = TRUE;
    Mount->Mapping = WimFsAllocate(NULL, Mount->Length);
    if (!Mount->Mapping) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }
    while (Done < Mount->Length) {
        Chunk = (ULONG)((Mount->Length - Done > 1024 * 1024) ?
                       1024 * 1024 : Mount->Length - Done);
        Offset.QuadPart = Done;
        Status = ZwReadFile(File, NULL, NULL, NULL, &Io,
            (PUCHAR)Mount->Mapping + Done, Chunk, &Offset, NULL);
        if (!NT_SUCCESS(Status)) goto Exit;
        if (!Io.Information || Io.Information > Chunk) {
            Status = STATUS_END_OF_FILE;
            goto Exit;
        }
        Done += Io.Information;
    }
    Status = WimFsOpenArchive(Mount, ImageIndex);
Exit:
    ZwClose(File);
    if (!NT_SUCCESS(Status)) WimFsUnmountArchive(Mount);
    return Status;
}

/* Synchronous read backend; caller serializes access to the reader.
 * LIBWIM decodes independent WIM chunks (including XPRESS-Huffman) into
 * the reserved arena. Only the requested range is copied to the caller. */
NTSTATUS WimFsReadStream(WIMFS_MOUNT *Mount, const WIM_DIRECTORY_NODE *Node, SIZE_T Stream,
                         ULONGLONG Offset, PVOID Buffer, ULONG Length, PULONG Read)
{
    WIM_LOOKUP_ENTRY Entry;
    size_t Used = 0, LookupIndex;
    ULONGLONG StreamSize;
    BOOLEAN HasLookup;
    WIM_READER_STATUS Result;
    PAGED_CODE();
    if (!Read) return STATUS_INVALID_PARAMETER;
    *Read = 0;
    if (!Mount || !Mount->Reader || !Node || (!Buffer && Length))
        return STATUS_INVALID_PARAMETER;
    if (Stream == WIMFS_MAIN_STREAM) {
        if (Node->IsDirectory) return STATUS_FILE_IS_A_DIRECTORY;
        StreamSize = Node->MainStreamSize;
        LookupIndex = Node->MainStreamLookupIndex;
        HasLookup = Node->HasMainStream;
    } else {
        if (Stream >= Node->NamedStreamCount) return STATUS_INVALID_PARAMETER;
        StreamSize = Node->NamedStreams[Stream].Size;
        LookupIndex = Node->NamedStreams[Stream].LookupIndex;
        HasLookup = Node->NamedStreams[Stream].HasLookup;
    }
    if (!Length) return STATUS_SUCCESS;
    if (Offset >= StreamSize) return STATUS_END_OF_FILE;
    if (!HasLookup) return STATUS_FILE_CORRUPT_ERROR;
    if (Length > StreamSize - Offset) Length = (ULONG)(StreamSize - Offset);
    Result = WimReaderGetLookupEntry(Mount->Reader, LookupIndex, &Entry);
    if (Result == WIM_READER_OK) {
        if (Entry.PartNumber != Mount->Reader->Header.PartNumber ||
            Entry.Resource.OriginalSize != StreamSize ||
            (Entry.Resource.Flags & (WIM_RESOURCE_FLAG_METADATA | WIM_RESOURCE_FLAG_FREE)))
            return STATUS_FILE_CORRUPT_ERROR;
        /* Compressed resources require the mount-time nonpaged reserve.
         * Raw resources do not need an arena, even in an uncompressed WIM. */
        if ((Entry.Resource.Flags & WIM_RESOURCE_FLAG_COMPRESSED) &&
            (!Mount->Scratch || !Mount->ScratchSize))
            return STATUS_FILE_CORRUPT_ERROR;
        WimFsScratchReset(Mount);
        Mount->ScratchActive = TRUE;
        Result = WimReaderReadResourceRange(Mount->Reader, &Entry.Resource,
                                            Offset, Buffer, Length, &Used);
        Mount->ScratchActive = FALSE;
        ASSERT(Mount->ScratchUsed == 0);
        WimFsScratchReset(Mount);
        if (Result == WIM_READER_OK && Used == Length) *Read = Length;
    }
    if (*Read == Length) return STATUS_SUCCESS;
    return Result == WIM_READER_OUT_OF_MEMORY ? STATUS_INSUFFICIENT_RESOURCES :
           Result == WIM_READER_UNSUPPORTED ? STATUS_NOT_SUPPORTED :
           STATUS_FILE_CORRUPT_ERROR;
}


/* Caller holds the volume mutex. This is a full lookup-resource digest scan,
 * not a claim of cryptographic authenticity of an untrusted WIM. */
NTSTATUS WimFsVerifyArchive(WIMFS_MOUNT *Mount)
{
    UCHAR Digest[20];
    WIM_READER_STATUS Result;
    if (!Mount || !Mount->Reader || !Mount->VerifyBuffer) return STATUS_INVALID_DEVICE_STATE;
    Result = WimReaderHashMetadata(Mount->Reader, Mount->VerifyBuffer, WIMFS_VERIFY_SIZE, Digest);
    if (Result != WIM_READER_OK || RtlCompareMemory(Digest, Mount->MetadataDigest, sizeof(Digest)) != sizeof(Digest))
        return STATUS_WRONG_VOLUME;
    WimFsScratchReset(Mount);
    Mount->ScratchActive = TRUE;
    Result = WimReaderVerifyResources(Mount->Reader, Mount->VerifyBuffer, WIMFS_VERIFY_SIZE);
    Mount->ScratchActive = FALSE;
    ASSERT(Mount->ScratchUsed == 0);
    WimFsScratchReset(Mount);
    if (Result == WIM_READER_OK) return STATUS_SUCCESS;
    if (Result == WIM_READER_OUT_OF_MEMORY) return STATUS_INSUFFICIENT_RESOURCES;
    if (Result == WIM_READER_UNSUPPORTED) return STATUS_NOT_SUPPORTED;
    return STATUS_FILE_CORRUPT_ERROR;
}
