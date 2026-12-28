# BCD hive reader

The RC95LDR BCD subsystem owns REGF hive validation, key/value lookup,
typed element decoding, boot-object projection, and bounded transactional
hive mutation. `Rc95BcdOpenHive` validates the REGF base block, HBIN chain,
allocated/free cell boundaries, and root key before exposing any cell
references. Lookup and enumeration APIs return borrowed views into the
caller-owned image; `Rc95BcdDecodeElement` classifies the element format
nibble (bits 24..27) independently from its application type (bits 28..31)
and validates each supported scalar/list representation.

## Volume discovery

`Rc95BcdLoadFromVolume` accepts an `RC95LDR_VOLUME`: a block-device reference
plus a mounted filesystem adapter. The filesystem adapter owns partition and
filesystem translation and implements open/read-at/close. The BCD loader
uses caller-provided storage, enforces the reported file size against capacity,
reads the complete file, validates it, and always closes the handle. No heap
allocator or writable filesystem operation is required.

The adapter is expected to perform reads through the associated
`RC95LDR_BLOCK_DEVICE`; the common core exposes checked `Rc95LdrReadBlocks`
for its underlying block-I/O implementation. This keeps BIOS, UEFI, and future
NTFS adapters outside the BCD parser.

## Regression tests

Configure with `-DRC95LDR_BUILD_TESTS=ON` to build the synthetic fixture test.
It creates a minimal REGF hive with a root key and a valid `li` subkey index,
then corrupts cell extents, index signatures, and sequence numbers. It also
checks typed integer decoding and invalid scalar lengths.

For a real-world regression input, export a BCD store on Windows:

```bat
bcdedit /export rc95-bcd-real.hiv
```

Pass the exported hive path to `rc95ldr_bcd_tests`. The test opens the file
read-only and validates the complete hive. Keep machine-specific BCD exports
out of source control unless they have been reviewed and sanitized; they can
contain machine identifiers and boot configuration details.

The fixture test is intentionally small and deterministic. It does not claim
that the generated hive is a Windows-produced hive. It covers REGF/HBIN and
cell corruption, typed element payloads, object/element enumeration, boot
candidate projection, partition-device payloads, and transactional cell/value
updates. A sanitized Windows-exported hive remains the integration regression
input for compatibility with real-world registry index layouts.

## Typed payload decoding

`Rc95BcdDecodeElement` validates the payload class selected by the element
identifier and returns non-owning views into the hive image:

- Device: little-endian device type and additional-options DWORDs, followed
  by a bounded device-specific byte view. Device-specific tails are deliberately
  not interpreted as a universal structure; the device type determines their
  format and future versioned decoders must validate those formats separately.
- String: validated UTF-16LE, including surrogate-pair checks.
- Object: a 16-byte GUID decoded into its Windows GUID fields.
- Object list: a DWORD count followed by exactly that many packed GUIDs.
  Use `Rc95BcdReadGuid` for endian-safe access to each entry.
- Integer: one little-endian 64-bit value.
- Boolean: one little-endian DWORD restricted to 0 or 1.
- Integer list: a DWORD count followed by exactly that many 64-bit values.
- Binary: a bounded opaque byte view.

All views are borrowed from the original value and become invalid when the
caller releases or replaces the hive image. Decoders do not allocate memory.

## FreeLoader filesystem adapter

`boot/freeldr/freeldr/lib/rc95ldr/rc95ldrfs.c` bridges the common RC95LDR
volume interface to FreeLoader's ARC file and raw-device APIs. It opens the
currently selected `FrLdrBootPath` as a raw block device, then uses the
existing ARC filesystem dispatch for file operations. Block reads use
checked LBA-to-byte conversion and bounded, exact ARC reads.

The exported `Rc95LdrFreeldrLoadBcd` entry point searches the boot volume:

- BIOS build: NTFS `\\Boot\\BCD` only.
- UEFI build: `\\EFI\\Microsoft\\Boot\\BCD` first, then
  `\\Boot\\BCD`; NTFS is accepted in either location, while FAT is
  accepted only when FreeLoader identifies the mounted volume as FAT32.

FAT12/FAT16 and FATX are not accepted as UEFI BCD sources by this adapter.
The selected boot volume is resolved through FreeLoader's existing ARC device
registration, so the same adapter is compiled into BIOS and UEFI FreeLoader.
The caller supplies the BCD image buffer; the hive parser remains independent
of ARC and firmware APIs.

This ARC bridge remains the legacy selected-boot-volume BCD reader. The new
RC95LDR UEFI discovery orchestrator is separate: it enumerates GPT disks and
all ESP candidates, mounts FAT32 ESPs, reads each BCD store, resolves the
Windows loader's `device` and `osdevice` independently,
then mounts and validates the selected NTFS Windows installation. It uses
this ARC adapter for NTFS file access rather than requiring the ESP and
Windows volume to be the same partition.


## Boot Manager object walker

`Rc95BcdCollectWindowsBootCandidates` walks the BCD Boot Manager object
(`{9dea862c-5cdd-4e70-acc1-f32b344d4795}`). It decodes the Default object
reference and DisplayOrder object list, resolves each listed object under
`Objects`, and extracts the Windows-loader application-device, application-path,
OS-device, and SystemRoot elements. Candidate-owned storage keeps the decoded device
views, UTF-16 loader application path, and UTF-16 SystemRoot stable after the
walker returns. Entries without
the required loader elements are skipped; malformed hive structures and
malformed typed elements fail closed.

The resulting candidate array is consumed by
`Rc95LdrSelectWindowsInstallation`: the valid enabled default is preferred,
then remaining enabled entries are tried in DisplayOrder. BCD `device` and
`osdevice` are resolved independently; the boot-files volume may be the
FAT32 ESP, while `osdevice` must uniquely identify an NTFS partition.

## Device payload support

The current partition payload decoder recognizes the BCD partition device
type and the MBR signature/byte-offset and GPT disk-GUID/partition-GUID
payload forms. The compact RC95 RAMDISK v1 descriptor also preserves a
physical partition identity, options-object GUID and root-relative WIM path:

| Offset (bytes) | Field |
| ---: | --- |
| 0 | DWORD device type = 4 |
| 4 | DWORD additional options = 0 |
| 8 | DWORD version tag = 0x31444d52 (RMD1) |
| 12 | 16-byte RAMDISK options-object GUID, Windows GUID byte order |
| 28 | DWORD nested partition-descriptor byte length (20 MBR or 40 GPT) |
| 32 | Complete compact partition descriptor (type 2, additional options 0, identity) |
| 32 + nested length | Root-relative UTF-16LE WIM path, including one NUL terminator |

The decoder rejects zero identities, invalid lengths, nested virtual devices,
invalid Unicode and ambiguous paths. This is an explicitly tagged **RC95
serialization**, extending the existing project-specific compact device
format; it is not a verified Windows BCD RAMDISK binary layout.
Unrecognized versions/encodings, boot-relative backing devices, locate,
locate-ex and VHD are unsupported. Stock Windows interoperability requires a
reviewed Windows-produced fixture or public layout evidence.

The walker retains independent decoded application and OS RAMDISK records
in candidate-owned memory. The policy filter retains a RAMDISK osdevice
whose backing partition resolves uniquely to FAT32 or NTFS; an application
device can be a resolved physical partition or the same RAMDISK target
(exact partition, options object and path). Compaction rebases owned device
views, preserving the archive identity and path. The firmware boot-target
resolver binds the exact WIM backing partition into `WimSourcePartition`,
looks up the descriptor's options-object GUID in the same hive, and binds
the SDI device and path independently. The WIM target has no physical OS
partition. The legacy mounted-partition-only resolver still rejects RAMDISK
targets rather than treating the backing partition as the installed OS.

BIOS and UEFI dispatch selected RAMDISK targets through the native WIM
acquisition path. The firmware validates the SDI file, acquires the WIM from
its resolved FAT32/NTFS partition, captures the physical identity, releases
the physical mount, and opens the uniquely named `RC95-OS` image for WINLOAD.
The raw WIM handoff contains the one-based WIM image index. SDI validation
does not transform the RC95 raw-WIM handoff into a Windows SDI boot.
BIOS discovery currently covers the boot disk; UEFI resolves across its
enumerated partition inventory. The native narrow-path providers require
ASCII paths; unsupported names fail rather than being silently substituted.
Use `Rc95BcdEncodeRamdiskDevice` to create a tagged RC95 descriptor.


## Missing and corrupt store diagnostics

The UEFI discovery path probes the expected ESP store at
`\\EFI\\Microsoft\\Boot\\BCD` on each eligible FAT32 ESP. A missing file
is treated as a candidate miss so another ESP can still be tried. If no
usable installation is found, the optional `TextUi` in
`RC95LDR_UEFI_DISCOVERY_OPS` reports a dedicated **Boot Configuration Data is
missing** screen when no store exists, or **Boot Configuration Data is corrupt**
when a present hive fails REGF/HBIN/cell validation or its boot-object walk is
malformed. Corrupt stores are rejected; they are never treated as empty/default
configuration. The diagnostic includes a detail code (`0xBCD00001` for missing,
`0xBCD00002` for corrupt) and recovery guidance. The legacy FreeLoader BIOS/UEFI boot-volume adapter exposes
`Rc95LdrFreeldrLoadBcdWithUi`; pass the active text UI to display the same
missing/corrupt diagnostics. The original `Rc95LdrFreeldrLoadBcd` entry point
remains available for callers that manage diagnostics themselves.


## In-place binary value updates

`Rc95BcdReplaceBinaryValue` validates the hive and replaces an existing
`REG_BINARY` value only when the replacement has exactly the same byte
length. It preserves registry cell/index layout and updates the REGF sequence
numbers and checksum. Missing values, non-binary values, and length changes
are rejected.

This API remains useful for same-size updates, but it is no longer the
only mutation primitive. The BCD library now also has free-cell allocation,
HBIN growth, NK/VK creation, key-index/value-list rebuilding, and transactional
structural replacement APIs described below. Together these operations can
construct missing keys and values in a caller-owned hive image; they do not
themselves persist a BCD file or implement Setup's backup/rollback protocol.
 
## Free-cell allocation

Rc95BcdAllocateCell performs a bounded first-fit allocation from an existing
free registry cell. Requested payload sizes are rounded together with the
four-byte cell header to an eight-byte boundary. The allocated cell is marked
used, its payload is zero-initialized, and remaining space is emitted as a
separate free cell. Splitting occurs only when the remainder can form a valid
eight-byte-minimum aligned cell; otherwise the entire original cell is used.

The returned cell offset is relative to the beginning of the hive bins, which
is the offset convention used by registry key/value references. The returned
capacity reports the actual payload capacity. The allocator updates both REGF
sequence numbers and the base-block checksum. It does not grow HBINs or the
image: exhaustion returns Rc95LdrOutOfMemory, and the original image remains
unchanged when no suitable free cell exists. The caller must still link the
allocated cell into the appropriate registry key/index structures.

The allocator first validates the complete hive with Rc95BcdOpenHive, then
scans the validated HBIN/cell chain. All size rounding and boundaries are
checked before mutation. It does not retain pointers across image relocation.

Rc95BcdGrowHiveBins appends one or more 4 KiB-aligned HBINs when the caller
provides a buffer with sufficient spare capacity and a distinct scratch image.
The new HBIN has a valid offset/size header and one free cell; the REGF bin
length, sequence numbers, and checksum are updated together. The candidate
image is reopened and fully validated before any bytes are committed to the
caller's image. ImageCapacity is the writable buffer capacity, while
NewImageSize reports the resulting serialized hive length. Allocation can
then use the appended free cells through Rc95BcdAllocateCell and the existing
transactional NK/VK operations. This is in-memory image growth only: callers must still persist the returned
image length through the filesystem contract. FAT32 now supplies create/open-
write, write-at, resize, flush, same-directory rename/replace, and delete
operations with chain/directory consistency checks and dirty-volume handling.
Its rename/replace operation is multi-sector and not journaled or atomic, so
the BCD persistence layer must stage a backup and implement explicit
validation/rollback rather than assume that rename alone is transactional.
Setup does not yet consume these callbacks; persisted BCD migration remains
unfinished.


## Creating NK and VK cells

Rc95BcdCreateKeyCell creates a standalone compressed-name NK cell. It
initializes parent, subkey, value, security, and class references to safe
empty/sentinel values and stores a validated printable-ASCII key name.

Rc95BcdCreateValueCell creates a standalone compressed-name VK cell. Data
payloads up to four bytes are encoded inline in the VK cell; larger payloads
receive a separately allocated external data cell. The data length, registry
type, name length, and cell offsets are encoded explicitly in little-endian
form.

Both APIs require a distinct caller-provided scratch buffer at least as large
as the hive image. They build in the scratch copy, reopen/validate the result,
and copy it back to the caller's image only on success. When a parent is
provided, key creation rebuilds the parent's subkey index and value creation
appends the new VK cell to its value list transactionally. Cell offsets
returned by these APIs are relative to the start of the hive bins, matching
NK/VK references in the hive.

`Rc95BcdRebuildKeyStructure` rebuilds subkey and value-list structures while
preserving caller-specified order, and reclaims detached index/list cells
only after checking that they are no longer referenced. The variable-length
`Rc95BcdReplaceValueCell` operation creates replacement VK/data/list cells,
switches the parent link, reclaims obsolete cells, reopens the hive, and
verifies the replacement before committing. All structural mutations require
caller-owned scratch storage and leave the original image unchanged on failure.

`Rc95BcdEnumerateSubKeys` exposes bounded RI/LI/LF/LH traversal to consumers
without requiring them to parse registry index cells. `Rc95BcdEnumerateElements`
uses the same bounded-index approach for BCD element keys. Both APIs validate
the declared child count and every referenced NK/VK cell before invoking the
callback.


## Command-line tools

BCDBOOT uses the shared RC95LDR parser to validate the source template and the
resulting store. It resolves the destination volume to exactly one MBR/GPT
partition, writes the partition device descriptor using the MBR signature and
byte offset or GPT disk/partition GUID pair, creates the Windows OS-loader
object and its four required elements, appends the object to Boot Manager
DisplayOrder, sets it as Default, then reopens the hive and verifies that the
Windows-loader candidate walker can project at least one usable candidate.
The destination BCD file is replaced from a fully validated temporary image.

BCDEDIT uses the same parser for live and offline enumeration, candidate
validation and bounded edits. The default store (also selectable with
`/system`) is the mounted `HKLM\BCD00000000` hive. At startup SMSS checks
the current firmware ARC system device against the kernel's SystemPartition
value, verifies its partition style, and mounts the canonical BIOS `Boot/BCD`
or GPT ESP `EFI/catv95/Boot/BCD` using the NT device path. No ESP drive letter
is required. Foreign EFI stores, non-ESP GPT partitions, RAM disks and
unresolved system devices are not mounted by this path.

BCDEDIT verifies the backing file in the kernel hive list, saves a consistent
private snapshot with the backup privilege, and uses the shared RC95LDR
parser to enumerate its objects or validate the boot candidate order.
`/set` writes the selected REG_BINARY element through the registry manager,
flushes the mounted hive, verifies a second snapshot and attempts to restore
the original value if validation fails. BCDEDIT serializes its own live
operations; other registry clients must not mutate the same store concurrently.
It never replaces a mounted backing file. `/store` remains available for
detached hive files, including in recovery environments. Supported edits
are quietboot, sos, winpe, loadoptions and description; the explicit loader GUID
or `{default}` may select OS-loader options. Live commands also support
`{current}`: RC95LDR appends a private RC95BCDENTRY token containing the
selected BCD object's GUID to the native kernel handoff. The kernel validates
the unique token and publishes CurrentBcdEntry under HKLM\HARDWARE\RC95LDR.
BCDEDIT resolves this identifier against the mounted store and validates that
the object is an OS-loader entry. The volatile key is never reused from a
previous boot; missing, ambiguous, nil or deleted identifiers fail closed.
`{current}` is intentionally unavailable for detached /store files and is
never substituted with Default.

On an installed system from an elevated prompt:

```cmd
bcdedit
bcdedit /system /validate
bcdedit /set {current} quietboot yes
bcdedit /enum {current}
bcdedit /set {current} quietboot no
```

The change takes effect during the next boot. Test on both a BIOS MBR
installation and a UEFI GPT installation with an unlettered ESP; verify the
value after reboot and confirm that an unrelated Microsoft EFI store and
staged BCD-Template files remain unchanged.


## WinPE boot policy

The OS-loader Boolean `winpe` (`26000022`) maps to the bare kernel switch
`MININT`, equivalent to legacy `/MININT`. The media BCD sets it to Yes for
`sources/boot.wim`. Direct BIOS/UEFI media boot (without a resolved BCD
object) supplies the same default only for `sources/boot.wim`; it does not
infer WinPE from a WIM image index or a ramdisk device. A selected BCD object
uses its own Boolean and explicit load options instead.

Use `bcdedit /set {default} winpe yes` or `winpe no` against the intended
store (or use its exact loader GUID). An explicit `/MININT` in `loadoptions`
remains authoritative even if the Boolean is No. Do not boot a normal
installation with WinPE enabled: Setup/BCDBOOT clear the Boolean for a new
installed OS, and `install.wim` is an installation payload, not a PE entry.

## Installed boot assets and Setup

The WIM manifests stage reusable boot files in `reactos/Boot/PCAT` and
`reactos/Boot/EFI`. Capture maps these to `WINNT/Boot/PCAT` and
`WINNT/Boot/EFI` in install.wim, and to `Windows/Boot/PCAT` and
`Windows/Boot/EFI` in the boot environment (whose system root remains Windows).
The firmware-specific `BCD-Template` files are immutable seeds, not live stores.
Setup personalizes the actual OS partition's MBR/GPT identity and relative system
root in the firmware-visible store. BIOS keeps `rc95ldr.sys` and `Boot/BCD`
on the system partition; UEFI keeps its loaders and BCD under the ESP's EFI tree.
WINLOAD remains in the installed OS's system32 directory, including when the
system partition and OS partition differ. The ISO retains its firmware bootstrap
files and external `sources/boot.wim`/ `sources/install.wim`; no liveimg.iso is
built. The historical CMake livecd target is a manifest dependency only.
