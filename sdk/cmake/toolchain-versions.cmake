# PROJECT:    RC95-OS build system
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Validate the supported target compiler versions
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

set(RC95_GCC_VERSION "16.2.0")
set(RC95_LLVM_VERSION "24.0.0")

# Check the actual GCC executables, including the MinGW runtime/assembler
# providers in a GNU-driver Clang build. -dumpversion alone can omit components.
function(rc95_check_gcc_version compiler)
    execute_process(COMMAND "${compiler}" -dumpfullversion -dumpversion
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _version OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _result STREQUAL "0" OR NOT _version VERSION_EQUAL RC95_GCC_VERSION)
        message(FATAL_ERROR "GCC ${RC95_GCC_VERSION} is required; ${compiler} reports '${_version}' (result ${_result}).")
    endif()
endfunction()

# CMake identifies clang and clang-cl as Clang. The version is the LLVM
# release version in either frontend, not the emulated MSVC version.
function(rc95_check_target_compiler language)
    set(_id "${CMAKE_${language}_COMPILER_ID}")
    set(_version "${CMAKE_${language}_COMPILER_VERSION}")
    if(_id STREQUAL "GNU")
        set(_required "${RC95_GCC_VERSION}")
    elseif(_id STREQUAL "Clang")
        set(_required "${RC95_LLVM_VERSION}")
    elseif(_id STREQUAL "MSVC")
        if(_version VERSION_LESS "19.30")
            message(FATAL_ERROR "Visual Studio 2022 (MSVC 19.30) or later is required for target ${language}; found '${_version}'.")
        endif()
        return()
    else()
        message(FATAL_ERROR "Unsupported target ${language} compiler: ${_id}")
    endif()
    if(NOT _version VERSION_EQUAL _required)
        message(FATAL_ERROR "${_id} ${_required} is required for target ${language}; found '${_version}'. Select the correct compiler and configure in a clean build directory.")
    endif()
endfunction()

# Fail before generating code with incompatible Windows ABI assumptions.
# The explicit toolchain ARCH must agree with the detected compiler ABI.
function(rc95_check_target_architecture)
    if(ARCH MATCHES "^(i386|arm)$")
        set(_pointer_size 4)
    elseif(ARCH MATCHES "^(amd64|arm64)$")
        set(_pointer_size 8)
    else()
        message(FATAL_ERROR "Unsupported target architecture: ${ARCH}")
    endif()

    # Some freestanding compilers cannot provide ABI metadata in CMake's
    # copied probe artifact. Verify both languages by compiling a static
    # assertion rather than treating missing metadata as an architecture.
    if(NOT CMAKE_SIZEOF_VOID_P)
        include(CheckCSourceCompiles)
        include(CheckCXXSourceCompiles)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
        set(_probe "typedef char rc95_check_pointer[(sizeof(void*) == ${_pointer_size}) ? 1 : -1]; int main(void) { return 0; }")
        unset(RC95_C_POINTER_SIZE_MATCHES CACHE)
        unset(RC95_CXX_POINTER_SIZE_MATCHES CACHE)
        check_c_source_compiles("${_probe}" RC95_C_POINTER_SIZE_MATCHES)
        check_cxx_source_compiles("${_probe}" RC95_CXX_POINTER_SIZE_MATCHES)
        if(NOT RC95_C_POINTER_SIZE_MATCHES OR NOT RC95_CXX_POINTER_SIZE_MATCHES)
            message(FATAL_ERROR "ARCH=${ARCH} requires ${_pointer_size}-byte pointers; target C/C++ pointer-size probe failed.")
        endif()
        set(CMAKE_SIZEOF_VOID_P "${_pointer_size}")
        set(CMAKE_SIZEOF_VOID_P "${_pointer_size}" PARENT_SCOPE)
    endif()

    if(NOT CMAKE_SIZEOF_VOID_P STREQUAL "${_pointer_size}")
        message(FATAL_ERROR "ARCH=${ARCH} requires ${_pointer_size}-byte pointers; the target compiler reports '${CMAKE_SIZEOF_VOID_P}'. Check the selected compiler and generator platform.")
    endif()

    if(MSVC)
        if(ARCH STREQUAL "i386")
            set(_expected x86)
        elseif(ARCH STREQUAL "amd64")
            set(_expected x64)
        elseif(ARCH STREQUAL "arm64")
            set(_expected arm64)
        else()
            message(FATAL_ERROR "Unsupported MSVC architecture: ${ARCH}")
        endif()

        foreach(_language C CXX)
            if(CMAKE_${_language}_COMPILER_ARCHITECTURE_ID)
                string(TOLOWER "${CMAKE_${_language}_COMPILER_ARCHITECTURE_ID}" _actual)
                if(NOT _actual STREQUAL _expected)
                    message(FATAL_ERROR "ARCH=${ARCH} requires MSVC target ${_expected}; ${_language} compiler reports '${_actual}'.")
                endif()
            endif()
        endforeach()
    endif()
endfunction()
