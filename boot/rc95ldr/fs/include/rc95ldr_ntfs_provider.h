#ifndef _RC95LDR_NTFS_PROVIDER_H_
#define _RC95LDR_NTFS_PROVIDER_H_

#include "rc95ldr_ntfs_stream.h"
#include "rc95ldr_wimboot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_NTFS_PROVIDER_MAX_OPEN_FILES 8u
#define RC95LDR_NTFS_PROVIDER_MAX_PATH 512u

typedef struct _RC95LDR_NTFS_FILE_SLOT {
    struct _RC95LDR_NTFS_PROVIDER_CONTEXT *Owner;
    RC95LDR_NTFS_STREAM Stream;
    uint8_t *Scratch;
    size_t ScratchLength;
    const uint8_t *ResidentData;
    uint64_t FileSize;
    uint32_t InUse;
    uint32_t Resident;
    /* WIMBoot pointer file: contents come from the backing store. */
    void *WimBootHandle;
    uint32_t WimBoot;
    /* MFT reference of the open file and whether the handle may mutate it. */
    uint64_t Reference;
    uint32_t Writable;
} RC95LDR_NTFS_FILE_SLOT;

typedef struct _RC95LDR_NTFS_PROVIDER_CONTEXT {
    const RC95LDR_NTFS_VOLUME *Volume;
    RC95LDR_FILESYSTEM Interface;
    RC95LDR_NTFS_FILE_SLOT Slots[RC95LDR_NTFS_PROVIDER_MAX_OPEN_FILES];
    void *Workspace;
    size_t WorkspaceLength;
    size_t SlotWorkspaceLength;
    const RC95LDR_WIMBOOT_BACKING *WimBoot;
    uint32_t Initialized;
    /* Write support (see Rc95LdrNtfsEnableWrite). Zero until enabled. */
    uint8_t *WriteWorkspace;
    size_t WriteWorkspaceLength;
    uint32_t WriteEnabled;
    uint32_t VolumeDirtyByUs;
    uint32_t WriteFailed;
} RC95LDR_NTFS_PROVIDER_CONTEXT;

/*
 * Returns the required caller-owned workspace for all concurrent file slots.
 * Workspace per slot: two FILE records, one INDEX buffer, and two sectors.
 */
RC95LDR_STATUS
Rc95LdrNtfsFileSystemWorkspaceSize(
    const RC95LDR_NTFS_VOLUME *Volume,
    size_t *WorkspaceLength);

/*
 * Bind a mounted NTFS volume to RC95LDR_FILESYSTEM. The volume and workspace
 * must outlive every open handle. The adapter is strictly read-only.
 */
RC95LDR_STATUS
Rc95LdrNtfsInitializeFileSystem(
    const RC95LDR_NTFS_VOLUME *Volume,
    RC95LDR_NTFS_PROVIDER_CONTEXT *Context,
    void *Workspace,
    size_t WorkspaceLength);

RC95LDR_STATUS
Rc95LdrNtfsBindVolume(
    const RC95LDR_NTFS_VOLUME *NtfsVolume,
    RC95LDR_NTFS_PROVIDER_CONTEXT *Context,
    void *Workspace, size_t WorkspaceLength,
    RC95LDR_VOLUME *Volume);

/*
 * Enables WIMBoot pointer-file resolution (see rc95ldr_wimboot.h). Without a
 * backing, opening a WIMBoot pointer file fails with Rc95LdrUnsupported; it is
 * never served as an empty or sparse file. The backing must outlive every open
 * handle. A backing that cannot resolve a pointer's resource (NotFound) is
 * reported to the caller as Rc95LdrCorruptData: the pointer is dangling.
 * Pass NULL to disable. Must be called after the context has been
 * initialized or bound, because initialization clears the context.
 */
RC95LDR_STATUS
Rc95LdrNtfsSetWimBoot(
    RC95LDR_NTFS_PROVIDER_CONTEXT *Context,
    const RC95LDR_WIMBOOT_BACKING *Backing);

/*
 * ---- Write support -------------------------------------------------------
 *
 * Writing is opt-in. A provider returned by Rc95LdrNtfsInitializeFileSystem /
 * Rc95LdrNtfsBindVolume is read-only (all five write callbacks are NULL) until
 * Rc95LdrNtfsEnableWrite succeeds. Enabling requires a block device with a
 * Write callback and a clean volume ($Volume dirty flag clear); a dirty volume
 * (hibernated, fast-startup, unclean shutdown) is refused, never repaired.
 *
 * Supported, all write-through and ordered data-before-metadata:
 *   - OpenWrite on an EXISTING regular file with an unnamed, uncompressed,
 *     unencrypted, non-sparse $DATA and no $ATTRIBUTE_LIST;
 *   - WriteAt inside, at the end of, or beyond the file (the gap is zeroed);
 *   - Resize in both directions (growth is lazily zero-filled through
 *     InitializedSize; shrinking keeps the allocation);
 *   - growth of non-resident files by allocating clusters from $Bitmap, when
 *     the re-encoded runlist still fits in the base FILE record;
 *   - resident files, while the value still fits in the base FILE record;
 *   - Flush, which also clears the volume dirty flag this provider set.
 *
 * Deliberately NOT supported (they return Rc95LdrUnsupported and change
 * nothing): creating files (OpenWrite with Create on a missing path),
 * RenameReplace, DeleteFile, converting resident data to non-resident,
 * growth that needs an $ATTRIBUTE_LIST, WIMBoot pointer files, and any file
 * in the NTFS system range (MFT record < 24). The NTFS journal ($LogFile) is
 * not written: the provider marks the volume dirty before its first mutation
 * so that Windows runs CHKDSK if the loader is interrupted. Parent directory
 * index entries keep stale size/timestamp copies, which NTFS tolerates.
 *
 * Because the write set is all-or-nothing in RC95LDR_FILESYSTEM, callers that
 * need file creation or rename (for example the BCD store updater) must not
 * be pointed at an NTFS volume; they fail closed before touching anything.
 */
RC95LDR_STATUS
Rc95LdrNtfsWriteWorkspaceSize(
    const RC95LDR_NTFS_VOLUME *Volume,
    size_t *WorkspaceLength);

/* Workspace must be caller-owned, 8-byte aligned and outlive the context. */
RC95LDR_STATUS
Rc95LdrNtfsEnableWrite(
    RC95LDR_NTFS_PROVIDER_CONTEXT *Context,
    void *Workspace, size_t WorkspaceLength);

/* Writes one MFT FILE record. Record is the fixed-up in-memory form and is
 * returned in that form. The update sequence number is advanced, sector-end
 * words are re-stamped, and records 0-3 are mirrored into $MFTMirr. */
RC95LDR_STATUS
Rc95LdrNtfsWriteMftRecord(
    const RC95LDR_NTFS_VOLUME *Volume, uint64_t RecordNumber,
    void *Record, size_t RecordLength);

void
Rc95LdrNtfsDestroyFileSystem(RC95LDR_NTFS_PROVIDER_CONTEXT *Context);

#ifdef __cplusplus
}
#endif
#endif
