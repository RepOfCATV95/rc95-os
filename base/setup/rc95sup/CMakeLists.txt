# PROJECT: CATV 95 Setup
# LICENSE: GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE: Build the WIM-based graphical installer
# COPYRIGHT: Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

list(APPEND SOURCE
    spapisup/fileqsup.c
    spapisup/infsupp.c
    answer.c
    drivepage.c
    rc95sup.c
    upgrade.c
    rc95sup_upgrade.h
    treelist.c
    rc95sup_header.h)

file(GLOB rc95sup_rc_deps res/*.*)
add_rc_deps(rc95sup.rc ${rc95sup_rc_deps})
add_executable(rc95sup ${SOURCE} rc95sup.rc)
add_pch(rc95sup rc95sup_header.h SOURCE)

set_module_type(rc95sup win32gui UNICODE)
target_link_libraries(rc95sup uuid)
add_delay_importlibs(rc95sup setuplib)
add_importlibs(rc95sup advapi32 version gdi32 user32 comctl32 shlwapi setupapi msvcrt kernel32 ntdll)
add_cd_file(TARGET rc95sup DESTINATION sources NAME_ON_CD setup.exe NO_CAB FOR bootcd regtest)

target_link_libraries(rc95sup rc95unattend)
