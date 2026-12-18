# Native RC95LDR installation layout.
#
# This file is included only after the RC95LDR subdirectory has declared its
# final executable targets. The build ARCH selects the matching i386 or
# amd64 WINLOAD image; BIOS and UEFI images remain separate binaries.
#
#   BIOS (x86)    winload.exe     target winload_bios   PE module, entry Rc95WinloadModuleEntry
#                 rc95ldr.sys     target rc95ldr_bios   flat payload produced from the native
#                                                       PE/ELF link by the selected toolchain
#                 veneer.exe      rc95ldr_veneer_bios_image (flat VNR1 image the Btrfs boot
#                                 sectors load). The veneer PE module (target veneer_bios) is
#                                 NOT staged under that name.
#   UEFI (amd64)  rc95ldr.efi     target rc95ldr_uefi   image_config.c platform
#                 winload.efi     target winload_uefi   module, V2 handoff
#                 veneer.efi      target veneer_uefi    module, V2 handoff
#                 mkbtrfs.efi     target mkbtrfs_uefi   application, V2 handoff
#
# A target that is not declared is not staged. boot/boot_images.cmake fails
# configuration when a required final x86 BIOS or AMD64 UEFI boot target is
# absent instead of silently producing media without that boot path.

if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    # rc95ldr_bios (rc95ldr.sys) is declared by the BIOS payload image build.
    if(TARGET rc95ldr_bios AND RC95LDR_BIOS_PAYLOAD_FILE)
        add_wim_boot_file(rc95ldr_bios "${RC95LDR_BIOS_PAYLOAD_FILE}" PCAT rc95ldr.sys)
        add_cd_file(FILE ${RC95LDR_BIOS_PAYLOAD_FILE} TARGET rc95ldr_bios
            DESTINATION . NO_CAB NAME_ON_CD rc95ldr.sys FOR bootcd regtest)
        add_cd_file(FILE ${RC95LDR_BIOS_PAYLOAD_FILE} TARGET rc95ldr_bios
            DESTINATION reactos/system32 NAME_ON_CD rc95ldr.sys FOR all)
        # Setup copies these payloads from the installation medium's loader directory.
        add_cd_file(FILE ${RC95LDR_BIOS_PAYLOAD_FILE} TARGET rc95ldr_bios
            DESTINATION loader NO_CAB NAME_ON_CD rc95ldr.sys FOR bootcd regtest)
    endif()

    if(TARGET winload_bios)
        add_wim_boot_file(winload_bios "$<TARGET_FILE:winload_bios>" PCAT winload.exe)
        add_cd_file(TARGET winload_bios DESTINATION reactos/system32 FOR all)
        add_cd_file(TARGET winload_bios
            DESTINATION reactos/system32 NO_CAB NAME_ON_CD winload.exe FOR bootcd regtest)
        add_cd_file(TARGET winload_bios
            DESTINATION loader NO_CAB NAME_ON_CD winload.exe FOR bootcd regtest)
    endif()
endif()

if(DEFINED EFI_PLATFORM_ID AND TARGET rc95ldr_uefi)
    add_wim_boot_file(rc95ldr_uefi "$<TARGET_FILE:rc95ldr_uefi>" EFI rc95ldr.efi)
    add_wim_boot_file(rc95ldr_uefi "$<TARGET_FILE:rc95ldr_uefi>" EFI bootmgfw.efi)
    add_cd_file(TARGET rc95ldr_uefi DESTINATION reactos/system32 FOR all)
    # Install RC95LDR in its private EFI directory and also publish the
    # architecture-standard removable-media bootstrap path.
    add_cd_file(TARGET rc95ldr_uefi
        DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD rc95ldr.efi FOR bootcd regtest)
    add_cd_file(TARGET rc95ldr_uefi
        DESTINATION loader NO_CAB NAME_ON_CD rc95ldr.efi FOR bootcd regtest)
    add_cd_file(TARGET rc95ldr_uefi
        DESTINATION efi/boot NO_CAB NAME_ON_CD boot${EFI_PLATFORM_ID}.efi FOR bootcd regtest)
endif()

if(DEFINED EFI_PLATFORM_ID AND TARGET winload_uefi)
    add_wim_boot_file(winload_uefi "$<TARGET_FILE:winload_uefi>" EFI winload.efi)
    add_cd_file(TARGET winload_uefi DESTINATION reactos/system32 FOR all)
    add_cd_file(TARGET winload_uefi
        DESTINATION reactos/system32 NO_CAB NAME_ON_CD winload.efi FOR bootcd regtest)
    add_cd_file(TARGET winload_uefi
        DESTINATION loader NO_CAB NAME_ON_CD winload.efi FOR bootcd regtest)
    add_cd_file(TARGET winload_uefi
        DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD winload.efi FOR bootcd regtest)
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
        add_wim_boot_file(rc95ldr_veneer_bios_image "${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/veneer_vnr1.bin" PCAT veneer.exe)
        add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/veneer_vnr1.bin
            DESTINATION loader NO_CAB NAME_ON_CD veneer.exe FOR bootcd regtest)
        add_dependencies(bootcd rc95ldr_veneer_bios_image)
        add_dependencies(bootcdregtest rc95ldr_veneer_bios_image)
    endif()
    # mkbtrfs is the native PE module (entry Rc95MkBtrfsModuleEntry) that the BIOS
    # module loader runs; its target is declared in rc95ldr/mkbtrfs.
    if(TARGET mkbtrfs)
        add_wim_boot_file(mkbtrfs "$<TARGET_FILE:mkbtrfs>" PCAT mkbtrfs.exe)
        add_cd_file(TARGET mkbtrfs
            DESTINATION loader NO_CAB NAME_ON_CD mkbtrfs.exe FOR bootcd regtest)
    endif()
endif()

if(DEFINED EFI_PLATFORM_ID)
    if(TARGET veneer_uefi)
        add_wim_boot_file(veneer_uefi "$<TARGET_FILE:veneer_uefi>" EFI veneer.efi)
        add_cd_file(TARGET veneer_uefi
            DESTINATION loader NO_CAB NAME_ON_CD veneer.efi FOR bootcd regtest)
        add_cd_file(TARGET veneer_uefi
            DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD veneer.efi FOR bootcd regtest)
    endif()
    if(TARGET mkbtrfs_uefi)
        add_wim_boot_file(mkbtrfs_uefi "$<TARGET_FILE:mkbtrfs_uefi>" EFI mkbtrfs.efi)
        add_cd_file(TARGET mkbtrfs_uefi
            DESTINATION loader NO_CAB NAME_ON_CD mkbtrfs.efi FOR bootcd regtest)
        add_cd_file(TARGET mkbtrfs_uefi
            DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD mkbtrfs.efi FOR bootcd regtest)
    endif()
endif()

# Native RC95LDR ISO-hybrid MBR template. native-isohybrid requires a complete
# 512-byte MBR template and patches its partition metadata beginning at offset 432.
if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    if(TARGET rc95ldr_bios_hybrid_image)
        add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/hybrid_mbr.bin
            DESTINATION loader NAME_ON_CD rc95ldr-hybrid-mbr.bin NO_CAB FOR bootcd)
        add_dependencies(bootcd rc95ldr_bios_hybrid_image)
        add_dependencies(bootcdregtest rc95ldr_bios_hybrid_image)
    endif()
    if(TARGET rc95ldr_bootsect)
        set(_rc95ldr_bootsect_dir ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect)
        foreach(_bootsect_file IN ITEMS
                regular_mbr.bin
                veneer_mbr.bin
                fat_mbr.bin
                fat16_mbr.bin
                ntfs_mbr.bin
                btrfs_mbr.bin)
            add_wim_boot_file(rc95ldr_bootsect "${_rc95ldr_bootsect_dir}/${_bootsect_file}" PCAT "${_bootsect_file}")
            add_cd_file(FILE ${_rc95ldr_bootsect_dir}/${_bootsect_file}
                DESTINATION loader NO_CAB FOR bootcd regtest)
        endforeach()
        add_dependencies(bootcd rc95ldr_bootsect)
        add_dependencies(bootcdregtest rc95ldr_bootsect)
    endif()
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
