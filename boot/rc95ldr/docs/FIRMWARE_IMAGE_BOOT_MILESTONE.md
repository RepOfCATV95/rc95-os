# RC95LDR firmware image and NTFS boot milestone

Status: **active — first integration milestone**

Target branch: `work/rc95ldr-bootloader-rearchitecture`  
Baseline branch: `catv95ntc2`

This milestone converts the existing RC95LDR libraries, firmware adapters, and
boot-sector pieces into reproducible firmware-loadable images, then proves a
minimal end-to-end Windows-on-NTFS boot path independently of FreeLoader.

It does not declare RC95LDR standalone or retire FreeLoader. Those decisions
remain gated on the full WINLOAD/kernel handoff and Setup migration.

## Current source-tree facts

- `boot/rc95ldr/uefi/CMakeLists.txt` currently defines
  `rc95ldr_uefi_discovery`, `rc95ldr_winload_uefi_entry`, and
  `rc95ldr_uefi_image_entry` as static libraries. It does not define the
  final `rc95ldr_uefi` EFI application target consumed by
  `boot/rc95ldr/boot_images.cmake`.
- The UEFI image-entry contract requires one image-lifetime
  `RC95LDR_UEFI_IMAGE_BOOT_CONFIG` definition and an entry symbol
  `Rc95LdrUefiImageEntry`. The configuration's platform startup callbacks
  must provide real memory-map, loader metadata, and kernel-handoff behavior;
  do not substitute stubs and label the image bootable.
- `boot/rc95ldr/bios/CMakeLists.txt` builds platform/entry/stage libraries
  and several flat bootstrap payloads. The image-install rules expect a final
  `rc95ldr_bios` target, but a complete final executable/image target and
  its packaging inputs must be verified before claiming BIOS deployment.
- The UEFI native Windows discovery route uses BCD, partition discovery, and
  NTFS provider integration. The RC95 UEFI image's separate WIM boot mode is
  not evidence that Windows-on-NTFS boot works.
- The native NTFS implementation is not yet complete for ordinary directory
  and file-data traversal in all paths. The existing FreeLoader ARC bridge is
  still identified as a compatibility path in the RC95LDR README. Do not
  claim native NTFS boot until the exact production route is shown not to
  depend on that bridge.
- Registered host tests are not evidence of execution. Every build/test result
  must include the exact architecture, toolchain, configuration, and command.

## Phase 1 — final firmware image targets

### UEFI

- [ ] Define a single production EFI application target named
      `rc95ldr_uefi` for each supported EFI architecture.
- [ ] Link `rc95ldr_uefi_image_entry` and set the PE/COFF entry point to
      `Rc95LdrUefiImageEntry`.
- [ ] Provide exactly one writable
      `Rc95LdrUefiImageBootConfiguration` per final image.
- [ ] Supply real platform startup/request/memory-map/kernel-handoff callbacks;
      reject unsupported configurations rather than linking placeholder
      callbacks.
- [ ] Verify PE machine type, subsystem, entry-point RVA, image sections,
      relocations, and firmware ABI.
- [ ] Install the target through the existing EFI image packaging rules and
      verify the architecture-standard removable-media path.

### BIOS

- [ ] Define a final native BIOS image target named `rc95ldr_bios` for the
      supported architecture/configuration.
- [ ] Link the BIOS platform, protected-mode WINLOAD entry, stage coordinator,
      and architecture-specific transfer/transition implementation.
- [ ] Produce and validate the complete Stage-0 + Stage-1 + B95I payload
      layout; check all physical load ranges, sector offsets, CRCs, and size
      limits as part of the build.
- [ ] Make the image packaging inputs explicit and reproducible. Do not rely
      on a developer-local prebuilt binary.
- [ ] Verify the final executable/image format and that the entry path has no
      unresolved FreeLoader symbols or runtime dependency.

## Phase 2 — native NTFS boot-volume path

- [ ] Complete bounded NTFS directory traversal and ordinary file reads needed
      to locate and load BCD, WINLOAD, the system hive, and boot-start drivers.
- [ ] Exercise resident and non-resident attributes, fragmented MFT/data runs,
      sparse files, large files, sector sizes, malformed metadata, and
      truncated/overflowing extents.
- [ ] Keep FAT32 ESP access and NTFS Windows-volume access as distinct
      providers; do not assume the ESP and OS volume are the same partition.
- [ ] Resolve BCD device/osdevice identities against actual MBR/GPT disk and
      partition identities; fail closed on missing or ambiguous matches.
- [ ] Ensure the production path uses RC95LDR-owned block, partition,
      filesystem, BCD, and image-loading interfaces. FreeLoader may remain as
      an explicit fallback, but must not be hidden inside a claimed native
      boot test.
- [ ] Validate the selected WINLOAD module ABI and reject incompatible loader
      families before invoking an entry point.

## Phase 3 — reproducible boot qualification

For every passing run, retain the exact build command, image hash, emulator
version/configuration, firmware version, serial/debug log, and result.

| Test | Required result |
| --- | --- |
| UEFI x64 + GPT + FAT32 ESP + NTFS OS | BCD selected and RC95LDR-owned path reaches matching RC95 WINLOAD |
| UEFI x86 where supported | Same contract with correct IA32 EFI image/ABI |
| BIOS i386 + MBR + NTFS OS | Stage-0/Stage-1 load the validated payload and reach matching RC95 WINLOAD |
| BIOS AMD64 where supported | Real-mode/long-mode transition and native handoff pass emulator validation |
| Corrupt BCD / malformed GPT / malformed NTFS | Deterministic diagnostic; no transfer |
| Missing WINLOAD / wrong ABI / short read | Deterministic diagnostic; no fallback to an unrelated OS |
| Child returns or fails | All firmware-owned handles, mappings, and allocations follow the documented cleanup rules |

Host regression tests must pass before firmware tests. Firmware tests must
then run under QEMU with OVMF for UEFI and an appropriate SeaBIOS/BIOS setup
for BIOS. Physical firmware qualification follows emulator success.

## Exit criteria

This milestone is complete only when:

1. Final UEFI and BIOS image targets build reproducibly from a clean tree.
2. Their packaged images are the exact images consumed by the boot media.
3. The UEFI NTFS and BIOS NTFS paths pass the end-to-end tests above without
   relying on FreeLoader's ARC/NTFS bridge.
4. Negative tests fail closed and produce useful stage/error diagnostics.
5. Results and logs are committed or attached to the CI run.

The milestone does **not** include FreeLoader removal, full Setup migration,
Btrfs boot qualification, WIM/ramdisk qualification, or final production
standalone declaration. Those remain subsequent milestones.
