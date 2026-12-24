
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)
list(APPEND SOURCE
    ntapm.c
    ntapmlog.c
    ntapmpnp.c
    ntapm.h)

add_library(ntapm MODULE ${SOURCE} ntapm.rc)
set_module_type(ntapm kernelmodedriver)
target_link_libraries(ntapm memcmp ${PSEH_LIB})
add_importlibs(ntapm ntoskrnl hal)
add_cd_file(TARGET ntapm DESTINATION reactos/system32/drivers FOR all)
