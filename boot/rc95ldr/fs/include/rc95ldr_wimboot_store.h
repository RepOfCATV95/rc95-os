#ifndef _RC95LDR_WIMBOOT_STORE_H_
#define _RC95LDR_WIMBOOT_STORE_H_

/*
 * libwim-backed resource store for WIMBoot pointer files. It plugs into the
 * NTFS provider through RC95LDR_WIMBOOT_BACKING.
 *
 * Each registered source is an already-opened RC95LDR_WIM_CONTEXT (see
 * Rc95LdrWimOpenFile / Rc95LdrWimOpenMemory); no image needs to be selected
 * because pointer files address resources by SHA-1, not by path. Resources
 * are decoded whole into allocator memory, bounded by MaximumFileSize, and
 * their SHA-1 is re-verified against the pointer's hash before any byte is
 * returned.
 *
 * Which WIM a DataSourceId names is recorded by Windows in
 * \System Volume Information\WimOverlay.dat. This store does not parse that
 * file: the caller registers each backing WIM against its id explicitly, or
 * registers one with RC95LDR_WIMBOOT_ANY_SOURCE.
 */

#include "rc95ldr_wim_provider.h"
#include "rc95ldr_wimboot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_WIMBOOT_MAX_SOURCES 4u
#define RC95LDR_WIMBOOT_STORE_SLOTS 8u

typedef struct _RC95LDR_WIMBOOT_SOURCE {
    uint64_t DataSourceId;
    RC95LDR_WIM_CONTEXT *Wim;
} RC95LDR_WIMBOOT_SOURCE;

typedef struct _RC95LDR_WIMBOOT_STORE_SLOT {
    uint8_t *Data;
    uint64_t Size;
    uint32_t InUse;
} RC95LDR_WIMBOOT_STORE_SLOT;

typedef struct _RC95LDR_WIMBOOT_STORE {
    RC95LDR_WIMBOOT_SOURCE Sources[RC95LDR_WIMBOOT_MAX_SOURCES];
    size_t SourceCount;
    RC95LDR_WIM_ALLOCATOR Allocator;
    uint64_t MaximumFileSize;
    RC95LDR_WIMBOOT_STORE_SLOT Slots[RC95LDR_WIMBOOT_STORE_SLOTS];
    RC95LDR_WIMBOOT_BACKING Backing;
    uint32_t Initialized;
} RC95LDR_WIMBOOT_STORE;

/* MaximumFileSize of zero selects RC95LDR_WIM_DEFAULT_MAX_FILE_SIZE. */
RC95LDR_STATUS
Rc95LdrWimbootStoreInitialize(
    RC95LDR_WIMBOOT_STORE *Store, const RC95LDR_WIM_ALLOCATOR *Allocator,
    uint64_t MaximumFileSize);

/* The WIM context is borrowed and must outlive the store. Loads the WIM
 * lookup table if needed. Duplicate ids and a full table are rejected. */
RC95LDR_STATUS
Rc95LdrWimbootStoreAddSource(
    RC95LDR_WIMBOOT_STORE *Store, uint64_t DataSourceId,
    RC95LDR_WIM_CONTEXT *Wim);

const RC95LDR_WIMBOOT_BACKING *
Rc95LdrWimbootStoreGetBacking(RC95LDR_WIMBOOT_STORE *Store);

/* Closes outstanding handles; registered WIM contexts stay caller-owned. */
void Rc95LdrWimbootStoreDestroy(RC95LDR_WIMBOOT_STORE *Store);

#ifdef __cplusplus
}
#endif
#endif
