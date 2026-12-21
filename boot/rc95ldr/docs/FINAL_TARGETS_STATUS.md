# Final image targets: what is built, what is verified, what is not

| Target | Output | State |
|---|---|---|
| `rc95ldr_uefi` | rc95ldr.efi | **Built and boot-tested under OVMF** up to native preparation (see UEFI_IMAGES.md). Cannot complete a boot. |
| `winload_uefi` | winload.efi | Built; refuses a launch without a V2 handoff (OVMF) and runs end to end through a fake firmware in host tests. |
| `veneer_uefi` | veneer.efi | Same. |
| `winload_bios` | winload.exe | Built (i386 PE32, relocated, no imports) and accepted by the BIOS module loader's own checks and PE mapper. Never executed: no BIOS payload exists to load it. |
| `veneer_bios` | (module) | Built and checked like winload.exe; not staged as `veneer.exe` (see below). |
| `rc95ldr_bios` | rc95ldr.sys | **Built for i386 with GNU ld** from `bios/image_config.c` and `bios/image.ld` (startup/provider/stack storage, link map, boot-from-WIM request construction). Never executed under a BIOS. Native preparation is unavailable and fails closed, as in rc95ldr.efi; no hard-disk (NTFS/Btrfs) route is configured. AMD64 and MSVC are not covered. |
| BIOS `veneer.exe` | veneer.exe | Unchanged: the flat VNR1 image from `rc95ldr_veneer_bios_image` that the Btrfs boot sectors load. |

## Open items, in order of consequence

1. **UEFI native preparation** and **kernel import resolution** (`ResolveKernelImport`):
   without them rc95ldr.efi stops before leaving UEFI. Both need RC95-OS ABI decisions.
2. **BIOS rc95ldr.sys.** The image configuration now exists; what remains is the same
   two items above, a hard-disk (NTFS/Btrfs) buffer configuration, AMD64/MSVC image
   builds, and a boot under a BIOS or emulator. The PE (MinGW) link path is
   untested.
3. **Naming/layout inconsistencies in the tree** (not changed here):
   `Rc95LdrUefiStartRc95Wim` hard-codes `\Windows` while `bootloader/bootdata/hivebcd.inf.in` and the
   ramdisk test fixture use `\WINNT`; `uefidiscover.c`/`biosdisk.c` still probe
   `\EFI\Microsoft\Boot\BCD` while `efisys.bin` carries `EFI/catv95/Boot/BCD`.
4. i386 UEFI: no native handoff exists, so the image targets are AMD64 only.
