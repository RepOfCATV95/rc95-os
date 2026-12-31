list(APPEND SOURCE
    repfb.c
    resource.c
    repfb.h)

add_library(repfb MODULE ${SOURCE} repfb.rc)
set_module_type(repfb kernelmodedriver)
add_importlibs(repfb videoprt ntoskrnl)
# On x86 KeGetCurrentIrql is exported by HAL, not NTOSKRNL.
# Keep the IRQL checks before acquiring the mapping mutex.
if(ARCH STREQUAL "i386")
    add_importlibs(repfb hal)
endif()
add_driver_inf(repfb repfb.inf)
add_pch(repfb repfb.h SOURCE)
target_link_libraries(repfb libcntpr)

add_cd_file(TARGET repfb DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(repfb_reg.inf)
