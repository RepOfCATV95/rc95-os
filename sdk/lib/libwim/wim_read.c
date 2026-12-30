/*
 * PROJECT:    RC95-OS LIBWIM
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIM resource acquisition and streamed verification
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <string.h>
#include <libwim/wim_read.h>
#include <libwim/sha1.h>

#define WIM_RESOURCE_DESCRIPTOR_SIZE 24u
#define WIM_OFFSET_LOOKUP_TABLE 48u
#define WIM_OFFSET_XML_DATA 72u
#define WIM_OFFSET_BOOT_METADATA 96u
#define WIM_OFFSET_INTEGRITY_TABLE 124u



static uint16_t WimReadLe16(const uint8_t *P)
{
    return (uint16_t)(P[0] | ((uint16_t)P[1] << 8));
}

static uint32_t WimReadLe32(const uint8_t *P)
{
    return (uint32_t)P[0] | ((uint32_t)P[1] << 8) |
           ((uint32_t)P[2] << 16) | ((uint32_t)P[3] << 24);
}

static uint64_t WimReadLe64(const uint8_t *P)
{
    return (uint64_t)WimReadLe32(P) |
           ((uint64_t)WimReadLe32(P + 4) << 32);
}

static uint32_t WimReadCrc32(const uint8_t *Data, size_t Size)
{
    uint32_t Crc = 0xFFFFFFFFu;
    size_t I;
    unsigned Bit;
    for (I = 0; I < Size; ++I) {
        Crc ^= Data[I];
        for (Bit = 0; Bit < 8; ++Bit)
            Crc = (Crc >> 1) ^ (0xEDB88320u & (0u - (Crc & 1u)));
    }
    return ~Crc;
}

static int WimRangeIsValid(uint64_t Offset, uint64_t Length, size_t Total)
{
    return Offset <= (uint64_t)Total &&
           Length <= (uint64_t)Total - Offset;
}

static int WimIsPowerOfTwo(uint32_t Value)
{
    return Value != 0 && (Value & (Value - 1)) == 0;
}

static WIM_READER_STATUS
WimParseResource(const uint8_t *Image, size_t ImageSize, size_t HeaderOffset,
                 WIM_RESOURCE_DESCRIPTOR *D)
{
    uint64_t EncodedSize;
    if (HeaderOffset > ImageSize ||
        WIM_RESOURCE_DESCRIPTOR_SIZE > ImageSize - HeaderOffset)
        return WIM_READER_BAD_HEADER;

    EncodedSize = WimReadLe64(Image + HeaderOffset);
    D->Flags = (uint8_t)(EncodedSize >> 56);
    D->CompressedSize = EncodedSize & WIM_RESOURCE_SIZE_MASK;
    D->Offset = WimReadLe64(Image + HeaderOffset + 8);
    D->OriginalSize = WimReadLe64(Image + HeaderOffset + 16);

    if (D->CompressedSize == 0 && D->OriginalSize == 0)
        return WIM_READER_OK;
    if (D->CompressedSize == 0 || D->OriginalSize == 0 ||
        D->Offset < WIM_HEADER_MIN_SIZE ||
        !WimRangeIsValid(D->Offset, D->CompressedSize, ImageSize))
        return WIM_READER_BAD_RESOURCE;
    if (D->Flags & (WIM_RESOURCE_FLAG_SPANNED | WIM_RESOURCE_FLAG_SOLID))
        return WIM_READER_UNSUPPORTED;
    return WIM_READER_OK;
}

WIM_READER_STATUS
WimReaderOpenMemory(WIM_READER **Reader, const void *ImageBytes,
                    size_t ImageSize, const WIM_READER_OPTIONS *Options)
{
    const uint8_t *Image = (const uint8_t *)ImageBytes;
    static const size_t ResourceOffsets[WIM_RESOURCE_KIND_COUNT] = {
        WIM_OFFSET_LOOKUP_TABLE, WIM_OFFSET_XML_DATA,
        WIM_OFFSET_BOOT_METADATA, WIM_OFFSET_INTEGRITY_TABLE
    };
    WIM_READER *R;
    WIM_READER_STATUS Status;
    uint32_t HeaderSize, Compression;
    unsigned I;

    if (!Reader)
        return WIM_READER_INVALID_ARGUMENT;
    *Reader = NULL;
    if (!Image || !Options || Options->StructureSize < sizeof(*Options) ||
        !Options->Allocator.Allocate || !Options->Allocator.Free)
        return WIM_READER_INVALID_ARGUMENT;
    if (ImageSize < WIM_HEADER_MIN_SIZE)
        return WIM_READER_BAD_HEADER;
    if (memcmp(Image, WIM_HEADER_SIGNATURE, 8) != 0)
        return WIM_READER_BAD_SIGNATURE;

    HeaderSize = WimReadLe32(Image + 8);
    if (HeaderSize < WIM_HEADER_MIN_SIZE || HeaderSize > ImageSize)
        return WIM_READER_BAD_HEADER;
    /*
     * The standard WIM header has no checksum: bytes 204..207 belong to its
     * unused area and are zero in images made by Windows and wimlib. This
     * library's own writer stores a CRC-32 of the first 204 bytes there, so a
     * zero field (standard) or a matching CRC is accepted; anything else is
     * a damaged header.
     */
    {
        uint32_t Stored = WimReadLe32(Image + 204);
        if (Stored != 0 && Stored != WimReadCrc32(Image, 204))
            return WIM_READER_BAD_HEADER;
    }

    R = (WIM_READER *)Options->Allocator.Allocate(
        Options->Allocator.Context, sizeof(*R));
    if (!R)
        return WIM_READER_OUT_OF_MEMORY;
    memset(R, 0, sizeof(*R));
    R->Image = Image;
    R->ImageSize = ImageSize;
    R->Options = *Options;

    R->Header.HeaderSize = HeaderSize;
    R->Header.Version = WimReadLe32(Image + 12);
    R->Header.Flags = WimReadLe32(Image + 16);
    R->Header.ChunkSize = WimReadLe32(Image + 20);
    R->Header.PartNumber = WimReadLe16(Image + 40);
    R->Header.TotalParts = WimReadLe16(Image + 42);
    R->Header.ImageCount = WimReadLe32(Image + 44);
    R->Header.BootIndex = WimReadLe32(Image + 120);

    if (!R->Header.PartNumber || !R->Header.TotalParts ||
        R->Header.PartNumber > R->Header.TotalParts ||
        ((R->Header.Flags & WIM_HEADER_FLAG_COMPRESSION_MASK) &&
         !WimIsPowerOfTwo(R->Header.ChunkSize)) ||
        R->Header.ChunkSize > 16u * 1024u * 1024u) {
        Status = WIM_READER_BAD_HEADER;
        goto Fail;
    }

    Compression = R->Header.Flags & WIM_HEADER_FLAG_COMPRESSION_MASK;
    if (Compression &&
        Compression != WIM_HEADER_FLAG_COMPRESS_XPRESS &&
        Compression != WIM_HEADER_FLAG_COMPRESS_XPRESS_2 &&
        Compression != WIM_HEADER_FLAG_COMPRESS_LZX &&
        Compression != WIM_HEADER_FLAG_COMPRESS_LZMS) {
        Status = WIM_READER_BAD_HEADER;
        goto Fail;
    }

    for (I = 0; I < WIM_RESOURCE_KIND_COUNT; ++I) {
        Status = WimParseResource(Image, ImageSize, ResourceOffsets[I],
                                  &R->Resources[I]);
        if (Status != WIM_READER_OK)
            goto Fail;
        if (Options->MaximumResourceSize &&
            R->Resources[I].OriginalSize > Options->MaximumResourceSize) {
            Status = WIM_READER_BAD_RESOURCE;
            goto Fail;
        }
    }

    *Reader = R;
    return WIM_READER_OK;

Fail:
    memset(R, 0, sizeof(*R));
    Options->Allocator.Free(Options->Allocator.Context, R);
    return Status;
}

WIM_READER_STATUS
WimReaderOpenSource(WIM_READER **Reader, size_t ImageSize,
                    WIM_READ_AT ReadAt, void *Context,
                    const WIM_READER_OPTIONS *Options)
{
    uint8_t Header[208];
    WIM_READER_STATUS Status;
    if (!Reader) return WIM_READER_INVALID_ARGUMENT;
    *Reader = NULL;
    if (!ReadAt || ImageSize < sizeof(Header))
        return WIM_READER_INVALID_ARGUMENT;
    Status = ReadAt(Context, 0, Header, sizeof(Header));
    if (Status != WIM_READER_OK) return Status;
    /* The memory parser accesses only the fixed header during open. */
    Status = WimReaderOpenMemory(Reader, Header, ImageSize, Options);
    if (Status == WIM_READER_OK) {
        (*Reader)->Image = NULL;
        (*Reader)->ReadAt = ReadAt;
        (*Reader)->ReadContext = Context;
    }
    return Status;
}

void WimReaderClose(WIM_READER *Reader)
{
    WIM_CODEC_ALLOCATOR A;
    if (!Reader)
        return;
    A = Reader->Options.Allocator;
    if (Reader->LookupEntries)
        A.Free(A.Context, Reader->LookupEntries);
    if (Reader->Catalogue) {
        extern void WimReaderFreeImageCatalogueInternal(WIM_READER *);
        WimReaderFreeImageCatalogueInternal(Reader);
    }
    memset(Reader, 0, sizeof(*Reader));
    A.Free(A.Context, Reader);
}

WIM_READER_STATUS
WimReaderGetHeaderInfo(const WIM_READER *Reader, WIM_HEADER_INFO *Info)
{
    if (!Reader || !Info)
        return WIM_READER_INVALID_ARGUMENT;
    *Info = Reader->Header;
    return WIM_READER_OK;
}

WIM_READER_STATUS
WimReaderGetResource(const WIM_READER *Reader, WIM_RESOURCE_KIND Kind,
                     WIM_RESOURCE_DESCRIPTOR *Descriptor)
{
    if (!Reader || !Descriptor || (unsigned)Kind >= WIM_RESOURCE_KIND_COUNT)
        return WIM_READER_INVALID_ARGUMENT;
    *Descriptor = Reader->Resources[Kind];
    return WIM_READER_OK;
}

#define WIM_LOOKUP_ENTRY_DISK_SIZE 50u

WIM_READER_STATUS
WimReaderLoadLookupTable(WIM_READER *Reader)
{
    WIM_RESOURCE_DESCRIPTOR *Lookup;
    uint8_t *Raw;
    size_t RawSize, Used = 0, Count, I;
    WIM_LOOKUP_ENTRY *Entries;
    WIM_READER_STATUS Status;

    if (!Reader)
        return WIM_READER_INVALID_ARGUMENT;
    if (Reader->LookupEntries)
        return WIM_READER_OK;
    Lookup = &Reader->Resources[WIM_RESOURCE_LOOKUP_TABLE];
    if (!Lookup->OriginalSize ||
        Lookup->OriginalSize > (uint64_t)(size_t)-1 ||
        (Reader->Options.MaximumResourceSize &&
         Lookup->OriginalSize > Reader->Options.MaximumResourceSize) ||
        (size_t)Lookup->OriginalSize % WIM_LOOKUP_ENTRY_DISK_SIZE != 0)
        return WIM_READER_BAD_RESOURCE;
    RawSize = (size_t)Lookup->OriginalSize;
    Count = RawSize / WIM_LOOKUP_ENTRY_DISK_SIZE;
    if (Count > (size_t)-1 / sizeof(*Entries))
        return WIM_READER_BAD_RESOURCE;

    Raw = (uint8_t *)Reader->Options.Allocator.Allocate(
        Reader->Options.Allocator.Context, RawSize);
    if (!Raw)
        return WIM_READER_OUT_OF_MEMORY;
    Status = WimReaderReadResource(Reader, Lookup, Raw, RawSize, &Used);
    if (Status != WIM_READER_OK || Used != RawSize) {
        Reader->Options.Allocator.Free(Reader->Options.Allocator.Context, Raw);
        return Status == WIM_READER_OK ? WIM_READER_CORRUPT_DATA : Status;
    }

    Entries = (WIM_LOOKUP_ENTRY *)Reader->Options.Allocator.Allocate(
        Reader->Options.Allocator.Context, Count * sizeof(*Entries));
    if (!Entries) {
        Reader->Options.Allocator.Free(Reader->Options.Allocator.Context, Raw);
        return WIM_READER_OUT_OF_MEMORY;
    }
    memset(Entries, 0, Count * sizeof(*Entries));
    for (I = 0; I < Count; ++I) {
        const uint8_t *P = Raw + I * WIM_LOOKUP_ENTRY_DISK_SIZE;
        uint64_t EncodedSize = WimReadLe64(P);
        Entries[I].Resource.Flags = (uint8_t)(EncodedSize >> 56);
        Entries[I].Resource.CompressedSize = EncodedSize & WIM_RESOURCE_SIZE_MASK;
        Entries[I].Resource.Offset = WimReadLe64(P + 8);
        Entries[I].Resource.OriginalSize = WimReadLe64(P + 16);
        Entries[I].PartNumber = WimReadLe16(P + 24);
        Entries[I].ReferenceCount = WimReadLe32(P + 26);
        memcpy(Entries[I].Sha1, P + 30, sizeof(Entries[I].Sha1));

        if (Entries[I].Resource.Flags &
            (WIM_RESOURCE_FLAG_SPANNED | WIM_RESOURCE_FLAG_SOLID)) {
            Reader->Options.Allocator.Free(
                Reader->Options.Allocator.Context, Entries);
            Reader->Options.Allocator.Free(
                Reader->Options.Allocator.Context, Raw);
            return WIM_READER_UNSUPPORTED;
        }
        if (!Entries[I].PartNumber ||
            Entries[I].PartNumber > Reader->Header.TotalParts ||
            ((Entries[I].Resource.CompressedSize == 0) !=
             (Entries[I].Resource.OriginalSize == 0)) ||
            (Reader->Options.MaximumResourceSize &&
             Entries[I].Resource.OriginalSize >
                 Reader->Options.MaximumResourceSize) ||
            (Entries[I].Resource.OriginalSize != 0 &&
             Entries[I].PartNumber == Reader->Header.PartNumber &&
             (Entries[I].Resource.Offset < Reader->Header.HeaderSize ||
              !WimRangeIsValid(Entries[I].Resource.Offset,
                               Entries[I].Resource.CompressedSize,
                               Reader->ImageSize)))) {
            Reader->Options.Allocator.Free(
                Reader->Options.Allocator.Context, Entries);
            Reader->Options.Allocator.Free(
                Reader->Options.Allocator.Context, Raw);
            return WIM_READER_BAD_RESOURCE;
        }
    }
    Reader->Options.Allocator.Free(Reader->Options.Allocator.Context, Raw);
    Reader->LookupEntries = Entries;
    Reader->LookupEntryCount = Count;
    return WIM_READER_OK;
}

WIM_READER_STATUS
WimReaderGetLookupEntryCount(WIM_READER *Reader, size_t *EntryCount)
{
    WIM_READER_STATUS Status;
    if (!Reader || !EntryCount)
        return WIM_READER_INVALID_ARGUMENT;
    *EntryCount = 0;
    Status = WimReaderLoadLookupTable(Reader);
    if (Status != WIM_READER_OK)
        return Status;
    *EntryCount = Reader->LookupEntryCount;
    return WIM_READER_OK;
}

WIM_READER_STATUS
WimReaderGetLookupEntry(WIM_READER *Reader, size_t Index,
                        WIM_LOOKUP_ENTRY *Entry)
{
    WIM_READER_STATUS Status;
    if (!Reader || !Entry)
        return WIM_READER_INVALID_ARGUMENT;
    Status = WimReaderLoadLookupTable(Reader);
    if (Status != WIM_READER_OK)
        return Status;
    if (Index >= Reader->LookupEntryCount)
        return WIM_READER_INVALID_ARGUMENT;
    *Entry = Reader->LookupEntries[Index];
    return WIM_READER_OK;
}

WIM_READER_STATUS
WimReaderReadLookupResource(WIM_READER *Reader, size_t Index,
                            uint8_t *Output, size_t OutputCapacity,
                            size_t *OutputUsed)
{
    WIM_LOOKUP_ENTRY Entry;
    WIM_READER_STATUS Status;
    size_t Actual=0,i;
    uint8_t Digest[20];
    int HasDigest=0;
    if (!Reader || !OutputUsed || (!Output && OutputCapacity))
        return WIM_READER_INVALID_ARGUMENT;
    *OutputUsed=0;
    Status=WimReaderGetLookupEntry(Reader,Index,&Entry);
    if(Status!=WIM_READER_OK) return Status;
    if(Entry.PartNumber!=Reader->Header.PartNumber) return WIM_READER_UNSUPPORTED;
    Status=WimReaderReadResource(Reader,&Entry.Resource,Output,OutputCapacity,&Actual);
    if(Status!=WIM_READER_OK) return Status;
    for(i=0;i<sizeof(Entry.Sha1);i++) if(Entry.Sha1[i]) { HasDigest=1; break; }
    if(HasDigest) {
        WimSha1(Output,Actual,Digest);
        if(memcmp(Digest,Entry.Sha1,sizeof(Digest))!=0)
            return WIM_READER_CORRUPT_DATA;
    }
    *OutputUsed=Actual;
    return WIM_READER_OK;
}

static WIM_CODEC_ALGORITHM
WimReaderCompressionAlgorithm(uint32_t Flags)
{
    switch (Flags & WIM_HEADER_FLAG_COMPRESSION_MASK) {
    case WIM_HEADER_FLAG_COMPRESS_XPRESS:
    case WIM_HEADER_FLAG_COMPRESS_XPRESS_2:
        /* The WIM XPRESS flag selects XPRESS-Huffman, not plain LZ77. */
        return WIM_CODEC_XPRESS_HUFFMAN;
    case WIM_HEADER_FLAG_COMPRESS_LZX:
        return WIM_CODEC_LZX;
    case WIM_HEADER_FLAG_COMPRESS_LZMS:
        return WIM_CODEC_LZMS;
    default:
        return (WIM_CODEC_ALGORITHM)0;
    }
}

/*
 * Original WIM chunk table: the first chunk starts at offset zero immediately
 * after the table. Each subsequent table entry gives that chunk's offset
 * relative to the end of the table. Entries are 32-bit below 4 GiB
 * uncompressed resource size and 64-bit otherwise.
 */
static uint64_t
WimGetChunkOffset(const uint8_t *Table, uint64_t Index, unsigned EntrySize)
{
    const uint8_t *P = Table + (size_t)(Index * EntrySize);
    return EntrySize == 4 ? WimReadLe32(P) : WimReadLe64(P);
}

WIM_READER_STATUS
WimReaderReadResource(const WIM_READER *Reader,
                      const WIM_RESOURCE_DESCRIPTOR *Descriptor,
                      uint8_t *Output, size_t OutputCapacity,
                      size_t *OutputUsed)
{
    uint64_t OutputSize64, NumChunks, TableEntries, TableSize64;
    uint64_t PreviousOffset = 0;
    uint64_t PayloadOffset, PayloadSize, OutOffset;
    size_t OutputSize;
    unsigned EntrySize;
    WIM_CODEC_ALGORITHM Algorithm;

    if (OutputUsed)
        *OutputUsed = 0;
    if (!Reader || !Descriptor || !OutputUsed ||
        (OutputCapacity && !Output))
        return WIM_READER_INVALID_ARGUMENT;
    OutputSize64 = Descriptor->OriginalSize;
    if (OutputSize64 > (uint64_t)(size_t)-1 ||
        OutputSize64 > OutputCapacity)
        return WIM_READER_BUFFER_TOO_SMALL;
    if (!OutputSize64)
        return Descriptor->CompressedSize == 0
            ? WIM_READER_OK : WIM_READER_BAD_RESOURCE;
    if (!Descriptor->CompressedSize ||
        (Descriptor->Flags & (WIM_RESOURCE_FLAG_SPANNED |
                              WIM_RESOURCE_FLAG_SOLID)) ||
        Descriptor->Offset < Reader->Header.HeaderSize ||
        !WimRangeIsValid(Descriptor->Offset, Descriptor->CompressedSize,
                         Reader->ImageSize))
        return WIM_READER_BAD_RESOURCE;

    OutputSize = (size_t)OutputSize64;
    if (Reader->ReadAt)
        return WimReaderReadResourceRange(Reader, Descriptor, 0, Output, OutputSize, OutputUsed);
    if (!(Descriptor->Flags & WIM_RESOURCE_FLAG_COMPRESSED)) {
        if (Descriptor->CompressedSize != OutputSize64)
            return WIM_READER_BAD_RESOURCE;
        if (Reader->Progress) {
            size_t Done = 0;
            while (Done < OutputSize) {
                size_t Take = OutputSize - Done;
                if (Take > 256u * 1024u) Take = 256u * 1024u;
                memcpy(Output + Done, Reader->Image + (size_t)Descriptor->Offset + Done, Take);
                Done += Take;
                Reader->Progress(Reader->ProgressContext);
            }
        } else {
            memcpy(Output, Reader->Image + (size_t)Descriptor->Offset, OutputSize);
        }
        *OutputUsed = OutputSize;
        return WIM_READER_OK;
    }

    Algorithm = WimReaderCompressionAlgorithm(Reader->Header.Flags);
    if (!WimIsPowerOfTwo(Reader->Header.ChunkSize))
        return WIM_READER_BAD_HEADER;

    NumChunks = ((OutputSize64 - 1) / Reader->Header.ChunkSize) + 1;
    TableEntries = NumChunks - 1;
    EntrySize = OutputSize64 <= UINT32_MAX ? 4 : 8;
    if (TableEntries > UINT64_MAX / EntrySize)
        return WIM_READER_BAD_RESOURCE;
    TableSize64 = TableEntries * EntrySize;
    if (TableSize64 > Descriptor->CompressedSize)
        return WIM_READER_CORRUPT_DATA;
    PayloadOffset = Descriptor->Offset + TableSize64;
    PayloadSize = Descriptor->CompressedSize - TableSize64;
    OutOffset = 0;

    {
        uint64_t I;
        const uint8_t *Table = Reader->Image + (size_t)Descriptor->Offset;
        for (I = 0; I < NumChunks; ++I) {
            uint64_t ChunkStart = I == 0 ? 0 :
                WimGetChunkOffset(Table, I - 1, EntrySize);
            uint64_t ChunkEnd = I + 1 == NumChunks ? PayloadSize :
                WimGetChunkOffset(Table, I, EntrySize);
            uint64_t ChunkStoredSize;
            size_t ChunkOutputSize;
            const uint8_t *ChunkInput;
            uint8_t *ChunkOutput;

            if (ChunkStart < PreviousOffset || ChunkEnd <= ChunkStart ||
                ChunkEnd > PayloadSize)
                return WIM_READER_CORRUPT_DATA;
            ChunkStoredSize = ChunkEnd - ChunkStart;
            ChunkOutputSize = (size_t)(OutputSize64 - OutOffset);
            if (ChunkOutputSize > Reader->Header.ChunkSize)
                ChunkOutputSize = Reader->Header.ChunkSize;
            if (ChunkStoredSize > SIZE_MAX)
                return WIM_READER_CORRUPT_DATA;

            ChunkInput = Reader->Image + (size_t)(PayloadOffset + ChunkStart);
            ChunkOutput = Output + (size_t)OutOffset;
            if (ChunkStoredSize == ChunkOutputSize) {
                memcpy(ChunkOutput, ChunkInput, ChunkOutputSize);
            } else {
                WIM_CODEC_OPTIONS CodecOptions;
                WIM_CODEC_INSTANCE *Codec = NULL;
                WIM_CODEC_STATUS CodecStatus;
                size_t InputUsed = 0, ChunkOutputUsed = 0;

                if (ChunkStoredSize > ChunkOutputSize)
                    return WIM_READER_CORRUPT_DATA;
                if (!Algorithm ||
                    !(WimCodecGetCapabilities(Algorithm) &
                      WIM_CODEC_CAP_WIM_CHUNKS))
                    return WIM_READER_UNSUPPORTED;
                memset(&CodecOptions, 0, sizeof(CodecOptions));
                CodecOptions.StructureSize = sizeof(CodecOptions);
                CodecOptions.ChunkSize = Reader->Header.ChunkSize;
                CodecOptions.ExpectedOutputSize = ChunkOutputSize;
                CodecOptions.MaximumOutputSize = ChunkOutputSize;
                CodecOptions.Allocator = Reader->Options.Allocator;
                CodecStatus = WimCodecOpen(&Codec, Algorithm,
                                           WIM_CODEC_DECODE, &CodecOptions);
                if (CodecStatus != WIM_CODEC_STATUS_OK)
                    return CodecStatus == WIM_CODEC_STATUS_OUT_OF_MEMORY
                        ? WIM_READER_OUT_OF_MEMORY : WIM_READER_UNSUPPORTED;
                CodecStatus = WimCodecProcess(
                    Codec, ChunkInput, (size_t)ChunkStoredSize, &InputUsed,
                    ChunkOutput, ChunkOutputSize, &ChunkOutputUsed,
                    WIM_CODEC_PROCESS_FINAL);
                WimCodecClose(Codec);
                if (CodecStatus != WIM_CODEC_STATUS_STREAM_END ||
                    InputUsed != ChunkStoredSize ||
                    ChunkOutputUsed != ChunkOutputSize)
                    return WIM_READER_CORRUPT_DATA;
            }

            OutOffset += ChunkOutputSize;
            PreviousOffset = ChunkEnd;
            if (Reader->Progress) Reader->Progress(Reader->ProgressContext);
        }
    }

    if (OutOffset != OutputSize64 || PreviousOffset != PayloadSize)
        return WIM_READER_CORRUPT_DATA;
    *OutputUsed = OutputSize;
    return WIM_READER_OK;
}

static WIM_READER_STATUS ReadSourceBytes(const WIM_READER *R, uint64_t Offset, void *Buffer, size_t Length)
{
    if (!WimRangeIsValid(Offset, Length, R->ImageSize)) return WIM_READER_BAD_RESOURCE;
    if (R->ReadAt) return R->ReadAt(R->ReadContext, Offset, Buffer, Length);
    memcpy(Buffer, R->Image + (size_t)Offset, Length);
    return WIM_READER_OK;
}

WIM_READER_STATUS WimReaderReadResourceRange(const WIM_READER *R,
    const WIM_RESOURCE_DESCRIPTOR *D, uint64_t Offset, uint8_t *Output,
    size_t Length, size_t *Used)
{
    uint64_t Count, Table, Payload, I, Start, End, Base;
    size_t Chunk, Stored, Skip, Copy;
    unsigned Width;
    uint8_t Entry[8], *Input = NULL, *Decoded = NULL;
    WIM_READER_STATUS Status = WIM_READER_BAD_RESOURCE;
    WIM_CODEC_ALLOCATOR A;
    if (!Used) return WIM_READER_INVALID_ARGUMENT;
    *Used = 0;
    if (!R || !D || (!Output && Length) || Offset > D->OriginalSize ||
        Length > D->OriginalSize - Offset) return WIM_READER_INVALID_ARGUMENT;
    if (!Length) return WIM_READER_OK;
    if ((D->Flags & (WIM_RESOURCE_FLAG_SPANNED | WIM_RESOURCE_FLAG_SOLID)) ||
        D->Offset < R->Header.HeaderSize ||
        !WimRangeIsValid(D->Offset, D->CompressedSize, R->ImageSize))
        return WIM_READER_BAD_RESOURCE;
    if (!(D->Flags & WIM_RESOURCE_FLAG_COMPRESSED)) {
        if (D->CompressedSize != D->OriginalSize) return WIM_READER_BAD_RESOURCE;
        Status = ReadSourceBytes(R, D->Offset + Offset, Output, Length);
        if (Status == WIM_READER_OK) *Used = Length;
        return Status;
    }
    Chunk = R->Header.ChunkSize;
    if (!WimIsPowerOfTwo(Chunk) || Chunk > 16u*1024u*1024u)
        return WIM_READER_BAD_HEADER;
    Count = (D->OriginalSize - 1) / Chunk + 1;
    Width = D->OriginalSize <= UINT32_MAX ? 4 : 8;
    if (Count - 1 > UINT64_MAX / Width) return WIM_READER_BAD_RESOURCE;
    Table = (Count - 1) * Width;
    if (Table >= D->CompressedSize) return WIM_READER_BAD_RESOURCE;
    Payload = D->CompressedSize - Table;
    A = R->Options.Allocator;
    Input = A.Allocate(A.Context, Chunk);
    Decoded = A.Allocate(A.Context, Chunk);
    if (!Input || !Decoded) { Status = WIM_READER_OUT_OF_MEMORY; goto Done; }
    while (Length) {
        WIM_READER Local = *R;
        WIM_RESOURCE_DESCRIPTOR Part = *D;
        size_t Actual, Produced;
        I = Offset / Chunk;
        Base = I * Chunk;
        Actual = (size_t)((D->OriginalSize - Base < Chunk) ? D->OriginalSize - Base : Chunk);
        Start = 0; End = Payload;
        if (I) {
            Status = ReadSourceBytes(R, D->Offset + (I-1)*Width, Entry, Width);
            if (Status != WIM_READER_OK) goto Done;
            Start = WimGetChunkOffset(Entry, 0, Width);
        }
        if (I+1 < Count) {
            Status = ReadSourceBytes(R, D->Offset + I*Width, Entry, Width);
            if (Status != WIM_READER_OK) goto Done;
            End = WimGetChunkOffset(Entry, 0, Width);
        }
        if (End <= Start || End > Payload || End-Start > Actual) {
            Status = WIM_READER_CORRUPT_DATA; goto Done;
        }
        Stored = (size_t)(End-Start);
        Status = ReadSourceBytes(R, D->Offset + Table + Start, Input, Stored);
        if (Status != WIM_READER_OK) goto Done;
        Local.ReadAt = NULL; Local.Image = Input; Local.ImageSize = Stored;
        Local.Header.HeaderSize = 0;
        Part.Offset = 0; Part.CompressedSize = Stored; Part.OriginalSize = Actual;
        Status = WimReaderReadResource(&Local, &Part, Decoded, Actual, &Produced);
        if (Status != WIM_READER_OK) goto Done;
        if (Produced != Actual) { Status = WIM_READER_CORRUPT_DATA; goto Done; }
        Skip = (size_t)(Offset - Base);
        Copy = Actual - Skip;
        if (Copy > Length) Copy = Length;
        memcpy(Output, Decoded + Skip, Copy);
        Output += Copy; Offset += Copy; Length -= Copy; *Used += Copy;
    }
    Status = WIM_READER_OK;
Done:
    if (Input) A.Free(A.Context, Input);
    if (Decoded) A.Free(A.Context, Decoded);
    if (Status != WIM_READER_OK) *Used = 0;
    return Status;
}

WIM_READER_STATUS WimReaderHashMetadata(const WIM_READER *r,void *buffer,size_t capacity,uint8_t digest[20])
{
    WIM_SHA1_CONTEXT hash;
    unsigned i;
    if(!r || !buffer || !capacity || !digest) return WIM_READER_INVALID_ARGUMENT;
    WimSha1Initialize(&hash);
    for(i=0;i<WIM_RESOURCE_KIND_COUNT;i++) {
        const WIM_RESOURCE_DESCRIPTOR *d=&r->Resources[i];
        uint64_t at=0;
        if(!d->CompressedSize) continue;
        if(!WimRangeIsValid(d->Offset,d->CompressedSize,r->ImageSize)) return WIM_READER_BAD_RESOURCE;
        while(at<d->CompressedSize) {
            size_t amount=(d->CompressedSize-at<capacity)?(size_t)(d->CompressedSize-at):capacity;
            WIM_READER_STATUS status=ReadSourceBytes(r,d->Offset+at,buffer,amount);
            if(status!=WIM_READER_OK) return status;
            WimSha1Update(&hash,buffer,amount); at+=amount;
        }
    }
    WimSha1Finalize(&hash,digest);
    return WIM_READER_OK;
}
WIM_READER_STATUS WimReaderVerifyResourcesEx(WIM_READER *r,void *buffer,size_t capacity,
                                             size_t *failedIndex)
{
    size_t count,i,j;
    WIM_READER_STATUS status;
    if(failedIndex) *failedIndex=SIZE_MAX;
    if(!r || !buffer || !capacity) return WIM_READER_INVALID_ARGUMENT;
    status=WimReaderGetLookupEntryCount(r,&count);
    if(status!=WIM_READER_OK) return status;
    for(i=0;i<count;i++) {
        WIM_LOOKUP_ENTRY entry;
        WIM_SHA1_CONTEXT hash;
        uint8_t digest[20];
        uint64_t at=0;
        if(failedIndex) *failedIndex=i;
        status=WimReaderGetLookupEntry(r,i,&entry);
        if(status!=WIM_READER_OK) return status;
        if(entry.Resource.Flags&WIM_RESOURCE_FLAG_FREE) continue;
        if(entry.PartNumber!=r->Header.PartNumber) return WIM_READER_UNSUPPORTED;
        for(j=0;j<sizeof(entry.Sha1) && !entry.Sha1[j];j++) {}
        if(j==sizeof(entry.Sha1)) {
            if(entry.Resource.OriginalSize) return WIM_READER_CORRUPT_DATA;
            continue;
        }
        WimSha1Initialize(&hash);
        while(at<entry.Resource.OriginalSize) {
            size_t used=0;
            size_t amount=(entry.Resource.OriginalSize-at<capacity)?(size_t)(entry.Resource.OriginalSize-at):capacity;
            status=WimReaderReadResourceRange(r,&entry.Resource,at,buffer,amount,&used);
            if(status!=WIM_READER_OK) return status;
            if(used!=amount) return WIM_READER_CORRUPT_DATA;
            WimSha1Update(&hash,buffer,used); at+=used;
        }
        WimSha1Finalize(&hash,digest);
        if(memcmp(digest,entry.Sha1,sizeof(digest))) return WIM_READER_CORRUPT_DATA;
    }
    if(failedIndex) *failedIndex=SIZE_MAX;
    return WIM_READER_OK;
}

WIM_READER_STATUS WimReaderVerifyResources(WIM_READER *r,void *buffer,size_t capacity)
{
    return WimReaderVerifyResourcesEx(r,buffer,capacity,NULL);
}

/* WIM integrity data covers the stored bytes beginning at the fixed
 * 208-byte header boundary and ending at the end of the lookup table.
 * The integrity resource itself is not part of that span. */
WIM_READER_STATUS WimReaderVerifyIntegrity(const WIM_READER *r,void *buffer,size_t capacity,int *present)
{
    const WIM_RESOURCE_DESCRIPTOR *table,*lookup;
    uint8_t head[12],expected[20],digest[20];
    uint64_t checkEnd,offset,count,i;
    uint32_t size,entries,chunk;
    size_t used;
    WIM_READER_STATUS status;
    if(!r || !buffer || !capacity || !present) return WIM_READER_INVALID_ARGUMENT;
    *present=0;
    table=&r->Resources[WIM_RESOURCE_INTEGRITY_TABLE];
    lookup=&r->Resources[WIM_RESOURCE_LOOKUP_TABLE];
    if(!table->OriginalSize && !table->CompressedSize) return WIM_READER_OK;
    *present=1;
    if(table->OriginalSize<sizeof(head) || !WimRangeIsValid(table->Offset,table->CompressedSize,r->ImageSize) ||
       !WimRangeIsValid(lookup->Offset,lookup->CompressedSize,r->ImageSize)) return WIM_READER_BAD_RESOURCE;
    checkEnd=lookup->Offset+lookup->CompressedSize;
    if(checkEnd<WIM_HEADER_MIN_SIZE || table->Offset<checkEnd) return WIM_READER_CORRUPT_DATA;
    status=WimReaderReadResourceRange(r,table,0,head,sizeof(head),&used);
    if(status!=WIM_READER_OK) return status;
    if(used!=sizeof(head)) return WIM_READER_CORRUPT_DATA;
    size=WimReadLe32(head); entries=WimReadLe32(head+4); chunk=WimReadLe32(head+8);
    if(!chunk || size!=table->OriginalSize || (uint64_t)entries*20+12!=size)
        return WIM_READER_CORRUPT_DATA;
    count=checkEnd-WIM_HEADER_MIN_SIZE;
    /* Check ceil(count / chunk) without a 64-bit division/remainder helper.
     * Both factors are 32-bit, so their product always fits in uint64_t. */
    if((!entries && count) ||
       (entries && (count<=(uint64_t)(entries-1)*chunk ||
                    count>(uint64_t)entries*chunk)))
        return WIM_READER_CORRUPT_DATA;
    offset=WIM_HEADER_MIN_SIZE;
    for(i=0;i<entries;i++) {
        uint64_t remain=checkEnd-offset;
        WIM_SHA1_CONTEXT hash;
        if(remain>chunk) remain=chunk;
        status=WimReaderReadResourceRange(r,table,12+i*20,expected,sizeof(expected),&used);
        if(status!=WIM_READER_OK) return status;
        if(used!=sizeof(expected)) return WIM_READER_CORRUPT_DATA;
        WimSha1Initialize(&hash);
        while(remain) {
            size_t amount=remain<capacity?(size_t)remain:capacity;
            status=ReadSourceBytes(r,offset,buffer,amount);
            if(status!=WIM_READER_OK) return status;
            WimSha1Update(&hash,buffer,amount); offset+=amount; remain-=amount;
        }
        WimSha1Finalize(&hash,digest);
        if(memcmp(expected,digest,sizeof(digest))) return WIM_READER_CORRUPT_DATA;
    }
    return offset==checkEnd?WIM_READER_OK:WIM_READER_CORRUPT_DATA;
}
