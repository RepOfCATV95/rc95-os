# RC95-OS installation media

Both BootCD and BootCDRegTest use the following canonical layout (paths are
case-insensitive on the target filesystems):

| ISO path | Producer / purpose |
| --- | --- |
| `setup.exe` | Welcome launcher |
| `sources/setup.exe` | CATV 95 Setup (rc95sup target) |
| `sources/boot.wim`, `sources/install.wim` | Independent boot and installation WIMs |
| `sources/setupdata.inf`, `sources/registry.inf`, `sources/caroots.inf` | Setup metadata and registry imports |
| `sources/system32/setuplib.dll` | Setup's private delay-loaded library |
| `sources/unattend.xml` | Optional answer-file template |
| `boot/BCD`, `boot/boot.sdi` | BIOS boot configuration and SDI |
| `boot/etfsboot.com` | Complete B95S/B95I BIOS El Torito image |
| `boot/mkbtrfs.exe`, `boot/veneer.exe`, `boot/*_mbr.bin` | Native BIOS utility, VNR1 shim and disk boot code |
| `boot/efisys.bin` | El Torito EFI FAT image, when the EFI target exists |
| `efi/boot/boot<arch>.efi` | Firmware-standard removable-media entry |
| `efi/catv95/Boot/BCD`, `efi/catv95/Boot/rc95ldr.efi` | Canonical CATV 95 EFI boot store and loader |
| `efi/rc95ldr/*.efi` | RC95LDR, WINLOAD and Btrfs EFI modules |

The EFI files and FAT image are produced only when native EFI image targets
are available. BIOS bootable media retain the root `rc95ldr.sys` for disk
and hybrid boot, and `boot/rc95ldr.sys`, `boot/winload.exe` and
`boot/BCD-Template` for media-based deployment. Existing architecture-specific
loose payloads and support files remain available to Setup and regression
tests. Reusable Boot/PCAT and Boot/EFI assets in the WIMs are unchanged.
The obsolete ISO `loader/` directory is not emitted by these image rules.

Setup obtains the media root from its executable path. Welcome, boot-image
userinit and the command script prefer `sources/setup.exe` and can still
locate legacy architecture-specific installers. BIOS Setup resolves boot assets
from `boot/` first and uses the historical `loader/` path only on older media.
Installed-system BCD mirrors and BCDBOOT/BOOTSECT deployment contracts remain
unchanged; UEFI discovery prefers the CATV 95 store and falls back to the
Microsoft store if the former is absent.

## Verification

Configure the layout fixture for i386 and amd64 and run the ISO boot-image
contract script. Actual media validation also requires building both ISO
targets, inspecting the El Torito catalog, booting under BIOS/UEFI and
performing a WIM installation.
