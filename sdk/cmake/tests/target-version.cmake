# PROJECT:    RC95-OS build configuration tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify that NT compatibility settings remain coherent.
# COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors

cmake_minimum_required(VERSION 3.17)
include(CMakeDependentOption)
set(ARCH i386)
set(CONFIG "${CMAKE_CURRENT_LIST_DIR}/../config.cmake")

function(expect variable expected)
    if(NOT "${${variable}}" STREQUAL "${expected}")
        message(FATAL_ERROR "${variable}: expected ${expected}, got ${${variable}}")
    endif()
endfunction()

function(check_target nt major minor ntddi build qfe ie)
    # Function scopes model independent CMake configure passes while retaining
    # the cache, including user overrides.
    include("${CONFIG}")
    expect(REACTOS_TARGET_NT "${nt}")
    expect(DLL_EXPORT_VERSION "${nt}")
    expect(REACTOS_NT_MAJOR "${major}")
    expect(REACTOS_NT_MINOR "${minor}")
    expect(REACTOS_TARGET_NTDDI "${ntddi}")
    expect(REACTOS_PRODUCT_BUILD "${build}")
    expect(REACTOS_PRODUCT_QFE "${qfe}")
    expect(REACTOS_TARGET_IE "${ie}")
    if(nt STREQUAL "0x601")
        expect(RC95_KERNEL_ABI_NT "0x600")
        expect(RC95_KERNEL_ABI_NTDDI "0x06000200")
    else()
        expect(RC95_KERNEL_ABI_NT "${nt}")
        expect(RC95_KERNEL_ABI_NTDDI "${ntddi}")
    endif()
endfunction()

check_target(0x600 6 0 0x06000200 6003 20489 0x700)

set(REACTOS_TARGET_NT 0x601 CACHE STRING "" FORCE)
check_target(0x601 6 1 0x06010100 7601 17514 0x800)

set(REACTOS_TARGET_NT 0x0502 CACHE STRING "" FORCE)
check_target(0x502 5 2 0x05020200 3790 3959 0x603)

set(REACTOS_TARGET_NT 1536 CACHE STRING "" FORCE)
check_target(0x600 6 0 0x06000200 6003 20489 0x700)

set(REACTOS_PRODUCT_BUILD 6002 CACHE STRING "" FORCE)
check_target(0x600 6 0 0x06000200 6002 20489 0x700)
