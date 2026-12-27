include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

spec2def(apmutils.cpl apmutils.spec)
add_rc_deps(apmutils.rc ${CMAKE_CURRENT_SOURCE_DIR}/resources/apmutils.ico)

add_library(apmutils MODULE
    apmutils.c
    apmutils.rc
    ${CMAKE_CURRENT_BINARY_DIR}/apmutils.def)

set_module_type(apmutils cpl UNICODE)
add_importlibs(apmutils user32 advapi32 setupapi msvcrt kernel32 ntdll)
add_cd_file(TARGET apmutils DESTINATION reactos/system32 FOR all)
