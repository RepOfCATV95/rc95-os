
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)
list(APPEND SOURCE
    apmbatt.c
    apmbattexec.c
    fdo.c
    apmbatt.h)

add_library(apmbatt MODULE ${SOURCE} apmbatt.rc)
set_module_type(apmbatt kernelmodedriver)
add_importlibs(apmbatt ntoskrnl hal battc)
add_cd_file(TARGET apmbatt DESTINATION reactos/system32/drivers FOR all)
