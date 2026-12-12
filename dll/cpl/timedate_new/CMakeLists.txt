spec2def(timedate.cpl timedate.spec)

list(APPEND SOURCE
    clock.c
    dateandtime.c
    internettime.c
    miniclock.c
    monthcal.c
    multiclocks.c
    timedate.c
    timezone.c
    timedate.h)

file(GLOB timedate_lang_deps lang/*.rc)
add_rc_deps(timedate.rc ${CMAKE_CURRENT_SOURCE_DIR}/../timedate/resources/applet.ico ${timedate_lang_deps})

add_library(timedate MODULE
    ${SOURCE}
    timedate.rc
    ${CMAKE_CURRENT_BINARY_DIR}/timedate.def)
add_pch(timedate timedate.h SOURCE)

set_module_type(timedate cpl UNICODE)
target_link_libraries(timedate tzlib time_analogclocklib)
add_importlibs(timedate w32time advapi32 user32 gdi32 comctl32 msvcrt kernel32 kernel32_vista ntdll)
add_cd_file(TARGET timedate DESTINATION reactos/system32 FOR all)
