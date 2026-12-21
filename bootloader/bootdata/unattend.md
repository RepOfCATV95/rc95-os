# RC95 unattended installation, version 1

The installation medium contains `sources/unattend.xml`. The default document
is disabled. RC95LDR starts the normal BIOS/UEFI installation-media BCD entry
and loads `sources/boot.wim`; userinit locates the external media containing
`sources/install.wim` and `<architecture>/rc95sup.exe`. The loader itself
does not execute or trust an answer file. CATV 95 Setup validates the answer on
that same physical source, preflights the selected WIM image and resolves the
target against the live partition inventory before any partition operation.
After deployment it passes the resolved system and destination paths into the
existing BIOS/UEFI RC95LDR boot-manager/BCD installation routines. The validated
document is copied to the installed System32 for syssetup and intl.cpl on the
first boot. Internal setupdata.inf and $winnt$.inf contain only installer
catalog/source metadata; they are not unattended answer formats.

## Schema

Use the exact root `<unattend xmlns="urn:rc95:unattend:1">` and closing tag
`</unattend>`. The optional XML declaration is
`<?xml version="1.0" encoding="utf-8"?>`. Files are at most 16 KiB, with
printable ASCII setting values; an optional UTF-8 BOM, whitespace between
elements and XML comments are accepted. Use each element at most once.
Unknown fields, arbitrary entities, DTD, extra attributes and malformed
documents are rejected. Boolean values are 0 or 1.

| Field | Values |
|---|---|
| Enabled | Required. 0 = manual, 1 = validated unattended installation |
| DiskStyle | Required if enabled; MBR or GPT |
| MbrSignature | Exactly eight nonzero hexadecimal digits for MBR only |
| DiskGuid, PartitionGuid | Canonical nonzero 36-character GUIDs for GPT only |
| PartitionOffset, PartitionLength | Required if enabled; exact positive decimal byte values, not sector numbers |
| FormatPartition | 0 (default) preserves the existing filesystem; 1 authorizes formatting the exact target |
| FileSystem | FAT, NTFS or BTRFS; required if formatting, otherwise verifies the existing filesystem when supplied |
| ImageIndex | One-based positive WIM image index (default 1) |
| InstallationDirectory | Single 1–8 character alphanumeric/underscore name; default WINNT; must exist in the selected WIM |
| LocaleID | Eight hexadecimal digits, default 00000409 |
| FullName, OrgName | Optional, at most 50 characters each |
| ComputerName | Optional DNS/NetBIOS-style name, at most 15 characters |
| TimeZoneIndex | Optional numeric timezone index |
| DisableAutoDaylightTimeSet, RappsDownload | Optional boolean |
| InstallationType | Optional 0 = server, 1 = workstation, 2 = server core |
| BitsPerPel, XResolution, YResolution, VRefresh | Optional numeric display settings |
| ThemeFile | Optional lowercase .msstyles path relative to the installed Resources/Themes directory (at most 259 characters) |

Use actual values from the intended disk inventory. Disk ordinals are not
identities. MBR requires the disk signature and the exact partition geometry;
GPT requires both GUIDs and the exact geometry. Duplicate disk identities,
ambiguous partitions, mismatched firmware, source disks and new/raw partitions
are rejected. Unattended setup does not auto-create or resize partitions; UEFI
requires an existing formatted EFI System Partition on the target disk and a distinct GPT basic-data installation partition. There
is no automatic destructive regtest answer; provide a machine-specific document
for destructive testing. Legacy INF answers, arbitrary commands and plaintext
administrator-password settings are not supported. First boot deliberately asks the user to set the administrator password instead of silently installing an empty one.

Run the portable parser tests on a host:

```sh
cc -std=c99 -Wall -Wextra -Werror -Isdk/include sdk/lib/rc95unattend/answer.c sdk/lib/rc95unattend/answer_test.c -o /tmp/rc95-answer-test
/tmp/rc95-answer-test bootloader/bootdata/unattend.xml.in
```
