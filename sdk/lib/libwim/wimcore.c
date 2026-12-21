/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIMCORE: chunk-addressed random access to WIM resources.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 */
#include <string.h>
#include <libwim/wimcore.h>
#include <libwim/sha1.h>

#define WC_HEADER_SIZE        208u
#define WC_LOOKUP_ENTRY_SIZE  50u
#define WC_DEFAULT_MAX_LOOKUP (UINT64_C(256) * 1024 * 1024)
#define WC_DEFAULT_MAX_CHUNK  (16u * 1024u * 1024u)

#define WC_OFF_LOOKUP 48u

struct _WIM_CORE {
    WIM_CORE_SOURCE Source;
    WIM_CODEC_ALLOCATOR Allocator;
    WIM_CORE_INFO Info;
    uint32_t HeaderSize;
    WIM_RESOURCE_DESCRIPTOR Lookup;
    WIM_LOOKUP_ENTRY *Blobs;
    size_t *Sorted;           /* Blob indices ordered by SHA-1 */
    size_t SortedCount;
};

struct _WIM_CORE_STREAM {
    const WIM_CORE *Core;
    WIM_RESOURCE_DESCRIPTOR D;
    int Compressed;
    uint32_t ChunkSize;
    uint64_t NumChunks;
    unsigned EntrySize;
    uint64_t TableSize;
    uint64_t PayloadOffset;   /* Absolute file offset of first chunk */
    uint64_t PayloadSize;
    uint8_t *Cache;
    uint8_t *Scratch;
    size_t BufferSize;
    uint64_t CachedIndex;
    int CacheValid;
};

/* ------------------------------------------------------------------ */

static uint16_t Le16(const uint8_t *P) { return (uint16_t)(P[0] | (P[1] << 8)); }
static uint32_t Le32(const uint8_t *P)
{
    return (uint32_t)P[0] | ((uint32_t)P[1] << 8) |
           ((uint32_t)P[2] << 16) | ((uint32_t)P[3] << 24);
}
static uint64_t Le64(const uint8_t *P)
{
    return (uint64_t)Le32(P) | ((uint64_t)Le32(P + 4) << 32);
}

static int IsPow2(uint32_t V) { return V != 0 && (V & (V - 1)) == 0; }

static WIM_CODEC_ALGORITHM
AlgorithmFromFlags(uint32_t Flags, int *Valid)
{
    *Valid = 1;
    switch (Flags & WIM_HEADER_FLAG_COMPRESSION_MASK) {
    case 0: return (WIM_CODEC_ALGORITHM)0;
    case WIM_HEADER_FLAG_COMPRESS_XPRESS:
    case WIM_HEADER_FLAG_COMPRESS_XPRESS_2: return WIM_CODEC_XPRESS_HUFFMAN;
    case WIM_HEADER_FLAG_COMPRESS_LZX: return WIM_CODEC_LZX;
    case WIM_HEADER_FLAG_COMPRESS_LZMS: return WIM_CODEC_LZMS;
    default: *Valid = 0; return (WIM_CODEC_ALGORITHM)0;
    }
}

static void
ParseDescriptor(const uint8_t *P, WIM_RESOURCE_DESCRIPTOR *D)
{
    uint64_t Encoded = Le64(P);
    D->Flags = (uint8_t)(Encoded >> 56);
    D->CompressedSize = Encoded & WIM_RESOURCE_SIZE_MASK;
    D->Offset = Le64(P + 8);
    D->OriginalSize = Le64(P + 16);
}

static WIM_CORE_STATUS
CheckDescriptor(const WIM_CORE *C, const WIM_RESOURCE_DESCRIPTOR *D)
{
    if (D->CompressedSize == 0 && D->OriginalSize == 0)
        return WIM_CORE_OK;
    if (D->CompressedSize == 0 || D->OriginalSize == 0)
        return WIM_CORE_BAD_RESOURCE;
    if (D->Flags & (WIM_RESOURCE_FLAG_SPANNED | WIM_RESOURCE_FLAG_SOLID))
        return WIM_CORE_UNSUPPORTED;
    if (D->Offset < C->HeaderSize ||
        D->CompressedSize > UINT64_MAX - D->Offset)
        return WIM_CORE_BAD_RESOURCE;
    if (C->Source.Size != 0 &&
        (D->Offset > C->Source.Size ||
         D->CompressedSize > C->Source.Size - D->Offset))
        return WIM_CORE_BAD_RESOURCE;
    return WIM_CORE_OK;
}

/* ------------------------------------------------------------------ */
/* Sources                                                             */
/* ------------------------------------------------------------------ */

static WIM_CORE_STATUS
MemoryReadAt(void *Context, uint64_t Offset, void *Buffer, size_t Length)
{
    const WIM_CORE_MEMORY_SOURCE *M = (const WIM_CORE_MEMORY_SOURCE *)Context;
    if (Offset > M->Size || Length > M->Size - (size_t)Offset)
        return WIM_CORE_IO_ERROR;
    if (Length)
        memcpy(Buffer, M->Data + (size_t)Offset, Length);
    return WIM_CORE_OK;
}

void
WimCoreSourceFromMemory(WIM_CORE_SOURCE *Source, WIM_CORE_MEMORY_SOURCE *Storage,
                        const void *Data, size_t Size)
{
    Storage->Data = (const uint8_t *)Data;
    Storage->Size = Size;
    Source->Context = Storage;
    Source->ReadAt = MemoryReadAt;
    Source->Size = Size;
}

static WIM_CORE_STATUS
IoReadAt(void *Context, uint64_t Offset, void *Buffer, size_t Length)
{
    WIM_IO *Io = (WIM_IO *)Context;
    if (Offset > (uint64_t)INT64_MAX)
        return WIM_CORE_IO_ERROR;
    if (WimIoSeek(Io, (int64_t)Offset, WIM_IO_SEEK_BEGIN) != WIM_IO_OK)
        return WIM_CORE_IO_ERROR;
    return WimIoReadExact(Io, Buffer, Length) == WIM_IO_OK
        ? WIM_CORE_OK : WIM_CORE_IO_ERROR;
}

WIM_CORE_STATUS
WimCoreSourceFromIo(WIM_CORE_SOURCE *Source, WIM_IO *Io)
{
    uint64_t Size;
    if (Source == NULL || Io == NULL)
        return WIM_CORE_INVALID_ARGUMENT;
    if (WimIoGetSize(Io, &Size) != WIM_IO_OK)
        return WIM_CORE_IO_ERROR;
    Source->Context = Io;
    Source->ReadAt = IoReadAt;
    Source->Size = Size;
    return WIM_CORE_OK;
}

/* ------------------------------------------------------------------ */
/* Streams                                                             */
/* ------------------------------------------------------------------ */

static void *
CoreAlloc(const WIM_CORE *C, size_t Size)
{
    return C->Allocator.Allocate(C->Allocator.Context, Size);
}

static void
CoreFree(const WIM_CORE *C, void *P)
{
    if (P)
        C->Allocator.Free(C->Allocator.Context, P);
}

WIM_CORE_STATUS
WimCoreOpenResourceStream(const WIM_CORE *Core,
                          const WIM_RESOURCE_DESCRIPTOR *Descriptor,
                          WIM_CORE_STREAM **StreamOut)
{
    WIM_CORE_STREAM *S;
    WIM_CORE_STATUS Status;

    if (StreamOut)
        *StreamOut = NULL;
    if (!Core || !Descriptor || !StreamOut)
        return WIM_CORE_INVALID_ARGUMENT;
    Status = CheckDescriptor(Core, Descriptor);
    if (Status != WIM_CORE_OK)
        return Status;

    S = (WIM_CORE_STREAM *)CoreAlloc(Core, sizeof(*S));
    if (!S)
        return WIM_CORE_OUT_OF_MEMORY;
    memset(S, 0, sizeof(*S));
    S->Core = Core;
    S->D = *Descriptor;

    if (Descriptor->OriginalSize != 0) {
        S->Compressed = (Descriptor->Flags & WIM_RESOURCE_FLAG_COMPRESSED) != 0;
        if (!S->Compressed) {
            if (Descriptor->CompressedSize != Descriptor->OriginalSize) {
                Status = WIM_CORE_BAD_RESOURCE;
                goto Fail;
            }
        } else {
            uint64_t Entries;
            if (Core->Info.Algorithm == 0 || Core->Info.ChunkSize == 0) {
                Status = WIM_CORE_BAD_RESOURCE;  /* compressed in a plain WIM */
                goto Fail;
            }
            if (!(WimCodecGetCapabilities(Core->Info.Algorithm) &
                  WIM_CODEC_CAP_WIM_CHUNKS) ||
                !(WimCodecGetCapabilities(Core->Info.Algorithm) &
                  WIM_CODEC_CAP_DECODE)) {
                Status = WIM_CORE_UNSUPPORTED;
                goto Fail;
            }
            S->ChunkSize = Core->Info.ChunkSize;
            S->NumChunks = (Descriptor->OriginalSize - 1) / S->ChunkSize + 1;
            S->EntrySize = Descriptor->OriginalSize <= UINT32_MAX ? 4 : 8;
            Entries = S->NumChunks - 1;
            if (Entries > UINT64_MAX / S->EntrySize ||
                Entries * S->EntrySize > Descriptor->CompressedSize) {
                Status = WIM_CORE_CORRUPT_DATA;
                goto Fail;
            }
            S->TableSize = Entries * S->EntrySize;
            S->PayloadOffset = Descriptor->Offset + S->TableSize;
            S->PayloadSize = Descriptor->CompressedSize - S->TableSize;
            S->BufferSize = Descriptor->OriginalSize < S->ChunkSize
                ? (size_t)Descriptor->OriginalSize : S->ChunkSize;
        }
    }
    *StreamOut = S;
    return WIM_CORE_OK;

Fail:
    CoreFree(Core, S);
    return Status;
}

void
WimCoreStreamClose(WIM_CORE_STREAM *S)
{
    const WIM_CORE *C;
    if (!S)
        return;
    C = S->Core;
    CoreFree(C, S->Cache);
    CoreFree(C, S->Scratch);
    memset(S, 0, sizeof(*S));
    CoreFree(C, S);
}

uint64_t
WimCoreStreamSize(const WIM_CORE_STREAM *S)
{
    return S ? S->D.OriginalSize : 0;
}

static WIM_CORE_STATUS
StreamReadTable(WIM_CORE_STREAM *S, uint64_t Index, uint64_t *Start, uint64_t *End)
{
    uint8_t T[16];
    const WIM_CORE *C = S->Core;
    unsigned E = S->EntrySize;
    WIM_CORE_STATUS Status;

    if (S->NumChunks == 1) {
        *Start = 0;
        *End = S->PayloadSize;
        return WIM_CORE_OK;
    }
    if (Index == 0) {
        Status = C->Source.ReadAt(C->Source.Context, S->D.Offset, T, E);
        if (Status != WIM_CORE_OK) return Status;
        *Start = 0;
        *End = E == 4 ? Le32(T) : Le64(T);
    } else if (Index == S->NumChunks - 1) {
        Status = C->Source.ReadAt(C->Source.Context,
                                  S->D.Offset + (Index - 1) * E, T, E);
        if (Status != WIM_CORE_OK) return Status;
        *Start = E == 4 ? Le32(T) : Le64(T);
        *End = S->PayloadSize;
    } else {
        Status = C->Source.ReadAt(C->Source.Context,
                                  S->D.Offset + (Index - 1) * E, T, 2 * E);
        if (Status != WIM_CORE_OK) return Status;
        *Start = E == 4 ? Le32(T) : Le64(T);
        *End = E == 4 ? Le32(T + 4) : Le64(T + 8);
    }
    return WIM_CORE_OK;
}

static WIM_CORE_STATUS
StreamLoadChunk(WIM_CORE_STREAM *S, uint64_t Index)
{
    const WIM_CORE *C = S->Core;
    uint64_t Start, End, ChunkStart, Stored;
    size_t OutSize;
    WIM_CORE_STATUS Status;

    if (S->CacheValid && S->CachedIndex == Index)
        return WIM_CORE_OK;
    if (!S->Cache) {
        S->Cache = (uint8_t *)CoreAlloc(C, S->BufferSize);
        if (!S->Cache)
            return WIM_CORE_OUT_OF_MEMORY;
    }
    S->CacheValid = 0;

    ChunkStart = Index * S->ChunkSize;
    OutSize = (size_t)(S->D.OriginalSize - ChunkStart);
    if (OutSize > S->ChunkSize)
        OutSize = S->ChunkSize;

    Status = StreamReadTable(S, Index, &Start, &End);
    if (Status != WIM_CORE_OK)
        return Status;
    if (Start >= End || End > S->PayloadSize)
        return WIM_CORE_CORRUPT_DATA;
    Stored = End - Start;
    if (Stored > OutSize)
        return WIM_CORE_CORRUPT_DATA;

    if (Stored == OutSize) {
        Status = C->Source.ReadAt(C->Source.Context, S->PayloadOffset + Start,
                                  S->Cache, OutSize);
        if (Status != WIM_CORE_OK)
            return Status;
    } else {
        WIM_CODEC_OPTIONS Opt;
        WIM_CODEC_INSTANCE *Codec = NULL;
        WIM_CODEC_STATUS Cs;
        size_t Used = 0, Produced = 0;

        if (!S->Scratch) {
            S->Scratch = (uint8_t *)CoreAlloc(C, S->BufferSize);
            if (!S->Scratch)
                return WIM_CORE_OUT_OF_MEMORY;
        }
        Status = C->Source.ReadAt(C->Source.Context, S->PayloadOffset + Start,
                                  S->Scratch, (size_t)Stored);
        if (Status != WIM_CORE_OK)
            return Status;

        memset(&Opt, 0, sizeof(Opt));
        Opt.StructureSize = sizeof(Opt);
        Opt.ChunkSize = S->ChunkSize;
        Opt.ExpectedOutputSize = OutSize;
        Opt.MaximumOutputSize = OutSize;
        Opt.Allocator = C->Allocator;
        Cs = WimCodecOpen(&Codec, C->Info.Algorithm, WIM_CODEC_DECODE, &Opt);
        if (Cs != WIM_CODEC_STATUS_OK)
            return Cs == WIM_CODEC_STATUS_OUT_OF_MEMORY
                ? WIM_CORE_OUT_OF_MEMORY : WIM_CORE_UNSUPPORTED;
        Cs = WimCodecProcess(Codec, S->Scratch, (size_t)Stored, &Used,
                             S->Cache, OutSize, &Produced,
                             WIM_CODEC_PROCESS_FINAL);
        WimCodecClose(Codec);
        if (Cs != WIM_CODEC_STATUS_STREAM_END || Used != (size_t)Stored ||
            Produced != OutSize)
            return WIM_CORE_CORRUPT_DATA;
    }
    S->CachedIndex = Index;
    S->CacheValid = 1;
    return WIM_CORE_OK;
}

WIM_CORE_STATUS
WimCoreStreamRead(WIM_CORE_STREAM *S, uint64_t Offset, void *Buffer,
                  size_t Length, size_t *BytesRead)
{
    uint8_t *Out = (uint8_t *)Buffer;
    size_t Done = 0;
    WIM_CORE_STATUS Status;

    if (BytesRead)
        *BytesRead = 0;
    if (!S || !BytesRead || (Length && !Buffer))
        return WIM_CORE_INVALID_ARGUMENT;
    if (Offset >= S->D.OriginalSize || Length == 0)
        return WIM_CORE_OK;
    if ((uint64_t)Length > S->D.OriginalSize - Offset)
        Length = (size_t)(S->D.OriginalSize - Offset);

    if (!S->Compressed) {
        Status = S->Core->Source.ReadAt(S->Core->Source.Context,
                                        S->D.Offset + Offset, Out, Length);
        if (Status == WIM_CORE_OK)
            *BytesRead = Length;
        return Status;
    }

    while (Done < Length) {
        uint64_t Pos = Offset + Done;
        uint64_t Index = Pos / S->ChunkSize;
        size_t InChunk = (size_t)(Pos % S->ChunkSize);
        size_t Take;

        Status = StreamLoadChunk(S, Index);
        if (Status != WIM_CORE_OK) {
            *BytesRead = Done;
            return Status;
        }
        {
            uint64_t ChunkStart = Index * S->ChunkSize;
            size_t ChunkLen = (size_t)(S->D.OriginalSize - ChunkStart);
            if (ChunkLen > S->ChunkSize)
                ChunkLen = S->ChunkSize;
            Take = ChunkLen - InChunk;
        }
        if (Take > Length - Done)
            Take = Length - Done;
        memcpy(Out + Done, S->Cache + InChunk, Take);
        Done += Take;
    }
    *BytesRead = Done;
    return WIM_CORE_OK;
}

WIM_CORE_STATUS
WimCoreStreamVerify(WIM_CORE_STREAM *S, const uint8_t Expected[WIM_SHA1_SIZE])
{
    WIM_SHA1_CONTEXT Ctx;
    uint8_t Digest[WIM_SHA1_SIZE];
    WIM_CORE_STATUS Status;

    if (!S || !Expected)
        return WIM_CORE_INVALID_ARGUMENT;
    WimSha1Initialize(&Ctx);
    if (!S->Compressed) {
        uint8_t Buf[512];
        uint64_t Pos = 0;
        while (Pos < S->D.OriginalSize) {
            size_t N = sizeof(Buf), Got = 0;
            if ((uint64_t)N > S->D.OriginalSize - Pos)
                N = (size_t)(S->D.OriginalSize - Pos);
            Status = WimCoreStreamRead(S, Pos, Buf, N, &Got);
            if (Status != WIM_CORE_OK || Got != N)
                return Status != WIM_CORE_OK ? Status : WIM_CORE_IO_ERROR;
            WimSha1Update(&Ctx, Buf, N);
            Pos += N;
        }
    } else {
        uint64_t I;
        for (I = 0; I < S->NumChunks; ++I) {
            uint64_t ChunkStart = I * S->ChunkSize;
            size_t Len = (size_t)(S->D.OriginalSize - ChunkStart);
            if (Len > S->ChunkSize)
                Len = S->ChunkSize;
            Status = StreamLoadChunk(S, I);
            if (Status != WIM_CORE_OK)
                return Status;
            WimSha1Update(&Ctx, S->Cache, Len);
        }
    }
    WimSha1Finalize(&Ctx, Digest);
    return memcmp(Digest, Expected, WIM_SHA1_SIZE) == 0
        ? WIM_CORE_OK : WIM_CORE_HASH_MISMATCH;
}

/* ------------------------------------------------------------------ */
/* Container                                                           */
/* ------------------------------------------------------------------ */

static int
HashLess(const WIM_CORE *C, size_t A, size_t B)
{
    return memcmp(C->Blobs[A].Sha1, C->Blobs[B].Sha1, WIM_SHA1_SIZE) < 0;
}

static void
SiftDown(const WIM_CORE *C, size_t *H, size_t Start, size_t End)
{
    size_t Root = Start;
    for (;;) {
        size_t Child = 2 * Root + 1, Swap = Root, T;
        if (Child >= End)
            return;
        if (HashLess(C, H[Swap], H[Child]))
            Swap = Child;
        if (Child + 1 < End && HashLess(C, H[Swap], H[Child + 1]))
            Swap = Child + 1;
        if (Swap == Root)
            return;
        T = H[Root]; H[Root] = H[Swap]; H[Swap] = T;
        Root = Swap;
    }
}

static void
SortIndex(const WIM_CORE *C, size_t *H, size_t N)
{
    size_t I, T;
    if (N < 2)
        return;
    for (I = N / 2; I-- > 0;)
        SiftDown(C, H, I, N);
    for (I = N - 1; I > 0; --I) {
        T = H[0]; H[0] = H[I]; H[I] = T;
        SiftDown(C, H, 0, I);
    }
}

void
WimCoreClose(WIM_CORE *Core)
{
    WIM_CODEC_ALLOCATOR A;
    if (!Core)
        return;
    A = Core->Allocator;
    if (Core->Blobs) A.Free(A.Context, Core->Blobs);
    if (Core->Sorted) A.Free(A.Context, Core->Sorted);
    memset(Core, 0, sizeof(*Core));
    A.Free(A.Context, Core);
}

void
WimCoreGetInfo(const WIM_CORE *Core, WIM_CORE_INFO *Info)
{
    if (Core && Info)
        *Info = Core->Info;
}

WIM_CORE_STATUS
WimCoreGetBlob(const WIM_CORE *Core, size_t Index, WIM_LOOKUP_ENTRY *Entry)
{
    if (!Core || !Entry || Index >= Core->Info.BlobCount)
        return WIM_CORE_INVALID_ARGUMENT;
    *Entry = Core->Blobs[Index];
    return WIM_CORE_OK;
}

WIM_CORE_STATUS
WimCoreFindBlob(const WIM_CORE *Core, const uint8_t Hash[WIM_SHA1_SIZE],
                uint32_t Flags, size_t *Index)
{
    size_t Lo = 0, Hi;
    if (Index)
        *Index = 0;
    if (!Core || !Hash || !Index || (Flags & ~WIM_CORE_FIND_ALLOW_METADATA))
        return WIM_CORE_INVALID_ARGUMENT;
    Hi = Core->SortedCount;
    while (Lo < Hi) {                      /* lower bound */
        size_t Mid = Lo + (Hi - Lo) / 2;
        if (memcmp(Core->Blobs[Core->Sorted[Mid]].Sha1, Hash, WIM_SHA1_SIZE) < 0)
            Lo = Mid + 1;
        else
            Hi = Mid;
    }
    for (; Lo < Core->SortedCount; ++Lo) {
        const WIM_LOOKUP_ENTRY *E = &Core->Blobs[Core->Sorted[Lo]];
        if (memcmp(E->Sha1, Hash, WIM_SHA1_SIZE) != 0)
            break;
        if ((E->Resource.Flags & WIM_RESOURCE_FLAG_METADATA) &&
            !(Flags & WIM_CORE_FIND_ALLOW_METADATA))
            continue;
        *Index = Core->Sorted[Lo];
        return WIM_CORE_OK;
    }
    return WIM_CORE_NOT_FOUND;
}

WIM_CORE_STATUS
WimCoreGetLookupTableHash(const WIM_CORE *Core, uint8_t Hash[WIM_SHA1_SIZE])
{
    WIM_SHA1_CONTEXT Ctx;
    uint8_t Buf[512];
    uint64_t Pos = 0;
    WIM_CORE_STATUS Status;

    if (!Core || !Hash)
        return WIM_CORE_INVALID_ARGUMENT;
    WimSha1Initialize(&Ctx);
    while (Pos < Core->Lookup.CompressedSize) {
        size_t N = sizeof(Buf);
        if ((uint64_t)N > Core->Lookup.CompressedSize - Pos)
            N = (size_t)(Core->Lookup.CompressedSize - Pos);
        Status = Core->Source.ReadAt(Core->Source.Context,
                                     Core->Lookup.Offset + Pos, Buf, N);
        if (Status != WIM_CORE_OK)
            return Status;
        WimSha1Update(&Ctx, Buf, N);
        Pos += N;
    }
    WimSha1Finalize(&Ctx, Hash);
    return WIM_CORE_OK;
}

WIM_CORE_STATUS
WimCoreOpenBlobStream(const WIM_CORE *Core, size_t Index, WIM_CORE_STREAM **Stream)
{
    if (Stream)
        *Stream = NULL;
    if (!Core || !Stream || Index >= Core->Info.BlobCount)
        return WIM_CORE_INVALID_ARGUMENT;
    if (Core->Blobs[Index].PartNumber != Core->Info.PartNumber)
        return WIM_CORE_UNSUPPORTED;       /* lives in another part */
    return WimCoreOpenResourceStream(Core, &Core->Blobs[Index].Resource, Stream);
}

WIM_CORE_STATUS
WimCoreOpen(WIM_CORE **CoreOut, const WIM_CORE_SOURCE *Source,
            const WIM_CORE_OPTIONS *Options)
{
    uint8_t H[WC_HEADER_SIZE];
    WIM_CORE *C = NULL;
    WIM_CORE_STATUS Status;
    uint64_t MaxLookup;
    uint32_t MaxChunk, Flags;
    int Valid;
    uint8_t *Raw = NULL;
    size_t RawSize, Count, I, Indexed = 0, RawUsed = 0;
    WIM_CORE_STREAM *LS = NULL;

    if (CoreOut)
        *CoreOut = NULL;
    if (!CoreOut || !Source || !Source->ReadAt || !Options ||
        Options->StructureSize < sizeof(*Options) || Options->Flags != 0 ||
        !Options->Allocator.Allocate || !Options->Allocator.Free)
        return WIM_CORE_INVALID_ARGUMENT;
    MaxLookup = Options->MaximumLookupTableSize
        ? Options->MaximumLookupTableSize : WC_DEFAULT_MAX_LOOKUP;
    MaxChunk = Options->MaximumChunkSize
        ? Options->MaximumChunkSize : WC_DEFAULT_MAX_CHUNK;

    if (Source->Size != 0 && Source->Size < WC_HEADER_SIZE)
        return WIM_CORE_BAD_HEADER;
    Status = Source->ReadAt(Source->Context, 0, H, sizeof(H));
    if (Status != WIM_CORE_OK)
        return Status;
    if (memcmp(H, WIM_HEADER_SIGNATURE, 8) != 0)
        return WIM_CORE_BAD_SIGNATURE;

    C = (WIM_CORE *)Options->Allocator.Allocate(Options->Allocator.Context,
                                                sizeof(*C));
    if (!C)
        return WIM_CORE_OUT_OF_MEMORY;
    memset(C, 0, sizeof(*C));
    C->Source = *Source;
    C->Allocator = Options->Allocator;

    C->HeaderSize = Le32(H + 8);
    Flags = Le32(H + 16);
    C->Info.Version = Le32(H + 12);
    C->Info.Flags = Flags;
    C->Info.ChunkSize = Le32(H + 20);
    C->Info.PartNumber = Le16(H + 40);
    C->Info.TotalParts = Le16(H + 42);
    C->Info.ImageCount = Le32(H + 44);
    memcpy(C->Info.Guid, H + 24, WIM_GUID_SIZE);
    C->Info.Algorithm = AlgorithmFromFlags(Flags, &Valid);

    if (C->HeaderSize < WC_HEADER_SIZE ||
        (Source->Size != 0 && C->HeaderSize > Source->Size) || !Valid ||
        C->Info.PartNumber == 0 || C->Info.TotalParts == 0 ||
        C->Info.PartNumber > C->Info.TotalParts ||
        (C->Info.Algorithm != 0 &&
         (!IsPow2(C->Info.ChunkSize) || C->Info.ChunkSize > MaxChunk))) {
        Status = WIM_CORE_BAD_HEADER;
        goto Fail;
    }
    if (C->Info.Algorithm == 0)
        C->Info.ChunkSize = 0;

    ParseDescriptor(H + WC_OFF_LOOKUP, &C->Lookup);
    Status = CheckDescriptor(C, &C->Lookup);
    if (Status != WIM_CORE_OK)
        goto Fail;
    if (C->Lookup.OriginalSize == 0 ||
        C->Lookup.OriginalSize > MaxLookup ||
        C->Lookup.OriginalSize > (uint64_t)(size_t)-1 ||
        C->Lookup.OriginalSize % WC_LOOKUP_ENTRY_SIZE != 0) {
        Status = WIM_CORE_BAD_RESOURCE;
        goto Fail;
    }
    RawSize = (size_t)C->Lookup.OriginalSize;
    Count = RawSize / WC_LOOKUP_ENTRY_SIZE;

    Raw = (uint8_t *)CoreAlloc(C, RawSize);
    if (!Raw) { Status = WIM_CORE_OUT_OF_MEMORY; goto Fail; }
    Status = WimCoreOpenResourceStream(C, &C->Lookup, &LS);
    if (Status != WIM_CORE_OK)
        goto Fail;
    Status = WimCoreStreamRead(LS, 0, Raw, RawSize, &RawUsed);
    WimCoreStreamClose(LS);
    if (Status != WIM_CORE_OK)
        goto Fail;
    if (RawUsed != RawSize) { Status = WIM_CORE_CORRUPT_DATA; goto Fail; }

    if (Count > (size_t)-1 / sizeof(*C->Blobs) ||
        Count > (size_t)-1 / sizeof(*C->Sorted)) {
        Status = WIM_CORE_BAD_RESOURCE;
        goto Fail;
    }
    C->Blobs = (WIM_LOOKUP_ENTRY *)CoreAlloc(C, Count * sizeof(*C->Blobs));
    C->Sorted = (size_t *)CoreAlloc(C, Count * sizeof(*C->Sorted));
    if (!C->Blobs || !C->Sorted) { Status = WIM_CORE_OUT_OF_MEMORY; goto Fail; }
    memset(C->Blobs, 0, Count * sizeof(*C->Blobs));

    for (I = 0; I < Count; ++I) {
        const uint8_t *P = Raw + I * WC_LOOKUP_ENTRY_SIZE;
        WIM_LOOKUP_ENTRY *E = &C->Blobs[I];
        static const uint8_t Zero[WIM_SHA1_SIZE] = {0};

        ParseDescriptor(P, &E->Resource);
        E->PartNumber = Le16(P + 24);
        E->ReferenceCount = Le32(P + 26);
        memcpy(E->Sha1, P + 30, WIM_SHA1_SIZE);

        if (E->PartNumber == 0 || E->PartNumber > C->Info.TotalParts ||
            (E->Resource.CompressedSize == 0) != (E->Resource.OriginalSize == 0)) {
            Status = WIM_CORE_BAD_RESOURCE;
            goto Fail;
        }
        if (E->Resource.OriginalSize != 0 &&
            E->PartNumber == C->Info.PartNumber) {
            Status = CheckDescriptor(C, &E->Resource);
            /* Solid/spanned blobs make the entry unusable, not the WIM. */
            if (Status != WIM_CORE_OK && Status != WIM_CORE_UNSUPPORTED)
                goto Fail;
        }
        if (!(E->Resource.Flags & WIM_RESOURCE_FLAG_FREE) &&
            E->Resource.OriginalSize != 0 &&
            memcmp(E->Sha1, Zero, WIM_SHA1_SIZE) != 0)
            C->Sorted[Indexed++] = I;
    }
    C->Info.BlobCount = Count;
    C->SortedCount = Indexed;
    SortIndex(C, C->Sorted, Indexed);

    CoreFree(C, Raw);
    *CoreOut = C;
    return WIM_CORE_OK;

Fail:
    CoreFree(C, Raw);
    WimCoreClose(C);
    return Status;
}
