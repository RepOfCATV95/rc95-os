# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Final image sources must not depend on FreeLoader
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# The final image sources (platform configuration and module entries) must not
# depend on legacy FreeLoader: no include of a FreeLoader header and no use of
# its tree. Checked on exactly the files that make up rc95ldr.efi's platform and
# the module entry points; the broader boundary check covers the rest of the tree.
#   cmake -DRC95LDR_DIR=<boot/rc95ldr> -P check_freeldr_free_images.cmake
if(NOT IS_DIRECTORY "${RC95LDR_DIR}")
    message(FATAL_ERROR "RC95LDR_DIR must name boot/rc95ldr")
endif()
set(_files
    uefi/image_config.c
    bios/image_config.c
    bios/include/rc95ldrbiosimage.h
    uefi/winload_platform.c
    uefi/include/rc95ldruefiwinloadplatform.h
    uefi/winload_module.c
    uefi/veneer_module.c
    winload/module_entry.c
    winload/include/rc95ldrwinloadmodule.h
    veneer/module_entry.c
    veneer/include/veneer_module.h
    bios/winload_module.c)
set(_violations "")
foreach(_f IN LISTS _files)
    if(NOT EXISTS "${RC95LDR_DIR}/${_f}")
        list(APPEND _violations "${_f}: missing")
        continue()
    endif()
    file(READ "${RC95LDR_DIR}/${_f}" _c)
    if(_c MATCHES "#[ \t]*include[ \t]*[<\"][^>\"]*(freeldr|FREELDR|boot/freeldr|ntldr)[^>\"]*[>\"]")
        list(APPEND _violations "${_f}: includes a FreeLoader header")
    endif()
    if(_c MATCHES "(^|[^A-Za-z0-9_])(Fr[A-Z][A-Za-z0-9_]*|Mm[A-Z][A-Za-z0-9_]*|Arc[A-Z][a-z][A-Za-z0-9_]*)[ \t\r\n]*\\(" AND
       NOT _f MATCHES "winload_platform.c")
        list(APPEND _violations "${_f}: calls a FreeLoader-style API")
    endif()
endforeach()
# CMake side: the image targets must link only RC95LDR libraries and the CRT shims.
file(READ "${RC95LDR_DIR}/uefi/CMakeLists.txt" _cm)
if(_cm MATCHES "freeldr|FREELDR|uefildr")
    list(APPEND _violations "uefi/CMakeLists.txt: references FreeLoader")
endif()
if(_violations)
    string(JOIN "\n  " _r ${_violations})
    message(FATAL_ERROR "FreeLoader dependency in the final image sources:\n  ${_r}")
endif()
message(STATUS "final image sources are FreeLoader-free")
