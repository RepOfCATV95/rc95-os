# PROJECT:    RC95-OS Bootsect
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Build and install the native BIOS volume boot-code utility
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# Native BIOS boot code is architecture-independent data, so the utility
# can be built by both GNU and MSVC toolchains without a BIOS assembler.
add_executable(bootsect bootsect.c bootsect_core.c bootsect.rc)
set_module_type(bootsect win32cui UNICODE)
add_importlibs(bootsect msvcrt kernel32)
add_cd_file(TARGET bootsect DESTINATION reactos/system32 FOR all)
