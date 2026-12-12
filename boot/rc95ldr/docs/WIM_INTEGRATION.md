# RC95LDR WIM image provider

The WIM provider is a read-only filesystem adapter over `sdk/lib/libwim`.
It reuses the clean-room XPRESS, LZX and LZMS codec registry, WIM lookup
catalogue, metadata/tree parser and SHA-1 lookup-resource verification.

## Mount and lifetime

Call `Rc95LdrWimOpenFile()` (or `Rc95LdrWimOpenMemory()` when the caller
already has the bytes) to validate the WIM and load its image catalogue
without choosing an image. `Rc95LdrWimGetImageCount()` and
`Rc95LdrWimGetImageInfo()` then enumerate the available editions; select the
zero-based image with `Rc95LdrWimSelectImage()`. `Rc95LdrWimMountFile()` is the convenience path that reads a bounded WIM
copy (default 1 GiB) and selects an image in one call. Individual decoded resources default to a
512 MiB cap and each opened file defaults to 256 MiB. The caller supplies the
allocator used for the WIM reader, image copy and open-file buffers. The mount
owns the copy and retains it until `Rc95LdrWimUnmount()`. `ImageIndex` is
zero-based; the `WIM_IMAGE_INFO.Index` field is the WIM's one-based display
index. Free returned image-info strings with `WimImageInfoFree()` before
unmounting.

`Rc95LdrWimMountMemory()` is also available as a one-call open-and-select
operation when the platform already owns a stable image buffer. The buffer must remain valid until unmount. The returned
`RC95LDR_VOLUME` exposes a normal read-only `RC95LDR_FILESYSTEM` interface and
can be bound with `Rc95LdrInitializeVolumeFileProvider()` for existing WINLOAD
file consumers. It is an image filesystem, not a block device; no GPT, MBR,
sector geometry or synthetic boot sector is produced.

## Filesystem semantics

Paths are root-relative, ASCII case-insensitive, and accept either slash
convention. Absolute paths, traversal, ADS syntax and Win32 wildcard/device
characters are rejected. Each opened file is decoded into a bounded buffer;
`ReadAt` then provides checked arbitrary-offset reads. Eight simultaneous
handles are supported. Unmount closes outstanding handles before releasing
the tree, reader and owned image.

The reader rejects malformed headers, out-of-range resources, corrupt lookup
entries and unsupported split/solid resources. The WIM reader's existing
codec capabilities remain authoritative; the adapter does not claim support
for resource types the reader rejects.

## Boot-flow boundary

The native UEFI flow now reads the selected installation's BCD `ramdisk=`
option, resolves `[boot]` against that BCD object's boot-files partition,
mounts the exact partition, opens the bounded WIM copy, and exposes the chosen
image through the same scoped file-provider ABI used by WINLOAD. It prefers
the catalogue image named for Windows Setup and otherwise selects the first
image (ADK WinPE fallback). The WIM copy and reader remain alive throughout
the synchronous WINLOAD transaction; source-volume mounts are released after
the WIM has been copied. BCD paths are checked for traversal and invalid path
characters. The non-WIM path remains unchanged.

This connects BCD WIM file discovery and file access to the native UEFI
WINLOAD request builder. The flow also resolves the `ramdiskoptions` GUID
against the same loaded BCD hive and decodes the required
`BcdLibraryDevice_RamdiskSdiDevice` (0x31000003) and
`BcdLibraryString_RamdiskSdiPath` (0x32000004) elements. The SDI path is
normalized to a root-relative path and checked for traversal and invalid
characters. The device descriptor must identify exactly the selected
boot-files partition or OS partition; unsupported or ambiguous device
identities fail closed. The decoded path, device-volume choice and object
identity are retained in the selected installation record for the request
builder.

The UEFI flow mounts the partition named by the decoded SDI device (or reuses
the mounted OS volume when it is the same partition), opens the root-relative
SDI path, and reads the complete file into a loader-pool allocation. The
parser enforces a 4 KiB minimum header, a 64 MiB maximum, the eight-byte
`$SDI0001` signature, and validates the supported TOC section types and
file-relative extents. It rejects unsupported types, out-of-range or
overlapping blobs, inconsistent boot-code metadata, and missing PART/DISK
RAM-disk extents.

WINLOAD now allocates a page-aligned physical copy of the complete SDI image,
attests it with the platform allocator, and reserves it as `LoaderXIPRom`.
The NT loader block receives `ArcBootDeviceName = "ramdisk(0)"` and the
selected PART/DISK extent through `RDIMAGEOFFSET` and `RDIMAGELENGTH`
load options. The typed handoff context carries and validates the retained
physical allocation and selected extent. The allocation is not freed after a
successful transfer, so early kernel initialization can consume it; returning
error paths release it.

This implements the ARC `RAMDISK_BOOT_DISK` contract used by this source
tree's `IopStartRamdisk()` implementation. It is not yet a complete retail
Windows PE boot-application handoff: the WIM contents are currently exposed
to WINLOAD as a file provider, but are not yet transferred as a persistent
kernel-visible WIM-backed disk. BIOS WIM boot, split WIM sets, Windows
boot-application persistence semantics, and real-media boot validation remain
outstanding.


## Windows RAMDISK_BOOT_DISK handoff

For a decoded SDI image, the UEFI request adapter passes the validated full
image and its parsed PART/DISK extent into WINLOAD. WINLOAD allocates a
page-aligned physical copy, attests it with the platform allocator, and tracks
it as `RC95LDR_ALLOC_RAMDISK`. The final NT memory map exposes the allocation
as `LoaderXIPRom`, the descriptor consumed by this tree's
`ntoskrnl/io/iomgr/ramdisk.c` boot path.

For Windows NT legacy and modern profiles, the native loader-block builder
sets `ArcBootDeviceName = "ramdisk(0)"` and appends
`RDIMAGEOFFSET=<blob offset> RDIMAGELENGTH=<blob length>` to the original
load options. This matches `IopStartRamdisk()`: it scans for a
`LoaderXIPRom` descriptor and passes its base, offset and length to
`FSCTL_CREATE_RAM_DISK`. The typed handoff context carries the allocation
and selected extent under `RC95LDR_HANDOFF_RAMDISK`.

The SDI pages remain allocated after successful transfer for early kernel
I/O-manager initialization. If preparation or firmware transfer returns with
an error, the WINLOAD transaction releases them. This implements the ARC
RAM-disk contract in this source tree; it does not assert that every retail
Windows build uses identical private loader extensions. Real firmware boot
validation remains necessary.


## WIMBoot pointer files

WIMBoot volumes (Windows 8.1 "Windows Image Boot") keep most system files as
NTFS pointer files whose contents live in a backing WIM. The NTFS provider can
resolve them for WINLOAD so that `ntoskrnl`, `hal`, boot-start drivers and the
SYSTEM hive load from a WIMBoot-deployed volume.

### On-disk shape handled

A pointer file has

* an unnamed, sparse, nonresident `$DATA` with the file's logical size and no
  allocated clusters, and
* a resident `$REPARSE_POINT` with tag `IO_REPARSE_TAG_WOF` (`0x80000017`):

```
REPARSE_DATA_BUFFER header   tag, ReparseDataLength (= 44), reserved   8 bytes
WOF_EXTERNAL_INFO            Version = 1, Provider = 1 (WIM)           8 bytes
WIM_PROVIDER_EXTERNAL_INFO   Version = 1, Flags = 0,
                             DataSourceId (u64), ResourceHash[20]     36 bytes
```

`Rc95LdrWimbootParseReparse()` (`fs/wimboot.c`) decodes this strictly: another
tag returns `Rc95LdrNotFound` (the file is then opened as an ordinary file),
the Compact OS WOF file provider and unknown versions or flags return
`Rc95LdrUnsupported`, and any length inconsistency returns
`Rc95LdrCorruptData`.

### Resolution

`NtfsProviderOpen()` checks for a `$REPARSE_POINT` before the plain-file checks.
For a WOF/WIM pointer it asks the installed `RC95LDR_WIMBOOT_BACKING` to open
the resource named by `(DataSourceId, ResourceHash)`, requires the resource's
uncompressed size to equal the pointer's `$DATA` size, and serves `ReadAt`
from the backing with the same bounds checks as any other handle.

* No backing installed: `Rc95LdrUnsupported`. A pointer is never served as an
  empty or sparse file.
* Backing cannot find the resource: `Rc95LdrCorruptData` (dangling pointer).
* Size mismatch: `Rc95LdrCorruptData`, and the backing handle is released.
* `Rc95LdrNtfsDestroyFileSystem()` closes backing handles still open.

### libwim-backed store

`rc95ldr_wimboot_store.h` supplies the backing used in production. Register
each backing WIM, already opened with `Rc95LdrWimOpenFile()` or
`Rc95LdrWimOpenMemory()` (no image selection is required, since pointers
address resources by SHA-1), then install the store on the NTFS provider:

```c
Rc95LdrNtfsBindVolume(&Ntfs, &Provider, Workspace, WorkspaceLength, &Volume);
Rc95LdrWimOpenFile(&Wim, &Volume, BackingWimPath, 0, 0, 0, &Alloc, NULL);
Rc95LdrWimbootStoreInitialize(&Store, &Alloc, 0);
Rc95LdrWimbootStoreAddSource(&Store, RC95LDR_WIMBOOT_ANY_SOURCE, &Wim);
Rc95LdrNtfsSetWimBoot(&Provider, Rc95LdrWimbootStoreGetBacking(&Store));
```

The store decodes each resource whole (bounded by `MaximumFileSize`) and
re-verifies its SHA-1 against the pointer's hash before returning any byte.
Metadata and free resources are never served, and resources in other parts of
a split WIM are rejected as unsupported.

### Limits and follow-up

* Loader read path only. After handoff the NT kernel still needs a WOF filter
  driver to read pointer files; none is provided here.
* The mapping from `DataSourceId` to a WIM file is recorded by Windows in
  `\System Volume Information\WimOverlay.dat`. That file is not parsed: the
  caller names the backing WIM, either per id or as the
  `RC95LDR_WIMBOOT_ANY_SOURCE` catch-all (sufficient for the common
  single-WIM layout).
* The backing WIM is read into memory whole (default cap 1 GiB, as for the
  RAM-disk WIM path), so a larger install WIM needs a raised cap or a
  chunk-addressed reader in libwim.
* The `$REPARSE_POINT` attribute must be in the base FILE record. A pointer
  whose reparse attribute lives in an `$ATTRIBUTE_LIST` extension record is
  not detected.
* `Rc95LdrNtfsReadFilePrefix()` (used for early single-file reads) does not
  resolve pointers; only the `RC95LDR_FILESYSTEM` provider does.
* The BIOS and UEFI boot flows do not yet install a store; this change adds
  the mechanism and its API, not the per-flow discovery of the backing WIM.


### libwim WIMBoot support (follow-up to the limits above)

`sdk/lib/libwim` now provides `wimcore.h` (chunk-addressed, `ReadAt`-based
access, so the backing WIM need not be read into memory) and `wimboot.h`
(pointer codec, WimOverlay.dat parser, backing store). Two differences from the
loader-side parser in `fs/wimboot.c` are worth reconciling when the store is
switched over:

* Windows deployments write the **version 2** WIM-provider record (80 bytes,
  ReparseDataLength 88). `Rc95LdrWimbootParseReparse()` accepts only the
  36-byte version 1 shape (length 44) and would report such pointers as
  `Rc95LdrCorruptData`. `WimBootParseReparse()` accepts both.
* `WimOverlay.dat` can now be decoded with `WimBootParseOverlay()` and matched
  to a WIM by GUID with `WimBootStoreAddByOverlay()`.

The rc95ldr sources were not modified.
