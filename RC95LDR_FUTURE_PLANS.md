# RC95LDR and WINLOAD Future Plans

## Purpose

This document is the consolidated planning reference for the RC95-OS boot path migration from FreeLoader to RC95LDR and WINLOAD. It records the temporary coexistence rules, the capabilities required for standalone operation, and the gates for removing FreeLoader from RC95-OS.

This is a forward-looking plan, not a claim that the standalone transition is already complete.

## Shipping and retirement policy

**FreeLoader is a temporary migration dependency, not a permanent RC95-OS boot option.** The objective of this branch is to retire FreeLoader from RC95-OS and make RC95LDR/WINLOAD the exclusive supported boot architecture.

During migration, FreeLoader may remain buildable and temporarily available so incomplete RC95LDR paths do not strand installations or make the development branch unbootable. This coexistence is transitional only: it must not be described as the final shipping policy, and it must not be used to declare RC95LDR standalone or complete.

FreeLoader removal is gated by replacement coverage, Setup/BCD migration, image-generation integration, and firmware qualification. Once every supported boot/install/recovery path has a validated RC95LDR/WINLOAD implementation, remove FreeLoader targets, binaries, boot sectors, configuration payloads, Setup boot-store handling, and compatibility dispatch from RC95-OS. Preserve user data and provide an explicit migration path for existing FreeLoader installations; do not silently strand existing systems.

## Intended component responsibilities

- **RC95LDR** is the RC95-OS-specific boot manager / loader front end. It is responsible for discovering bootable installations and boot devices, interpreting boot policy and configuration, selecting an installation, and preparing the handoff to the OS loader.
- **WINLOAD** is the OS loader stage. It is responsible for loading and validating the selected kernel and its boot-critical dependencies, preparing the loader state expected by the kernel and transferring control through the defined kernel entry contract.
- **FreeLoader** is the legacy implementation being retired. It may be used only as a temporary migration fallback until the corresponding RC95LDR/WINLOAD path passes its retirement gate.

The exact division of low-level services between RC95LDR and WINLOAD must remain explicit in their interfaces. Shared functionality should be provided through documented contracts or reusable libraries rather than hidden assumptions about another boot stage's internal state.

## Standalone transition prerequisites

RC95LDR and WINLOAD are to become standalone only after **all** of the following capability areas are implemented, integrated, and validated. A partial implementation in one area does not satisfy the overall standalone gate.

### 1. Memory mapping and memory management

- Establish and document the physical-memory map, reserved regions, firmware-owned ranges, loader allocations, and usable RAM ranges for each supported boot environment.
- Provide the required physical-to-virtual mapping operations and page-table setup for the target architecture and boot mode.
- Track allocations and ownership across the RC95LDR-to-WINLOAD transition; prevent loader data, page tables, kernel images, and boot-driver images from overlapping.
- Define the final memory map and memory descriptors passed to the kernel, including the treatment of reclaimable loader memory.
- Validate boundary conditions, low-memory constraints, alignment, address-width limits, and failure paths.

### 2. Kernel loading and handoff

- Load the supported kernel image formats with bounds, architecture, machine, and header validation.
- Resolve image placement, relocations where required, entry-point validation, and required alignment.
- Construct the complete loader block / boot parameter structures required by the RC95-OS kernel.
- Transfer all required firmware, platform, boot-device, command-line, and memory-map information through documented structures.
- Define the CPU state, paging state, interrupt state, stack, and calling convention at the kernel entry point.
- Perform a deterministic handoff and provide diagnosable errors when loading or handoff validation fails.

### 3. Boot-time driver loading

- Discover, select, validate, and load boot-start drivers required to access the system volume and initialize the boot-critical platform.
- Preserve driver ordering and dependency information, and reject missing or incompatible required drivers with actionable diagnostics.
- Populate the kernel loader data structures with driver names, paths, image ranges, and other metadata required by the kernel.
- Ensure that boot-time drivers are available before the kernel requires their services; do not rely on a filesystem or storage stack that has not yet been initialized.
- Validate the complete boot path using configurations that require boot-critical storage and platform drivers.

### 4. Pre-OS video modes

- Provide reliable pre-OS display initialization and video-mode selection for supported firmware and hardware paths.
- Define a stable interface for querying available modes and setting a selected mode, including framebuffer geometry, pixel format, pitch, and framebuffer address.
- Preserve a usable text or recovery display path when a preferred graphics mode cannot be established.
- Pass validated display information to the kernel using the agreed loader handoff structures.
- Test mode changes, unsupported modes, framebuffer bounds, and fallback behavior before kernel entry.

### 5. Filesystem and storage support

- Implement the filesystem and storage access needed to discover installations and read every required boot artifact without depending on FreeLoader internals.
- Provide consistent device discovery and path resolution across supported firmware / boot environments.
- Validate filesystem metadata, file sizes, image bounds, and read failures; handle unavailable, corrupt, and unsupported volumes without unsafe continuation.
- Support the filesystems required by the RC95-OS installation and boot layout, including the necessary discovery and access paths for the system volume.
- Keep filesystem and block-device interfaces sufficiently modular to support additional devices and filesystems without changing the kernel handoff contract.

RC95LDR filesystem support now includes read-only FAT32 for the UEFI ESP,
read-only NTFS, and a native read-only Btrfs provider for supported
single-device volumes. The Btrfs implementation validates superblocks and
SYSTEM chunks, builds bounded chunk/root/filesystem-tree views, resolves the
default subvolume, and exposes regular-file reads through the firmware-neutral
provider ABI. UEFI has a scoped BCD-selected Btrfs provider bridge; BIOS has
partition discovery, mount/provider binding, and a Btrfs WINLOAD transaction
entrypoint. BIOS BCD/WINLOAD selection and end-to-end firmware boot validation
remain qualification work. Compressed extents, data-checksum verification,
symlink traversal, non-default subvolumes, and multi-device/RAID volumes remain
unsupported and must fail closed. This bootloader support is read-only and
does not replace the in-kernel Btrfs driver or the legacy FreeLoader fallback.
See `boot/rc95ldr/docs/BTRFS_SUPPORT.md` for the implementation boundary and
current detailed status.

## Implementation and rollout stages

The following stages are ordered gates. Work may proceed in parallel where interfaces are stable, but a later stage must not be declared complete until its dependencies have been tested together.

1. **Contract definition:** document the RC95LDR/WINLOAD boundary, loader data structures, ownership rules, error reporting, and kernel entry contract.
2. **Independent discovery and file access:** implement device discovery, filesystem access, installation selection, and robust loading of boot artifacts without relying on FreeLoader-private state.
3. **Memory and image preparation:** complete memory-map handling, allocation tracking, image placement, relocations, and final loader memory descriptors.
4. **Boot-driver preparation:** load and describe all required boot-time drivers in dependency order.
5. **Pre-OS display integration:** implement video-mode selection, fallback display behavior, and display handoff metadata.
6. **Kernel handoff:** complete and validate the architecture-specific CPU / paging state and kernel entry transition.
7. **Standalone qualification:** run end-to-end boot, failure-injection, recovery, and regression tests across the supported firmware, storage, filesystem, and display configurations.
8. **Default-path transition:** after qualification, select RC95LDR/WINLOAD as the normal path for each supported configuration and disable the corresponding FreeLoader route.
9. **FreeLoader retirement:** after all supported configurations and recovery/install paths have passed their replacement gates, remove FreeLoader from the build, images, Setup, and runtime dispatch.

## Standalone completion criteria

The standalone transition is complete only when all five prerequisite areas above—memory mapping, kernel handoff, boot-time driver loading, pre-OS video modes, and filesystem/storage support—are implemented and work together in a reproducible end-to-end boot.

Qualification must demonstrate at least:

- A clean boot from the supported installation and boot-device configurations.
- Correct kernel and boot-driver loading, with verified image bounds and loader metadata.
- A correct final memory map and deterministic kernel handoff.
- A usable pre-OS display path, including recovery behavior when a requested mode is unavailable.
- Correct filesystem discovery and file reads, including clear handling of corrupt or unsupported inputs.
- Useful diagnostics for failures at each stage and a tested recovery route that does not depend on the FreeLoader implementation being retired.
- Regression coverage for existing installations during the migration window, followed by tests proving that final RC95LDR/WINLOAD images contain no FreeLoader dependency.

Until these criteria are met, RC95LDR and WINLOAD must be treated as work in progress and must not be represented as a fully independent replacement for FreeLoader. Passing the standalone criteria is necessary but not sufficient for deletion: Setup migration, image packaging, recovery coverage, and a repository-wide dependency audit must also pass.

## Documentation maintenance

This file is the canonical planning document for RC95LDR, WINLOAD, standalone qualification, and the staged retirement of FreeLoader. New planning notes on these subjects should be incorporated here instead of creating additional overlapping planning documents.

When older planning documents are present in the repository, migrate any unique and still-valid requirements into this document, then replace the older documents with a short pointer to this file or remove them if they are obsolete. Do not delete a document until its contents have been checked and any unique requirements have been preserved.

Implementation status belongs in code, tests, and focused implementation documentation; this file describes intended architecture, sequencing, and completion gates.


## Migration inventory and compatibility boundaries

The migration is responsibility-based; source files must not be moved mechanically without preserving behavior and tests. The intended ownership boundaries are:

| Existing responsibility | RC95LDR / WINLOAD destination |
| --- | --- |
| BIOS boot sectors, real-mode entry, BIOS disk bootstrap | RC95LDR BIOS entry and platform block-I/O adapter |
| UEFI entry, device paths, GOP, Block I/O and ExitBootServices lifecycle | RC95LDR UEFI entry and UEFI platform adapter |
| ARC path parsing and legacy device naming | RC95LDR ARC compatibility layer mapping to normalized device/partition identities |
| Disk, partition, RAM-disk and SCSI enumeration | RC95LDR storage and partition manager |
| Filesystem dispatch and file access | RC95LDR filesystem interface and filesystem adapters |
| BCD, legacy INI, boot options and OS selection | RC95LDR BCD/policy/UI; legacy INI remains a compatibility provider while needed |
| Display, video and boot graphics | RC95LDR firmware-neutral display/graphics interface with GOP and legacy framebuffer backends |
| PE image mapping, kernel/HAL preparation, registry and boot-driver preparation | WINLOAD |
| Architecture-specific page tables, CPU context and kernel entry | WINLOAD architecture backends and handoff layer |
| Resume orchestration | WINLOAD common resume logic with architecture-specific restore hooks |

Firmware-specific services must stay behind platform adapters. BIOS code must not call UEFI protocols, and UEFI code must not depend on BIOS interrupts. Shared policy, BCD, partition identity, filesystem, image-loading and OS-preparation code should use firmware-neutral interfaces.

The BIOS real-mode stage should remain minimal: establish a known CPU state, preserve boot-drive identity, perform bounded reads through the BIOS adapter, and transfer to the next execution mode. BCD parsing, filesystem policy, menus and OS selection do not belong in 16-bit startup code. UEFI must enumerate Block I/O and device paths, identify ESPs by GPT type GUID, read the BCD store, and defer ExitBootServices until no further boot-service calls are needed.

The WINLOAD migration inventory includes PE32/PE32+ validation and relocation, kernel/HAL selection, boot-start driver and INF dependency processing, SYSTEM hive/control-set preparation, loader memory descriptors, architecture-specific page tables/context, loader-block construction, final firmware quiesce and kernel handoff. IA-32 and AMD64 may share algorithms where their data models permit, but pointer-width assumptions must not leak across architectures; fixed-width on-disk and loader-block fields require layout assertions.

## Normal-entry integration policy

Rc95LdrNormalBootEntry is the intended normal-boot dispatch seam. The existing FreeLoader BootMain integration may exercise it after machine and boot-device initialization, but an unsupported or incomplete RC95LDR result must continue to fall through to the existing FreeLoader/rosload compatibility loader. Calling the new entry point during startup is not evidence that the replacement can already boot the kernel.

The current integration targets are i386 and AMD64. ARM64 remains deferred until BGRT handling, GOP integration, and the RC95LDR BGFX framework are implemented together and a separate ARM64 firmware-entry, display, memory-map and handoff implementation is reviewed. Existing ARM/ARM64 FreeLoader support is not removed or re-labelled by this schedule.

The standalone migration does not authorize deleting legacy code merely because a new module exists. Keep the existing BIOS and UEFI FreeLoader entry points, boot sectors, freeldr.sys, uefildr.efi, and compatibility routes until each replacement has equivalent tested behavior on its relevant firmware. Likewise, preserve ARC boot compatibility while callers are migrated. New executable names and installer/image-packaging references change only when the replacement target is actually built and selected by the boot flow.

## Required validation gates for retiring individual legacy paths

Before retiring a legacy implementation, require:

- Host unit tests for parsers, bounds, BCD policy, partition resolution and PE metadata; malformed input must fail closed.
- i386 and AMD64 build coverage for the supported compiler configurations.
- BIOS/CSM and UEFI virtual-machine boot tests, including separate ESP and NTFS volumes.
- Hardware coverage for disk controllers, removable media and firmware variations where available.
- Boot traces identifying the selected BCD object, resolved device, kernel, HAL, boot drivers, loader block and final entry address.
- Recovery-path and legacy ARC/INI compatibility tests.

The project must keep RC95LDR RC95-OS-specific. It is not a general-purpose bootloader SDK or a compatible loader for other operating-system forks. In particular, the defunct CATV 95 LiberNT fork is not a supported profile and must not reuse RC95LDR build targets, image packaging, configuration, loader-block structures or kernel-handoff contracts. Any genuinely OS-independent shared component requires an explicit interface review and independent validation by each consumer.


## Implementation status snapshot — 2026-11-29

This section records the implementation visible on `work/rc95ldr-bootloader-rearchitecture` at the snapshot date. It distinguishes source integration and host regression coverage from a verified firmware boot. A configured CI job or a registered test is not, by itself, evidence that the latest branch revision passed it.

### Branch relationship

At the time of this update, `work/rc95ldr-bootloader-rearchitecture` is **one commit ahead of** `catv95ntc2` and has no commits behind it. The branch is therefore a focused rearchitecture delta on top of the current mainline, not a long-lived fork of an older base. Recheck this relationship before future integration or merge decisions.

### Implemented in the current source tree

- **Native RC95LDR component layout:** CMake now builds distinct core, firmware, BIOS, UEFI, BCD, text UI, BGFX, filesystem, VENEER, and WINLOAD components. The native source tree has dependency-boundary checks intended to prevent accidental FreeLoader entry/interrupt/ARC dependencies and to keep the Btrfs provider independent.
- **BIOS bootstrap work:** native BIOS Stage 0/Stage 1 source paths exist, including i386 GAS and MSVC/MASM variants, EDD-based Stage 1 loading, protected-mode handoff components, and BIOS platform/startup/WINLOAD libraries. The build scripts include size checks and optional raw-image packaging paths. This is implementation progress, not a claim that every firmware/architecture image is packaged and boot-qualified.
- **UEFI platform work:** native UEFI discovery, Block I/O and volume handling, memory services, entry/services, video, native filesystem mounting, and WINLOAD orchestration are present as linkable components. UEFI has the most complete native filesystem/provider integration described below.
- **Filesystem providers:** read-only FAT32 and NTFS paths are present. The native Btrfs implementation includes bounded superblock/chunk/root/filesystem-tree parsing, default-subvolume file lookup, and read-only regular-file access for inline, regular, preallocated, and sparse-hole ranges. It is scoped to supported single-device layouts and fails closed on unsupported features. UEFI keeps the provider associated with the exact BCD-selected OS volume through WINLOAD; BIOS now has Btrfs mount/provider binding, BCD-selected-volume plumbing, a Btrfs WINLOAD transaction, and a startup dispatch option.
- **WINLOAD provider boundary:** the shared file open/read/close boundary can consume a scoped filesystem provider. UEFI and BIOS Btrfs paths use that boundary rather than introducing separate filesystem parsers inside WINLOAD. Btrfs capability attestation is tied to the active selected-volume provider, not merely to a platform flag.
- **BCD tooling:** `bcdboot` has been added to copy BIOS/UEFI boot files, resolve the destination partition identity, validate/create the offline BCD store, and add a Windows loader object. `bcdedit` currently provides validated, read-only enumeration of an offline BCD hive; it is not yet a general-purpose mutating editor.
- **Test infrastructure:** host regression targets cover BCD, discovery, BIOS/UEFI services, memory maps, handoff, filesystems, WINLOAD policy, and Btrfs parsing/provider behavior. The workflow defines GCC/Clang host-test jobs, a bounded Clang libFuzzer smoke test for the Btrfs superblock parser, and repository build/ISO jobs. The BGFX workflow separately builds and runs renderer, firmware-menu, and UEFI adapter tests.

### Explicitly incomplete / not yet qualified

- **Standalone replacement is not complete.** The branch still adds the FreeLoader build, and Setup's boot-store creation/detection/update paths still use `freeldr.ini`. RC95LDR ISO entries are conditional on final executable targets; the current top-level boot integration notes that the native subdirectories still provide libraries and boot-sector components rather than all final linked image targets.
- **BIOS Btrfs is not yet an end-to-end validated boot path.** The source contains the BCD-selected Btrfs transaction and built-in loader/kernel/SYSTEM-hive probes, but the Btrfs implementation notes still require a positive BIOS disk-image fixture and firmware boot validation. Do not equate the transaction code or mocked lifecycle tests with a successful BIOS Windows boot.
- **UEFI Btrfs is more integrated, but still not end-to-end qualified.** Exact-volume provider scope and WINLOAD file-boundary tests exist; BCD-selected boot-file loading and firmware CI validation remain outstanding.
- **Btrfs compatibility remains deliberately limited.** Compression, data-checksum verification, multi-device/RAID layouts, symlink traversal, and non-default subvolume selection remain unsupported. Writable Btrfs, repair, and formatting are out of scope for RC95LDR.
- **The full standalone gates remain open:** complete memory-map/allocator ownership and final descriptors; validated PE/kernel/HAL and boot-start-driver preparation; complete loader-block and architecture-specific kernel handoff; reliable pre-OS video-mode selection/fallback; complete firmware-neutral storage/filesystem coverage; Setup/BCD and recovery migration; packaged images; and BIOS/UEFI end-to-end qualification across supported architectures and devices.
- **CI status must be checked against the exact head SHA.** Workflow definitions and test registration are present in source, but this documentation update does not assert that the latest target-branch workflow runs are green.

### Immediate engineering priorities

1. Finish final BIOS and UEFI executable/image targets and make their packaging paths explicit for each supported architecture.
2. Add a positive BIOS Btrfs disk-image fixture, then run the BCD-selected BIOS Btrfs-to-WINLOAD transaction under firmware emulation.
3. Complete UEFI BCD-selected boot-file and firmware-level boot qualification, including direct-volume and WIM/ramdisk cases.
4. Close the remaining WINLOAD gates for boot-start driver ordering, loader-block contents, final memory descriptors, and deterministic kernel entry.
5. Complete Setup's remaining BCD migration: GPT identity mapping, BCD-backed installation selection in all Setup flows, fresh-store creation, UEFI deployment, and recovery/install qualification before changing the default boot route.
6. Capture CI results for the exact branch head and retain boot traces/artifacts for every firmware/architecture qualification run.

**Current assessment:** RC95LDR has progressed beyond a design-only proposal: substantial native BIOS/UEFI, BCD, filesystem-provider, WINLOAD, and host-test infrastructure is in the tree. It is still an integration and qualification project, not yet a proven standalone replacement for FreeLoader. Keep the legacy path available until the replacement gates above are demonstrated end to end.


### Setup native BCD OS-discovery checkpoint — 2026-11-29

Setup's existing BCD hive reader and `BcdEnumerateBootEntries` callback are now
connected to OS installation discovery. The Setup callback recognizes the
`BCD_NTOS_OPTIONS` signature, decodes the BCD `OSDevice` partition descriptor,
matches its MBR disk signature and byte offset against Setup's enumerated
partition geometry, combines that partition's device path with the BCD
volume-relative `SystemRoot`, validates the installation, and adds it to the
normal NTOS installation list. The matched mounted volume is retained on the
installation record. The BCD-backed record has an empty ARC path because BCD identifies partitions by identity rather than ARC syntax; this change does not yet convert it to a legacy ARC path or complete every downstream Setup boot-entry/write flow. Legacy FreeLoader/NTLDR ARC-path discovery remains intact.

This first Setup bridge intentionally accepts **MBR BCD partition identities
only**. Setup now retains the GPT disk GUID and projects validated GPT
partitions into a separate read-only `GptPartListHead` inventory with their
type GUID, unique partition GUID, partition number, and sector geometry.
These entries are deliberately excluded from the MBR primary/logical lists.
Basic Data, EFI System, and Windows Recovery partitions are associated with volumes only after
Setup opens that exact partition device and successfully queries its
MOUNTDEV device name. Duplicate volume-device names are rejected, and
unmounted or unsupported GPT partition types remain without a volume.
GPT BCD entries are still skipped pending exact disk-GUID plus
unique-partition-GUID discovery.

A CMake source-contract test, `rc95ldr_setup_bcd_os_discovery_contract`, guards
the BCD callback dispatch, identity decoding, MBR geometry match, SystemRoot
construction, and volume association. This is not yet a runtime disk-fixture
test or proof that every Setup UI/install path consumes BCD-backed records.



#### Completed sub-step: retain GPT extended layouts — 2026-11-29

Setup's disk inventory now issues `IOCTL_DISK_GET_DRIVE_LAYOUT_EX` for disks
identified by their protective MBR as GPT. It grows the output buffer on
`STATUS_BUFFER_TOO_SMALL`, verifies that the returned
`PartitionStyle` is actually GPT, and retains the complete
`DRIVE_LAYOUT_INFORMATION_EX` in `DISKENTRY::LayoutBufferEx`. The buffer is
released with the disk entry. The legacy MBR `LayoutBuffer` and
`IOCTL_DISK_GET_DRIVE_LAYOUT` path are unchanged.

The validated disk GUID is copied to `DISKENTRY::GptDiskId` with an explicit
validity flag; zero GUIDs are marked unusable for identity matching. Valid
partitions are projected into a separate `GptPartListHead` list of
`PARTENTRY` records, preserving the partition type GUID, unique partition
GUID, on-disk partition number, byte-derived sector geometry, and device name.
Zero GUIDs, duplicate unique partition GUIDs, invalid geometry, and
out-of-range entries are skipped. Eligible Basic Data, EFI System, and
Windows Recovery entries may retain a queried real volume association; no
synthetic volume name is created. GPT records are not inserted into the MBR
primary/logical lists.

The MBR mutation boundary is explicit: GPT entries are rejected by active
partition selection, partition creation/deletion, MBR type updates, MBR layout
serialization, and MBR MountedDevices signature writes. The existing MBR
primary/logical lists and layout path remain separate. GPT MountedDevices identity encoding and GPT BCD installation discovery
remain incomplete. The MBR signature lookup still skips entries without an
MBR layout. The source-contract test covers layout retrieval, GUID retention,
read-only inventory projection, cleanup, and the MBR mutation guards.

This sub-step has not been validated by a full ReactOS build, a live storage
driver, or a GPT disk-image runtime fixture.

### GPT-aware Setup partition inventory — next integration boundary

The BCD decoder already understands GPT partition identities, but Setup cannot
yet resolve them. This is not only an OS-discovery limitation: the current
`AddDiskToList()` path detects a protective MBR/GPT disk and returns before
loading its partition layout. Consequently, GPT disks have no Setup
`PARTENTRY` objects or mounted `VOLENTRY` associations for the BCD callback
to match.

The next implementation must be staged as follows:

1. Retain a `DRIVE_LAYOUT_INFORMATION_EX` inventory for GPT disks, queried
   with `IOCTL_DISK_GET_DRIVE_LAYOUT_EX`; keep the existing MBR layout path
   and write/update behavior unchanged.
2. Extend Setup's disk/partition records with GPT disk GUID, partition type
   GUID, and unique partition GUID. The disk GUID is now retained in
   `DISKENTRY::GptDiskId`; populate per-partition identity from the validated
   layout while preserving the on-disk partition number and byte geometry.
   **Completed (source implementation):** `PARTENTRY` retains the GPT type
   and unique GUIDs in the separate inventory.
3. **Completed (source implementation):** create a separate read-only GPT
   partition inventory for existing partitions, excluding invalid/unused
   entries and keeping GPT records out of MBR primary/logical lists and all
   MBR mutation paths. Runtime disk-image qualification remains outstanding.
4. Associate mountable GPT data partitions with their actual volume device
   objects and retain those volume associations for OS discovery. Do not
   synthesize a volume or infer a partition from its ordinal alone.
5. Implemented at source level: BCD discovery matches both GPT disk GUID and
   unique partition GUID exactly, requires a unique match and an associated
   volume, then uses the same SystemRoot validation and installation-list
   insertion path used by MBR entries. Runtime qualification remains open.
6. Add disk-image fixtures covering duplicate/missing GUIDs, multiple disks,
   non-512-byte sectors, unmounted partitions, ESP/application-device versus
   OS-device separation, and malformed GPT layouts. Ambiguous or unsupported
   identities must remain fail-closed.

GPT BCD source discovery is now implemented, but must not be treated as
runtime-qualified until the disk-image fixtures and storage-stack tests below
pass. The existing MBR BCD discovery path and legacy ARC discovery are
unaffected. This checkpoint is not a claim that GPT boot deployment is complete.


#### GPT partition-to-volume association — 2026-11-29

Setup now attempts volume association for GPT Basic Data, EFI System, and
Windows Recovery partitions while projecting the validated GPT layout. It creates a normal
VOLENTRY, opens the partition's NT device path (\\Device\\HarddiskN\\PartitionN),
and uses IOCTL_MOUNTDEV_QUERY_DEVICE_NAME through InitVolumeDeviceName() to
obtain the actual volume device name. A failed open/query leaves
PARTENTRY::Volume null; Setup does not synthesize a volume name. If the
queried volume device name is already associated with a different volume
record, the new association is rejected as ambiguous.

Successful associations are mounted through the existing volume helper with
PARTITION_ENTRY_UNUSED, deliberately avoiding MBR FAT partition-type
heuristics. The resulting filesystem/format state is retained on the normal
volume record, and GPT volumes receive drive letters after existing MBR
primary and logical volumes. Microsoft Reserved and other non-filesystem GPT
partition types are not treated as volumes. GPT records remain confined to
GptPartListHead; no MBR layout, active-flag, or partition-writing path is
changed.

The source-contract test now checks the GPT volume-association path, unique
volume-device-name check, GPT-safe mount call, and drive-letter enumeration.
This is source-level coverage only: a full build, live GPT storage-stack
test, and disk-image fixture are still required. GPT BCD discovery now uses
both valid GUIDs as an exact pair and requires a unique partition match with
a successfully associated volume.


#### Exact GPT BCD identity matching — 2026-11-29

Setup's native BCD OS-device resolver now accepts both supported partition
encodings. The MBR path remains the existing disk-signature plus byte-offset
lookup. The GPT path requires all of the following:

- The decoded BCD disk GUID is nonzero and exactly equals a valid
  `DISKENTRY::GptDiskId` on a disk whose style is GPT.
- The decoded BCD unique partition GUID is nonzero and exactly equals
  `PARTENTRY::GptPartitionId` within that same disk's GPT inventory.
- Exactly one partition matches the complete disk-GUID + partition-GUID pair.
  Duplicate exact pairs across disks/partitions are rejected as ambiguous.
- The matched partition has a successfully associated real volume. No
  partition-number, disk-order, offset, label, or geometry fallback is used.

Only after this identity resolution succeeds does discovery build the
SystemRoot NT path, validate the installation, and add it to Setup's OS list.
The source-contract test checks both GUID comparisons, GPT disk-style and
validity guards, duplicate rejection, volume requirement, and the unchanged
MBR dispatch. Full build and runtime GPT image qualification remain pending.
