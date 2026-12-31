
macro(require_program varname execname)
    find_program(${varname} ${execname})
    if(NOT ${varname})
        message(FATAL_ERROR "${execname} not found")
    endif()
endmacro()

# pass variables necessary for the toolchain (needed for try_compile)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARCH MINGW_TOOLCHAIN_PREFIX MINGW_TOOLCHAIN_SUFFIX)
list(REMOVE_DUPLICATES CMAKE_TRY_COMPILE_PLATFORM_VARIABLES)

if(NOT ARCH MATCHES "^(i386|amd64|arm)$")
    message(FATAL_ERROR "Unsupported GCC ARCH: ${ARCH}")
endif()

# Choose the right MinGW toolchain prefix
if(NOT DEFINED MINGW_TOOLCHAIN_PREFIX)
    if(ARCH STREQUAL "i386")

        if(CMAKE_HOST_WIN32)
            set(MINGW_TOOLCHAIN_PREFIX "" CACHE STRING "MinGW Toolchain Prefix")
        else()
            set(MINGW_TOOLCHAIN_PREFIX "i686-w64-mingw32-" CACHE STRING "MinGW-W64 Toolchain Prefix")
        endif()

    elseif(ARCH STREQUAL "amd64")
        set(MINGW_TOOLCHAIN_PREFIX "x86_64-w64-mingw32-" CACHE STRING "MinGW Toolchain Prefix")
    elseif(ARCH STREQUAL "arm")
        set(MINGW_TOOLCHAIN_PREFIX "arm-mingw32ce-" CACHE STRING "MinGW Toolchain Prefix")
    endif()
endif()

if(NOT DEFINED MINGW_TOOLCHAIN_SUFFIX)
    set(MINGW_TOOLCHAIN_SUFFIX "" CACHE STRING "MinGW Toolchain Suffix")
endif()

# The name of the target operating system
set(CMAKE_SYSTEM_NAME Windows)
if(ARCH STREQUAL "amd64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
elseif(ARCH STREQUAL "arm")
    set(CMAKE_SYSTEM_PROCESSOR arm)
else()
    set(CMAKE_SYSTEM_PROCESSOR i686)
endif()

# Which tools to use
include("${CMAKE_CURRENT_LIST_DIR}/sdk/cmake/toolchain-versions.cmake")
require_program(CMAKE_C_COMPILER ${MINGW_TOOLCHAIN_PREFIX}gcc${MINGW_TOOLCHAIN_SUFFIX})
require_program(CMAKE_CXX_COMPILER ${MINGW_TOOLCHAIN_PREFIX}g++${MINGW_TOOLCHAIN_SUFFIX})
require_program(CMAKE_ASM_COMPILER ${MINGW_TOOLCHAIN_PREFIX}gcc${MINGW_TOOLCHAIN_SUFFIX})
rc95_check_gcc_version("${CMAKE_C_COMPILER}")
rc95_check_gcc_version("${CMAKE_CXX_COMPILER}")
rc95_check_gcc_version("${CMAKE_ASM_COMPILER}")
set(CMAKE_ASM_COMPILER_ID "GNU")
set(CMAKE_MC_COMPILER native-windmc)
# Native MSYS2 installations may ship unprefixed binutils beside GCC.
# Only accept that fallback from the selected, architecture-matched compiler directory.
get_filename_component(_mingw_bin "${CMAKE_C_COMPILER}" DIRECTORY)
execute_process(COMMAND "${CMAKE_C_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE _mingw_machine OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _mingw_machine_result)
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE _mingw_cxx_machine OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _mingw_cxx_result)
execute_process(COMMAND "${CMAKE_ASM_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE _mingw_asm_machine OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _mingw_asm_result)
if(NOT _mingw_machine_result STREQUAL "0" OR NOT _mingw_cxx_result STREQUAL "0" OR
   NOT _mingw_asm_result STREQUAL "0" OR
   NOT _mingw_machine STREQUAL _mingw_asm_machine OR
   NOT _mingw_machine STREQUAL _mingw_cxx_machine OR
   (ARCH STREQUAL "i386" AND NOT _mingw_machine MATCHES "^i[3-6]86-.*mingw") OR
   (ARCH STREQUAL "amd64" AND NOT _mingw_machine MATCHES "^x86_64-.*mingw") OR
   (ARCH STREQUAL "arm" AND NOT _mingw_machine MATCHES "^arm.*mingw"))
    message(FATAL_ERROR "Incompatible GCC/G++/ASM targets '${_mingw_machine}'/'${_mingw_cxx_machine}'/'${_mingw_asm_machine}' for ARCH=${ARCH}")
endif()
macro(require_mingw_binutil varname tool)
    if(MINGW_TOOLCHAIN_PREFIX)
        find_program(${varname} NAMES ${MINGW_TOOLCHAIN_PREFIX}${tool}
            HINTS "${_mingw_bin}" NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT ${varname} AND
       _mingw_machine_result EQUAL 0 AND
       ((ARCH STREQUAL "amd64" AND _mingw_machine MATCHES "^x86_64-.*mingw") OR
        (ARCH STREQUAL "i386" AND _mingw_machine MATCHES "^i[3-6]86-.*mingw")))
        find_program(${varname} NAMES ${tool}
            PATHS "${_mingw_bin}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT ${varname})
        message(FATAL_ERROR "${MINGW_TOOLCHAIN_PREFIX}${tool} not found; install matching MinGW binutils or set ${varname}")
    endif()
endmacro()
require_mingw_binutil(CMAKE_AR ar)
require_mingw_binutil(CMAKE_RANLIB ranlib)
require_mingw_binutil(CMAKE_NM nm)
require_mingw_binutil(CMAKE_RC_COMPILER windres)
require_mingw_binutil(CMAKE_DLLTOOL dlltool)
require_mingw_binutil(CMAKE_OBJCOPY objcopy)
require_mingw_binutil(CMAKE_STRIP strip)
require_mingw_binutil(CMAKE_LINKER ld)

# CMake copies the compiler ABI probe archive out of its scratch tree.
# A thin archive references external objects and loses its ABI metadata.
get_property(_rc95_in_try_compile GLOBAL PROPERTY IN_TRY_COMPILE)
if(_rc95_in_try_compile)
    set(_rc95_archive_mode cr)
else()
    set(_rc95_archive_mode crT)
endif()
set(CMAKE_C_CREATE_STATIC_LIBRARY "<CMAKE_AR> ${_rc95_archive_mode} <TARGET> <LINK_FLAGS> <OBJECTS>")
set(CMAKE_CXX_CREATE_STATIC_LIBRARY ${CMAKE_C_CREATE_STATIC_LIBRARY})
set(CMAKE_ASM_CREATE_STATIC_LIBRARY ${CMAKE_C_CREATE_STATIC_LIBRARY})

# Don't link with anything by default unless we say so
set(CMAKE_C_STANDARD_LIBRARIES "-lgcc" CACHE STRING "Standard C Libraries")

#MARK_AS_ADVANCED(CLEAR CMAKE_CXX_STANDARD_LIBRARIES)
set(CMAKE_CXX_STANDARD_LIBRARIES "-lgcc" CACHE STRING "Standard C++ Libraries")

# This allows to have CMake test the compiler without linking
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_SHARED_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import")

set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/overrides-gcc.cmake")

# Get GCC version
set(GCC_VERSION "${RC95_GCC_VERSION}")
