
## ShellBtrfs uses Vista APIs even on the NT5 compatibility build.
## Keep the SDK version macros coherent instead of advertising Windows 8.1.
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT}
                   -DNTDDI_VERSION=${REACTOS_TARGET_NTDDI})
add_definitions(-D_WIN32_WINNT=0x0600 -DWINVER=0x0600 -DNTDDI_VERSION=0x06000200)

include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)

spec2def(shellbtrfs.dll shellbtrfs.spec)

list(APPEND SOURCE
    balance.cpp
    contextmenu.cpp
    devices.cpp
    factory.cpp
    iconoverlay.cpp
    main.cpp
    mountmgr_local.cpp
    propsheet.cpp
    reactos.cpp
    recv.cpp
    scrub.cpp
    send.cpp
    volpropsheet.cpp)

list(APPEND PCH_SKIP_SOURCE
    guid.c
    ${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs/crc32c.c)

if((ARCH STREQUAL "i386") OR (ARCH STREQUAL "amd64"))
    list(APPEND ASM_SOURCE ${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs/crc32c.S)
    add_asm_files(btrfs_asm ${ASM_SOURCE})
endif()

add_library(shellbtrfs MODULE
    ${SOURCE}
    ${btrfs_asm}
    ${PCH_SKIP_SOURCE}
    shellbtrfs.rc
    ${CMAKE_CURRENT_BINARY_DIR}/shellbtrfs.def)

target_compile_definitions(shellbtrfs PRIVATE _CRT_NON_CONFORMING_SWPRINTFS RC95_BTRFS_FSCTL_COMPAT)

file(GLOB shellbtrfs_rc_deps *.ico)
add_rc_deps(shellbtrfs.rc ${shellbtrfs_rc_deps})

set_module_type(shellbtrfs win32dll UNICODE)
target_link_libraries(shellbtrfs uuid cppstl)
set_target_cpp_properties(shellbtrfs WITH_EXCEPTIONS)
add_importlibs(shellbtrfs advapi32 advapi32_vista ole32 shell32 shlwapi user32 comctl32 uxtheme setupapi comdlg32 gdi32 msvcrt kernel32_vista kernel32 ntdll)
add_pch(shellbtrfs precomp.h "${PCH_SKIP_SOURCE}")
add_cd_file(TARGET shellbtrfs DESTINATION reactos/system32 FOR all)
