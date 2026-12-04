#ifndef _RC95LDR_WIMBOOT_H_
#define _RC95LDR_WIMBOOT_H_

/*
 * WIMBoot ("Windows Image Boot") pointer-file support for the RC95LDR NTFS
 * provider.
 *
 * A WIMBoot-deployed volume stores most system files as small NTFS "pointer
 * files". Each pointer file carries
 *   - an unnamed $DATA attribute that is sparse, with the logical size of the
 *     real file and no allocated clusters, and
 *   - a resident $REPARSE_POINT attribute with the WOF reparse tag
 *     (IO_REPARSE_TAG_WOF, 0x80000017) whose payload is
 *         WOF_EXTERNAL_INFO          { Version = 1, Provider = 1 (WIM) }
 *         WIM_PROVIDER_EXTERNAL_INFO { Version = 1, Flags = 0,
 *                                      DataSourceId, ResourceHash[20] }
 *     The real content is the WIM resource whose SHA-1 equals ResourceHash,
 *     inside the backing WIM that DataSourceId names.
 *
 * This header holds the on-disk reparse-payload decoder and the backing-store
 * interface that the NTFS provider calls. It has no libwim dependency; the
 * libwim-backed store lives in rc95ldr_wimboot_store.h.
 *
 * Scope: this is the boot-loader read path only. The kernel-side WOF filter
 * that keeps pointer files readable after the NT kernel takes over is a
 * separate component and is not provided here.
 */

#include "rc95ldr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_WOF_REPARSE_TAG              0x80000017u
#define RC95LDR_WOF_CURRENT_VERSION          1u
#define RC95LDR_WOF_PROVIDER_WIM             1u
#define RC95LDR_WOF_PROVIDER_FILE            2u  /* Compact OS; not WIMBoot. */
#define RC95LDR_WIM_PROVIDER_CURRENT_VERSION 1u
#define RC95LDR_WIMBOOT_HASH_SIZE            20u

/* REPARSE_DATA_BUFFER header (tag, data length, reserved) = 8 bytes. */
#define RC95LDR_WIMBOOT_REPARSE_HEADER_SIZE  8u
/* WOF_EXTERNAL_INFO (8) + WIM_PROVIDER_EXTERNAL_INFO (4+4+8+20). */
#define RC95LDR_WIMBOOT_REPARSE_DATA_SIZE    44u

/* Backing-source registered with this id matches any pointer file whose
 * DataSourceId has no exact registration. Typical for single-WIM volumes. */
#define RC95LDR_WIMBOOT_ANY_SOURCE           UINT64_MAX

typedef struct _RC95LDR_WIMBOOT_POINTER {
    uint64_t DataSourceId;
    uint8_t  Hash[RC95LDR_WIMBOOT_HASH_SIZE];
} RC95LDR_WIMBOOT_POINTER;

/*
 * Decodes the value of an NTFS $REPARSE_POINT attribute.
 *   Rc95LdrSuccess        WIMBoot pointer decoded into *Pointer.
 *   Rc95LdrNotFound       A reparse point that is not WOF-tagged; the caller
 *                         should treat the file as an ordinary file.
 *   Rc95LdrUnsupported    WOF-tagged but not a version-1 WIM-provider
 *                         pointer (for example Compact OS WOF file provider).
 *   Rc95LdrCorruptData    Malformed or inconsistent reparse buffer.
 */
RC95LDR_STATUS
Rc95LdrWimbootParseReparse(
    const void *Value, size_t ValueLength,
    RC95LDR_WIMBOOT_POINTER *Pointer);

/*
 * Resource backing interface. Open resolves a pointer to a readable resource
 * and reports its uncompressed size; ReadAt provides bounded random access;
 * Close releases the handle. Implementations must be reentrant across the
 * NTFS provider's concurrently open handles.
 */
typedef struct _RC95LDR_WIMBOOT_BACKING {
    void *Context;
    RC95LDR_STATUS (*Open)(void *Context,
        const RC95LDR_WIMBOOT_POINTER *Pointer,
        void **Handle, uint64_t *Size);
    RC95LDR_STATUS (*ReadAt)(void *Context, void *Handle,
        uint64_t Offset, void *Buffer, size_t Length);
    void (*Close)(void *Context, void *Handle);
} RC95LDR_WIMBOOT_BACKING;

#ifdef __cplusplus
}
#endif
#endif
