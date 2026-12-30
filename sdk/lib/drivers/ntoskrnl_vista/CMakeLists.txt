remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})
add_definitions(-DWINVER=0x602)
add_definitions(-D_WIN32_WINNT=0x602)

add_definitions(-DUNICODE -D_UNICODE -D_NTOSKRNL_ -D_NTSYSTEM_)

include_directories(${REACTOS_SOURCE_DIR}/sdk/lib/rtl)

list(APPEND SOURCE
    etw.c
    fsrtl.c
    io.c
    po.c
    pofx.c
    porequest.c
    ke.c)

add_library(ntoskrnl_vista ${SOURCE})
target_link_libraries(ntoskrnl_vista PRIVATE pseh) # rtl_vista)
add_dependencies(ntoskrnl_vista bugcodes xdk)

target_compile_definitions(ntoskrnl_vista PUBLIC NTKRNLVISTA)

# Vista and later use the real kernel-wide power-setting registry.
if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
    target_compile_definitions(ntoskrnl_vista PRIVATE RC95_NATIVE_POWER_SETTINGS)
endif()
