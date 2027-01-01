# PROJECT:    RC95-OS WOW64 runtime
# LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:    Native controlled PE32 process startup host
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
add_executable(wow64host wow64host.c)
set_module_type(wow64host win32cui UNICODE)
add_importlibs(wow64host kernel32 ntdll msvcrt)
add_cd_file(TARGET wow64host DESTINATION reactos/system32 FOR all)
