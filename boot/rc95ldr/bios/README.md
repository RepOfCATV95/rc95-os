# RC95LDR native BIOS startup

The native BIOS frontend is an RC95LDR-owned platform adapter. It does not
include or call FreeLoader, ARC, `Int386`, or the legacy relocator.

## Entry contract

The native loader-facing assembly symbol is `Rc95LdrBiosI386Entry`. Its
register protocol is deliberately small and independent of FreeLoader:

- `EAX = RC95LDR_BIOS_ENTRY_MAGIC` (`0x52353942`);
- `EBX =` flat pointer to a fully initialized, caller-owned
  `RC95LDR_BIOS_STARTUP` descriptor.

The entry requires 32-bit protected mode (`CR0.PE=1`, `CR0.PG=0`), A20 on,
identity-mapped image/data, `CS=0x08`, and a flat writable data selector at
`0x10`. It disables interrupts, establishes RC95LDR's private 512 KiB startup
stack, and calls `Rc95LdrBiosEntryMain`; that bridge calls
`Rc95LdrPrepareNativePlatform`. The original stack is restored and
the `RC95LDR_STATUS` is returned in EAX if the coordinator returns. The
startup image must be linked/loaded at addresses valid under the identity map.

The current Stage-0 packager contract is 512-byte logical sectors only; larger sector sizes are rejected because this real-mode loader uses 512-byte EDD transfer arithmetic and the conventional BIOS boot-sector layout. The packager tests cover the B95S/B95I separation, maximum 32-KiB Stage-1 extent, CS=0 entry bounds, and rejection of larger sector sizes. Source-contract tests cover EDD probing, LBA 1/LBA 2 DAP setup, header validation, CRC-32, and the far transfer. These source tests do not replace assembling the sector or executing it in an emulator.\n\nThe disk-reading Stage 0 is `arch/i386/stage0.S`. It preserves the BIOS
boot drive, checks INT 13h extensions with AH=41h, reads B95S from LBA 1 and
Stage 1 from LBA 2 with AH=42h/DAP, validates the B95S fields and the exact
Stage-1 CRC-32, then far-jumps to the declared `CS=0` entry. It rejects a
missing EDD interface or malformed header; there is intentionally no CHS
fallback. The Stage-0 object is kept separate from the protected-mode loader
libraries. The flat boot-sector binary supplied to `mkrc95biosimage.py` must
be produced from this source by the boot-sector build/link step.

The subsequent real-mode transition stage is `Rc95LdrBiosStageRealModeEntry` in
`arch/i386/stage.S`. It accepts `DS:SI` pointing to a packed
`RC95LDR_BIOS_STAGE_HANDOFF` and `DL` containing the BIOS boot drive. It
checks the handoff signature/version, switches VGA text output to 80x50,
enables and verifies A20, loads its private flat GDT, and enters 32-bit protected mode
with paging left disabled. It then calls `Rc95LdrBiosStageMain` with the boot
drive, startup descriptor address, and RC95LDR-owned platform provider. The
packed handoff is 16 bytes: signature/version, startup-descriptor pointer,
provider pointer, and protected-mode stack top.

## El Torito CD bootstrap status

The no-emulation CD Stage-0 source is `arch/i386/stage0_cd.S` (with a
parallel GAS implementation under `arch/i386/gas/`). BIOS loads the complete
Stage-0, padded B95S slot, and resident Stage-1 prefix. Stage 0 validates the
resident image and transfers to Stage 1; Stage 1 loads the B95I manifest and
protected-mode payload and constructs the checked B95H handoff.

The ISO uses `-boot-load-size 68`, loading the complete resident Stage-0,
B95S slot, and Stage-1 prefix. Stage-1 queries the El Torito boot-image RBA,
then reads the 2048-byte-block B95I manifest and payload extents relative to
that image. The separate raw-disk image continues to use 512-byte sectors.
Stage-1 validates the loaded extents and creates the B95H handoff before
entering the protected-mode coordinator. The BIOS CD path then opens
`sources/boot.wim`, selects its validated WIM boot index (or the legacy
`RC95-OS` image when no boot index is declared), and keeps its WIM
provider alive through WINLOAD. Emulator and firmware boot validation are
still required.

`Rc95LdrBiosStageMain` validates the provider, asks it to populate the BIOS
service state and every required WINLOAD callback, and validates the callback
set. On i386 it then calls `Rc95LdrBiosInvokeNativeEntry`, an assembly bridge
that places `RC95LDR_BIOS_ENTRY_MAGIC` in EAX and the startup descriptor in EBX
before entering `Rc95LdrBiosI386Entry`. Thus the real-mode stage and a future
standalone BIOS WINLOAD image converge on the same checked register ABI; the
stage no longer bypasses that ABI with a direct C coordinator call. The
non-i386 build returns `Rc95LdrUnsupported`. No FreeLoader entry, ARC adapter,
`Int386`, or relocator is used.

`Rc95LdrPrepareNativePlatform` is the first C-level BIOS startup coordinator.
It is entered by the native i386 startup/loader stage after establishing:

- flat 32-bit protected mode, with paging disabled and identity-mapped memory;
- A20 enabled;
- `CS=0x08`, `DS/ES/SS=0x10`;
- a valid writable stack and a C runtime environment;
- caller-owned `RC95LDR_BIOS_STARTUP`, BIOS service state, and firmware-neutral
  `RC95LDR_WINLOAD_PLATFORM` storage.

The entry descriptor and all callback-owned storage remain valid through the
WINLOAD call. `Context` is the caller's adapter context. The platform callbacks
own file access, physical allocation, allocation attestation, native module
mapping, SYSTEM-hive loading, loader-block storage, and final handoff.

The i386 first-stage coordinator establishes the private gateway before it
enters `Rc95LdrBiosI386Entry`: after the real-mode stage has loaded the image
and switched to flat protected mode, `Rc95LdrBiosStageMain` invokes
`Rc95LdrBiosPrepareNativePlatform`. That operation commits reservations for
physical `0x5000..0x7fff` plus the provider's separate EDD scratch range,
copies the position-independent gateway image to `0x5000`, and replaces the
rejecting interrupt callback with the real-mode thunk. Only after this succeeds
does the stage enter the native startup ABI. Consequently E820 collection,
EDD probing, display services, and later BIOS disk I/O all run through an
already-installed RC95LDR gateway; gateway installation is not deferred until
WINLOAD startup. The gateway owns `0x5000..0x5fff`, the register packet is at
`0x6000`, and the provider's scratch range is `0x10000..0x1ffff`, separate
from the Stage-1 execution window and below 1 MiB.

Stage 0 uses firmware INT 13h EDD directly only for the two bootstrap reads.
It does not call the protected-mode thunk before the CPU and stack are in the
gateway's required flat protected-mode environment. Stage 1 then owns the
real-mode-to-protected-mode transition and startup-provider handoff.

## Startup sequence

1. Validate the startup ABI and the supplied BIOS/platform service tables.
2. Reserve the gateway and scratch low-memory ranges.
3. Install the RC95LDR i386 real-mode interrupt gateway.
4. Collect and normalize the E820 memory map.
5. Probe the boot drive using INT 13h EDD and expose an RC95LDR block device.
6. Switch the display to 80x50 VGA text mode immediately at real-mode takeover
   (INT 10h mode 3 plus the 8x8 font), hide the cursor during initialization,
   then reassert 80x50 through the installed BIOS gateway and initialize the
   text UI (INT 10h/16h).
7. Call `Rc95LdrBiosWinloadEntry`, which enters the shared
   `Rc95LdrWinloadStart` and `Rc95LdrLoadAndBootWindows` policy path.
8. The caller's `BuildNativePreparation` platform callback supplies the
   resident SYSTEM hive, kernel/HAL/boot-driver module records, metadata,
   allocation ledger, memory reservations, and final loader-block storage.
   The shared cold-boot path validates those records and calls
   `Rc95LdrPrepareNativeLoaderBlock` (the native loader-block preparation
   implementation exposed by `nativeprepare.c`).
9. The shared loader validates the handoff and invokes the BIOS platform's
   non-returning `ExitFirmwareAndHandoff` callback.

The BIOS adapter does not duplicate BCD, filesystem, PE, loader-block, or
kernel-handoff policy. `Rc95LdrBiosInitializeNativeServices` supplies the
identity-mapped low-memory mapping callbacks and configures the BIOS EDD
scratch area; its interrupt callback is a rejecting stub that is replaced by
the private gateway during startup. `Rc95LdrBiosInitializeMemoryAllocator`
and `Rc95LdrBiosInstallMemoryCallbacks` provide a first-fit E820 allocator,
identity-mapped allocation results, release tracking, extent attestation, and
memory-map projection. It allocates only available ranges above 1 MiB, honors
all current reservations and live allocations, and limits allocations to the
i386 4 GiB address space. A provider may embed the allocator in its shared
platform context whose first member is `RC95LDR_BIOS_MEMORY_ALLOCATOR`; set
`Platform.Context` to that wrapper before calling
`Rc95LdrBiosInstallMemoryCallbacks`, then have the file callbacks reach the
provider-specific context in the wrapper. The memory helper preserves a
pre-populated shared `Platform.Context`.

A native `BuildPlatform` provider should initialize `BiosServices` with
`Rc95LdrBiosInitializeNativeServices(BootDrive)`, point the startup descriptor
at persistent reservation/E820 buffers, initialize its allocator with
`Rc95LdrBiosInitializeMemoryAllocator`, and install the four memory callbacks
with `Rc95LdrBiosInstallMemoryCallbacks`. It must then add its own file-open,
read, close, native-preparation, release, boot-request, and final-handoff
callbacks using that shared context. All provider storage must outlive the
WINLOAD transaction. Before installing the allocator, the provider must also
reserve the loaded BIOS-stage image, the RC95LDR image, its own context and
allocator storage, the protected-mode stack, the handoff descriptor, and the
startup/provider descriptors. The real-mode stage image must be linked at its
physical load address below 1 MiB, entered with `CS=0`, and kept outside
`0x5000..0x7fff` (gateway/packet) and `0x10000..0x1ffff` (EDD scratch). The BIOS boot-device and E820 objects are available to
the caller's request/platform callbacks through the supplied startup context.

## EDD image manifest and BIOS disk discovery

`rc95ldrbiosdisk.h` defines the RC95LDR BIOS image manifest consumed by
`Rc95LdrBiosLoadManifestImage`. The manifest is a packed 536-byte structure
(version 1) stored at a caller-selected LBA. It contains up to 16 independent
segments. Each segment specifies a starting LBA, a sector-aligned byte length,
a physical load address, a CRC-32 (IEEE) of the loaded bytes, and zero flags.
The entry address must fall inside one loaded segment. The loader rejects
out-of-disk extents, overlapping source or destination segments, addresses
below 1 MiB or above the i386 physical address space, nonzero reserved flags,
and destination ranges overlapping the supplied memory-reservation set.
Segments are loaded through INT 13h extensions using the RC95LDR BIOS gateway.
The caller must reserve the manifest/stage/loader/provider/stack and BIOS
gateway scratch regions before invoking it; the manifest itself is not a
replacement for the runtime `RC95LDR_BIOS_STAGE_HANDOFF`.

The BIOS disk discovery adapter uses the same EDD block-device implementation
as startup. It parses and bounds-checks MBR primary partitions, follows a
bounded EBR chain for logical partitions, detects protective MBRs and validates
GPT header/entry CRCs, and identifies FAT32 and NTFS boot sectors. It preserves
MBR disk signatures and GPT disk/partition GUIDs in
`RC95LDR_PARTITION_INFO`. FAT32 partitions can be mounted through
`Rc95LdrBiosMountFat32`; NTFS partitions can be mounted read-only through
`Rc95LdrBiosMountNtfs` for geometry/MFT bootstrap. The discovery context,
scratch buffer, block context, and embedded block-device adapter must remain
alive for the lifetime of mounted volumes.

The loader-side EDD services execute after the private gateway is available
in flat protected mode; Stage 0's direct EDD calls are limited to B95S and
Stage-1 bootstrap loading. The BCD discovery transaction is implemented for
FAT32 BCD stores; NTFS-resident BCD lookup and the provider's required
Windows-file validation callback remain integration work. The Stage-0 source
and object target do not by themselves prove a bootable disk image: a flat
512-byte boot-sector binary, end-to-end packaging, and BIOS/QEMU execution
still need verification.

## BCD-to-Windows discovery transaction

`Rc95LdrDiscoverBiosWindows` now connects the BIOS EDD partition and
filesystem adapters to the shared BCD candidate policy. It enumerates the
boot disk, visits each detected FAT32 system/boot partition, and probes the
firmware-appropriate BCD paths:

- GPT: `\\EFI\\Microsoft\\Boot\\BCD`, then `\\Boot\\BCD`.
- MBR: `\\Boot\\BCD`, then `\\EFI\\Microsoft\\Boot\\BCD`.

For each valid hive it walks Boot Manager Default/DisplayOrder, decodes
partition device payloads, resolves MBR disk-signature/byte-offset or GPT
disk/partition GUID identities against the enumerated disk, removes unusable
entries, and applies the common default-then-display-order selection policy.
It then mounts the selected `osdevice` as NTFS and validates the Windows
installation. A provider may override validation; otherwise the transaction calls
`Rc95LdrBiosValidateWindowsVolume` using an
`RC95LDR_BIOS_NTFS_VALIDATION_CONTEXT` passed as `Ops.Context`. The built-in
validator reads the BCD-selected loader, `SystemRoot\\system32\\ntoskrnl.exe`,
and `SystemRoot\\system32\\config\\SYSTEM`; it checks PE signatures for
the loader/kernel and the `regf` base-block signature plus minimum hive size.
A platform may still provide an override when it needs stronger policy or
additional checks. A successful NTFS geometry mount alone is never accepted.

On success the NTFS volume remains mounted and caller-owned. The caller must
keep the discovery context, embedded block device, disk/service tables, and
scratch storage alive until `Rc95LdrBiosUnmountNtfs` is called. The returned
`BcdPartitionIndex` identifies the FAT32 partition from which the successful
BCD hive was read; `Installation.PartitionIndex` and
`Installation.OsPartitionIndex` identify the BCD-resolved boot and OS
partitions. The candidate and hive buffers remain caller-owned.

The current transaction reads BCD from FAT32 volumes; NTFS-resident BCD lookup
is not yet implemented. The first native NTFS file reader is deliberately
read-only and bounded: it resolves path components by scanning the MFT, reads
resident or single-extent unnamed data streams, and rejects sparse, compressed,
encrypted, multi-extent/attribute-list file streams rather than guessing.
Directory lookup currently uses MFT scanning rather than traversing the
available `$I30` index-allocation tree, so large volumes may be slow. The
built-in validator is therefore a concrete baseline and not a claim of full
NTFS 3.x compatibility or full registry-hive integrity validation.

## Interactive BIOS BCD candidate selection

The native BIOS startup descriptor (ABI version 6) supports an optional
interactive boot menu through `FirmwareMenuOps`. When this pointer is non-NULL,
the coordinator passes its startup context into the selected NTFS or Btrfs
transaction. The caller may also provide `FirmwareMenuTitle` and
`FirmwareMenuItems`; custom item strings must follow the filtered BCD candidate
order and provide at least one string per candidate. If item strings are
omitted, the loader uses generic `Windows Boot Entry N` labels. The firmware
menu operations may be caller-provided or left empty for the native BIOS
adapter to bind.

Selection occurs after a BCD hive has been loaded and its Windows candidates
have been filtered, but before an OS volume is mounted. The callback receives
that live hive and the exact filtered candidate array. The returned pointer is
validated against the array, and discovery resolves and mounts only that
candidate's `osdevice`. Its loader path, system root, boot options and
`graphicsmodedisabled` value then flow into the same filesystem provider and
WINLOAD transaction. A failed explicit selection is reported; the loader does
not silently substitute another entry or another BCD store. If
`FirmwareMenuOps` is NULL, the existing automatic default/display-order
selection behavior is unchanged.

The menu is opt-in. A partially specified menu configuration is rejected.
The caller must keep the startup descriptor, menu operations, optional item
strings, and all referenced callback contexts alive for the complete boot
transaction. The menu uses the existing BIOS VBE/text fallback path and adds no
heap allocation.

## Scope and validation

The BIOS thunk and `Rc95LdrPrepareNativePlatform` native implementation are
built for i386. Non-i386 host builds retain the API but return
`Rc95LdrUnsupported` for native startup; the injected interrupt implementation
continues to support host-side BIOS service tests.

The BIOS stage transition, protected-mode callback bootstrap, and EAX/EBX
native-entry bridge remain available for callers that already have a populated
16-byte `RC95LDR_BIOS_STAGE_HANDOFF`. The standalone i386 Stage-1 disk path is
separate: Stage 0 loads B95S Stage 1, Stage 1 reads B95I with EDD 3.0 flat
address packets, constructs the 32-byte B95H handoff, and enters
`Rc95LdrBiosStage1Main`. That entry validates the loaded manifest and segment
CRCs before dispatching to the same protected-mode Stage coordinator. The
Stage-1 disk path has parallel GNU/GAS and MSVC/MASM i386
implementations. The MASM binary is assembled through the repository's
16-bit `add_asm16_bin` path, flattened at physical `0x8000`, and checked
against the same 32-KiB Stage-0 window. The COFF flattener now computes output
bases for all emitted code sections before applying relocations, applies
the i386 DIR16/REL16/DIR32/DIR32NB/REL32 formulas, and preserves COFF section
alignment in the flat image. This lets real-mode and protected-mode MASM
segments reference one another without relying on section-table order alone.
The BIOS branch now includes a concrete i386 `BuildPlatform` implementation
in `platform_provider.c`. `Rc95LdrBiosInitializeNativeProvider` binds
caller-owned E820 storage and a required configuration callback;
`Rc95LdrBiosInitializePlatformProvider` creates the version-2 stage provider.
At stage entry, `Rc95LdrBiosBuildPlatform` initializes the native BIOS
service table for the preserved boot drive, initializes persistent memory
reservations and the E820 buffer, initializes the first-fit physical allocator,
and installs its allocation, free, extent-attestation and memory-map callbacks.
It then invokes the configuration hook to bind the filesystem file callbacks,
boot-request builder/releaser, native preparation/release and final handoff.
The hook must leave `Platform.Context` pointing at the provider context; that
context begins with the allocator so the installed memory callbacks and
provider-specific callbacks share one stable context. The release hook clears
the allocator ledger after the stage transaction unwinds.

This is a concrete platform bootstrap and memory-services provider, not a
complete machine-specific OS boot policy. The typed
`RC95LDR_BIOS_NATIVE_STARTUP_CONFIG` and
`Rc95LdrBiosConfigureNativeStartup` binder now wire the existing NTFS or
Btrfs boot transaction, boot-request callbacks, RC95 native provider, menu
configuration, and complete WINLOAD platform template into the startup
descriptor. Exactly one of NTFS or Btrfs must be configured for the hard-disk
route. The binder preserves the provider-owned allocator callbacks and their
shared context while copying the remaining WINLOAD operations. The platform
template callbacks receive the provider context; applications with additional
state can embed `RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT` as the first member of
a larger provider-owned object.

The remaining callbacks are intentionally explicit: the repository does not
yet define a universal source for the selected OS's SYSTEM hive/module
preparation, loader-block construction and final BIOS kernel transfer. Those
are policy- and target-specific and must be implemented by the supplied
WINLOAD template and boot-request callbacks. The i386 implementation
is deliberately unavailable on AMD64: AMD64 BIOS requires a separate
long-mode interrupt bridge and must not inherit the i386 real-mode gateway.
A configurable `rc95ldr_bios_disk_image` CMake target now connects the selected
Stage-0 binary, Stage-1 binary and `mkrc95biosimage.py`. It is enabled when the `rc95ldr_bios` payload target exists (i386, GNU ld; addresses are read from its link) or when
the flat protected payload and its physical entry/startup/provider/stack
addresses are supplied through the `RC95LDR_BIOS_IMAGE_*` cache variables.
This is intentional: CMake cannot infer physical addresses from the static
libraries. `RC95LDR_BIOS_IMAGE_EXTRA_SEGMENTS` accepts additional
semicolon-separated `LOAD_ADDRESS:FILE` payload extents. The target validates
and emits the raw disk image; it does not link the protected payload itself.
End-to-end firmware boot validation remains outstanding.
BIOS EDD is required; no CHS fallback is silently substituted.


## BIOS bootstrap header and EDD manifest v1

The image has two deliberately separate metadata contracts:

- **B95S** is the 32-byte low-memory Stage-1 bootstrap header. Stage 0 reads
  this header directly from LBA 1 and uses it to load and verify Stage 1.
  `Rc95LdrBiosLoadManifestImage` never parses B95S.
- **B95I** is the existing 536-byte high-memory payload manifest. The
  protected-mode RC95LDR loader consumes B95I after the private BIOS gateway
  and protected-mode runtime are available. Its load-address restriction
  remains unchanged: every B95I segment must load at or above 1 MiB.

The image layout produced by `tools/mkrc95biosimage.py` is:

| LBA | Contents |
| --- | --- |
| 0 | Stage-0 BIOS boot sector |
| 1 | 32-byte B95S header, padded to one logical sector |
| 2.. | Stage-1 real-mode image, sector padded |
| following | B95I manifest, padded to whole sectors |
| following | B95I payload extents, each sector-aligned and contiguous |

B95S is packed little-endian as `Signature` (B95S), `Version` (1),
`HeaderSize` (32), `LoadAddress`, exact `ImageLength`,
`EntryOffset`, IEEE CRC-32, zero `Flags`, and zero `Reserved`.
The CRC covers exactly `ImageLength` bytes, excluding sector padding.
Stage 0 must reject unknown versions, incorrect sizes, nonzero reserved
fields, zero/overflowing lengths, an entry offset outside the image, an
image outside the CS=0 Stage-1 address window, and any overlap with its own stack,
scratch, or boot-sector reservations. It must also compare the destination
end against the conventional-memory limit reported by INT 12h; the packager's
0xA0000 ceiling is only a static upper bound, not a substitute for that
runtime check. The default load address is 0x8000. Because the existing transition stage enters with CS=0 and a 16-bit IP, the current Stage-1 image and its entry must fit below physical 0x10000; the packager enforces this narrower execution window. Stage 0 must still check the actual destination against the boot environment's reserved ranges.

B95I retains its original 24-byte header and 16 fixed 32-byte segment records.
It contains `Signature` (B95I), `Version` (1), `HeaderSize` (536),
`SegmentCount`, zero `Flags`, and physical `ImageEntry`. Each record
contains `Lba`, page-aligned `ByteLength`, page-aligned `LoadAddress`,
IEEE CRC-32, and zero `Flags`. Unused records are all zero; each CRC covers
the complete 4-KiB-padded payload bytes. Page alignment lets the native stage
reserve every loaded extent without separate segments sharing a page.

Example (addresses are illustrative; use actual linked symbol addresses):

```text
python tools/mkrc95biosimage.py --boot-sector stage0.bin \
  --stage1 rc95ldr_bios_stage1.bin --output rc95bios.img \
  --entry 0x102000 --stage1-startup-address 0x100000 \
  --stage1-provider-address 0x101000 --stage1-stack-top 0x110000 \
  --stage1-entry-address 0x102000 \
  --segment 0x100000:rc95ldr-protected.bin
```

Both i386 GAS and MASM Stage-1 images are linked for physical `0x8000`
with entry offset zero; the packager rejects alternate load/entry offsets. It requires exactly
one B95C block and patches the startup/provider/stack/Stage1Main addresses
plus the derived B95I LBA before computing the B95S CRC. It rejects invalid
boot-sector signatures, empty images, overlapping physical destinations,
non-page-aligned or low B95I destinations, 32-bit LBA/address overflow, and
entry/startup/provider/stack addresses outside the payload segments. B95I is
placed immediately after the complete sector-padded Stage-1 extent.

**Boot-image verification:** the GAS and MASM Stage-1 binaries and the
GAS Stage-0 binary are built as separate flat images. The packager's structural checks and the Stage-1
assembly compile/size check do not prove a successful firmware boot; the
combined BIOS image still needs QEMU/real-firmware execution and a validated
protected-payload link map. The protected-mode
`Rc95LdrBiosLoadManifestImage` remains a separate runtime disk API and is
not the real-mode Stage-1 loader.

## AMD64 BIOS execution contract

The AMD64 frontend shares the BIOS EDD disk, partition, filesystem, BCD,
WINLOAD, allocator, and manifest code with i386. Its native entry is
`Rc95LdrBiosAmd64Entry` in `arch/amd64/entry.S`: RCX carries the startup
descriptor and EDX carries `RC95LDR_BIOS_ENTRY_MAGIC`. The bridge validates
long-mode execution, switches to a private aligned stack with Windows x64
shadow space, and calls the same `Rc95LdrBiosEntryMain` coordinator.

This is deliberately **not** described as a BIOS real-mode gateway. Legacy
BIOS interrupts cannot be invoked directly from 64-bit long mode. The AMD64
provider supplies `InvokeInterrupt` through the dedicated long-mode-preserving
transition bridge (reserved low-memory workspace, RT64 transition image, BIOS
island, call adapter), accepts a call only after the image proves the caller's
complete CPU context was restored, and rejects environments it cannot restore
exactly (PCID/VMX/CET, CR3 >= 4 GiB, ...). See `AMD64-BIOS-BRIDGE.md` for the
contract, limitations and validation (host model plus a qemu/SeaBIOS harness).
The AMD64 loader must attach an `RC95LDR_BIOS_AMD64_BRIDGE` to the provider
context before `BuildPlatform`.
The i386 protected-mode-to-real-mode thunk remains separate and is never
selected by AMD64 code.

The AMD64 allocator is architecture-width-aware through `uintptr_t`, while
the legacy BIOS EDD packet and scratch memory remain below 1 MiB. The current
allocator's 4-GiB physical allocation ceiling remains intentional until the
AMD64 provider supplies a tested high-memory mapping/copy strategy. This
long-mode entry is a protected startup ABI, not an independently bootable
BIOS disk image by itself: the real-mode first-stage loader that reaches it is
the AMD64 build of Stage 1 (see "AMD64 Stage 1: protected mode to long mode"
below), and the provider-owned BIOS transition runs through the RT64 image the
platform library embeds under both GNU and MSVC.


## El Torito / ISO9660 boot support

The native CD path is separate from the hard-disk B95S layout. The El Torito
no-emulation boot image is loaded by firmware at physical 0x7C00 (load segment
0x07C0). Its image layout is:

- offset 0: 512-byte stage0_cd.S boot sector;
- offset 512: B95S Stage-1 header;
- offset 1024: Stage-1 image, linked for physical 0x8000.

The CD Stage 0 normalizes CS to zero, validates the in-memory B95S header and
Stage-1 CRC, and jumps to the already-loaded Stage 1. It does not assume that
the boot image is located at ISO LBA 0 and does not call FreeLoader. The ISO
builder must use El Torito no-emulation mode, load segment 0x07C0, and a load
count of 68 512-byte sectors. This loads the complete resident Stage-0, B95S
slot, and Stage-1 prefix. The B95I manifest starts at image-relative
2048-byte block 17, immediately after the initial-load region. The packager
rejects a resident prefix that does not fit in those 68 sectors and keeps the
manifest and protected payload after that prefix.

mkrc95biosimage.py can emit this combined image in addition to the normal
hard-disk image by passing both --cd-boot-sector and --cd-boot-image.
The CD boot sector is rc95ldr_bios_cd_stage0.bin; the conventional disk boot
sector is rc95ldr_bios_stage0.bin. The Stage-1 image must be linked at
0x8000 and fit in the remaining 32-KiB CS=0 window.

After Stage 1 establishes the protected-mode BIOS gateway, startup probes
INT 13h AH=4Bh/AL=01h, verifies the no-emulation media type, probes EDD
geometry, and mounts the ISO9660 filesystem. If a BIOS omits the El Torito
status function, a 2048-byte EDD device is still checked for a valid ISO
Primary Volume Descriptor. The BIOS frontend opens `sources/boot.wim`, selects
the validated WIM boot index (falling back to the unique `RC95-OS` image
only when the index is zero), and scopes its read-only file provider for WINLOAD.
The WIM and its page-allocator-backed buffers remain live until WINLOAD
returns.

The ISO9660 provider validates PVD/SVD descriptors, volume/block geometry,
recognizes ISO 9660:1999 version-2 Enhanced Volume Descriptors without using
an unsupported enhanced directory tree,
directory records and extent bounds. It prefers valid Joliet names, supports
ASCII paths, nested directories, ISO version suffixes, random-access reads,
and eight simultaneous file handles. Rock Ridge, non-ASCII Joliet path
components, multi-extent files and UDF are not implemented. ISO logical block
size must be 2048 bytes.

The BIOS image target stages this complete image as `loader/etfsboot.com` and
the ISO rules use it for the El Torito catalog with the 68-sector initial load.
The target remains conditional on a linked protected payload and its B95C
physical addresses; a QEMU/real-firmware boot has not yet been validated.

## Native BIOS PE module handoff

`Rc95LdrBiosLoadAndInvokeNativeModule` is the BIOS module-chain helper.
It opens a module through the active WINLOAD file provider, reads it into a
tracked page allocation, validates the PE machine/headers and image extent,
maps it with the shared PE mapper, constructs the versioned
`RC95LDR_MODULE_HANDOFF` descriptor, and transfers through an architecture-
specific trampoline. The i386 trampoline uses cdecl stack arguments; AMD64
uses the Windows x64 register ABI and reserves shadow space. No
integer-to-function-pointer cast is used in C.

The helper currently rejects PE images with unresolved imports; a module
must be import-free until a policy-controlled resolver is supplied. Both
the file buffer and mapped image are released if control returns, and every
allocation is checked by `ValidateAllocationExtent` before it is dereferenced.
The provider's version-2 `ReleasePlatform` callback is paired with every
attempted `BuildPlatform`, including partial failures, so partially acquired
startup resources can be unwound.

Providers should invoke the native module helper only after the BIOS gateway,
file provider, allocator and allocation-attestation callbacks are initialized.
The helper does not infer a module path or silently select VENEER; the
boot-policy provider must select the exact module required by the selected
filesystem and firmware route.

## Native BCD-selected NTFS startup

Protected-mode BIOS hard-disk startup now routes through
`Rc95LdrBiosStartWindowsFromNtfs()` in `ntfsboot.c`. The startup ABI is
version 3 and exposes `RC95LDR_BIOS_STARTUP.NtfsBoot`. The caller owns the
partition array, BCD candidate array, hive buffer, disk-discovery scratch,
Windows-file validation scratch/probe buffers, and NTFS provider workspace.
No heap allocation is hidden in this path.

The helper enumerates the boot disk, finds a FAT32 BCD store, resolves the
selected Windows loader and its `device`/`osdevice`, mounts that exact NTFS
partition, validates the selected loader/kernel/SYSTEM hive, binds
`Rc95LdrNtfsBindVolume()`, installs the generic file-provider scope, and
calls the shared BIOS WINLOAD entry. The build/release request callbacks
receive `RC95LDR_BIOS_NTFS_WINLOAD_CONTEXT`; its `CallerContext` retains the
original caller context while `SelectedInstallation` and `WindowsVolume`
identify the exact mounted OS installation.

Cleanup order is file-provider scope, NTFS filesystem adapter, then NTFS
volume. A successful WINLOAD handoff is non-returning; every returning failure
unwinds the resources acquired by this helper. The ISO9660/El Torito path
continues to use its own ISO provider scope.

The provider workspace size is geometry-dependent. Before entering native
startup, provision a caller-owned buffer large enough for
`Rc95LdrNtfsFileSystemWorkspaceSize()` for the selected volume geometry; the
helper checks the actual required size after mount and returns
`Rc95LdrBufferTooSmall` rather than overrunning an undersized buffer.


## Stage-1 disk-loader and handoff contract (B95C/B95H)

The BIOS disk path now has concrete i386 GAS and MASM Stage-1 loaders at
`arch/i386/gas/stage1.S` and `arch/i386/stage1.S`. CMake links it at physical `0x8000` and builds
`rc95ldr_bios_stage1_binary`; the generated image is checked against the
32-KiB conventional-memory window used by Stage 0. The loader:

1. Validates the embedded B95C version, size, startup/provider alignment,
   stack location and manifest LBA before using those fields. Before the
   protected-mode call it proves the Stage1Main entry and complete 16-KiB
   stack are contained in the loaded segments. The C verifier also rejects
   overlap between the startup descriptor, provider object and protected
   stack before it clears or calls any of them.
2. Requires INT 13h extensions version 3.0 or later and issues 24-byte
   EDD 3.0 flat-address DAP reads. The DAP is laid out as size/reserved, block count, offset/segment
   (`FFFF:FFFF` to select flat addressing), 64-bit starting LBA at byte offset
   8, and 64-bit flat buffer address at byte offset 16. Both fields are
   little-endian; this ordering is part of the Stage-1 disk ABI.
3. Reads the B95I manifest to physical `0x7000` (two 512-byte sectors for disk
   boot or one 2048-byte block for CD boot) and preflights every segment's
   32-bit bounds and pairwise disk/physical overlap. Before
   the first high-memory transfer, it enables A20 through INT 15h and port
   0x92, then verifies that `0000:0500` no longer aliases `FFFF:0510`.
   It loads payloads in chunks of at most 127 sectors to page-aligned
   addresses above 1 MiB.
4. Builds the 32-byte B95H object at `0x6f00`, enters flat 32-bit protected
   mode with the previously verified A20 line active, switches to the
   B95C-provided stack, and calls the
   B95C `Stage1MainEntry`.

The fixed low-memory layout is reserved by the BIOS reservation
range `0x5000..0x8000`: the temporary stack is at `0x6e00`, B95H at
`0x6f00`, the aligned EDD packet at `0x6f40`, and the B95I manifest at
`0x7000`. The Stage-1 path additionally reserves its complete 32-KiB
execution window, `0x8000..0x10000`, after entering protected mode. Payload
reads reject
non-32-bit LBA/physical fields, unaligned or empty segments, addresses below
1 MiB, arithmetic overflow, failed EDD reads, and short block transfers.

**B95S**, **B95I**, **B95C**, and **B95H** remain distinct contracts:

- B95S is the Stage-0 header and CRC for the low-memory Stage-1 image.
- B95I is the 536-byte manifest and payload segment/CRC table.
- B95C is the 32-byte configuration embedded in Stage 1:
  startup descriptor, provider, 16-KiB protected stack top, Stage1Main entry,
  32-bit manifest LBA, and sector shift (9 for disk, 11 for CD).
- B95H is the 32-byte runtime handoff: boot drive, startup/provider pointers,
  stack top, and manifest LBA.

The image packager requires exactly one B95C block and patches it after
calculating the B95I LBA. It requires
`--stage1-startup-address`, `--stage1-provider-address`,
`--stage1-stack-top`, and `--stage1-entry-address`. The entry address must
match `--entry`; all supplied addresses must lie within B95I payload
segments, and the complete 16-KiB stack must fit inside one segment. B95S
CRC is computed over the patched Stage-1 bytes.

`Rc95LdrBiosStage1Main` validates B95H, then checks the in-memory manifest
at `0x7000`, segment bounds, pairwise disk/memory overlap, unused records,
the B95I entry, StageMain location, startup/provider extents, stack extent,
and each loaded segment's CRC-32/IEEE before calling
`Rc95LdrBiosStageMain`. The Stage-1 coordinator then enables the BIOS gateway,
collects E820, requires each payload extent to reside wholly in usable RAM,
and reserves all B95I extents before entering WINLOAD's page allocator.

**Remaining limitations:** both GNU/GAS and MSVC/MASM Stage-1 sources
(i386, and the AMD64 long-mode variant below) are present and wired into their
respective build paths. The MASM path still requires compilation by the real
ML/ML64 toolchain in CI; it has been assembled and booted here only with UASM,
a MASM-compatible assembler. The i386 MASM source additionally references a
label of the 16-bit segment from its 32-bit tail (`[Stage1Config + 20]`),
which UASM rejects with A2089 unless the operand is register based; that
pre-existing i386 line is untouched, the AMD64 variant avoids the construct.
Stage 1 requires a BIOS that accepts the 24-byte EDD flat-address packet; it
does not provide a CHS or bounce-buffer fallback. Payload CRC checks are
performed by `Rc95LdrBiosStage1Main` after the protected-mode entry has been
reached, but before StageMain/provider dispatch; the assembly loader does not
yet independently CRC-check all segments before entering that function.
The configurable `rc95ldr_bios_disk_image` target wires Stage 0, Stage 1 and
the packager when the protected payload and all B95C physical addresses are
provided as CMake cache inputs. It does not produce or link that protected
payload automatically. SeaBIOS does not honour the EDD 3.0 flat 64-bit
buffer address, so the EDD loads cannot be exercised under QEMU/SeaBIOS (the
unmodified i386 Stage 1 stops at its manifest check there too); the AMD64
QEMU test (`tests/emulator/amd64_stage1`) therefore loads Stage 1 and B95I
with INT 13h and runs everything from `AllSegmentsLoaded` onward unchanged.
No physical-firmware boot test has been run.

## AMD64 Stage 1: protected mode to long mode

For `ARCH=amd64` the same Stage-1 source (`arch/i386/gas/stage1.S` and the MASM
`arch/i386/stage1.S`) is assembled with `RC95LDR_STAGE1_LONG_MODE`. The
EDD/B95I loading is unchanged; what differs is the tail, and one early gate:

1. **CPU gate.** Before the first media read, Stage 1 checks that CPUID exists
   (EFLAGS.ID toggles) and that it reports long mode, NX, MSRs, PAE, FXSR, SSE
   and SSE2. NX is required because the AMD64 BIOS bridge rejects an address
   space without `EFER.NXE`. A failing CPU prints
   `RC95LDR: CPU lacks AMD64 long mode, NX or SSE2` and halts.
2. **B95H execution mode.** B95H byte 10 (formerly reserved, always zero)
   becomes `ExecutionMode`: 0 for the i386 Stage 1, 1 for the AMD64 one.
   `Rc95LdrBiosStage1Main` refuses a handoff whose mode differs from the
   architecture it was built for, so a payload is never entered by the wrong
   Stage 1.
3. **Protected mode.** Stage 1 enters flat 32-bit protected mode exactly as
   on i386.
4. **Initial address space and GDT.** On the real-mode stack it builds, in the
   fixed 32-KiB area `0x20000..0x27FFF`, disjoint from the EDD scratch buffer
   `0x10000..0x1FFFF` (layout and policy are defined once in
   `include/rc95ldrbiosamd64stage1.h`): PML4, PDPT, four page directories,
   one page table and a descriptor page holding a four-entry GDT (null, 64-bit
   code `0x08`, data `0x10`, 32-bit code `0x18`) and an empty IDT image.
   `[0, 4 GiB)` is identity mapped. The first 2 MiB uses 4-KiB PTEs because
   the BIOS bridge needs per-page permissions there: the Stage-1 window
   `0x8000..0xFFFF` is read-only executable, `0x100000..0x1FFFFF` (the first
   payload megabyte) is RWX, everything else in that range is RW+NX; the rest
   is 2-MiB RWX leaves. Nothing above 4 GiB is mapped.
5. **Mode switch**, in architectural order: `CR4.PAE|OSFXSR|OSXMMEXCPT`,
   `CR3`, `EFER.LME|NXE`, `lgdt`, `lidt`, `CR0 = PG|WP|NE|MP|PE` (CD, NW, EM
   and TS cleared), then a far jump through the 64-bit code selector. ML cannot
   assemble 64-bit code, so the MASM twin carries the final 64-bit stub as DB
   bytes; `tests/amd64_stage1_long_mode_tests.py` proves they equal GNU as's
   output.
6. **Entry.** The stub loads the data selectors, takes the stack from
   `B95H.ProtectedStackTop`, aligns it for a call with 32 bytes of shadow
   space, passes the B95H pointer in both RCX (Windows x64) and RDI (System V)
   and calls `Stage1Main`. Interrupts stay masked and the IDT is empty; the
   payload installs its own before unmasking anything.

The payload must keep `0x20000..0x27FFF` reserved for as long as CR3 points at
it. Because the BIOS bridge validates its workspace's page permissions and the
workspace location is only known at run time,
`Rc95LdrBiosAmd64InitializeStage1PlatformOps` (amd64platform.c) provides platform
ops whose dedicated workspace map/unmap callbacks apply the bridge's W^X shape (RT64 and island
pages RO+X, the rest RW+NX) to Stage 1's page table and restore the default on
unmap, reference counted per base so the bootstrap and final workspaces may
coincide or overlap. Ordinary low-memory mappings do not change page permissions.

Packaging: `rc95ldr_bios_disk_image`/`rc95ldr_bios_cd_image` are available for
AMD64 through the linked native payload and explicit-payload cache variables.
The AMD64 image packer (`--arch amd64`) requires a zero-filled 512 KiB stack;
i386 now requires the same zero-filled 512 KiB stack.

## rc95ldr.sys image configuration

`rc95ldr.sys` is the flat native-mode payload (target `rc95ldr_bios`, i386
or AMD64). `image_config.c` supplies the storage and static wiring that no
library can own, mirroring `uefi/image_config.c`: the `RC95LDR_BIOS_STARTUP`
descriptor, the version-2 platform provider, the provider state (E820 range
storage, typed `RC95LDR_BIOS_NATIVE_STARTUP_CONFIG`, request path buffers), the
architecture-specific stack (512 KiB on both i386 and AMD64), and
RC95-OS boot-request construction for the
`sources\boot.wim` route. Everything is statically initialized because the
payload is entered at `Rc95LdrBiosStage1Main` with no C runtime.

`image.ld` links one page-aligned segment at `RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS`
(default 0x100000) with `.b95st` (startup), `.b95pv` (provider and state) and
`.b95sk` (stack) first. Zero-initialized data is emitted as real bytes so the
B95I CRC and the allocator reservation cover it. After linking,
`tools/extract_image_layout.cmake` reads the startup, provider, stack and entry
addresses from the image and rejects layouts `Rc95LdrBiosStage1Main` would
refuse; `tools/package_bios_image.cmake` passes them to `mkrc95biosimage.py`.

The default image configuration does not yet configure an NTFS/Btrfs hard-disk
route. Native preparation and the AMD64 BIOS bridge are registered by the
production platform provider; a successful full kernel boot still requires
validation on actual BIOS firmware.

### Diagnosing a returned AMD64 BIOS payload

On the MSVC Stage-1 screen, `PM` means protected mode was reached,
`LM` means the 64-bit entry stub executed, and `RT` means the C payload
returned instead of transferring control to the kernel. `EX` indicates
an emergency exception halt. These markers are not error codes by themselves.
The native AMD64 C entry now prints a second line in VGA text memory even
if the BIOS services could not be initialized:

`RC95LDR: <phase> <status> <core stage> <detail>`

The last three values are eight-digit hexadecimal numbers. Status is the
`RC95LDR_STATUS` enum, core stage is the `RC95LDR_STAGE` enum, and detail
is the core error detail (the raw RT64 rejection code when provider building
fails). When native boot has selected VBE graphics, it attempts to return to
text mode on error while the BIOS bridge is still available.

The native AMD64 entry adapter uses its own stack, in addition to the Stage-1
bootstrap stack; both use the same 512 KiB budget. The El Torito status query
uses the 19-byte Specification Packet: the boot image RBA is at offset 4;
bytes 16–18 are geometry, not an image address. The BIOS call does not return
the boot catalog LBA, so that field is zero (unknown).


### Installable boot sectors on MSVC builds

The x86 installable MBR, FAT16/FAT32, NTFS and Btrfs VBRs and the VNR1
shim use the shared GNU real-mode sources in `bootsect/`. The OS payload
can still be compiled using MSVC. On Windows, install MSYS2 UCRT64 GCC
and binutils (the x86 MSVC CI jobs do this automatically), then pass
the matching executables through the CMake cache entries
`RC95LDR_MSVC_BOOTSECT_GCC`, `RC95LDR_MSVC_BOOTSECT_LD`, and
`RC95LDR_MSVC_BOOTSECT_OBJCOPY` if they are not on PATH. Media configuration
fails if the tools are missing instead of silently omitting these images.
Setup prefers the deployed WIM `Boot/PCAT` assets, validates size and
the BIOS signature, and still requires 512-byte logical sectors for
raw BIOS installation with the current persistent recovery journal.
