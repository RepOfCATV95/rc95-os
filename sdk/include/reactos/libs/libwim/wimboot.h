/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WIMBoot ("Windows Image Boot") pointer files, WimOverlay.dat and
 *             resolution of pointers against backing WIMs through WIMCORE.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 *
 * A WIMBoot volume stores most files as NTFS pointer files: a sparse,
 * zero-allocation unnamed $DATA plus a $REPARSE_POINT tagged
 * IO_REPARSE_TAG_WOF (0x80000017). The reparse payload is
 *   WOF_EXTERNAL_INFO { Version = 1, Provider = 1 (WIM) }
 * followed by a WIM-provider record, which exists in two shapes:
 *   v1 (36 bytes, the shape of the documented WIM_PROVIDER_EXTERNAL_INFO):
 *      Version, Flags, DataSourceId, ResourceHash[20]
 *   v2 (80 bytes, what Windows deployments actually write):
 *      Version = 2, Flags, DataSourceId, ResourceHash[20], BlobTableHash[20],
 *      Size, SizeInWim, OffsetInWim
 * Both are parsed and produced here. v2 also records where the blob lives in
 * the WIM, which lets a loader skip the lookup table (see TRUST_LOCATION).
 *
 * DataSourceId names a backing WIM registered in
 * "\System Volume Information\WimOverlay.dat"; WimBootParseOverlay decodes it.
 *
 * Scope: this is the read path. The kernel-side WOF filter that keeps
 * pointer files readable after boot is a separate component.
 */
#ifndef _LIBWIM_WIMBOOT_H_
#define _LIBWIM_WIMBOOT_H_

#include <stddef.h>
#include <stdint.h>
#include <libwim/wim_types.h>
#include <libwim/wimcore.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIM_WOF_REPARSE_TAG            0x80000017u
#define WIM_WOF_CURRENT_VERSION        1u
#define WIM_WOF_PROVIDER_WIM           1u
#define WIM_WOF_PROVIDER_FILE          2u     /* Compact OS; not WIMBoot */
#define WIM_WIMBOOT_REPARSE_HEADER_SIZE 8u    /* tag, data length, reserved */
#define WIM_WIMBOOT_RECORD_V1_SIZE     36u
#define WIM_WIMBOOT_RECORD_V2_SIZE     80u
#define WIM_WIMBOOT_FLAG_NOT_ACTIVE    0x00000001u
#define WIM_WIMBOOT_FLAG_SUSPENDED     0x00000002u

typedef enum _WIM_WIMBOOT_STATUS {
    WIM_WIMBOOT_OK = 0,
    WIM_WIMBOOT_INVALID_ARGUMENT,
    WIM_WIMBOOT_NOT_WIMBOOT,      /* Reparse point with a different tag */
    WIM_WIMBOOT_UNSUPPORTED,      /* WOF but not a known WIM-provider shape */
    WIM_WIMBOOT_CORRUPT_DATA,
    WIM_WIMBOOT_BUFFER_TOO_SMALL,
    WIM_WIMBOOT_NOT_FOUND,        /* No source or no blob for the pointer */
    WIM_WIMBOOT_MISMATCH,         /* Pointer disagrees with the backing WIM */
    WIM_WIMBOOT_OUT_OF_MEMORY,
    WIM_WIMBOOT_IO_ERROR
} WIM_WIMBOOT_STATUS;

typedef struct _WIM_WIMBOOT_POINTER {
    uint32_t RecordVersion;                 /* 1 or 2 */
    uint32_t Flags;
    uint64_t DataSourceId;
    uint8_t ResourceHash[WIM_SHA1_SIZE];    /* SHA-1 of the file's data */
    /* Valid only when RecordVersion == 2: */
    uint8_t BlobTableHash[WIM_SHA1_SIZE];   /* SHA-1 of stored lookup table */
    uint64_t Size;                          /* Uncompressed size */
    uint64_t SizeInWim;                     /* Stored size; != Size => compressed */
    uint64_t OffsetInWim;
} WIM_WIMBOOT_POINTER;

/* Decode the value of an NTFS $REPARSE_POINT attribute (whole buffer). */
WIM_WIMBOOT_STATUS WimBootParseReparse(
    const void *Buffer, size_t Size, WIM_WIMBOOT_POINTER *Pointer);

/* Encode a pointer; *Used receives the byte count (52 for v1, 96 for v2: 8-byte header + data). */
WIM_WIMBOOT_STATUS WimBootBuildReparse(
    const WIM_WIMBOOT_POINTER *Pointer, void *Buffer, size_t Capacity,
    size_t *Used);

/* ---- WimOverlay.dat ------------------------------------------------ */

#define WIM_WIMBOOT_OVERLAY_MAGIC   0x66436F57u
#define WIM_WIMBOOT_MAX_PATH        520u
#define WIM_WIMBOOT_PARTITION_GPT   0u
#define WIM_WIMBOOT_PARTITION_MBR   1u

typedef struct _WIM_WIMBOOT_OVERLAY_SOURCE {
    uint64_t DataSourceId;
    uint32_t WimType;                       /* 1 = OS WIM */
    uint32_t WimIndex;
    uint8_t WimGuid[WIM_GUID_SIZE];         /* From the WIM header */
    uint32_t PartitionTableType;            /* WIM_WIMBOOT_PARTITION_* */
    uint64_t PartitionStartOffset;          /* MBR only */
    uint8_t PartitionGuid[WIM_GUID_SIZE];   /* GPT only */
    uint32_t DiskId;                        /* MBR only */
    uint8_t DiskGuid[WIM_GUID_SIZE];        /* GPT only */
    uint16_t Path[WIM_WIMBOOT_MAX_PATH + 1];/* UTF-16, "\dir\file.wim", NUL-ended */
    size_t PathLength;                      /* In UTF-16 units, without NUL */
} WIM_WIMBOOT_OVERLAY_SOURCE;

/*
 * Parse WimOverlay.dat. *Count always receives the number of registered
 * sources; if it exceeds Capacity nothing is returned beyond Capacity entries
 * and the result is WIM_WIMBOOT_BUFFER_TOO_SMALL. NextDataSourceId may be NULL.
 */
WIM_WIMBOOT_STATUS WimBootParseOverlay(
    const void *Data, size_t Size,
    WIM_WIMBOOT_OVERLAY_SOURCE *Sources, size_t Capacity, size_t *Count,
    uint64_t *NextDataSourceId);

/* ---- Backing store -------------------------------------------------- */

#define WIM_WIMBOOT_ANY_SOURCE          UINT64_MAX
#define WIM_WIMBOOT_STORE_MAX_SOURCES   8u

#define WIM_WIMBOOT_OPEN_VERIFY_HASH       0x00000001u /* SHA-1 whole blob first */
#define WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH  0x00000002u /* v2: lookup-table digest */
#define WIM_WIMBOOT_OPEN_TRUST_LOCATION    0x00000004u /* v2: use recorded offset */

typedef struct _WIM_WIMBOOT_STORE_ENTRY {
    uint64_t DataSourceId;
    const WIM_CORE *Core;
} WIM_WIMBOOT_STORE_ENTRY;

typedef struct _WIM_WIMBOOT_STORE {
    WIM_WIMBOOT_STORE_ENTRY Sources[WIM_WIMBOOT_STORE_MAX_SOURCES];
    size_t Count;
} WIM_WIMBOOT_STORE;

void WimBootStoreInitialize(WIM_WIMBOOT_STORE *Store);

/* Cores are borrowed and must outlive the store. Duplicate ids are rejected. */
WIM_WIMBOOT_STATUS WimBootStoreAddSource(
    WIM_WIMBOOT_STORE *Store, uint64_t DataSourceId, const WIM_CORE *Core);

/* Register Core under the overlay entry whose WIM GUID matches its header. */
WIM_WIMBOOT_STATUS WimBootStoreAddByOverlay(
    WIM_WIMBOOT_STORE *Store,
    const WIM_WIMBOOT_OVERLAY_SOURCE *Sources, size_t Count,
    const WIM_CORE *Core);

/*
 * Open the data a pointer file stands for. The source is chosen by
 * DataSourceId, else the WIM_WIMBOOT_ANY_SOURCE registration. For v2 pointers
 * the recorded size/offset must agree with the blob unless TRUST_LOCATION.
 * The resulting stream's size is the file's logical size.
 */
WIM_WIMBOOT_STATUS WimBootOpenPointer(
    const WIM_WIMBOOT_STORE *Store, const WIM_WIMBOOT_POINTER *Pointer,
    uint32_t Flags, WIM_CORE_STREAM **Stream);

/* Microsoft's recommended WIMBoot backing configuration: XPRESS, 4 KiB chunks. */
int WimBootIsRecommendedBacking(const WIM_CORE_INFO *Info);

#ifdef __cplusplus
}
#endif
#endif /* _LIBWIM_WIMBOOT_H_ */
