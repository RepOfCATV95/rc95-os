# PROJECT: RC95-OS API tests
# LICENSE: GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE: Build SetupAPI regression tests
# COPYRIGHT: Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

set(SETUPAPI_APITEST_SOURCE
    devclass.c
    SetupDiInstallClassExA.c
    SetupDiGetActualModelsSection.c
    SetupInstallServicesFromInfSectionEx.c
    SetupQueueCopyNodecomp.c
    testlist.c)

add_executable(setupapi_apitest ${SETUPAPI_APITEST_SOURCE})
set_module_type(setupapi_apitest win32cui)
target_link_libraries(setupapi_apitest chkstk)
add_dependencies(setupapi_apitest psdk xdk)
add_importlibs(setupapi_apitest advapi32 setupapi user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET setupapi_apitest)
