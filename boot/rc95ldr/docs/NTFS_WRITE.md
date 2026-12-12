# NTFS write support

`Rc95LdrNtfsEnableWrite` (fs/ntfs_write.c) turns the read-only NTFS provider into
one that can modify **existing** files. It is opt-in: until it succeeds, all five
write callbacks of `RC95LDR_FILESYSTEM` are NULL, exactly as before.

## What works

| Operation | Behaviour |
|---|---|
| `OpenWrite` (existing file) | One writer per file; a live writer excludes every other handle on the same MFT reference. |
| `WriteAt` | Overwrite, extend, or write past the end (the gap is zero-filled on disk first). |
| `Resize` | Grow lazily through `InitializedSize` (no data written); shrink keeps the allocation. |
| Cluster growth | Clusters come from `$Bitmap`; the last run is extended in place when the next cluster is free, otherwise a new run is appended. The runlist is re-encoded (`Rc95LdrNtfsEncodeRunlist`) and must still fit the base FILE record. |
| Resident data | Written inside the FILE record while it still fits. |
| `Flush` | Device flush, then clears the volume dirty flag this provider set. |

Ordering is data, then `$Bitmap`, then the FILE record. FILE records are written
with a fresh update-sequence number and re-stamped sector ends; records 0-3 are
mirrored to `$MFTMirr`.

## What it refuses (returns `Rc95LdrUnsupported`, writes nothing)

* creating a file (`OpenWrite` with `Create` on a missing path), `RenameReplace`,
  deleting;
* a dirty volume at `Rc95LdrNtfsEnableWrite` time (hibernated, Fast Startup, unclean);
* MFT records < 24, files with `$ATTRIBUTE_LIST`, compressed/encrypted/sparse data,
  named streams, WIMBoot pointer files;
* resident-to-non-resident conversion, and growth whose runlist no longer fits the
  base FILE record.

Because `RC95LDR_FILESYSTEM` requires the write set to be all-or-nothing, callers
that need create/rename (the BCD store updater) must not be pointed at NTFS: they
fail at their first create, before touching anything.

## Crash safety

`$LogFile` is **not** written. The provider sets `VOLUME_IS_DIRTY` before its first
mutation and clears it only in a successful `Flush`. If the loader dies in between,
Windows runs CHKDSK on the next mount. After any device error the provider latches
`WriteFailed`: later writes return `Rc95LdrIoError`, `Flush` leaves the volume dirty,
and new write opens are refused. Parent-directory index entries keep stale size and
timestamp copies, which NTFS tolerates.

## Lookup fix shipped with it

`NtfsRouteIndexEntry` returned `Rc95LdrCorruptData` when the target name sorted
before an entry of a leaf index, so any missing file in a resident directory
reported corruption instead of `Rc95LdrNotFound`. It now reports not-found.

## Workspace

`Rc95LdrNtfsWriteWorkspaceSize` gives the extra caller-owned, 8-byte-aligned
buffer (four FILE records, two sectors, two stream descriptors). The read-path
workspace size is unchanged.

## Verification

`tests/ntfs_write_tests.c` builds a synthetic volume (`$MFT`, `$Volume`, root
index, `$Bitmap`, resident / non-resident / attribute-list files) and checks every
operation above against a byte model, including fragmented growth, zero-gap
exposure, volume-full rollback, mirror writes, USN advance, exclusive writers and
device-failure latching. It is clean under ASan/UBSan. It has **not** been run
against a real NTFS volume or Windows CHKDSK.
