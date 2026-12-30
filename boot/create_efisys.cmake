# PROJECT:    RC95-OS boot image build
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Size and generate the El Torito EFI System Partition image.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# Executed at build time: the loader's exact size depends on the compiler,
# architecture, optimization and debug configuration. Both paths contain a
# copy of the EFI executable, and the BCD plus FAT allocation overhead must
# fit as well. Keep a minimum 4 MiB and reserve 1 MiB for filesystem overhead.
foreach(_arg FATTEN LOADER BCD OUTPUT PLATFORM)
    if(NOT DEFINED ${_arg} OR "${${_arg}}" STREQUAL "")
        message(FATAL_ERROR "Missing EFISYS argument: ${_arg}")
    endif()
endforeach()

file(SIZE "${LOADER}" _loader_bytes)
file(SIZE "${BCD}" _bcd_bytes)
if(_loader_bytes EQUAL 0 OR _bcd_bytes EQUAL 0)
    message(FATAL_ERROR "Empty EFI loader or BCD store")
endif()

# Round up to a 1 MiB boundary, including space for two independently
# cluster-rounded copies and FAT/root/directory metadata.
math(EXPR _sectors "((2 * ${_loader_bytes} + ${_bcd_bytes} + 1048576 + 1048575) / 1048576) * 2048")
if(_sectors LESS 8192)
    set(_sectors 8192)
endif()
# El Torito's no-emulation sector count is a 16-bit field. Fail clearly
# rather than create an image that cannot be represented in the catalog.
if(_sectors GREATER 65535)
    message(FATAL_ERROR "EFI system image requires ${_sectors} sectors; El Torito limit is 65535")
endif()

set(_temporary "${OUTPUT}.tmp")
file(REMOVE "${_temporary}")
message(STATUS "Generating EFI System Partition: ${_sectors} sectors")
execute_process(COMMAND "${FATTEN}" "${_temporary}" -format ${_sectors} EFIBOOT
    -mkdir EFI -mkdir EFI/BOOT -mkdir EFI/catv95 -mkdir EFI/catv95/Boot
    -add "${LOADER}" "EFI/BOOT/boot${PLATFORM}.efi"
    -add "${LOADER}" "EFI/catv95/Boot/rc95ldr.efi"
    -add "${BCD}" "EFI/catv95/Boot/BCD"
    RESULT_VARIABLE _status)
if(NOT "${_status}" STREQUAL "0")
    file(REMOVE "${_temporary}")
    message(FATAL_ERROR "fatten failed generating EFI system image: ${_status}")
endif()
file(RENAME "${_temporary}" "${OUTPUT}")
