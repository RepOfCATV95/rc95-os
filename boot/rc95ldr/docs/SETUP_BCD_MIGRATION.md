# Setup migration from FreeLoader INI to RC95LDR BCD


## Canonical installation template (current pipeline)

The build compiles `bootloader/bootdata/hivebcd.inf.in` using native-mkhive and
stages the firmware-neutral installation seed as `boot/BCD-Template` on
Setup media and `System32/Config/BCD-Template` in the installed WIM and LiveCD.
Media BCD files are not used as installation seeds. Setup seeds only when the
selected firmware store is missing, and updates the existing loader object
with the real OS partition identity, firmware-specific loader path and normal
boot options. Newly seeded UEFI mirrors are copied after personalization.
Existing upgrade stores retain their settings. BCDBOOT stages a fresh seed,
personalizes the same object using the OS volume (not the /s volume), validates
it with the loader's parser, and then replaces the destination BCD. The seed
itself is never modified. A failed BCD edit does not publish the staging file.
The earlier migration notes below describe the historical implementation.
## Status

Status: the BIOS Setup path now opens and updates an existing `\Boot\BCD` store; it does not create a BCD hive or create/update `freeldr.ini`. The BCD mutation and recoverable staged-persistence backend are wired through the Setup boot-store API. CI compilation and real BIOS boot qualification remain pending.

The portable RC95LDR BCD library validates and walks caller-owned REGF hive
images and now also supports bounded transactional mutation: free-cell
allocation, NK/VK creation, key-index/value-list rebuilding, arbitrary-length
value replacement, detached-cell reclamation, and appending aligned HBINs
when the caller supplies spare image capacity. Each structural operation
uses a distinct scratch image, reopens the candidate hive, and commits to the
caller's buffer only after validation.

The BCD device layer has a symmetric partition-descriptor encoder and
decoder. The BIOS Setup path now queries `IOCTL_DISK_GET_PARTITION_INFO_EX`
for the selected volume and `IOCTL_DISK_GET_DRIVE_LAYOUT_EX` for its physical
disk, verifies that both results identify the same partition, and encodes the
real MBR signature plus byte offset or GPT disk/partition GUIDs. It writes the
same verified partition descriptor to the BCD application-device and
OS-device elements; it never synthesizes identifiers.

The filesystem contract now has create/open-write, write-at, resize, flush,
rename/replace, and delete operations. FAT32 implements those operations for
regular files with 8.3 creation/rename names, FAT-chain and mirrored-FAT
consistency checks, zero-filled growth, and dirty-volume marking. Its
same-directory rename/replace is a multi-sector operation rather than an
atomic/journaled transaction; a failed write can leave the volume dirty and
require filesystem checking. Other filesystem providers remain read-only.

**FAT32 ownership gate (implemented; Setup caller integration remains):**
Rc95LdrFat32ValidateOwnership now walks the reachable directory tree
iteratively and audits every data-cluster FAT entry. It detects cross-links
between files and directories, duplicate directory references, invalid/cyclic
chains, mirror divergence, allocated-but-unreachable clusters, and reachable
clusters marked free. The caller supplies a byte-per-cluster ownership map,
a cluster-count-sized directory queue, and a sector scratch buffer. The validator rejects overlapping workspace
ranges (including overlap with the mounted volume state) and checks queue-size
arithmetic before touching the buffers. No volume-sized bitmap or traversal
queue is placed on the bootloader stack.

Rc95LdrFat32SetOwnershipWorkspace attaches and immediately validates that
workspace. FAT32 writable open/create, write-at, resize, delete, and
rename/replace now fail closed unless the workspace is attached and a fresh
whole-volume audit succeeds before mutation. The caller must keep the
workspace and all three buffers alive and unchanged for the lifetime of the
mounted writable volume. Reattach and revalidate after every remount. This
prevents callers from accidentally using the mutation API without first
providing enough audit memory.

This is a filesystem-level safety gate, not Setup integration: Setup still
needs to allocate the workspace based on the mounted volume's ClusterCount,
call the setter before exposing write callbacks, handle validation failures,
and exercise the complete staged BCD commit on real FAT32 media.

The BCD library now has a staged volume-commit primitive. It writes a sibling
temporary file, flushes and reads it back, validates the REGF hive, moves the
previous store to a recoverable `.BAK` sibling, promotes the candidate,
and validates the promoted file again. A failed promotion attempts to restore
the backup. The backup is deliberately retained until a later boot qualifies.
This is recoverable staging, not a filesystem-level atomic transaction.

The host regression test exercises staged-commit failure cleanup at
open-write, resize, write-at, flush, temporary-file open/read-back, and rename
promotion. For each pre-promotion I/O failure, it checks that the original BCD
bytes remain authoritative and the temporary file is removed; promotion
failure checks restoration from the backup. These tests validate callback
error propagation and the in-memory test filesystem's recovery behavior, not
power-loss atomicity of a real FAT32 device.

The BIOS Setup call site now uses the BCD backend in
`base/setup/lib/utils/bldrsup.c`. It requires an existing `Boot\\BCD` file
on the selected system partition, opens it read/write, updates the existing
`{winload}` object (or creates that object inside the existing hive if it is
absent), sets the real application and OS partition descriptors, sets the
application path to `\Windows\system32\winload.exe`, and selects the
object in Boot Manager's default/display order. Closing the store performs
the staged, read-back-verified commit and retains the `.BAK` recovery file.

The BIOS installation path no longer creates or updates `freeldr.ini`, and
the corresponding FreeLoader INI creation/update helpers have been removed
from `bootsup.c`. The BCD store itself is not created by this path: if
`Boot\\BCD` is absent or invalid, Setup fails rather than creating a new hive
or falling back to FreeLoader. This makes availability of a pre-existing BIOS
BCD store an explicit prerequisite for this installation route.

## Audited legacy paths

- `base/setup/lib/bootsup.c`
  - `InstallBootloaderFiles` copies `rc95ldr.sys` and
    `system32\\winload.exe`.
  - `InstallBcdBootEntry` derives the selected partition's real MBR/GPT
    identity, requires an existing `Boot\\BCD`, and updates the BCD loader
    object for the BIOS `.exe` path.
  - FAT/FAT32, NTFS, and Btrfs BIOS bootcode paths no longer create or update
    `freeldr.ini`; the obsolete FreeLoader INI helpers were removed.
- `base/setup/lib/utils/bldrsup.h`
  - `BOOT_STORE_TYPE` has `FreeLdr` and `NtLdr`; BootMgr is commented out.
  - The public API is store-generic, but its key representation and options
    are not yet a complete BCD object/element model.
- `base/setup/lib/utils/bldrsup.c`
  - `BOOT_STORE_BCDREG_CONTEXT` is a placeholder.
  - `NtosBootLoaders` registers only INI-backed FreeLdr and NtLdr stores.
  - `FindBootStore` assumes a loader executable plus a configuration file;
    BCD discovery must instead validate the BCD store and its Boot Manager
    object rather than require `freeldr.ini`.

## Required implementation sequence

### 1. Define the Setup-facing BCD contract

Keep the existing INI store implementation intact during the migration.
Introduce a distinct BCD store type and context; do not overload the INI
context. Define ownership and lifetime for the hive buffer, object identifiers,
element payloads, and file handles. Define explicit read-only versus writable
access and return `STATUS_NOT_SUPPORTED` for operations that the backend
cannot safely perform.

The Setup-facing interface must support:
- locating and opening the system BCD store on the selected system partition;
- validating the hive and identifying the Boot Manager object;
- enumerating the default and display-order OS loader objects;
- resolving device, OS device, system-root, and loader-path elements;
- creating/updating the RC95LDR/WINLOAD loader object and Boot Manager
  default/display-order references;
- preserving unrelated entries and unknown elements;
- flushing changes atomically, with a recoverable backup/rollback path.

### 2. Implement a writable BCD backend

Do not patch offsets through parser views. The separate in-memory mutation
layer now provides bounded free-cell allocation, NK/VK creation, value
replacement, key-index/value-list rebuilding, detached-cell reclamation, and
transactional HBIN append into caller-provided capacity. It updates REGF
sequence numbers/checksum and reopens the candidate hive before committing
each structural operation.

Remaining writer work is to validate and preserve security/class metadata and
other registry features not represented by the current mutation APIs, and to
exercise the new persistence transaction against injected failures. FAT32
rename/replace is not atomic; the BCD layer therefore stages a validated
temporary, retains a backup, and attempts rollback rather than assuming rename
alone is sufficient. The caller must provide a verification buffer large
enough for both the old and candidate stores.
Preserve the old BCD store until a subsequent boot has been qualified. The
in-memory APIs must not be described as a complete Setup-capable BCD writer.

### 3. BIOS Setup BCD update (implemented; qualification remains)

The BIOS path now:
1. copies `rc95ldr.sys` and `system32\\winload.exe` to the selected system
   partition;
2. queries and cross-checks the selected partition's real MBR/GPT identity;
3. opens the existing `Boot\\BCD` store read/write and refuses to create a
   replacement store if it is missing;
4. updates the existing `{winload}` loader object with application device,
   OS device, `\Windows` system root, and
   `\Windows\system32\winload.exe` application path;
5. updates Boot Manager default/display order while preserving unrelated
   objects and entries;
6. commits through the BCD backend's staged write/read-back/backup/rollback
   path.

The implementation still needs CI build validation and real BIOS boot
qualification. A copied `rc95ldr.sys` file alone is never reported as a
successful installation.

### 4. Migrate discovery and upgrade paths

**Native BCD OS discovery is now connected in Setup (implementation present;
build and runtime qualification remain).** Setup enumerates the Boot Manager
default/display-order entries through the native BCD reader, validates the
OS-loader elements, and resolves the OS-device partition to the retained
partition inventory. MBR identities continue to use the disk signature plus
byte offset. GPT identities require both a nonzero, valid GPT disk GUID and a
nonzero unique partition GUID, compared byte-for-byte against the retained
`GptDiskId` and `GptPartitionId` values. Duplicate exact identity matches are
rejected, and a matching GPT partition is accepted only when its volume
association succeeded; there is no partition-number or geometry fallback.
This allows BCD discovery on associated GPT volumes without exposing GPT
entries to MBR mutation paths. The byte-exact identity state machine is
factored into `base/setup/lib/utils/rc95gptbcdidentity.h`, which is called by
the production Setup resolver and compiled directly by the host-side
`rc95ldr_setup_gpt_bcd_identity_tests` target. Its fixtures cover valid exact
pairs, cloned disk GUIDs, repeated partition GUIDs, duplicate exact pairs
(including an unmounted duplicate), zero identity/inventory GUIDs, invalid
GPT inventory records, and missing volume associations. The separate CMake
source contract verifies that Setup remains wired to this tested helper and
does not add ordinal/geometry fallbacks.

Keep NTLDR discovery as a separate legacy Windows compatibility path if the
product still supports it; do not confuse NTLDR support with FreeLoader
support.

For upgrades, detect existing FreeLoader installations, preserve their
partition and OS identity, create the equivalent BCD entry, and retain the old
INI/boot sectors only as rollback artifacts until the new path has booted
successfully. Provide a recovery route that does not require the FreeLoader
implementation to remain part of the final product.

### 5. Remove the legacy backend

Only after the RC95LDR BCD path is tested on supported BIOS and UEFI systems:
- remove `FreeLdr` from `BOOT_STORE_TYPE` and the loader registry;
- remove FreeLoader INI enumeration and mutation functions;
- remove Setup calls that create/update `freeldr.ini`;
- remove FreeLoader-specific migration helpers and boot-sector deployment;
- remove staged `freeldr.sys`, `freeldr.ini`, and obsolete boot-store assets;
- add regression checks that Setup output and install media contain no
  FreeLoader payload or configuration dependency.

## Required tests

- malformed/truncated hive, invalid checksum, sequence mismatch, and invalid
  cell/index references;
- BCD object and element enumeration with unknown elements preserved;
- writer round-trip: open, modify, serialize, reopen, and compare semantic
  contents;
- allocation exhaustion and integer-overflow rejection;
- interrupted write and rollback preserving the previous store;
- existing multi-entry BCD store retains unrelated Windows entries, display
  order, timeout, and default policy;
- fresh install and upgrade both create a bootable RC95LDR entry;
- BIOS and UEFI firmware paths independently resolve and launch the matching
  RC95LDR/WINLOAD pair;
- final Setup and installation media have no FreeLoader dependency.

## Completion rule

The BIOS Setup migration is complete only when the existing-store update has
passed CI and real boot qualification, OS detection consumes BCD entries,
and unrelated entries survive migration. This BIOS path intentionally requires
an existing `Boot\\BCD`; creating stores for fresh installations and UEFI
Setup integration remain separate work.
