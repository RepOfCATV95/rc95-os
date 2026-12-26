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
static void Exercise(unsigned compression, int malformed)
{
    static uint8_t image[512 * 1024], data[70000];
    static const uint8_t alternate[] = "named stream";
    static const char xml[] = "<WIM><IMAGE INDEX=\"1\"><NAME>Fixture</NAME></IMAGE></WIM>";
    uint8_t metadata[1024] = {0}, digest[20], secondary[20], original[20], changed[20];
    uint8_t scratch[4096], stream[sizeof(alternate)];
    WIM_WRITE_BLOB blobs[3] = {{0}};
    WIM_WRITER_OPTIONS writer = {0};
    WIM_READER_OPTIONS options = {0};
    WIM_FILE_INDEX index = {0};
    WIM_DIRECTORY_NODE *root = NULL, *a, *b, *c;
    WIM_LOOKUP_ENTRY entry;
    WIM_READER *reader = NULL;
    WIM_IO *io;
    uint64_t image_size;
    size_t offset = 8, used, corrupt;
    int fail = 0;
    memset(image, 0, sizeof(image)); memset(data, 'A', sizeof(data));
    WimSha1(data, sizeof(data), digest); WimSha1(alternate, sizeof(alternate), secondary);
    Put(metadata, 8, 4);
    offset += Dentry(metadata + offset, 0, 16, 0, NULL, NULL, 0);
    Put(metadata + 8 + 16, offset, 8);
    offset += Dentry(metadata + offset, 'a', 32, 7, digest, secondary, sizeof(alternate));
    offset += Dentry(metadata + offset, 'b', 32, 7, digest, secondary, sizeof(alternate));
    if (malformed) {
        size_t dir = offset;
        offset += Dentry(metadata + offset, 'c', 16, 0, NULL, NULL, 0);
        Put(metadata + dir + 16, 112, 8); /* Revisit root's child list. */
    } else offset += Dentry(metadata + offset, 'c', 32, 0, digest, NULL, 0);
    offset += 8;
    blobs[0].Data = metadata; blobs[0].Size = offset; blobs[0].Flags = WIM_RESOURCE_FLAG_METADATA; blobs[0].ReferenceCount = 1;
    blobs[1].Data = data; blobs[1].Size = sizeof(data); blobs[1].ReferenceCount = 3;
    blobs[2].Data = alternate; blobs[2].Size = sizeof(alternate); blobs[2].ReferenceCount = 2;
    writer.StructureSize = sizeof(writer); writer.ImageCount = 1; writer.BootIndex = 1;
    writer.Flags = compression; writer.ChunkSize = 4096;
    writer.Blobs = blobs; writer.BlobCount = 3; writer.XmlData = xml; writer.XmlSize = sizeof(xml) - 1;
    assert(WimIoOpenMemoryWrite(&io, image, sizeof(image), 0) == WIM_IO_OK);
    assert(WimWriterWrite(io, &writer) == WIM_WRITER_OK);
    assert(WimIoGetSize(io, &image_size) == WIM_IO_OK); WimIoClose(io);
    options.StructureSize = sizeof(options); options.Allocator.Context = &fail;
    options.Allocator.Allocate = Allocate; options.Allocator.Free = Release;
    assert(WimReaderOpenMemory(&reader, image, (size_t)image_size, &options) == WIM_READER_OK);
    if (malformed) {
        assert(WimReaderLoadImageDirectoryTreeByNumber(reader, 1, &root) == WIM_READER_CORRUPT_DATA && !root);
        WimReaderClose(reader); return;
    }
    assert(WimReaderLoadImageDirectoryTreeByNumber(reader, 1, &root) == WIM_READER_OK);
    assert(root->ChildCount == 3);
    a = root->Children[0]; b = root->Children[1]; c = root->Children[2];
    fail = 1; assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_OUT_OF_MEMORY && !index.Entries); fail = 0;
    b->Attributes ^= 1;
    assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_CORRUPT_DATA && !index.Entries);
    b->Attributes ^= 1;
    assert(WimImageBuildFileIndex(reader, root, &index) == WIM_READER_OK && index.Count == 4);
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
    puts("WIM identity, named stream, corruption and metadata verification tests passed");
    return 0;
}
