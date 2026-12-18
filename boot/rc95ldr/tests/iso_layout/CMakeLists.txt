# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Configure-time ISO layout contract for the RC95LDR boot images
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# Configure-time test: includes the real rc95ldr/boot_images.cmake against
# stand-in targets and asserts where each file lands on the ISO.
#   cmake -S iso_layout -B <dir> -DBOOT_DIR=<ReactOS boot/> -DARCH=<i386|amd64>
cmake_minimum_required(VERSION 3.16)
project(rc95ldr_iso_layout NONE)
if(NOT BOOT_DIR OR NOT EXISTS "${BOOT_DIR}/rc95ldr/boot_images.cmake")
    message(FATAL_ERROR "BOOT_DIR must name ReactOS boot/")
endif()
if(NOT ARCH)
    set(ARCH amd64)
endif()
set(EFI_PLATFORM_ID x64)
find_package(Python3 COMPONENTS Interpreter)
set(_etfsboot_file ${CMAKE_BINARY_DIR}/rc95ldr/bios/rc95ldr_bios_cd_image.bin)

set(_standins rc95ldr_bios winload_bios rc95ldr_bios_cd_image rc95ldr_veneer_bios_image
    rc95ldr_bootsect mkbtrfs rc95ldr_uefi winload_uefi veneer_uefi bootcd bootcdregtest)
foreach(_t IN LISTS _standins)
    add_custom_target(${_t})
endforeach()

set(_log "")
function(add_cd_file)
    cmake_parse_arguments(A "NO_CAB" "TARGET;DESTINATION;NAME_ON_CD" "FILE;FOR" ${ARGN})
    if(A_FILE AND NOT A_NAME_ON_CD)
        list(GET A_FILE 0 _first)
        get_filename_component(A_NAME_ON_CD "${_first}" NAME)
    endif()
    if(A_TARGET AND NOT A_NAME_ON_CD AND NOT A_FILE)
        set(A_NAME_ON_CD "${A_TARGET}")
    endif()
    set(_log "${_log};${A_DESTINATION}/${A_NAME_ON_CD}" PARENT_SCOPE)
endfunction()

include(${BOOT_DIR}/rc95ldr/boot_images.cmake)

function(expect_file _path)
    list(FIND _log "${_path}" _i)
    if(_i LESS 0)
        message(FATAL_ERROR "ISO layout: expected ${_path}\n  staged: ${_log}")
    endif()
endfunction()
expect_file("boot/etfsboot.com")        # ISO 9660 boot sector (El Torito target)
expect_file("loader/etfsboot.com")      # compatibility copy
expect_file("loader/mkbtrfs.exe")
expect_file("loader/veneer.exe")
expect_file("boot/boot.sdi")            # ramdisksdipath
expect_file("reactos/system32/winload.exe")
expect_file("efi/boot/boot${EFI_PLATFORM_ID}.efi")
expect_file("efi/rc95ldr/rc95ldr.efi")
expect_file("reactos/system32/winload.efi")
expect_file("loader/veneer.efi")
message(STATUS "ISO layout contract OK (${ARCH}): ${_log}")
