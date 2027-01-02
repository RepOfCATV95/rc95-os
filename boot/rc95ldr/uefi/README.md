# RC95LDR native UEFI entry and module services

RC95LDR uses the repository's EDK2-compatible SDK declarations from
`sdk/include/reactos/edk2`. The module service adapter defines only the
Simple File System and File Protocol ABI members it consumes; it does not
redeclare the system-table or boot-services table layouts.

## Entry validation and child image loading

`Rc95LdrUefiInitializeImage` validates the incoming `EFI_HANDLE`,
`EFI_SYSTEM_TABLE` signature/revision/header extent, the
`EFI_BOOT_SERVICES` signature/revision/header extents and required service
pointers, then obtains and validates this image's
`EFI_LOADED_IMAGE_PROTOCOL`. It rejects truncated tables, missing protocols,
mismatched system-table ownership, oversized images and pointer-range overflow.

`Rc95LdrUefiLoadAndStartImage` validates a bounded, terminated device path,
uses firmware `LoadImage`, verifies the child's Loaded Image protocol and
system-table ownership, attaches optional bounded load options, and invokes
`StartImage`. If the child returns, its exit-data pool is freed and its image
is unloaded. A successful OS handoff is expected not to return.

## Shared module services

`Rc95LdrUefiInitializeModuleServices` constructs the same version-1
`RC95LDR_MODULE_SERVICES` (`R95S`) ABI used by the BIOS module provider.
It opens `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL` on the child image's
`LoadedImage->DeviceHandle` (using the parent image as the protocol agent),
opens that volume root, and supplies:

- Bounded UTF-16, read-only file open (16 simultaneous handles).
- File-size discovery through `EFI_FILE_INFO`.
- Checked offset reads using `SetPosition` followed by `Read`, rejecting
  overflow, out-of-file ranges, and short reads.
- UEFI `AllocatePages`/`FreePages` wrappers with page rounding, power-of-two
  alignment, and a bounded allocation ledger (64 tracked allocations).
- Allocation-extent validation against the ledger; UEFI identity-mapped
  physical/virtual extents must match.

The V2 provider also uses `LocateHandleBuffer(ByProtocol)` to enumerate EFI
Block I/O handles, obtains each `EFI_BLOCK_IO_PROTOCOL` and its Device Path
protocol through `HandleProtocol`, and adapts firmware `ReadBlocks` into
the loader partition-discovery interface. It bounds the handle inventory,
validates device-path node lengths and termination, enforces each media
`IoAlign`, and uses page-aligned scratch storage for GPT/MBR and filesystem
probing. The V2 callbacks expose block counts/sizes, validated GPT/MBR
partition records, and read-only block reads. MBR partition type bytes are
retained in the V2 wire record. Empty device/partition inventories are valid;
malformed media, misaligned reads, unsupported alignment requirements, and
truncated device paths fail closed.

The mandatory service-table `Quiesce` callback closes outstanding child file
handles, the volume root, the opened Simple File System protocol, the block
handle inventory pool, and temporary discovery scratch pages before
`ExitBootServices`. It leaves tracked page allocations owned by the child so
they can be included in the final memory map. After quiescing, provider
operations are rejected. If the child returns, parent cleanup releases tracked
pages and retries any handle closes that previously failed.

The provider rejects malformed paths, path traversal components, unsupported
alignments, exhausted handle/allocation tables, and stale or forged file
handles. `Rc95LdrUefiDestroyModuleServices` closes any remaining handles and
releases tracked page allocations on a returning child path.

`Rc95LdrUefiLoadAndStartModule` now constructs the service provider and
service table before `StartImage`, attaches both pointers and the exact table
size to the R95M handoff, and keeps the provider, table, and parent handoff
alive for the entire synchronous child call. When the child returns, the
provider is torn down before the child image is unloaded. The child-side
`Rc95LdrUefiGetModuleHandoff` validates both R95M and R95S identity/version/
size/callback requirements before returning the handoff.

This provider is deliberately synchronous and boot-services-owned. Children
must finish all file and page-service use before `ExitBootServices`; these
callbacks are not runtime services and must not be called after boot services
are exited. WINLOAD must call the service table's `Quiesce` callback after
its last file operation and before acquiring a fresh memory map and performing
the `ExitBootServices` map-key transaction.

## PE/COFF entry and single native boot pipeline

`Rc95LdrUefiImageEntry(EFI_HANDLE, EFI_SYSTEM_TABLE *)` is the PE/COFF
application entry point. The final EFI executable links
`rc95ldr_uefi_image_entry`, sets its PE/COFF entry symbol to
`Rc95LdrUefiImageEntry`, and defines exactly one writable, image-lifetime
instance of `RC95LDR_UEFI_IMAGE_BOOT_CONFIG` named
`Rc95LdrUefiImageBootConfiguration`.

The version-2 image configuration selects one of two production boot modes:

- `Rc95LdrUefiBootRc95Wim`: open the loaded-image device's Simple File System,
  load `sources/boot.wim`, select exactly the `RC95-OS` image, and run the
  RC95-native WINLOAD request builder.
- `Rc95LdrUefiBootWindowsBcd`: run native Block I/O/GPT/MBR discovery,
  locate the ESP BCD store, resolve the selected Windows installation,
  validate its NTFS volume and boot files, then run the Windows-compatible
  WINLOAD request builder.

The Windows mode requires the bounded partition, candidate and hive buffers
already carried by the configuration. The RC95 WIM mode does not require
those discovery workspaces. Unknown modes, missing Windows workspaces and
nonzero reserved fields are rejected before platform dispatch. The
configuration also carries the native architecture, WINLOAD startup/result,
selected-installation output and optional text UI.

The startup record is where the final image supplies the platform-dependent
WINLOAD contract: boot context, platform operations, request construction and
release callbacks, memory-map/allocation services, and architecture-specific
kernel-handoff preparation/transfer. Those callbacks must remain valid for
the complete synchronous boot transaction. The final image does **not**
provide a second disk enumerator, GPT parser, ESP selector, BCD walker, NTFS
mount implementation, or independent WINLOAD dispatcher.

After validating the configuration, `Rc95LdrUefiImageEntry` opens the loaded
image device's EFI Simple File System, reads `sources/boot.wim`, requires an
exact, unique `RC95-OS` image-name match, and runs WINLOAD against that image.
The source file handle, root directory, and protocol are closed after the WIM
has been copied into loader-owned memory and before WINLOAD can exit boot
services. The WIM remains the active file provider through the synchronous
WINLOAD transaction. Its request builder must identify the RC95 OS family,
UEFI firmware, RC95 WINLOAD entry, and `\Windows` system root; a Windows/BCD
request is rejected. A successful kernel handoff is non-returning.

The separate `Rc95LdrUefiNativeDiscoverAndStartWindows` orchestration remains
available for BCD-based Windows discovery, but is no longer the production
EFI image entry's boot route.

The configuration object and its startup callbacks are image-owned. They must
remain valid for the entire synchronous call. The direct WIM path owns and
releases its temporary firmware file resources. The shared library does not
invent the final platform's memory-map policy or kernel transition code:
those remain explicit WINLOAD platform callbacks.

## Current integration boundary and validation

UEFI storage discovery, GPT/MBR partition enumeration, ESP/BCD discovery,
native NTFS access and NTFS provider binding are now reachable from the
production image entry through the explicit Windows BCD boot mode; the RC95
WIM mode remains available as a separate selection.

The remaining platform work is downstream of discovery: the final EFI image
must provide and validate its WINLOAD memory-management/memory-map policy,
complete target-specific loader metadata and architecture state, and the
non-returning kernel transfer. In particular, the final handoff still needs
the target-version loader extension and all required loader metadata, final
memory-map reservation/descriptor reconciliation, architecture-specific
stack/page-table/CPU state, and a correct `ExitBootServices` plus kernel
transfer sequence. The low-level `Rc95LdrUefiExitBootServices` primitive
handles caller-preallocated map storage and stale-key retry; it is not by
itself the complete kernel handoff.

Host tests cover V1/V2 service-table construction and V1-prefix preservation,
synthetic EFI Block I/O and Device Path adapters, partition translation and
block reads, file operations, path bounds, allocation alignment/extent
checks, cleanup, handoff population, and child unload failure. Separate
native-discovery and image-entry tests cover their respective contracts and
negative paths. Test registration is not evidence that tests have executed.
Firmware validation still requires QEMU/OVMF and physical firmware testing,
including i386/AMD64 builds and the full RC95LDR-to-WINLOAD-to-kernel chain.

The UEFI image entry does not call `ExitBootServices`. WINLOAD's final
platform handoff owns the final memory-map/key transaction.


The native firmware Block I/O adapter exposes ordinary caller-buffer alignment
to the filesystem layer and supplies a bounded aligned bounce allocation for
firmware that requires DMA alignment. This also covers GPT entry-array reads,
whose address can be offset from the aligned discovery buffer by a logical
sector. The temporary allocation is released before returning, and the
adapter rejects I/O after module-service quiesce.
