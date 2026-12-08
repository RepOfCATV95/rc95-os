# Final image targets: what is wired, what is not

Wired and verified at configure time (stand-in targets, real CMake files):
ISO folder layout, BCD stores, `boot.sdi`, `mkbtrfs.exe`, El Torito path, and the
gated `rc95ldr_uefi` link recipe (`RC95LDR_UEFI_IMAGE_CONFIG_SOURCE`).

**Not built or linked, and not claimed to boot:**

| Target | Output | Blocker |
|---|---|---|
| `rc95ldr_uefi` | rc95ldr.efi | Needs an image configuration TU that defines `Rc95LdrUefiImageBootConfiguration` with a real WINLOAD platform (memory map, page tables, kernel handoff). None exists. |
| `winload_uefi` | winload.efi | No EFI entry point exists for it (`Rc95LdrUefiWinloadEntry` is a library function). |
| `veneer_uefi` | veneer.efi | `veneer/` is a Btrfs discovery library; no EFI entry point. |
| `rc95ldr_bios` | rc95ldr.sys | The flat protected-mode payload is still an external input (`RC95LDR_BIOS_IMAGE_PAYLOAD` and the four address variables). |
| `winload_bios` | winload.exe | No module entry point exists for it (only mkbtrfs has one). |
| `veneer_bios` | veneer.exe | Already produced by `rc95ldr_veneer_bios_image` (VNR1). |

Until these exist, `boot/boot_images.cmake` aborts configuration for an
EFI-capable or BIOS El Torito ISO rather than producing one that cannot start.
This tree also lacks the NT SDK headers (`ntdef.h`, ...) needed to compile the
BIOS/UEFI sources outside a full ReactOS checkout, so none of the above could be
linked or booted (QEMU/OVMF) during this work.
