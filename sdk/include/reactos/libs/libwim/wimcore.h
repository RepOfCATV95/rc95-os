/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIMCORE: source-agnostic, chunk-addressed random access to WIM
 *             resources, with a SHA-1 blob index.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 *
 * WIM_READER (wim_read.h) needs the whole WIM image in memory and decodes
 * whole resources. WIMCORE instead reads through a ReadAt callback and decodes
 * only the chunks a request touches, so a multi-gigabyte backing WIM can sit
 * on disk (or behind a boot-loader filesystem provider) while individual blobs
 * are read on demand. It is the foundation for WIMBoot (wimboot.h).
 *
 * Supported: single-part WIMs, uncompressed resources and resources
 * compressed with the header's XPRESS(-Huffman), LZX or LZMS (non-solid)
 * chunk algorithm. Spanned/solid resources and blobs stored in another part
 * are reported as WIM_CORE_UNSUPPORTED.
 *
 * Threading: a WIM_CORE is immutable after WimCoreOpen and may be shared. A
 * WIM_CORE_STREAM owns a chunk cache and must not be used concurrently, but any
 * number of streams may be open on one core if the source's ReadAt is
 * reentrant (or the caller serialises).
 */
#ifndef _LIBWIM_WIMCORE_H_
#define _LIBWIM_WIMCORE_H_

#include <stddef.h>
#include <stdint.h>
#include <libwim/wim_types.h>
#include <libwim/wim_format.h>
#include <libwim/wim_codec.h>
#include <libwim/wim_io.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _WIM_CORE_STATUS {
    WIM_CORE_OK = 0,
    WIM_CORE_INVALID_ARGUMENT,
    WIM_CORE_OUT_OF_MEMORY,
    WIM_CORE_IO_ERROR,
    WIM_CORE_BAD_SIGNATURE,
    WIM_CORE_BAD_HEADER,
    WIM_CORE_BAD_RESOURCE,
    WIM_CORE_UNSUPPORTED,
    WIM_CORE_CORRUPT_DATA,
    WIM_CORE_NOT_FOUND,
    WIM_CORE_HASH_MISMATCH
} WIM_CORE_STATUS;

/* Must fill exactly Length bytes at Offset or fail. */
typedef WIM_CORE_STATUS (*WIM_CORE_READ_AT)(
    void *Context, uint64_t Offset, void *Buffer, size_t Length);

typedef struct _WIM_CORE_SOURCE {
    void *Context;
    WIM_CORE_READ_AT ReadAt;
    uint64_t Size;          /* Total byte size; 0 if unknown (range checks off). */
} WIM_CORE_SOURCE;

/* Adapters. The memory/stream they wrap must outlive the source. */
typedef struct _WIM_CORE_MEMORY_SOURCE {
    const uint8_t *Data;
    size_t Size;
} WIM_CORE_MEMORY_SOURCE;

void WimCoreSourceFromMemory(
    WIM_CORE_SOURCE *Source, WIM_CORE_MEMORY_SOURCE *Storage,
    const void *Data, size_t Size);
WIM_CORE_STATUS WimCoreSourceFromIo(WIM_CORE_SOURCE *Source, WIM_IO *Io);

typedef struct _WIM_CORE_OPTIONS {
    uint32_t StructureSize;
    uint32_t Flags;                   /* Reserved, zero. */
    WIM_CODEC_ALLOCATOR Allocator;    /* Required. */
    uint64_t MaximumLookupTableSize;  /* Zero selects 256 MiB. */
    uint32_t MaximumChunkSize;        /* Zero selects 16 MiB. */
} WIM_CORE_OPTIONS;

typedef struct _WIM_CORE_INFO {
    uint32_t Version;
    uint32_t Flags;
    uint32_t ChunkSize;               /* Zero when the WIM is uncompressed. */
    WIM_CODEC_ALGORITHM Algorithm;    /* Zero when the WIM is uncompressed. */
    uint16_t PartNumber;
    uint16_t TotalParts;
    uint32_t ImageCount;
    uint8_t Guid[WIM_GUID_SIZE];
    size_t BlobCount;                 /* Lookup-table entries, incl. empty. */
} WIM_CORE_INFO;

typedef struct _WIM_CORE WIM_CORE;
typedef struct _WIM_CORE_STREAM WIM_CORE_STREAM;

/* Parses the header, loads the lookup table and builds the SHA-1 index. */
WIM_CORE_STATUS WimCoreOpen(
    WIM_CORE **Core, const WIM_CORE_SOURCE *Source,
    const WIM_CORE_OPTIONS *Options);
void WimCoreClose(WIM_CORE *Core);
void WimCoreGetInfo(const WIM_CORE *Core, WIM_CORE_INFO *Info);

WIM_CORE_STATUS WimCoreGetBlob(
    const WIM_CORE *Core, size_t Index, WIM_LOOKUP_ENTRY *Entry);

/*
 * Find the blob whose SHA-1 is Hash. Free entries are never returned;
 * metadata blobs only with WIM_CORE_FIND_ALLOW_METADATA. WIM_CORE_NOT_FOUND
 * when there is no match.
 */
#define WIM_CORE_FIND_ALLOW_METADATA 0x00000001u
WIM_CORE_STATUS WimCoreFindBlob(
    const WIM_CORE *Core, const uint8_t Hash[WIM_SHA1_SIZE],
    uint32_t Flags, size_t *Index);

/*
 * SHA-1 of the lookup table exactly as stored in the WIM file (compressed
 * bytes when it is compressed). WIMBoot pointers record this digest.
 */
WIM_CORE_STATUS WimCoreGetLookupTableHash(
    const WIM_CORE *Core, uint8_t Hash[WIM_SHA1_SIZE]);

/* Open a stream over a blob, or over an arbitrary descriptor of this WIM. */
WIM_CORE_STATUS WimCoreOpenBlobStream(
    const WIM_CORE *Core, size_t Index, WIM_CORE_STREAM **Stream);
WIM_CORE_STATUS WimCoreOpenResourceStream(
    const WIM_CORE *Core, const WIM_RESOURCE_DESCRIPTOR *Descriptor,
    WIM_CORE_STREAM **Stream);
void WimCoreStreamClose(WIM_CORE_STREAM *Stream);

uint64_t WimCoreStreamSize(const WIM_CORE_STREAM *Stream);

/*
 * pread-style access. Reads min(Length, Size - Offset) bytes; *BytesRead is
 * zero at or beyond end of stream. Only the chunks overlapping the range are
 * decoded, and the most recently decoded chunk is cached.
 */
WIM_CORE_STATUS WimCoreStreamRead(
    WIM_CORE_STREAM *Stream, uint64_t Offset, void *Buffer, size_t Length,
    size_t *BytesRead);

/* Re-read the whole stream chunk by chunk and compare its SHA-1. */
WIM_CORE_STATUS WimCoreStreamVerify(
    WIM_CORE_STREAM *Stream, const uint8_t Expected[WIM_SHA1_SIZE]);

#ifdef __cplusplus
}
#endif
#endif /* _LIBWIM_WIMCORE_H_ */
