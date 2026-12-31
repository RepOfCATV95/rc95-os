# PROJECT:    RC95-OS build system tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise target compiler version gates
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

include("${CMAKE_CURRENT_LIST_DIR}/../toolchain-versions.cmake")

if(DEFINED TEST_ARCH)
    set(ARCH "${TEST_ARCH}")
    set(CMAKE_SIZEOF_VOID_P "${TEST_POINTER_SIZE}")
    set(MSVC TRUE)
    set(CMAKE_C_COMPILER_ARCHITECTURE_ID "${TEST_C_ARCH}")
    set(CMAKE_CXX_COMPILER_ARCHITECTURE_ID "${TEST_CXX_ARCH}")
    rc95_check_target_architecture()
    return()
endif()

if(DEFINED TEST_ID)
    set(CMAKE_C_COMPILER_ID "${TEST_ID}")
    set(CMAKE_C_COMPILER_VERSION "${TEST_VERSION}")
    rc95_check_target_compiler(C)
    return()
endif()

function(check_compiler id version accepted)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DTEST_ID=${id}"
        "-DTEST_VERSION=${version}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(accepted)
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "Expected ${id} ${version} to pass: ${output}${error}")
        endif()
    elseif(result STREQUAL "0")
        message(FATAL_ERROR "Unexpectedly accepted ${id} ${version}")
    endif()
endfunction()

check_compiler(GNU 16.2.0 TRUE)
check_compiler(GNU 8.4.0 FALSE)
check_compiler(GNU 16.1.0 FALSE)
check_compiler(Clang 24.0.0 TRUE)
check_compiler(Clang 13.0.1 FALSE)
check_compiler(Clang 24.0.1 FALSE)
check_compiler(MSVC 19.29 FALSE)
check_compiler(MSVC 19.30 TRUE)
check_compiler(MSVC 19.44 TRUE)
check_compiler(MSVC 20.00 TRUE)
check_compiler(AppleClang 24.0.0 FALSE)

function(check_architecture arch pointer_size c_arch cxx_arch accepted)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DTEST_ARCH=${arch}"
        "-DTEST_POINTER_SIZE=${pointer_size}" "-DTEST_C_ARCH=${c_arch}"
        "-DTEST_CXX_ARCH=${cxx_arch}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(accepted)
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "Expected ${arch} ${c_arch}/${cxx_arch} to pass: ${output}${error}")
        endif()
    elseif(result STREQUAL "0")
        message(FATAL_ERROR "Unexpectedly accepted ${arch} ${c_arch}/${cxx_arch}")
    endif()
endfunction()

check_architecture(i386 4 X86 X86 TRUE)
check_architecture(amd64 8 x64 x64 TRUE)
check_architecture(arm64 8 ARM64 ARM64 TRUE)
check_architecture(i386 8 x64 x64 FALSE)
check_architecture(amd64 4 X86 X86 FALSE)
check_architecture(arm64 8 x64 x64 FALSE)
check_architecture(amd64 8 x64 ARM64 FALSE)
