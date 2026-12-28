/*
 * PROJECT:    RC95-OS LIBWIM
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIM image metadata reader declarations
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#ifndef _LIBWIM_WIM_IMAGE_H_
#define _LIBWIM_WIM_IMAGE_H_

#include <stddef.h>
#include <stdint.h>
#include <libwim/wim_read.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _WIM_IMAGE_INFO {
    uint32_t Index;
    char *Name;
    char *Description;
    char *EditionId;
    uint64_t DirectoryCount;
    uint64_t FileCount;
    uint64_t TotalBytes;
} WIM_IMAGE_INFO;

typedef struct _WIM_NAMED_STREAM {
    char *Name;
    uint8_t Sha1[20];
    size_t LookupIndex;
    uint64_t Size;
    uint8_t HasLookup;
    uint8_t LegacySize; /* Older RC95 archives stored the stream size here. */
} WIM_NAMED_STREAM;

typedef struct _WIM_SECURITY_DESCRIPTOR {
    uint8_t *Data;
    uint32_t Size;
} WIM_SECURITY_DESCRIPTOR;

typedef struct _WIM_DIRECTORY_NODE {
    char *Name;
    uint32_t Attributes;
    uint32_t SecurityId;
    uint32_t ReparseTag;
    uint16_t ReparseReserved;
    uint16_t ReparseFlags;
    uint8_t ReparseSha1[20];
    size_t ReparseLookupIndex;
    uint64_t ReparseSize;
    uint8_t HasReparseStream;
    /* Only the root owns this immutable, separately aligned table. */
    WIM_SECURITY_DESCRIPTOR *SecurityDescriptors;
    size_t SecurityDescriptorCount;
    uint64_t HardLinkGroupId;
    uint64_t SubdirectoryOffset;
    uint64_t MetadataOffset; /* Byte offset of this entry in image metadata. */
    struct _WIM_DIRECTORY_NODE *Identity; /* Canonical alias after indexing. */
    uint32_t LinkCount;
    uint64_t CreationTime;
    uint64_t LastAccessTime;
    uint64_t LastWriteTime;
    uint8_t MainSha1[20];
    size_t MainStreamLookupIndex;
    uint64_t MainStreamSize;
    uint8_t HasMainStream;
    WIM_NAMED_STREAM *NamedStreams;
    size_t NamedStreamCount;
    struct _WIM_DIRECTORY_NODE *Parent;
    struct _WIM_DIRECTORY_NODE **Children;
    size_t ChildCount;
    size_t ChildCapacity;
    uint8_t IsDirectory;
} WIM_DIRECTORY_NODE;

typedef struct _WIM_IMAGE_CATALOGUE WIM_IMAGE_CATALOGUE;

typedef struct _WIM_FILE_INDEX {
    WIM_DIRECTORY_NODE **Entries; /* Sorted by metadata offset. */
    size_t Count;
} WIM_FILE_INDEX;

/* Build once, before exposing the immutable image to filesystem clients.
 * Aliases of a hard-link group share the lowest metadata offset as their ID.
 * The caller must release the index before freeing the underlying tree. */
WIM_READER_STATUS WimImageBuildFileIndex(WIM_READER *, WIM_DIRECTORY_NODE *, WIM_FILE_INDEX *);
WIM_DIRECTORY_NODE *WimImageFindFileId(const WIM_FILE_INDEX *, uint64_t);
void WimImageFreeFileIndex(WIM_READER *, WIM_FILE_INDEX *);

/* Parse the WIM XML resource and associate metadata lookup resources by image order. */
WIM_READER_STATUS WimReaderLoadImageCatalogue(WIM_READER *Reader);
WIM_READER_STATUS WimReaderGetImageCount(WIM_READER *Reader, size_t *Count);
/* Catalogue indices in GetImageInfo and LoadImageDirectoryTree are zero-based. */
WIM_READER_STATUS WimReaderGetImageInfo(WIM_READER *Reader, size_t ImageIndex,
                                         WIM_IMAGE_INFO *Info);
WIM_READER_STATUS WimReaderLoadImageDirectoryTree(WIM_READER *Reader,
                                                   size_t ImageIndex,
                                                   WIM_DIRECTORY_NODE **Root);
/* WIM XML/BCD image numbers and ramdisk IOCTLs are one-based.
 * This adapter preserves the existing zero-based catalogue API. */
WIM_READER_STATUS WimReaderLoadImageDirectoryTreeByNumber(WIM_READER *Reader,
                                                           uint32_t ImageNumber,
                                                           WIM_DIRECTORY_NODE **Root);
void WimImageDirectoryTreeFree(WIM_READER *Reader, WIM_DIRECTORY_NODE *Root);
/* Missing descriptor (UINT32_MAX) is distinct from an invalid ID. */
WIM_READER_STATUS WimImageGetSecurity(const WIM_DIRECTORY_NODE *, uint32_t,
                                    const uint8_t **, uint32_t *);
/* Reconstruct native reparse header from the dentry and verified blob. */
WIM_READER_STATUS WimImageReadReparsePoint(WIM_READER *, const WIM_DIRECTORY_NODE *,
                                         uint8_t *, size_t, size_t *);
WIM_READER_STATUS WimImageReadNamedStream(WIM_READER *Reader,
                                           const WIM_DIRECTORY_NODE *Node,
                                           size_t StreamIndex,
                                           uint8_t *Output,
                                           size_t OutputCapacity,
                                           size_t *OutputUsed);
WIM_READER_STATUS WimImageReadMainStream(WIM_READER *Reader,
                                          const WIM_DIRECTORY_NODE *Node,
                                          uint8_t *Output,
                                          size_t OutputCapacity,
                                          size_t *OutputUsed);
void WimImageInfoFree(WIM_READER *Reader, WIM_IMAGE_INFO *Info);

#ifdef __cplusplus
}
#endif
#endif
