# Native RC95LDR installation layout.
#
# This file is included only after the RC95LDR subdirectory has declared its
# final executable targets. The build ARCH selects the matching i386 or
# amd64 WINLOAD image; BIOS and UEFI images remain separate binaries.

if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    if(TARGET rc95ldr_bios)
        add_cd_file(TARGET rc95ldr_bios
            DESTINATION . NO_CAB NAME_ON_CD rc95ldr.sys FOR bootcd regtest)
        # Setup copies these payloads from the installation medium's loader directory.
        add_cd_file(TARGET rc95ldr_bios
            DESTINATION loader NO_CAB NAME_ON_CD rc95ldr.sys FOR bootcd regtest)
    endif()

    if(TARGET winload_bios)
        add_cd_file(TARGET winload_bios
            DESTINATION reactos/system32 NO_CAB NAME_ON_CD winload.exe FOR bootcd regtest)
        add_cd_file(TARGET winload_bios
            DESTINATION loader NO_CAB NAME_ON_CD winload.exe FOR bootcd regtest)
    endif()
endif()

if(DEFINED EFI_PLATFORM_ID AND TARGET rc95ldr_uefi)
    # Install RC95LDR in its private EFI directory and also publish the
    # architecture-standard removable-media bootstrap path.
    add_cd_file(TARGET rc95ldr_uefi
        DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD rc95ldr.efi FOR bootcd regtest)
    add_cd_file(TARGET rc95ldr_uefi
        DESTINATION efi/boot NO_CAB NAME_ON_CD boot${EFI_PLATFORM_ID}.efi FOR bootcd regtest)
endif()

if(DEFINED EFI_PLATFORM_ID AND TARGET winload_uefi)
    add_cd_file(TARGET winload_uefi
        DESTINATION reactos/system32 NO_CAB NAME_ON_CD winload.efi FOR bootcd regtest)
    add_cd_file(TARGET winload_uefi
        DESTINATION loader NO_CAB NAME_ON_CD winload.efi FOR bootcd regtest)
endif()

if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND TARGET rc95ldr_bios_cd_image)
    # Complete B95S + Stage-1 El Torito image (BIOS, ISO 9660 medium only).
    # boot/etfsboot.com is the ISO 9660 boot sector the El Torito catalog points
    # at (boot/boot_images.cmake). The loader/ copy keeps older tooling working;
    # identical content, one image build.
    add_cd_file(FILE ${_etfsboot_file} DESTINATION boot NAME_ON_CD etfsboot.com NO_CAB FOR bootcd regtest)
    add_cd_file(FILE ${_etfsboot_file} DESTINATION loader NAME_ON_CD etfsboot.com NO_CAB FOR bootcd regtest)
    add_dependencies(bootcd rc95ldr_bios_cd_image)
    add_dependencies(bootcdregtest rc95ldr_bios_cd_image)
endif()

if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    if(TARGET rc95ldr_veneer_bios_image)
        add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/veneer_vnr1.bin
            DESTINATION loader NO_CAB NAME_ON_CD veneer.exe FOR bootcd regtest)
        add_dependencies(bootcd rc95ldr_veneer_bios_image)
        add_dependencies(bootcdregtest rc95ldr_veneer_bios_image)
    endif()
    # mkbtrfs is the native PE module (entry Rc95MkBtrfsModuleEntry) that the BIOS
    # module loader runs; its target is declared in rc95ldr/mkbtrfs.
    if(TARGET mkbtrfs)
        add_cd_file(TARGET mkbtrfs
            DESTINATION loader NO_CAB NAME_ON_CD mkbtrfs.exe FOR bootcd regtest)
    endif()
endif()

if(DEFINED EFI_PLATFORM_ID)
    if(TARGET veneer_uefi)
        add_cd_file(TARGET veneer_uefi
            DESTINATION loader NO_CAB NAME_ON_CD veneer.efi FOR bootcd regtest)
    endif()
    if(TARGET mkbtrfs_uefi)
        add_cd_file(TARGET mkbtrfs_uefi
            DESTINATION loader NO_CAB NAME_ON_CD mkbtrfs.efi FOR bootcd regtest)
    endif()
endif()

# Native RC95LDR ISO-hybrid MBR template. native-isohybrid requires a complete
# 512-byte MBR template and patches its partition metadata beginning at offset 432.
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND TARGET rc95ldr_bootsect AND TARGET rc95ldr_bios)
    add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/hybrid_mbr.bin
        DESTINATION loader NAME_ON_CD rc95ldr-hybrid-mbr.bin NO_CAB FOR bootcd)
    set(_rc95ldr_bootsect_dir ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect)
    foreach(_bootsect_file IN ITEMS
            regular_mbr.bin
            veneer_mbr.bin
            fat_mbr.bin
            fat16_mbr.bin
            ntfs_mbr.bin
            btrfs_mbr.bin)
        add_cd_file(FILE ${_rc95ldr_bootsect_dir}/${_bootsect_file}
            DESTINATION loader NO_CAB FOR bootcd regtest)
    endforeach()
    add_dependencies(bootcd rc95ldr_bootsect)
    add_dependencies(bootcdregtest rc95ldr_bootsect)
endif()

# \boot\boot.sdi: the RAM disk container named by the BCD {ramdiskoptions}
# object (ramdisksdipath). The WIM it hosts is sources\boot.wim, referenced by
# the loader's ramdisk device. Generated, deterministic, no binary in the tree.
if(NOT Python3_EXECUTABLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()
set(_rc95ldr_boot_sdi ${CMAKE_BINARY_DIR}/boot/boot.sdi)
add_custom_command(
    OUTPUT ${_rc95ldr_boot_sdi}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/rc95ldr/tools/mksdi.py
            --output ${_rc95ldr_boot_sdi}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/rc95ldr/tools/mksdi.py
    VERBATIM)
add_custom_target(rc95ldr_boot_sdi DEPENDS ${_rc95ldr_boot_sdi})
add_cd_file(FILE ${_rc95ldr_boot_sdi} TARGET rc95ldr_boot_sdi
    DESTINATION boot NO_CAB FOR bootcd regtest)
