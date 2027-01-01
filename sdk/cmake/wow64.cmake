# PROJECT:    RC95-OS Build
# LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:    WOW64 guest toolchain selection
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>

# Guest artifacts are produced by a 32-bit target compiler running on x64.
# This is intentionally independent of the native AMD64 execution provider.
function(rc95_wow64_guest_toolchain target host result)
    string(TOLOWER "${target}" target)
    string(TOLOWER "${host}" host)
    if(target MATCHES "^(i386|i[4-6]86|x86|win32)$" AND
       host MATCHES "^(amd64|x86_64|x64)$")
        set(${result} ON PARENT_SCOPE)
    else()
        set(${result} OFF PARENT_SCOPE)
    endif()
endfunction()

# The AMD64 startup host must be built by an actual cross-target compiler
# and accompanied by the separately validated x86 payload.
function(rc95_wow64_startup_toolchain target host cross_os guest result)
    string(TOLOWER "${target}" target)
    string(TOLOWER "${host}" host)
    if(target MATCHES "^(amd64|x86_64|x64)$" AND guest AND
       (host MATCHES "^(i[3-6]86|x86|win32)$" OR cross_os))
        set(${result} ON PARENT_SCOPE)
    else()
        set(${result} OFF PARENT_SCOPE)
    endif()
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE)
    set(_wow64_host "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    # MSVC and clang-cl can use a host compiler of a different architecture
    # than the machine (HostX86 versus HostX64).
    if(CMAKE_VS_PLATFORM_TOOLSET_HOST_ARCHITECTURE)
        set(_wow64_host "${CMAKE_VS_PLATFORM_TOOLSET_HOST_ARCHITECTURE}")
    elseif((MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC") AND
           DEFINED ENV{VSCMD_ARG_HOST_ARCH})
        set(_wow64_host "$ENV{VSCMD_ARG_HOST_ARCH}")
    endif()
    rc95_wow64_guest_toolchain("${ARCH}" "${_wow64_host}" _wow64_guest)
    set(RC95_WOW64_GUEST_BUILD "${_wow64_guest}" CACHE BOOL
        "Automatically selected: build PE32 guest artifacts using an x64-hosted x86 toolchain" FORCE)
    set(RC95_WOW64_GUEST_NTDLL "" CACHE FILEPATH
        "Optional independently built PE32 NTDLL to stage under SysWOW64")
    if(RC95_WOW64_GUEST_NTDLL)
        if(NOT ARCH STREQUAL "amd64" OR DLL_EXPORT_VERSION LESS 0x600)
            message(FATAL_ERROR "WOW64 guest NTDLL packaging requires AMD64 NT6+")
        endif()
        include("${CMAKE_CURRENT_LIST_DIR}/wow64-image.cmake")
        rc95_validate_wow64_image("${RC95_WOW64_GUEST_NTDLL}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RC95_WOW64_GUEST_NTDLL}")
    endif()
    set(RC95_WOW64_GUEST_WIN32_DIR "" CACHE PATH
        "Directory containing separately built PE32 kernel32, user32 and gdi32")
    if(RC95_WOW64_GUEST_WIN32_DIR)
        if(NOT ARCH STREQUAL "amd64" OR DLL_EXPORT_VERSION LESS 0x600)
            message(FATAL_ERROR "WOW64 guest Win32 DLL packaging requires AMD64 NT6+")
        endif()
        include("${CMAKE_CURRENT_LIST_DIR}/wow64-image.cmake")
        foreach(_guest_dll kernel32 user32 gdi32)
            set(_guest_path "${RC95_WOW64_GUEST_WIN32_DIR}/${_guest_dll}.dll")
            rc95_validate_wow64_image("${_guest_path}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_guest_path}")
        endforeach()
    endif()
    set(_wow64_cross_os OFF)
    if(CMAKE_CROSSCOMPILING AND NOT CMAKE_HOST_WIN32)
        set(_wow64_cross_os ON)
    endif()
    rc95_wow64_startup_toolchain("${ARCH}" "${_wow64_host}" "${_wow64_cross_os}" "${RC95_WOW64_GUEST_NTDLL}" _wow64_startup)
    set(RC95_WOW64_APPLICATION_STARTUP "${_wow64_startup}" CACHE BOOL
        "Automatically selected: controlled PE32 process startup on cross-built AMD64 with guest runtime" FORCE)
    message(STATUS "WOW64 application startup: ${RC95_WOW64_APPLICATION_STARTUP}")
    if(ARCH STREQUAL "amd64")
        option(RC95_WOW64_PREPARE_PROCESS
            "Prepare paired PEB32/TEB32 for experimental PE32 process creation" OFF)
    else()
        set(RC95_WOW64_PREPARE_PROCESS OFF CACHE BOOL
            "Prepare paired PEB32/TEB32 for experimental PE32 process creation" FORCE)
    endif()
    message(STATUS "WOW64 guest artifact build: ${RC95_WOW64_GUEST_BUILD} (host=${_wow64_host}, target=${ARCH})")
endif()
