
if(ARCH STREQUAL "i386")
    set(SARCH "pc" CACHE STRING
    "Sub-architecture to build for. Specify one of:
     pc pc98 xbox")
elseif(ARCH STREQUAL "amd64")
    set(SARCH "" CACHE STRING
    "Sub-architecture to build for.")
elseif(ARCH STREQUAL "arm")
    set(SARCH "omap3-zoom2" CACHE STRING
    "Sub-architecture (board) to build for. Specify one of:
     kurobox versatile omap3-zoom2 omap3-beagle")
elseif(ARCH STREQUAL "arm64")
    # By design, arm64 kernels and OSes should be intercompatible, but
    # due to SoC vendors seemingly not being able to follow ARM design guidelines
    # properly, there might be a need for board-specific builds later on...
    set(SARCH "" CACHE STRING
    "Sub-architecture (board) to build for.")
endif()

if(ARCH STREQUAL "i386")
    set(OARCH "pentium" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     pentium, pentiumpro")
elseif(ARCH STREQUAL "amd64")
    set(OARCH "athlon64" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     k8 opteron athlon64 athlon-fx")
elseif(ARCH STREQUAL "arm")
    set(OARCH "armv7-a" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     armv5te armv7-a")
elseif(ARCH STREQUAL "arm64")
    # This should not be bumped unless REALLY needed, because (as of 2021)
    # there are still new designs using the original A53 cores w/ armv8.0.
    set(OARCH "armv8-a" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     armv8-a armv8.1-a armv8.2-a armv8.3-a armv8.4-a armv8.5-a armv8.6-a")
endif()

if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    set(TUNE "generic" CACHE STRING
    "Which CPU CATV 95 should be optimized for.")
elseif(ARCH STREQUAL "arm")
    set(TUNE "generic-armv7-a" CACHE STRING
    "Which CPU CATV 95 should be optimized for.")
elseif(ARCH STREQUAL "arm64")
    set(TUNE "generic" CACHE STRING
    "Which CPU CATV 95 should be optimized for.")
endif()

set(OPTIMIZE "4" CACHE STRING
"What level of optimization to use.
 0 = Off
 1 = Optimize for size (-Os) with some additional options
 2 = Optimize for size (-Os)
 3 = Optimize debugging experience (-Og)
 4 = Optimize (-O1)
 5 = Optimize even more (-O2)
 6 = Optimize yet more (-O3)
 7 = Disregard strict standards compliance (-Ofast)")

set(LTCG FALSE CACHE BOOL
"Whether to build with link-time code generation")

set(GDB FALSE CACHE BOOL
"Whether to use by default KDGDB.DLL instead of KDCOM.DLL for debugging with GDB.
Mainly used for cloud-based CATV 95 development using Gitpod and Docker.
If you don't use GDB, don't enable this.")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(DBG FALSE CACHE BOOL
"Whether to compile for debugging.")
else()
    set(DBG TRUE CACHE BOOL
"Whether to compile for debugging.")
endif()

if(MSVC)
    set(KDBG FALSE CACHE BOOL
"Whether to compile in the integrated kernel debugger.")
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(_WINKD_ FALSE CACHE BOOL "Whether to compile with the KD protocol.")
    else()
        set(_WINKD_ TRUE CACHE BOOL "Whether to compile with the KD protocol.")
    endif()
else()
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(KDBG FALSE CACHE BOOL "Whether to compile in the integrated kernel debugger.")
    else()
        set(KDBG TRUE CACHE BOOL "Whether to compile in the integrated kernel debugger.")
    endif()
    set(_WINKD_ FALSE CACHE BOOL "Whether to compile with the KD protocol.")
endif()

cmake_dependent_option(ISAPNP_ENABLE "Whether to enable the ISA PnP support." ON
                       "ARCH STREQUAL i386 AND NOT SARCH STREQUAL xbox" OFF)

set(GENERATE_DEPENDENCY_GRAPH FALSE CACHE BOOL
"Whether to create a GraphML dependency graph of DLLs.")

if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    option(_PREFAST_ "Whether to enable PREFAST while compiling." OFF)
    option(_VS_ANALYZE_ "Whether to enable static analysis while compiling." OFF)
    # RTC are incompatible with compiler optimizations.
    cmake_dependent_option(RUNTIME_CHECKS "Whether to enable runtime checks on MSVC" ON
                           "CMAKE_BUILD_TYPE STREQUAL Debug" OFF)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    option(STACK_PROTECTOR "Whether to enable the GCC stack checker while compiling" OFF)
endif()

set(USE_DUMMY_PSEH FALSE CACHE BOOL
"Whether to disable PSEH support.")

set(RC95_PRODUCT_TYPE "Client" CACHE STRING
"Product type to build. Specify one of:
 Client = Republic of CATV 95 Professional (index 1)
 Server = Republic of CATV 95 Server Family (index 2)")
set_property(CACHE RC95_PRODUCT_TYPE PROPERTY STRINGS Client Server)

if(RC95_PRODUCT_TYPE STREQUAL "Client")
    set(RC95_PRODUCT_INDEX 1)
    set(RC95_PRODUCT_NAME "Republic of CATV 95 Professional")
elseif(RC95_PRODUCT_TYPE STREQUAL "Server")
    set(RC95_PRODUCT_INDEX 2)
    set(RC95_PRODUCT_NAME "Republic of CATV 95 Server Family")
else()
    message(FATAL_ERROR "Invalid RC95_PRODUCT_TYPE '${RC95_PRODUCT_TYPE}'. Use Client or Server.")
endif()
message(STATUS "Product: ${RC95_PRODUCT_NAME} (index ${RC95_PRODUCT_INDEX})")

# DLL_EXPORT_VERSION was the public build selector before REACTOS_TARGET_NT.
# Accept it on a fresh configuration, but use one selector thereafter.
if(NOT DEFINED REACTOS_TARGET_NT AND DEFINED DLL_EXPORT_VERSION)
    set(_REACTOS_DEFAULT_NT "${DLL_EXPORT_VERSION}")
else()
    set(_REACTOS_DEFAULT_NT "0x600")
endif()
set(REACTOS_TARGET_NT "${_REACTOS_DEFAULT_NT}" CACHE STRING
"Target NT version (e.g. 0x502, 0x600, 0x601)")
unset(_REACTOS_DEFAULT_NT)

# Normalize equivalent literal spellings for spec2def and preprocessor users.
math(EXPR REACTOS_TARGET_NT "${REACTOS_TARGET_NT}" OUTPUT_FORMAT HEXADECIMAL)

set(DLL_EXPORT_VERSION "${REACTOS_TARGET_NT}" CACHE INTERNAL
"The NT version the user mode DLLs target." FORCE)

# Single source of truth for NT compatibility and executable resource versions.
# These values must also apply to host tools, before the cross-compile branch.
math(EXPR REACTOS_NT_MAJOR "${REACTOS_TARGET_NT} / 256")
math(EXPR REACTOS_NT_MINOR "${REACTOS_TARGET_NT} % 256")
math(EXPR _REACTOS_NT_VALUE "${REACTOS_TARGET_NT} + 0")
if(_REACTOS_NT_VALUE EQUAL 0x502)
    set(REACTOS_TARGET_NTDDI "0x05020200")
elseif(_REACTOS_NT_VALUE EQUAL 0x600)
    set(REACTOS_TARGET_NTDDI "0x06000200")
elseif(_REACTOS_NT_VALUE EQUAL 0x601)
    set(REACTOS_TARGET_NTDDI "0x06010100")
elseif(_REACTOS_NT_VALUE EQUAL 0xA00)
    set(REACTOS_TARGET_NTDDI "0x0A000010")
else()
    math(EXPR REACTOS_TARGET_NTDDI "${REACTOS_TARGET_NT} * 65536" OUTPUT_FORMAT HEXADECIMAL)
endif()

# The switch-vista executive implements the Vista SP2 private ABI.  The
# Windows 7 compatibility selector changes product/exports, not the internal
# dispatcher layout or loader-block ABI.  Keep the native ABI consistent
# across the executive, HAL, generated offsets and dependent components.
set(RC95_KERNEL_ABI_NT "${REACTOS_TARGET_NT}")
set(RC95_KERNEL_ABI_NTDDI "${REACTOS_TARGET_NTDDI}")
if(_REACTOS_NT_VALUE EQUAL 0x601)
    set(RC95_KERNEL_ABI_NT "0x600")
    set(RC95_KERNEL_ABI_NTDDI "0x06000200")
endif()

# Apply at directory scope before creating targets or preprocessing assembly.
# Do not alter the product NTDDI, DLL exports, resource version or user SDK.
function(rc95_use_kernel_headers)
    if(NOT "${RC95_KERNEL_ABI_NT}" STREQUAL "${REACTOS_TARGET_NT}")
        remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})
        add_definitions(-D_WIN32_WINNT=${RC95_KERNEL_ABI_NT}
                        -DWINVER=${RC95_KERNEL_ABI_NT}
                        -DNTDDI_VERSION=${RC95_KERNEL_ABI_NTDDI})
    endif()
endfunction()

# Defaults are selected by NT generation; keep individual overrides available.
if(_REACTOS_NT_VALUE GREATER_EQUAL 2560)
    set(_REACTOS_DEFAULT_BUILD 26100)
    set(_REACTOS_DEFAULT_QFE 1742)
elseif(_REACTOS_NT_VALUE GREATER_EQUAL 1537)
    set(_REACTOS_DEFAULT_BUILD 7601)
    set(_REACTOS_DEFAULT_QFE 17514)
elseif(_REACTOS_NT_VALUE GREATER_EQUAL 1536)
    set(_REACTOS_DEFAULT_BUILD 6003)
    set(_REACTOS_DEFAULT_QFE 20489)
else()
    set(_REACTOS_DEFAULT_BUILD 3790)
    set(_REACTOS_DEFAULT_QFE 3959)
endif()
# AUTO stays in the cache, so changing the NT target cannot retain the
# previous target's default build and QFE. Explicit overrides remain supported.
set(REACTOS_PRODUCT_BUILD "AUTO" CACHE STRING "NT-compatible product build number (AUTO selects the target default)")
set(REACTOS_PRODUCT_QFE "AUTO" CACHE STRING "NT-compatible product revision (AUTO selects the target default)")
if(REACTOS_PRODUCT_BUILD STREQUAL "AUTO")
    set(REACTOS_PRODUCT_BUILD "${_REACTOS_DEFAULT_BUILD}")
endif()
if(REACTOS_PRODUCT_QFE STREQUAL "AUTO")
    set(REACTOS_PRODUCT_QFE "${_REACTOS_DEFAULT_QFE}")
endif()
unset(_REACTOS_DEFAULT_BUILD)
unset(_REACTOS_DEFAULT_QFE)

if(_REACTOS_NT_VALUE GREATER_EQUAL 1537)
    set(_REACTOS_DEFAULT_IE "0x800")
elseif(_REACTOS_NT_VALUE GREATER_EQUAL 1536)
    set(_REACTOS_DEFAULT_IE "0x700")
else()
    set(_REACTOS_DEFAULT_IE "0x603")
endif()
set(REACTOS_TARGET_IE "AUTO" CACHE STRING "Internet Explorer header compatibility level (AUTO selects the target default)")
if(REACTOS_TARGET_IE STREQUAL "AUTO")
    set(REACTOS_TARGET_IE "${_REACTOS_DEFAULT_IE}")
endif()
unset(_REACTOS_DEFAULT_IE)

# Graphics ABI defaults. Keep the Vista DDI baseline for newer targets unless
# the graphics stack has been explicitly updated to support a newer DDI.
set(REACTOS_TARGET_D3D_UMD "0x000C" CACHE STRING "D3D user-mode display interface version")
set(REACTOS_TARGET_DXGKDDI "0x1052" CACHE STRING "Display miniport interface version")

