# PROJECT:    RC95-OS host tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    WOW64 toolchain selection regression matrix
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>

include("${CMAKE_CURRENT_LIST_DIR}/../wow64.cmake")
function(check target host expected)
    rc95_wow64_guest_toolchain("${target}" "${host}" result)
    if(NOT result STREQUAL expected)
        message(FATAL_ERROR "${host} -> ${target}: ${result}, expected ${expected}")
    endif()
endfunction()
# MSVC/clang-cl host spelling, GCC/Clang host spelling, native x86 and ARM.
check(i386 x64 ON)
check(x86 AMD64 ON)
check(i386 x86_64 ON)
check(amd64 x64 OFF)
check(amd64 x86_64 OFF)
check(i386 x86 OFF)
check(arm64 x64 OFF)
check(i386 aarch64 OFF)

function(check_startup target host cross_os guest expected)
    rc95_wow64_startup_toolchain("${target}" "${host}" "${cross_os}" "${guest}" result)
    if(NOT result STREQUAL expected)
        message(FATAL_ERROR "${host} -> ${target}: startup ${result}, expected ${expected}")
    endif()
endfunction()
check_startup(amd64 x86 OFF ON ON)
check_startup(amd64 x64 OFF ON OFF)
check_startup(amd64 x86 OFF OFF OFF)
check_startup(amd64 x86_64 ON ON ON)
check_startup(i386 x64 OFF ON OFF)
