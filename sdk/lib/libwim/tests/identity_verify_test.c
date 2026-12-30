/*
 * PROJECT:    RC95-OS LIBWIM tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Hard-link index, alternate streams and range verification regression
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libwim/wim_image.h>
#include <libwim/wim_write.h>
#include <libwim/sha1.h>

static void *Allocate(void *context, size_t size)
{
    return context && *(int *)context ? NULL : malloc(size);
}
static void Release(void *context, void *allocation)
{
    (void)context;
    free(allocation);
}
static void Put(uint8_t *p, uint64_t value, unsigned size)
{
    unsigned i;
    for (i = 0; i < size; ++i) { p[i] = (uint8_t)value; value >>= 8; }
}
static size_t Dentry(uint8_t *p, char name, unsigned attributes, uint64_t group,
                     const uint8_t *main_hash, const uint8_t *stream_hash, size_t stream_size)
{
    size_t length = name ? 112 : 104;
    Put(p, length, 8); Put(p + 8, attributes, 4); Put(p + 12, UINT32_MAX, 4);
    Put(p + 88, group, 8);
    if (main_hash) memcpy(p + 64, main_hash, 20);
    if (name) { Put(p + 100, 2, 2); p[102] = (uint8_t)name; }
    if (stream_hash) {
        static const char stream[] = ":n:$DATA";
        unsigned i;
        uint8_t *q = p + length;
        Put(p + 96, 1, 2);
        Put(q, 56, 8); memcpy(q + 8, stream_hash, 20);
        Put(q + 28, stream_size, 8); Put(q + 36, 16, 2);
        for (i = 0; i < sizeof(stream) - 1; ++i) q[38 + i * 2] = (uint8_t)stream[i];
        length += 56;
    }
    return length;
}
/* Standard WIM stream records use a reserved QWORD followed by SHA-1.
 * The unnamed main stream precedes a named stream, whose size is resolved
 * from the lookup table rather than embedded in metadata. */
static size_t StandardDentry(uint8_t *p, char name, const uint8_t *main_hash,
                              const uint8_t *stream_hash)
{
    size_t step = Dentry(p, name, 32, 7, NULL, NULL, 0);
    uint8_t *q = p + step;
    Put(p + 96, 2, 2);
    Put(q, 40, 8); memcpy(q + 16, main_hash, 20); q += 40;
    Put(q, 48, 8); memcpy(q + 16, stream_hash, 20);
    Put(q + 36, 2, 2); q[38] = 'n';
    return step + 88;
}

/* Append a conventional integrity table over the raw bytes between the
 * fixed header and the end of the lookup table. Nontrivial chunk boundaries
 * exercise both final partial chunk and tiny caller scratch. */
static size_t AddIntegrity(uint8_t *image,size_t size,uint64_t end)
{
    const unsigned chunk = 257;
    uint32_t count = (uint32_t)((end - 208 + chunk - 1) / chunk);
    uint32_t tableSize = 12 + count * 20, i;
    uint8_t *table = image + size;
    Put(table, tableSize, 4); Put(table + 4, count, 4); Put(table + 8, chunk, 4);
    for (i = 0; i < count; ++i) {
        size_t offset = 208 + (size_t)i * chunk;
        size_t length = end - offset < chunk ? (size_t)(end - offset) : chunk;
        WimSha1(image + offset, length, table + 12 + i * 20);
    }
    Put(image + 124, tableSize, 8); Put(image + 132, size, 8); Put(image + 140, tableSize, 8);
    return size + tableSize;
}

static void Exercise(unsigned compression, int malformed)
{
    static uint8_t image[512 * 1024], data[70000];
    static const uint8_t alternate[] = "named stream";
    static const char xml[] = "<WIM><IMAGE INDEX=\"1\"><NAME>Fixture</NAME></IMAGE></WIM>";
    uint8_t metadata[1024] = {0}, digest[20], secondary[20], original[20], changed[20], reparseHash[20];
    uint8_t reparse[16] = {0}, raw[32];
    const uint8_t *sd;
    uint32_t sdSize;
    uint8_t scratch[4096], stream[sizeof(alternate)];
    WIM_WRITE_BLOB blobs[4] = {{0}};
    WIM_WRITER_OPTIONS writer = {0};
    WIM_READER_OPTIONS options = {0};
    WIM_FILE_INDEX index = {0};
    WIM_DIRECTORY_NODE *root = NULL, *a, *b, *c;
    WIM_LOOKUP_ENTRY entry;
    WIM_READER *reader = NULL;
    WIM_IO *io;
    uint64_t image_size;
    size_t offset = malformed >= 2 ? 64 : 8, rootOffset=offset, childOffset, used, corrupt, tableOffset;
    int fail = 0, present = 0;
    memset(image, 0, sizeof(image)); memset(data, 'A', sizeof(data));
    WimSha1(data, sizeof(data), digest); WimSha1(alternate, sizeof(alternate), secondary);
    Put(metadata, offset, 4);
    if (malformed >= 2) {
        uint8_t *desc = metadata + 16;
        Put(metadata + 4, 1, 4); Put(metadata + 8, 44, 8);
        /* self-relative descriptor with owner/group S-1-1-0 */
        desc[0]=1; Put(desc+2, 0x8000, 2);
        Put(desc+4,20,4); Put(desc+8,32,4);
        desc[20]=desc[32]=1; desc[21]=desc[33]=1;
        desc[27]=desc[39]=1;
        Put(reparse+2, malformed==3 ? 200 : 2, 2);
        Put(reparse+6, 2, 2); Put(reparse+8, 1, 4);
        reparse[12]='c'; WimSha1(reparse,sizeof(reparse),reparseHash);
    }
    offset += Dentry(metadata + offset, 0, 16, 0, NULL, NULL, 0);
    childOffset=offset;
    Put(metadata + rootOffset + 16, offset, 8);
    if (malformed >= 2) {
        Put(metadata + rootOffset + 12, 0, 4);
        offset += StandardDentry(metadata + offset, 'a', digest, secondary);
        offset += StandardDentry(metadata + offset, 'b', digest, secondary);
    } else {
        offset += Dentry(metadata + offset, 'a', 32, 7, digest, secondary, sizeof(alternate));
        offset += Dentry(metadata + offset, 'b', 32, 7, digest, secondary, sizeof(alternate));
    }
    if (malformed == 1) {
        size_t dir = offset;
        offset += Dentry(metadata + offset, 'c', 16, 0, NULL, NULL, 0);
        Put(metadata + dir + 16, childOffset, 8); /* Revisit root's child list. */
    } else offset += Dentry(metadata + offset, 'c', 32, 0, digest, NULL, 0);
    if (malformed >= 2) {
        size_t link = offset;
        offset += Dentry(metadata + offset, 'r', 0x420, 0, reparseHash, NULL, 0);
        Put(metadata + link + 88, 0xA000000C, 4);
        Put(metadata + link + 12, malformed==4 ? 1 : 0, 4);
    }
    offset += 8;
    blobs[0].Data = metadata; blobs[0].Size = offset; blobs[0].Flags = WIM_RESOURCE_FLAG_METADATA; blobs[0].ReferenceCount = 1;
    blobs[1].Data = data; blobs[1].Size = sizeof(data); blobs[1].ReferenceCount = 3;
    blobs[2].Data = alternate; blobs[2].Size = sizeof(alternate); blobs[2].ReferenceCount = 2;
    writer.StructureSize = sizeof(writer); writer.ImageCount = 1; writer.BootIndex = 1;
    writer.Flags = compression; writer.ChunkSize = 4096;
    if (malformed >= 2) {
        blobs[3].Data = reparse; blobs[3].Size = sizeof(reparse); blobs[3].ReferenceCount = 1;
    }
    writer.Blobs = blobs; writer.BlobCount = malformed >= 2 ? 4 : 3; writer.XmlData = xml; writer.XmlSize = sizeof(xml) - 1;
    assert(WimIoOpenMemoryWrite(&io, image, sizeof(image), 0) == WIM_IO_OK);
    assert(WimWriterWrite(io, &writer) == WIM_WRITER_OK);
    assert(WimIoGetSize(io, &image_size) == WIM_IO_OK); WimIoClose(io);
    options.StructureSize = sizeof(options); options.Allocator.Context = &fail;
    options.Allocator.Allocate = Allocate; options.Allocator.Free = Release;
    assert(WimReaderOpenMemory(&reader, image, (size_t)image_size, &options) == WIM_READER_OK);
    assert(WimReaderVerifyIntegrity(reader, scratch, 61, &present) == WIM_READER_OK && !present);
    {
        WIM_RESOURCE_DESCRIPTOR lookup = reader->Resources[WIM_RESOURCE_LOOKUP_TABLE];
        WimReaderClose(reader);
        tableOffset=(size_t)image_size;
        image_size=AddIntegrity(image,(size_t)image_size,lookup.Offset+lookup.CompressedSize);
        assert(image_size<=sizeof(image));
        assert(WimReaderOpenMemory(&reader,image,(size_t)image_size,&options)==WIM_READER_OK);
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)==WIM_READER_OK && present);
        image[tableOffset+4]^=1;
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)!=WIM_READER_OK);
        image[tableOffset+4]^=1;
        /* Keep the table length/count consistent, but make the covered
         * span require too many or too few entries. */
        Put(image+tableOffset+8,1,4);
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)==WIM_READER_CORRUPT_DATA);
        Put(image+tableOffset+8,UINT32_MAX,4);
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)==WIM_READER_CORRUPT_DATA);
        Put(image+tableOffset+8,257,4);
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)==WIM_READER_OK && present);
        image[208]^=1;
        assert(WimReaderVerifyIntegrity(reader,scratch,61,&present)!=WIM_READER_OK);
        image[208]^=1;
    }
    if (malformed == 1 || malformed == 4) {
        assert(WimReaderLoadImageDirectoryTreeByNumber(reader, 1, &root) == WIM_READER_CORRUPT_DATA && !root);
        WimReaderClose(reader); return;
    }
    assert(WimReaderLoadImageDirectoryTreeByNumber(reader, 1, &root) == WIM_READER_OK);
    assert(root->ChildCount == (malformed >= 2 ? 4 : 3));
    assert(WimImageGetSecurity(root,UINT32_MAX,&sd,&sdSize)==WIM_READER_OK && !sd && !sdSize);
    if (malformed >= 2) {
        WIM_DIRECTORY_NODE *r = root->Children[3];
        assert(root->SecurityDescriptorCount==1);
        assert(WimImageGetSecurity(root,r->SecurityId,&sd,&sdSize)==WIM_READER_OK &&
               sdSize==44 && !memcmp(sd,metadata+16,sdSize));
        assert(WimImageGetSecurity(root,1,&sd,&sdSize)!=WIM_READER_OK);
        assert(r->ReparseTag==0xA000000C && r->ReparseSize==sizeof(reparse) && !r->HasMainStream);
        assert(WimImageReadReparsePoint(reader,r,raw,4,&used)==WIM_READER_BUFFER_TOO_SMALL && used==24);
        if(malformed==3) assert(WimImageReadReparsePoint(reader,r,raw,sizeof(raw),&used)==WIM_READER_CORRUPT_DATA);
        else {
            assert(WimImageReadReparsePoint(reader,r,raw,sizeof(raw),&used)==WIM_READER_OK);
            assert(used==24 && raw[0]==12 && raw[3]==0xA0 && raw[4]==16 && !memcmp(raw+8,reparse,16));
        }
    }
    a = root->Children[0]; b = root->Children[1]; c = root->Children[2];
    fail = 1; assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_OUT_OF_MEMORY && !index.Entries); fail = 0;
    b->Attributes ^= 1;
    assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_CORRUPT_DATA && !index.Entries);
    b->Attributes ^= 1;
    assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_OK && index.Count == (malformed >= 2 ? 5 : 4));
    assert(a->Identity == a && b->Identity == a && a->LinkCount == 2 && b->LinkCount == 2);
    assert(c->Identity == c && c->LinkCount == 1); /* Same content, not a hard link. */
    assert(WimImageFindFileId(&index, a->MetadataOffset) == a);
    assert(WimImageFindFileId(&index, b->MetadataOffset) == NULL);
    assert(WimImageFindFileId(&index, c->MetadataOffset) == c);
    assert(!WimImageFindFileId(&index, 0) && !WimImageFindFileId(&index, UINT64_MAX));
    assert(WimImageReadNamedStream(reader, a, 0, stream, sizeof(stream), &used) == WIM_READER_OK);
    assert(used == sizeof(alternate) && !memcmp(stream, alternate, used));
    assert(WimReaderHashMetadata(reader, scratch, sizeof(scratch), original) == WIM_READER_OK);
    assert(WimReaderVerifyResources(reader, scratch, sizeof(scratch)) == WIM_READER_OK);
    assert(WimReaderGetLookupEntry(reader, a->MainStreamLookupIndex, &entry) == WIM_READER_OK);
    corrupt = (size_t)entry.Resource.Offset + ((entry.Resource.Flags & WIM_RESOURCE_FLAG_COMPRESSED) ? 3 : 0);
    image[corrupt] ^= 0x80;
    assert(WimReaderVerifyResources(reader, scratch, sizeof(scratch)) != WIM_READER_OK);
    image[corrupt] ^= 0x80;
    image[reader->Resources[WIM_RESOURCE_LOOKUP_TABLE].Offset] ^= 0x80;
    assert(WimReaderHashMetadata(reader, scratch, sizeof(scratch), changed) == WIM_READER_OK);
    assert(memcmp(original, changed, sizeof(original)) != 0);
    WimImageFreeFileIndex(reader, &index);
    WimImageDirectoryTreeFree(reader, root); WimReaderClose(reader);
}
int main(void)
{
    Exercise(0, 0);
    Exercise(WIM_HEADER_FLAG_COMPRESS_XPRESS, 0);
    Exercise(0, 1);
    Exercise(0, 2);
    Exercise(WIM_HEADER_FLAG_COMPRESS_XPRESS, 2);
    Exercise(0, 3);
    Exercise(0, 4);
    puts("WIM identity, legacy/standard streams, security, reparse and integrity tests passed");
    return 0;
}

