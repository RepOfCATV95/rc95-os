# PROJECT:    RC95-OS installation media tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify shared WIM volume-root directory and file registrations
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

cmake_minimum_required(VERSION 3.16)
project(rc95_wim_layout NONE)

if(NOT SOURCE_ROOT OR NOT EXISTS "${SOURCE_ROOT}/boot/wim_root_layout.cmake")
    message(FATAL_ERROR "SOURCE_ROOT must name the repository")
endif()

include("${SOURCE_ROOT}/sdk/cmake/CMakeMacros.cmake")
include("${SOURCE_ROOT}/boot/wim_root_layout.cmake")

# The actual registration helper must work for directory-only grafts before
# creating image targets, and must preserve source and destination spaces.
set(_empty "${CMAKE_BINARY_DIR}/empty source")
file(MAKE_DIRECTORY "${_empty}")
add_wim_root_layout("${_empty}")

add_custom_target(installwim)
add_custom_target(livecd)
add_custom_target(test_wim_payload)
set(_browser "${CMAKE_BINARY_DIR}/browser payload.exe")
set(_wordpad "${CMAKE_BINARY_DIR}/accessory payload.exe")
file(WRITE "${_browser}" "browser")
file(WRITE "${_wordpad}" "wordpad")
add_wim_file(test_wim_payload "${_browser}" "Program Files/Internet Explorer/iexplore.exe")
add_wim_file(test_wim_payload "${_wordpad}" "Program Files/Windows NT/Accessories/wordpad.exe")
add_wim_boot_file(test_wim_payload "${_browser}" EFI test.efi)

foreach(_manifest IN ITEMS INSTALL_WIM_FILE_LIST LIVECD_FILE_LIST)
    get_property(_entries GLOBAL PROPERTY "${_manifest}")
    foreach(_directory IN ITEMS
            "Users/Default"
            "Users/Default/Documents"
            "Users/Default/Downloads"
            "Users/Default/AppData/LocalLow"
            "Users/Default/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch"
            "Users/Public"
            "Users/Public/Desktop"
            "Users/Public/Documents"
            "Users/Public/Downloads"
            "Program Files/Internet Explorer"
            "Program Files/Windows NT"
            "Program Files/Windows NT/Accessories")
        if(NOT "${_directory}=${_empty}" IN_LIST _entries)
            message(FATAL_ERROR "${_manifest} is missing directory ${_directory}")
        endif()
    endforeach()
    foreach(_entry IN ITEMS
            "Program Files/Internet Explorer/iexplore.exe=${_browser}"
            "Program Files/Windows NT/Accessories/wordpad.exe=${_wordpad}"
            "reactos/Boot/EFI/test.efi=${_browser}")
        if(NOT _entry IN_LIST _entries)
            message(FATAL_ERROR "${_manifest} is missing file ${_entry}")
        endif()
    endforeach()
endforeach()

foreach(_target IN ITEMS livecd installwim)
    get_target_property(_dependencies ${_target} MANUALLY_ADDED_DEPENDENCIES)
    if(NOT "test_wim_payload" IN_LIST _dependencies)
        message(FATAL_ERROR "${_target} is missing its payload dependency")
    endif()
endforeach()

foreach(_property IN ITEMS BOOTCD_FILE_LIST BOOTCDREGTEST_FILE_LIST REACTOS_CAB_DEPENDS)
    get_property(_entries GLOBAL PROPERTY "${_property}")
    if(_entries)
        message(FATAL_ERROR "WIM-only entries leaked into ${_property}: ${_entries}")
    endif()
endforeach()

# Verify application registration sites and the production layout call.
file(READ "${SOURCE_ROOT}/base/applications/iexplore/CMakeLists.txt" _iexplore)
file(READ "${SOURCE_ROOT}/base/applications/wordpad/CMakeLists.txt" _wordpad_cmake)
file(READ "${SOURCE_ROOT}/boot/boot_images.cmake" _images)
string(FIND "${_iexplore}"
    [=[add_wim_file(iexplore "$<TARGET_FILE:iexplore>" "Program Files/Internet Explorer/iexplore.exe")]=]
    _iexplore_index)
string(FIND "${_wordpad_cmake}"
    [=[add_wim_file(wordpad "$<TARGET_FILE:wordpad>" "Program Files/Windows NT/Accessories/wordpad.exe")]=]
    _wordpad_index)
if(_iexplore_index LESS 0 OR _wordpad_index LESS 0)
    message(FATAL_ERROR "Canonical application WIM registration is missing")
endif()
if(NOT _images MATCHES "add_wim_root_layout")
    message(FATAL_ERROR "Production ISO build does not register shared WIM directories")
endif()

file(READ "${SOURCE_ROOT}/dll/win32/userenv/setup.c" _profile_setup)
if(_profile_setup MATCHES "AppendSystemPostfix" OR
   NOT _profile_setup MATCHES "IsExistingProfileDirectory")
    message(FATAL_ERROR "Profile setup does not reuse WIM-provisioned directories")
endif()

message(STATUS "Shared WIM root layout contract OK")
