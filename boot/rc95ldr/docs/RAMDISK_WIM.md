# RAM disk with WIM support

`fs/ramdisk_wim.c` (`rc95ldr_ramdisk_wim.h`) is the single RAM disk object; the
raw block device in `core/ramdisk.c` is unchanged and is what it builds on.

| Kind | Source | Block device | Volume |
|---|---|---|---|
| Raw | bare disk/partition image | whole image, optionally writable | - |
| Sdi | `$SDI0001` with PART or DISK | the blob, optionally writable | - |
| Wim | a WIM file, or an SDI `WIM` blob | block-aligned prefix, **read-only** | `Rc95LdrRamDiskMountWim` -> `RC95LDR_VOLUME` |

`Auto` classifies by signature (`$SDI0001`, `MSWIM\0\0\0`). The WIM parser is the
production `libwim` reader through `rc95ldr_wim_provider`; image indices are
0-based (`RC95LDR_RAMDISK_BOOT_IMAGE` selects the header's 1-based `BootIndex`).
Mounting again releases the previous mount first.

## SDI

SDI parsing moved from `uefi/winload_flow.c` to firmware-neutral `core/sdi.c` and
gained the `WIM\0` blob type. A WIM blob is exclusive with PART/DISK (ambiguous
ramdisk payload -> `Rc95LdrCorruptData`). `Rc95LdrUefiParseSdiImage` keeps its name
and 64 MiB bound but returns `Rc95LdrUnsupported` for a WIM SDI: the UEFI native
handoff can only describe a partition or disk ramdisk and must not mis-describe it.

## Not done

* The kernel does not see the WIM as a ramdisk yet; winload reads files out of the
  mounted WIM volume only.
* No BCD consumer: the loader does not yet read `{ramdiskoptions}` or the ramdisk
  device from the BCD. The data is in `hivebcd.inf` (see BOOT_LAYOUT.md); the
  request fields are still filled programmatically.
