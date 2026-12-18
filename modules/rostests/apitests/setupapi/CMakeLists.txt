# PROJECT: RC95-OS API tests
# LICENSE: GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE: Build SetupAPI regression tests
# COPYRIGHT: Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

list(APPEND SOURCE
    devclass.c
    SetupDiInstallClassExA.c
    SetupDiGetActualModelsSection.c
    SetupInstallServicesFromInfSectionEx.c
    SetupQueueCopyNodecomp.c
    testlist.c)

add_executable(setupapi_apitest ${SOURCE})
set_module_type(setupapi_apitest win32cui)
add_importlibs(setupapi_apitest advapi32 setupapi user32 msvcrt kernel32)
add_rostests_file(TARGET setupapi_apitest)
