# RC95-OS Bootsect

`bootsect.exe` replaces BIOS volume boot code with RC95LDR's native
bootstrap. It does not format the volume, install an MBR, make a partition
active, copy boot files, or create/repair a BCD store.

## Usage

Run from an elevated command prompt:

```
bootsect /?
bootsect /check D:
bootsect /rc95ldr D:
bootsect /source C:\WINNT /check D:
bootsect /source C:\WINNT D:

bcdboot C:\WINNT /s D: /f BIOS /bootsect
```

`/rc95ldr` is the default; `/check` snapshots and validates the planned
sectors without writing. Specify exactly one local drive letter. There is
no force/dismount option: updates require a successful exclusive volume
lock, so use a recovery environment for a busy system volume.

The RC95LDR BIOS loader requires `RC95LDR.SYS` in the volume root and a
suitable BIOS boot configuration. This utility does not check or deploy
those files. Use `bcdboot C:\WINNT /s D: /f BIOS` to deploy them.
Alternatively, use the new `/bootsect` BCDBOOT switch to copy the files,
personalize BCD, and invoke the same VBR writer with the staged PCAT image
after the file handles are closed. This opt-in requires an MBR system
partition and BIOS boot files. A failed VBR update propagates its exit
code; ordinary BCDBOOT remains files-only.

`/source <WINNT-directory>` uses the WIM-staged `Boot\PCAT\fat16_mbr.bin`,
`fat_mbr.bin` or `ntfs_mbr.bin` for the selected volume filesystem. The
selected file must be present, have the exact expected size, a native VBR
jump/signature and a zeroed formatter-owned BPB. No fallback occurs when
an explicit source is invalid. Use only trusted, matching RC95-OS images;
these structural checks do not authenticate executable boot code. On 4Kn,
the selected staged file must exactly match the current embedded image;
this prevents accidentally installing an older 512-byte-only bootstrap.

## On-disk contract

| Filesystem | Primary image (512 / 4096-byte sectors) | Preserved primary bytes | Backup |
| --- | --- | --- | --- |
| FAT16 | 1 / 1 sector | 0x03–0x59 | None |
| FAT32 | 1 / 1 sector | 0x03–0x59 | BPB_BkBootSec, when present |
| NTFS | 8 / 1 sectors | 0x03–0x53 | Last partition sector (the sector after the NTFS addressable area) |

The preserved byte ranges above exclude the corrected hidden-sector field
(0x1C–0x1F), when it was originally zero.

FAT types are identified by data-cluster count, not the optional BPB type
string. The mounted filesystem name must also agree with the BPB.
FAT32 FSInfo and other reserved sectors are left intact. On 4Kn FAT,
bytes 512–4095 of the primary and backup sectors are preserved independently.
The NTFS image is always 4096 bytes: at 512-byte logical sectors, sectors
1–7 contain the second stage and the backup contains only sector zero.
At 4096-byte logical sectors, both stages fit in one logical sector, and
the backup contains that full sector.
All image sectors are bounded by the validated volume geometry.

The native boot code is 16-bit BIOS code using INT 13h extensions,
512- and 4096-byte **logical** sectors and 32-bit absolute LBAs. Bootsect
rejects other logical sector sizes, FAT12, unsupported
partition/geometry layouts, conflicting nonzero hidden sectors, alternate active
FAT32 FATs, and NTFS geometries incompatible with its record reader.
The NTFS backup layout must agree with the partition length. Its native
reader supports FILE and INDX records between one logical sector and 4096
bytes, so on 4Kn both record sizes must be 4096 bytes. A BIOS providing
EDD access to 4Kn disks is required to boot them; the utility does not
install MBR code or establish that firmware or the remainder of RC95LDR
can boot a particular 4Kn device.
If the existing BPB hidden-sector field is zero, the validated partition
start is written into it and the corresponding backup VBR; other BPB bytes
are preserved. A nonzero conflicting value remains an error. All transfers
use explicit byte offsets and must finish completely; partial or pending
I/O is handled before proceeding to the next sector range.

The utility reads every sector it may modify before the first raw write.
It writes secondary code and backup sectors before the primary VBR,
flushes and verifies each changed range, and restores and verifies every
attempted range on an I/O failure. Rollback is in memory, not a durable
crash-recovery journal: an interruption or power failure can still leave
inconsistent boot code.

Exit codes: 0 = successful update, check, or help; 1 = rejected operation
or update failure; 2 = update failure with unverified restoration.

## Embedded images and tests

The canonical images are assembled from
`boot/rc95ldr/bootsect/{fat16_mbr,fat_mbr,ntfs_mbr}.S`.
`bootcode_images.h` is their generated C representation, allowing the
utility to build under MSVC without GNU binutils or separately deployed
boot-sector files. Whenever those VBR sources change, regenerate the
header as part of the same change. On a GNU ELF host:

```sh
cd base/applications/cmdutils/bootsect
python3 generate_bootcode.py
python3 generate_bootcode.py --check
cc -std=c99 -Wall -Wextra -Werror -pedantic \
    bootsect_core.c tests/bootsect_tests.c -o /tmp/bootsect_tests
/tmp/bootsect_tests
```

The generator can also verify the actual outputs of the GNU RC95LDR
boot-sector build with `--check --binary-dir <build>/boot/rc95ldr/bootsect`.
Host tests use memory-backed 512-byte and 4096-byte logical-sector I/O
and exercise validation, exact BPB
preservation, backup and second-stage writes, write ordering, idempotence,
and rollback on read, write, flush and verification errors. The 4Kn tests
also verify full-sector identity checks, independent FAT tails and rejection
of stale staged images. Integration
testing on a real or virtual RC95-OS system is still required to exercise
the Win32 raw-volume APIs and BIOS boot.
