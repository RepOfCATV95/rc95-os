add_library(wimfs MODULE dispatch.c mount.c)
set_module_type(wimfs kernelmodedriver)
target_compile_definitions(wimfs PRIVATE __KERNEL__)
# libwim decoders can emit compiler stack-probe calls (MSVC __chkstk).
# Use the in-tree architecture-specific helper, not a user-mode CRT.
target_link_libraries(wimfs libwim_kernel chkstk ${PSEH_LIB})
add_importlibs(wimfs ntoskrnl hal)
add_cd_file(TARGET wimfs DESTINATION reactos/system32/drivers NO_CAB FOR all)
