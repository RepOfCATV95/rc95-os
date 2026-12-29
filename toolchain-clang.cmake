
if(DEFINED ENV{_ROSBE_ROSSCRIPTDIR})
    set(CMAKE_SYSROOT $ENV{_ROSBE_ROSSCRIPTDIR}/$ENV{ROS_ARCH})
endif()

# pass variables necessary for the toolchain (needed for try_compile)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARCH CLANG_VERSION
    MINGW_TOOLCHAIN_PREFIX MINGW_TOOLCHAIN_SUFFIX)
list(REMOVE_DUPLICATES CMAKE_TRY_COMPILE_PLATFORM_VARIABLES)

# The name of the target operating system
set(CMAKE_SYSTEM_NAME Windows)
# The processor we are targeting
if (ARCH STREQUAL "i386")
    set(CMAKE_SYSTEM_PROCESSOR i686)
elseif (ARCH STREQUAL "amd64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
elseif(ARCH STREQUAL "arm")
    set(CMAKE_SYSTEM_PROCESSOR arm)
else()
    message(FATAL_ERROR "Unsupported ARCH: ${ARCH}")
endif()

if (DEFINED CLANG_VERSION)
    set(CLANG_SUFFIX "-${CLANG_VERSION}")
else()
    set(CLANG_SUFFIX "")
endif()

# Which tools to use
set(triplet ${CMAKE_SYSTEM_PROCESSOR}-w64-mingw32)
if(NOT DEFINED MINGW_TOOLCHAIN_PREFIX)
    if(CMAKE_HOST_WIN32)
        set(MINGW_TOOLCHAIN_PREFIX "" CACHE STRING "MinGW toolchain prefix")
    else()
        set(MINGW_TOOLCHAIN_PREFIX "${triplet}-" CACHE STRING "MinGW toolchain prefix")
    endif()
endif()
if(NOT DEFINED MINGW_TOOLCHAIN_SUFFIX)
    set(MINGW_TOOLCHAIN_SUFFIX "" CACHE STRING "MinGW compiler suffix")
endif()

set(CMAKE_C_COMPILER clang${CLANG_SUFFIX})
set(CMAKE_C_COMPILER_TARGET ${triplet})
set(CMAKE_CXX_COMPILER clang++${CLANG_SUFFIX})
set(CMAKE_CXX_COMPILER_TARGET ${triplet})

# Clang uses GNU PE binutils and the matching MinGW runtime in this build.
# Resolve them explicitly; otherwise CMake may pick host or LLVM tools.
find_program(CMAKE_ASM_COMPILER NAMES
    ${MINGW_TOOLCHAIN_PREFIX}gcc${MINGW_TOOLCHAIN_SUFFIX}
    NO_CMAKE_FIND_ROOT_PATH)
find_program(RC95_CLANG_GXX NAMES
    ${MINGW_TOOLCHAIN_PREFIX}g++${MINGW_TOOLCHAIN_SUFFIX}
    NO_CMAKE_FIND_ROOT_PATH)
if(NOT CMAKE_ASM_COMPILER OR NOT RC95_CLANG_GXX)
    message(FATAL_ERROR "Clang requires matching MinGW GCC and G++ tools for ${triplet}")
endif()
get_filename_component(_mingw_bin "${CMAKE_ASM_COMPILER}" DIRECTORY)
execute_process(COMMAND "${CMAKE_ASM_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE _mingw_machine OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _mingw_result)
execute_process(COMMAND "${RC95_CLANG_GXX}" -dumpmachine
    OUTPUT_VARIABLE _mingw_cxx_machine OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _mingw_cxx_result)
if(NOT _mingw_result EQUAL 0 OR NOT _mingw_cxx_result EQUAL 0 OR
   NOT _mingw_machine STREQUAL _mingw_cxx_machine OR
   (ARCH STREQUAL "i386" AND NOT _mingw_machine MATCHES "^i[3-6]86-.*mingw") OR
   (ARCH STREQUAL "amd64" AND NOT _mingw_machine MATCHES "^x86_64-.*mingw"))
    message(FATAL_ERROR "MinGW tools target ${_mingw_machine}/${_mingw_cxx_machine}, expected ${triplet}")
endif()

function(rc95_require_clang_binutil variable tool)
    if(MINGW_TOOLCHAIN_PREFIX)
        find_program(${variable} NAMES ${MINGW_TOOLCHAIN_PREFIX}${tool}
            HINTS "${_mingw_bin}" NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT ${variable})
        find_program(${variable} NAMES ${tool}
            PATHS "${_mingw_bin}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT ${variable})
        message(FATAL_ERROR "Missing MinGW ${tool} for ${triplet}; set ${variable}")
    endif()
endfunction()

set(CMAKE_ASM_COMPILER_ID GNU)
set(CMAKE_MC_COMPILER native-windmc)
rc95_require_clang_binutil(CMAKE_RC_COMPILER windres)
rc95_require_clang_binutil(CMAKE_DLLTOOL dlltool)
rc95_require_clang_binutil(CMAKE_OBJCOPY objcopy)
rc95_require_clang_binutil(CMAKE_STRIP strip)
rc95_require_clang_binutil(LD_EXECUTABLE ld)
set(CMAKE_LINKER "${LD_EXECUTABLE}")

# This allows to have CMake test the compiler without linking
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_CREATE_STATIC_LIBRARY "<CMAKE_AR> crT <TARGET> <LINK_FLAGS> <OBJECTS>")
set(CMAKE_CXX_CREATE_STATIC_LIBRARY ${CMAKE_C_CREATE_STATIC_LIBRARY})
set(CMAKE_ASM_CREATE_STATIC_LIBRARY ${CMAKE_C_CREATE_STATIC_LIBRARY})

set(CMAKE_C_STANDARD_LIBRARIES "-lgcc" CACHE STRING "Standard C Libraries")
set(CMAKE_CXX_STANDARD_LIBRARIES "-lgcc" CACHE STRING "Standard C++ Libraries")

message(STATUS "Using linker ${LD_EXECUTABLE}")

set(CMAKE_SHARED_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import -fuse-ld=\"${LD_EXECUTABLE}\"")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import -fuse-ld=\"${LD_EXECUTABLE}\"")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -Wl,--enable-auto-image-base,--disable-auto-import -fuse-ld=\"${LD_EXECUTABLE}\"")

set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/overrides-gcc.cmake")
