/*
 * Re-pack a WIM through libwim: read every resource with WimReader, write it
 * back with WimWriterWrite using XPRESS-Huffman chunks, so that an outside
 * tool (wimlib) can verify/extract the result. Usage:
 *   rewrite_test in.wim out.wim [chunk-size]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libwim/libwim.h>

static void *Alloc(void *C, size_t S) { (void)C; return malloc(S); }
static void Free(void *C, void *P) { (void)C; free(P); }

static uint8_t *ReadFile(const char *Path, size_t *Size)
{
    FILE *F = fopen(Path, "rb");
    uint8_t *B;
    long L;
    if (!F) return NULL;
    fseek(F, 0, SEEK_END); L = ftell(F); fseek(F, 0, SEEK_SET);
    B = malloc((size_t)L);
    if (fread(B, 1, (size_t)L, F) != (size_t)L) { fclose(F); free(B); return NULL; }
    fclose(F);
    *Size = (size_t)L;
    return B;
}

int main(int argc, char **argv)
{
    size_t Size, Count, I, N = 0;
    uint8_t *Image;
    WIM_READER *R;
    WIM_READER_OPTIONS Ro;
    WIM_HEADER_INFO H;
    WIM_RESOURCE_DESCRIPTOR Xml;
    WIM_WRITE_BLOB *Blobs;
    uint8_t *XmlData;
    size_t XmlSize = 0;
    WIM_WRITER_OPTIONS Wo;
    WIM_IO *Io;
    uint8_t *Mem;
    size_t Cap;

    if (argc < 3) return 2;
    Image = ReadFile(argv[1], &Size);
    if (!Image) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
    memset(&Ro, 0, sizeof(Ro));
    Ro.StructureSize = sizeof(Ro);
    Ro.Allocator.Allocate = Alloc; Ro.Allocator.Free = Free;
    if (WimReaderOpenMemory(&R, Image, Size, &Ro) != WIM_READER_OK) { fprintf(stderr, "open fail\n"); return 1; }
    WimReaderGetHeaderInfo(R, &H);
    WimReaderGetResource(R, WIM_RESOURCE_XML_DATA, &Xml);
    XmlData = malloc((size_t)Xml.OriginalSize);
    if (WimReaderReadResource(R, &Xml, XmlData, (size_t)Xml.OriginalSize, &XmlSize) != WIM_READER_OK) return 1;

    if (WimReaderGetLookupEntryCount(R, &Count) != WIM_READER_OK) return 1;
    Blobs = calloc(Count, sizeof(*Blobs));
    for (I = 0; I < Count; ++I) {
        WIM_LOOKUP_ENTRY E;
        uint8_t *Buf;
        size_t Used = 0;
        WimReaderGetLookupEntry(R, I, &E);
        if (E.Resource.OriginalSize == 0) continue;
        Buf = malloc((size_t)E.Resource.OriginalSize);
        if (WimReaderReadLookupResource(R, I, Buf, (size_t)E.Resource.OriginalSize, &Used) != WIM_READER_OK) {
            fprintf(stderr, "read entry %zu failed\n", I); return 1;
        }
        Blobs[N].Data = Buf; Blobs[N].Size = Used;
        Blobs[N].ReferenceCount = E.ReferenceCount;
        Blobs[N].Flags = (E.Resource.Flags & WIM_RESOURCE_FLAG_METADATA);
        ++N;
    }

    memset(&Wo, 0, sizeof(Wo));
    Wo.StructureSize = sizeof(Wo);
    Wo.Version = H.Version;
    Wo.Flags = WIM_HEADER_FLAG_COMPRESS_XPRESS;
    Wo.ChunkSize = argc > 3 ? (uint32_t)atoi(argv[3]) : 32768;
    Wo.ImageCount = H.ImageCount;
    Wo.BootIndex = H.BootIndex;
    Wo.Guid = Image + 24;
    Wo.Blobs = Blobs; Wo.BlobCount = N;
    Wo.XmlData = XmlData; Wo.XmlSize = XmlSize;

    Cap = Size * 2 + (1 << 20);
    Mem = calloc(1, Cap);
    if (WimIoOpenMemoryWrite(&Io, Mem, Cap, 0) != WIM_IO_OK) return 1;
    if (WimWriterWrite(Io, &Wo) != WIM_WRITER_OK) { fprintf(stderr, "write failed\n"); return 1; }
    {
        uint64_t End;
        FILE *F;
        WimIoSeek(Io, 0, WIM_IO_SEEK_END);
        WimIoTell(Io, &End);
        F = fopen(argv[2], "wb");
        fwrite(Mem, 1, (size_t)End, F);
        fclose(F);
        printf("wrote %s (%llu bytes, %zu blobs, chunk %u)\n", argv[2], (unsigned long long)End, N, Wo.ChunkSize);
    }
    return 0;
}
