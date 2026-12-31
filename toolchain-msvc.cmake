
# pass variables necessary for the toolchain (needed for try_compile)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARCH USE_CLANG_CL RC95_CLANG_CL)
list(REMOVE_DUPLICATES CMAKE_TRY_COMPILE_PLATFORM_VARIABLES)

if(ARCH STREQUAL "arm")
    message(FATAL_ERROR "MSVC does not support 32-bit ARM builds (ARCH=arm). Use toolchain-gcc.cmake or toolchain-clang.cmake instead.")
endif()

if(NOT ARCH MATCHES "^(i386|amd64|arm64)$")
    message(FATAL_ERROR "Unsupported MSVC ARCH: ${ARCH}")
endif()

# the name of the target operating system
set(CMAKE_SYSTEM_NAME Windows)
if(ARCH STREQUAL "amd64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
elseif(ARCH STREQUAL "arm64")
    set(CMAKE_SYSTEM_PROCESSOR ${ARCH})
else()
    set(CMAKE_SYSTEM_PROCESSOR i686)
endif()

# set the generator platform
if(CMAKE_GENERATOR MATCHES "^Visual Studio" AND NOT DEFINED CMAKE_GENERATOR_PLATFORM)
    if(ARCH STREQUAL "amd64")
        set(CMAKE_GENERATOR_PLATFORM "x64")
    elseif(ARCH STREQUAL "arm64")
        set(CMAKE_GENERATOR_PLATFORM "ARM64")
    else()
        set(CMAKE_GENERATOR_PLATFORM "Win32")
    endif()
endif()

if(USE_CLANG_CL)
    include("${CMAKE_CURRENT_LIST_DIR}/sdk/cmake/toolchain-versions.cmake")
    find_program(RC95_CLANG_CL NAMES clang-cl HINTS ENV LLVM_PATH NO_CMAKE_FIND_ROOT_PATH)
    if(NOT RC95_CLANG_CL)
        message(FATAL_ERROR "LLVM ${RC95_LLVM_VERSION} clang-cl is required.")
    endif()
    set(CMAKE_C_COMPILER "${RC95_CLANG_CL}")
    set(CMAKE_CXX_COMPILER "${RC95_CLANG_CL}")
    # Clang now defaults to lld-link which we're not compatible with yet
    set(CMAKE_LINKER link)
    # llvm-lib with link.exe can't generate proper delayed imports
    set(CMAKE_AR lib)
    set(CMAKE_C_COMPILER_AR lib)
    set(CMAKE_CXX_COMPILER_AR lib)
    # Explicitly set target so CMake doesn't get confused
    if (ARCH STREQUAL "amd64")
        set(CMAKE_C_COMPILER_TARGET "x86_64-pc-windows-msvc")
        set(CMAKE_CXX_COMPILER_TARGET "x86_64-pc-windows-msvc")
    elseif(ARCH STREQUAL "arm64")
        set(CMAKE_C_COMPILER_TARGET "arm64-pc-windows-msvc")
        set(CMAKE_CXX_COMPILER_TARGET "arm64-pc-windows-msvc")
    else()
        # Retain the x86 driver mode without discarding user-supplied flags.
        foreach(_language C CXX)
            if(NOT " ${CMAKE_${_language}_FLAGS} " MATCHES "[ 	]-m32[ 	]")
                string(APPEND CMAKE_${_language}_FLAGS " -m32")
            endif()
        endforeach()
        set(CMAKE_C_COMPILER_TARGET "i686-pc-windows-msvc")
        set(CMAKE_CXX_COMPILER_TARGET "i686-pc-windows-msvc")
    endif()

    # Avoid wrapping RC compiler with cmcldeps utility for clang-cl.
    # Otherwise it breaks cross-compilation (32bit ReactOS cannot be compiled by 64bit LLVM),
    # target architecture is not passed properly
    set(CMAKE_NINJA_CMCLDEPS_RC OFF)
else()
    set(CMAKE_C_COMPILER cl)
    set(CMAKE_CXX_COMPILER cl)
endif()

set(CMAKE_MC_COMPILER native-windmc)
set(CMAKE_RC_COMPILER rc)
if(ARCH STREQUAL "amd64")
    set(CMAKE_ASM_MASM_COMPILER ml64)
    set(CMAKE_ASM_MASM_FLAGS_INIT "/Cp")
elseif(ARCH STREQUAL "arm64")
    set(CMAKE_ASM_MASM_COMPILER armasm64)
else()
    set(CMAKE_ASM_MASM_COMPILER ml)
    set(CMAKE_ASM_MASM_FLAGS_INIT "/Cp")
endif()

set(CMAKE_C_STANDARD_LIBRARIES "" CACHE INTERNAL "")

set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/overrides-msvc.cmake")
