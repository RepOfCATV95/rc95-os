
# EFI platform ID - Used for naming the EFI boot image on supported platforms.
if(ARCH STREQUAL "i386")
    if(NOT (SARCH STREQUAL "pc98" OR SARCH STREQUAL "xbox"))
        set(EFI_PLATFORM_ID "ia32")
    endif()
elseif(ARCH STREQUAL "amd64")
    set(EFI_PLATFORM_ID "x64")
elseif(ARCH STREQUAL "ia64")
    set(EFI_PLATFORM_ID "ia64")
elseif(ARCH STREQUAL "arm")
    set(EFI_PLATFORM_ID "arm")
elseif(ARCH STREQUAL "arm64")
    set(EFI_PLATFORM_ID "aa64")
else()
    message(FATAL_ERROR "Unknown ARCH '" ${ARCH} "', cannot generate a valid UEFI boot image filename.")
endif()

## efisys.bin (EFISYS: EFI/BOOT/boot<arch>.efi is RC95LDR, rc95ldr.efi)
# UEFI firmware starts the removable-media path directly, so the EFISYS FAT
# image carries no BIOS boot sector and has no FreeLoader dependency.
# rc95ldr_uefi (AMD64) is declared in rc95ldr/uefi/CMakeLists.txt.
# EFI/catv95/Boot/BCD is the UEFI BCD store built from the canonical template in
# bootloader/bootdata (see create_registry_hives); it is where RC95LDR looks on a GPT EFI System Partition.
set(_efisys_bcd_file ${CMAKE_BINARY_DIR}/boot/bootdata/uefi/BCD)
if(DEFINED EFI_PLATFORM_ID AND TARGET rc95ldr_uefi)
    add_custom_target(efisys
        COMMAND native-fatten ${CMAKE_CURRENT_BINARY_DIR}/efisys.bin -format 2880 EFIBOOT
            -mkdir EFI -mkdir EFI/BOOT -mkdir EFI/rc95ldr
            -mkdir EFI/catv95 -mkdir EFI/catv95/Boot
            -add $<TARGET_FILE:rc95ldr_uefi> EFI/BOOT/boot${EFI_PLATFORM_ID}.efi
            -add $<TARGET_FILE:rc95ldr_uefi> EFI/rc95ldr/rc95ldr.efi
            -add ${_efisys_bcd_file} EFI/catv95/Boot/BCD
        DEPENDS native-fatten rc95ldr_uefi
        VERBATIM)
    # bootdata is configured after this file; create_registry_hives adds the
    # same dependency when it runs second.
    if(TARGET bcd_hive_uefi)
        add_dependencies(efisys bcd_hive_uefi)
    endif()
endif()


# Create an 'empty' directory (guaranteed to be empty) to be able to add
# arbitrary empty directories to the ISO image using mkisofs.
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/empty)

# Retrieve the full paths to the generated boot files.
# - etfsboot.com must be the complete B95S + real-mode Stage-1 image.
#   The legacy etfsmbr.bin loader has a different on-disk contract (it searches
#   for /RC95LDR.SYS) and must never be substituted for that image.
# - rc95ldr_bios_cd_image generates the complete El Torito image, including
#   the B95I manifest and protected payload after its resident Stage-1 prefix.
# - BootCD and BootCDRegTest use that same noninteractive image.
set(_hybrid_mbr_file ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bootsect/hybrid_mbr.bin)
set(_etfsboot_file ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr/bios/rc95ldr_bios_cd_image.bin)
if(TARGET efisys)
    set(_efisys_file  ${CMAKE_CURRENT_BINARY_DIR}/efisys.bin) # get_target_property(_efisys_file  efisys  LOCATION)
endif()

# Create an mkisofs sort file that defines an explicit ordering to place the
# boot files at the beginning of the ISO image, making its analysis easier.
# See mkisofs/schilytools/mkisofs/README.sort for more details.
#
# As the default file sort weight is '0', give the boot files sort weights >= 1.
# Note that, sadly, '-sort' does not work using grafted points. As a result, we
# need in particular to use the boot catalog file "path" that mkisofs expects.
# Indeed, the boot catalog file name is appended to the first host-system path
# listed in the file list (whatever it is), and this does not work well if the
# first item is a graft point, especially if it's a file and not a directory.
#
# To fix that, the trick is to use, as the first file item, the empty directory
# created earlier. This ensures that:
# - the boot catalog file path is meaningful;
# - since its contents are included by mkisofs at the root of the ISO image,
#   using the empty directory ensures that no extra unwanted files are added.
#
set(ISO_SORT_FILE_DATA "\
${CMAKE_CURRENT_BINARY_DIR}/empty/boot.catalog 4
")
if(TARGET rc95ldr_bios_cd_image)
    string(APPEND ISO_SORT_FILE_DATA "${_etfsboot_file} 3\n")
endif()
if(TARGET efisys)
    string(APPEND ISO_SORT_FILE_DATA "${_efisys_file} 1\n")
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/bootfiles.sort ${ISO_SORT_FILE_DATA})

# ISO image identifier names
set(ISO_MANUFACTURER "Republic of CATV 95") # For both the publisher and the preparer
set(ISO_VOLNAME      "RC95")         # For both the Volume ID and the Volume set ID

# ISO image options
set(ISO_COMMON_OPTIONS
    -iso-level 4 -publisher ${ISO_MANUFACTURER} -preparer ${ISO_MANUFACTURER} -volid ${ISO_VOLNAME} -volset ${ISO_VOLNAME})
set(ISO_LAYOUT_OPTIONS
    -duplicates-once -no-cache-inodes -graft-points)
# Boot catalog and sorting files options
set(ISO_BOOT_FILES_OPTIONS
    -hide boot.catalog -sort ${CMAKE_CURRENT_BINARY_DIR}/bootfiles.sort)

## "El Torito" ISO boot options
# ISO_BOOT_OPTIONS; ISO_BOOT_OPTIONS_REGTEST (only for BootCDRegTest)

# BIOS-based PC boot entry and hybrid MBR (x86/x64 only)
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND TARGET rc95ldr_bios_cd_image)
    # The image target owns the complete El Torito contract, not just a
    # standalone boot sector or a protected-mode library.
    set(ISO_BOOT_OPTIONS
        -eltorito-platform x86 -eltorito-boot boot/etfsboot.com
        -no-emul-boot -boot-load-seg 0x07C0 -boot-load-size 68)
    set(ISO_BOOT_OPTIONS_REGTEST
        -eltorito-platform x86 -eltorito-boot boot/etfsboot.com
        -no-emul-boot -boot-load-seg 0x07C0 -boot-load-size 68)

    if(TARGET rc95ldr_bios_hybrid_image)
        set(ISO_HYBRID_DEPENDS rc95ldr_bios_hybrid_image native-isohybrid)
        set(ISO_HYBRID_BOOTCD
            COMMAND native-isohybrid -b ${_hybrid_mbr_file} -t 0x96 ${REACTOS_BINARY_DIR}/bootcd.iso)
        set(ISO_HYBRID_BOOTCDREGTEST
            COMMAND native-isohybrid -b ${_hybrid_mbr_file} -t 0x96 ${REACTOS_BINARY_DIR}/bootcdregtest.iso)
    endif()
endif()

if(ARCH STREQUAL "amd64" AND NOT TARGET rc95ldr_uefi)
    message(FATAL_ERROR
        "RC95LDR UEFI image target rc95ldr_uefi is required for AMD64. "
        "The ISO cannot be generated without the EFI System Partition/UEFI boot entry.")
elseif(DEFINED EFI_PLATFORM_ID AND NOT TARGET rc95ldr_uefi)
    message(STATUS
        "RC95LDR native UEFI handoff is AMD64-only; no EFI application is built for ${ARCH}.")
endif()

if(TARGET rc95ldr_uefi AND NOT RC95LDR_UEFI_NATIVE_PREPARATION)
    message(WARNING
        "The replacement rc95ldr.efi configuration has not established the native "
        "RC95 loader-block preparation contract. Verify native preparation and "
        "the AMD64 kernel handoff before shipping it as UEFI-bootable.")
endif()

if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND NOT TARGET rc95ldr_bios_cd_image)
    message(FATAL_ERROR
        "RC95LDR BIOS El Torito image target rc95ldr_bios_cd_image is required for ${ARCH}. "
        "The ISO cannot be generated without a BIOS boot entry; the legacy etfsmbr.bin "
        "loader is intentionally not used as a substitute.")
endif()

# EFI boot entry
if(TARGET efisys)
    set(ISO_BOOT_EFI_OPTIONS
        -eltorito-platform efi -eltorito-boot loader/efisys.bin -no-emul-boot)

    if(DEFINED ISO_BOOT_OPTIONS)
        list(APPEND ISO_BOOT_OPTIONS -eltorito-alt-boot)
        list(APPEND ISO_BOOT_OPTIONS_REGTEST -eltorito-alt-boot)
    endif()
    list(APPEND ISO_BOOT_OPTIONS ${ISO_BOOT_EFI_OPTIONS})
    list(APPEND ISO_BOOT_OPTIONS_REGTEST ${ISO_BOOT_EFI_OPTIONS})
endif()


# Create user profile directories in the LiveImage
function(add_allusers_profile_dirs _image_filelist _rootdir)
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Music=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Pictures=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Videos=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Favorites=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Documents=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/Public/Templates=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
endfunction()
function(add_user_profile_dirs _image_filelist _rootdir _username)
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/Network Shortcuts=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/Printer Shortcuts=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Local/Microsoft/Windows/INetCookies=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Local/Microsoft/Windows/INetCache=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Desktop=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Favorites=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Local/Microsoft/Windows/History=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Music=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Pictures=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Videos=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/Start Menu/Programs=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/Startup=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/SendTo=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/AppData/Roaming/Microsoft/Windows/Recent=${CMAKE_CURRENT_BINARY_DIR}/empty\n")

    file(APPEND ${_image_filelist} "${_rootdir}/${_username}/Templates=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
endfunction()


## BootCD
option(RC95_BOOTCD_LEGACY_LOOSE_LIVE "Include the loose LiveCD tree for legacy boot compatibility" OFF)
# Create the file list
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/bootcd.cmake.lst "${CMAKE_CURRENT_BINARY_DIR}/empty\n")

add_custom_target(bootcd
    COMMAND native-mkisofs -quiet -o ${REACTOS_BINARY_DIR}/bootcd.iso
        ${ISO_COMMON_OPTIONS} ${ISO_BOOT_OPTIONS} ${ISO_BOOT_FILES_OPTIONS} ${ISO_LAYOUT_OPTIONS}
        -path-list ${CMAKE_CURRENT_BINARY_DIR}/bootcd.$<CONFIG>.lst
    ${ISO_HYBRID_BOOTCD}
    DEPENDS ${ISO_HYBRID_DEPENDS} native-mkisofs
    VERBATIM)

## BootCDRegTest
# Create the file list
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/bootcdregtest.cmake.lst "${CMAKE_CURRENT_BINARY_DIR}/empty\n")

add_custom_target(bootcdregtest
    COMMAND native-mkisofs -quiet -o ${REACTOS_BINARY_DIR}/bootcdregtest.iso
        ${ISO_COMMON_OPTIONS} ${ISO_BOOT_OPTIONS_REGTEST} ${ISO_BOOT_FILES_OPTIONS} ${ISO_LAYOUT_OPTIONS}
        -path-list ${CMAKE_CURRENT_BINARY_DIR}/bootcdregtest.$<CONFIG>.lst
    ${ISO_HYBRID_BOOTCDREGTEST}
    DEPENDS ${ISO_HYBRID_DEPENDS} native-mkisofs
    VERBATIM)

## Boot WIM filesystem manifest (historical livecd name)
# Create the file list
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/livecd.cmake.lst "${CMAKE_CURRENT_BINARY_DIR}/empty\n")
# Create TEMP directory
file(APPEND ${CMAKE_CURRENT_BINARY_DIR}/livecd.cmake.lst "reactos/TEMP=${CMAKE_CURRENT_BINARY_DIR}/empty\n")

# Create user profile directories
file(APPEND ${CMAKE_CURRENT_BINARY_DIR}/livecd.cmake.lst "ProgramData/Microsoft/Windows/Start Menu/Programs/Startup=${CMAKE_CURRENT_BINARY_DIR}/empty\n")
add_allusers_profile_dirs(${CMAKE_CURRENT_BINARY_DIR}/livecd.cmake.lst "Users")
add_user_profile_dirs(${CMAKE_CURRENT_BINARY_DIR}/livecd.cmake.lst "Users" "Default")

# Compatibility dependency target for modules using FOR livecd. This is
# only the boot.wim manifest dependency graph; no standalone ISO is built.
add_custom_target(livecd)


if(TARGET efisys)
    # For devices such as USB drives, add also the EFI boot image into efi/boot.
    add_cd_file(TARGET efisys FILE ${CMAKE_CURRENT_BINARY_DIR}/efisys.bin DESTINATION loader NO_CAB FOR bootcd regtest)
endif()

# Capture the boot environment file list as the OS filesystem image used by RC95LDR.
# Keep the generated WIM outside the captured tree to avoid self-inclusion.
if(TARGET native-wimage)
    set(_wimage_target native-wimage)
elseif(TARGET wimage)
    set(_wimage_target wimage)
else()
    message(FATAL_ERROR "The Wimage host tool is required to produce boot.wim")
endif()

set(_boot_wim ${REACTOS_BINARY_DIR}/boot.wim)
set(_boot_wim_staging ${CMAKE_CURRENT_BINARY_DIR}/bootwim-root)
set(_boot_wim_script ${CMAKE_CURRENT_BINARY_DIR}/capture_boot_wim.cmake)
file(WRITE ${_boot_wim_script} [=[
file(STRINGS "${FILE_LIST}" _entries)
if(NOT _entries)
    message(FATAL_ERROR "WIM file list is empty: ${FILE_LIST}")
endif()
file(REMOVE_RECURSE "${STAGING_DIR}")
file(MAKE_DIRECTORY "${STAGING_DIR}")

foreach(_entry IN LISTS _entries)
    if(_entry STREQUAL "")
        continue()
    endif()
    # The first LiveCD manifest line is the empty-directory seed used by
    # mkisofs to anchor the ISO boot catalog. It is not a graft-point entry
    # and must not become a directory in the captured WIM.
    if(_entry STREQUAL "${CMAKE_CURRENT_LIST_DIR}/empty")
        continue()
    endif()
    string(FIND "${_entry}" "=" _separator)
    if(_separator LESS 1)
        message(FATAL_ERROR "Invalid LiveCD file-list entry: ${_entry}")
    endif()

    string(SUBSTRING "${_entry}" 0 ${_separator} _destination)
    if(INSTALL_IMAGE)
        string(REGEX REPLACE "^reactos(/|$)" "WINNT\\1" _destination "${_destination}")
    else()
    string(REGEX REPLACE "^reactos(/|$)" "Windows\\1" _destination "${_destination}")
    endif()
    math(EXPR _source_offset "${_separator} + 1")
    string(SUBSTRING "${_entry}" ${_source_offset} -1 _source)
    string(REPLACE "\\" "/" _normalized_destination "${_destination}")
    if(IS_ABSOLUTE "${_destination}" OR
       _normalized_destination MATCHES "(^|/)\\.\\.(/|$)")
        message(FATAL_ERROR "Unsafe LiveCD destination: ${_destination}")
    endif()
    if(NOT EXISTS "${_source}")
        message(FATAL_ERROR "LiveCD file is missing: ${_source}")
    endif()

    set(_staged_file "${STAGING_DIR}/${_destination}")
    if(IS_DIRECTORY "${_source}")
        file(MAKE_DIRECTORY "${_staged_file}")
    else()
        get_filename_component(_staged_directory "${_staged_file}" DIRECTORY)
        file(MAKE_DIRECTORY "${_staged_directory}")
        configure_file("${_source}" "${_staged_file}" COPYONLY)
    endif()
endforeach()

set(_capture_options)
if(BOOT_IMAGE)
    list(APPEND _capture_options --boot)
endif()
file(REMOVE "${OUTPUT}.tmp")
execute_process(
    COMMAND "${WIMAGE}" capture "${STAGING_DIR}" "${OUTPUT}.tmp" "${IMAGE_NAME}" ${_capture_options}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr)
if(NOT _result STREQUAL "0")
    message(FATAL_ERROR "Wimage failed to create ${OUTPUT}: ${_stderr}${_stdout}")
endif()
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
]=])

add_custom_target(bootwim
    COMMAND ${CMAKE_COMMAND}
        "-DFILE_LIST=${REACTOS_BINARY_DIR}/boot/livecd.$<CONFIG>.lst"
        "-DSTAGING_DIR=${_boot_wim_staging}"
        "-DWIMAGE=$<TARGET_FILE:${_wimage_target}>"
        "-DOUTPUT=${_boot_wim}"
        "-DIMAGE_NAME=RC95-OS Boot Environment"
        "-DBOOT_IMAGE=ON"
        -P ${_boot_wim_script}
    DEPENDS livecd ${_wimage_target}
    BYPRODUCTS "${_boot_wim}"
    VERBATIM)
add_cd_file(TARGET bootwim FILE ${_boot_wim}
    DESTINATION sources NAME_ON_CD boot.wim NO_CAB FOR bootcd regtest)


# Installation payload is independent of the live boot image.
set(_install_wim "${REACTOS_BINARY_DIR}/install.wim")
add_custom_target(installwim
    COMMAND ${CMAKE_COMMAND}
        "-DFILE_LIST=${REACTOS_BINARY_DIR}/boot/installwim.$<CONFIG>.lst"
        "-DSTAGING_DIR=${CMAKE_CURRENT_BINARY_DIR}/installwim-root"
        "-DWIMAGE=$<TARGET_FILE:${_wimage_target}>"
        "-DOUTPUT=${_install_wim}"
        "-DIMAGE_NAME=RC95-OS Installation"
        "-DINSTALL_IMAGE=ON"
        -P ${_boot_wim_script}
    DEPENDS ${_wimage_target}
    BYPRODUCTS "${_install_wim}"
    VERBATIM)
add_cd_file(TARGET installwim FILE ${_install_wim}
    DESTINATION sources NAME_ON_CD install.wim NO_CAB FOR bootcd regtest)
add_dependencies(bootcd bootwim installwim)
add_dependencies(bootcdregtest bootwim installwim)
