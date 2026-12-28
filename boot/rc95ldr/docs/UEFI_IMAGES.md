# UEFI images: platform, entry points, and what the smoke test proves

Three EFI applications (AMD64, subsystem 10, base-relocated; targets in
`uefi/CMakeLists.txt`):

| Target | File | Entry | Role |
|---|---|---|---|
| `rc95ldr_uefi` | rc95ldr.efi | `Rc95LdrUefiImageEntry` | RC95-OS boot-from-WIM flow; platform from `uefi/image_config.c` |
| `winload_uefi` | winload.efi | `Rc95LdrUefiWinloadImageEntry` | WINLOAD module, started with a V2 handoff |
| `veneer_uefi`  | veneer.efi  | `Rc95LdrUefiVeneerImageEntry`  | Btrfs discovery module, started with a V2 handoff |

## Module entry points

`winload.exe` / `winload.efi` and the VENEER modules are loaded by RC95LDR with a
**V2 module handoff** whose application services are an `RC95LDR_APP_SERVICES`
table (console and block devices), optionally followed by a module extension:

* WINLOAD appends `RC95LDR_WINLOAD_APP_SERVICES` (`R95W`): the parent-prepared
  `RC95LDR_WINLOAD_STARTUP` and result. `Rc95LdrWinloadModuleRun`
  (`winload/module_entry.c`) validates kind, firmware, architecture, V2 layout,
  bounds and that the startup record names the same firmware, then calls the
  firmware's WINLOAD entry (`Rc95LdrBiosWinloadEntry` / `Rc95LdrUefiWinloadEntry`).
* VENEER (`veneer/module_entry.c`) probes every block device the parent exposes
  for a Btrfs superblock, prints hits on the parent's console, and never writes.

On UEFI the parent uses `Rc95LdrUefiLoadAndStartModuleWithAppServices`; the child
reads it with `Rc95LdrUefiGetModuleHandoffV2`. A plain V1 launch carries no payload
and both images refuse it.

BIOS: `winload.exe` is the PE module built from `bios/winload_module.c`
(`Rc95WinloadModuleEntry`). The BIOS veneer *module* (`veneer_bios`) is built and
tested but **not** staged as `veneer.exe`, a name already taken by the flat VNR1
image the Btrfs boot sectors load.

## The UEFI platform (`uefi/winload_platform.c`)

No FreeLoader dependency (`tests/check_freeldr_free_images.cmake`; the smoke link
uses `boot/rc95ldr` and libwim only). It provides:

* a page allocator with **its own ledger** and `ValidateAllocationExtent` (virtual
  == physical, image fits its allocation, the whole allocation inside one live
  entry). It cannot forward to the boot-volume module services: the WIM source
  release quiesces and destroys those before WINLOAD allocates anything;
* the firmware memory map as `RC95LDR_FIRMWARE_MEMORY_KIND` ranges (adjacent
  same-kind/attribute descriptors coalesced, retry when the map grows, strict
  descriptor validation);
* UEFI-backed physical-memory operations for the native provider;
* the AMD64 `ExitBootServices` + validated kernel handoff
  (`Rc95LdrUefiAttachAmd64HandoffContext`), now compiled for GNU toolchains too;
* RC95-OS request construction (identity per `winload/profile.c`; cold boot only).

`Platform.OpenFile/ReadFileAt/CloseFile` exist because WINLOAD's request
validation requires them, but grant no ambient access (`Rc95LdrUnsupported`);
WINLOAD reads through the scoped file provider.

### Not provided: native preparation

Building the kernel loader block needs RC95-OS ABI inputs (loader state,
metadata, boot-driver set, hardware inventory) that a firmware platform cannot
invent. `BuildNativePreparation` therefore fails closed with `Rc95LdrUnsupported`
**after** the kernel is loaded, relocated and attested and **before** the firmware
is left. Likewise nothing supplies `ResolveKernelImport`, so a kernel with any
import directory is refused at mapping. `RC95LDR_UEFI_NATIVE_PREPARATION` stays
OFF and `boot/boot_images.cmake` warns when the ISO would carry this image.

## What was run

`tests/efi_smoke/run_smoke.py` builds the three images and boots them under
OVMF/QEMU: both modules refuse to run without a handoff; `rc95ldr.efi` reports a
missing `boot.wim`; with an `RC95-OS` image it opens the kernel through the WIM
provider, allocates and attests its buffers, validates and relocates the PE, and
stops at stage 9 / detail `0x204` (native preparation) with the status printed on
the console. A separate EFI application executes
`Rc95LdrAmd64TransferValidated` and checks all general-purpose registers, RSP,
IF and `EFER.NXE`; the same check fails for a routine that corrupts R9.

The run found three real defects that unit tests had not: the WINLOAD request
validation needs non-NULL file operations; the WIM provider rejected the leading
separator the scoped file provider always passes; and the services lifetime issue
above.

## Toolchains

`winload/arch/amd64/transfer.S` is now in the `<asm.inc>` dialect already used by
`resume.S`, so ml64 and GNU as both assemble it (the MSVC-only gate on AMD64
transfer and UEFI handoff is lifted). The MSVC link flags in
`rc95ldr_add_efi_image` are not exercised by the smoke test, which uses MinGW-w64.
