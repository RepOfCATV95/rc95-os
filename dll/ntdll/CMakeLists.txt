
add_subdirectory(nt_0600)

spec2def(ntdll.dll def/ntdll.spec ADD_IMPORTLIB)

# Link GCC stack protector lib
if (STACK_PROTECTOR)
    target_link_libraries(libntdll INTERFACE gcc_ssp_nt)
endif()

add_definitions(
    -D__NTDLL__
    -D_NTOSKRNL_
    -DCRTDLL)

include_directories(
    BEFORE include
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/subsys)

add_library(rtl_um OBJECT
    rtl/libsupp.c
    rtl/uilist.c
    rtl/version.c)
target_link_libraries(rtl_um apisets ${PSEH_LIB})
add_dependencies(rtl_um psdk)

# On NT6+ this is used by advapi32
add_library(etwtrace etw/trace.c)
target_link_libraries(etwtrace ${PSEH_LIB})
add_dependencies(etwtrace psdk)

list(APPEND SOURCE
    alpc/alpc.c
    dbg/dbgui.c
    ldr/ldrapi.c
    ldr/ldrinit.c
    ldr/ldrpe.c
    ldr/ldrutils.c
    ldr/verifier.c)

if(ARCH STREQUAL "i386")
    list(APPEND ASM_SOURCE dispatch/i386/dispatch.S)
elseif(ARCH STREQUAL "amd64")
    if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
        list(APPEND SOURCE wow64/thunk.c wow64/provider.c wow64/pe32.c)
        add_definitions(-DRC95_WOW64_HOST_PROVIDER)
    endif()
    list(APPEND ASM_SOURCE
        dispatch/amd64/dispatch.S
        compat/amd64/msys2.S)
elseif(ARCH STREQUAL "arm")
    list(APPEND ASM_SOURCE dispatch/arm/stubs_asm.s)
else()
    list(APPEND SOURCE dispatch/dispatch.c)
endif()

add_asm_files(ntdll_asm ${ASM_SOURCE})

list(APPEND PCH_SKIP_SOURCE
    ${CMAKE_CURRENT_BINARY_DIR}/ntdll_stubs.c)

add_library(ntdll MODULE
    ${SOURCE}
    ${ntdll_asm}
    ${PCH_SKIP_SOURCE}
    def/ntdll.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ntdll.def)

set_module_type(ntdll win32dll ENTRYPOINT 0)
#############################################
## HACK FOR MSVC COMPILATION WITH win32dll ##
set_subsystem(ntdll console)
################# END  HACK #################

target_link_libraries(ntdll ntdll_vista_static etwtrace csrlib rtl rtl_um rtl_vista ntdllsys ntdllsys_nt6 libcntpr setjmp uuid ${PSEH_LIB})
if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
    target_link_libraries(ntdll cryptlib ntdllsys_nt6)
endif()

if (STACK_PROTECTOR)
    target_link_libraries(ntdll gcc_ssp_nt)
endif()

add_pch(ntdll include/ntdll.h "${PCH_SKIP_SOURCE}")
add_dependencies(ntdll ntstatus asm)
add_cd_file(TARGET ntdll DESTINATION reactos/system32 NO_CAB FOR all)

# Newer VS versions link to _ftol2 / _ftoul2_legacy
if(MSVC AND ARCH STREQUAL "i386")
    target_link_libraries(libntdll ftol2)
endif()


# Stage separately from the x86 system32 installation. This is a build
# artifact, not a claim that the native Windows-compatible guest loader is ready.
if(RC95_WOW64_GUEST_BUILD AND DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
    add_custom_target(rc95_wow64_guest ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${REACTOS_BINARY_DIR}/wow64-guest"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:ntdll>" "${REACTOS_BINARY_DIR}/wow64-guest/ntdll.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:kernel32>" "${REACTOS_BINARY_DIR}/wow64-guest/kernel32.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:user32>" "${REACTOS_BINARY_DIR}/wow64-guest/user32.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:gdi32>" "${REACTOS_BINARY_DIR}/wow64-guest/gdi32.dll"
        DEPENDS ntdll kernel32 user32 gdi32 VERBATIM)
endif()


# The guest DLL is produced by a separate i386 build, never by the AMD64
# compiler or by substituting a 32-bit binary for native system32 NTDLL.
if(ARCH STREQUAL "amd64" AND RC95_WOW64_GUEST_NTDLL)
    add_cd_file(FILE "${RC95_WOW64_GUEST_NTDLL}" DESTINATION reactos/syswow64
                NAME_ON_CD ntdll.dll NO_CAB FOR all)
endif()

# Separate PE32 libraries are staged for development of the guest loader.
# Controlled startup still calls only the explicit native import veneers.
if(ARCH STREQUAL "amd64" AND RC95_WOW64_GUEST_WIN32_DIR)
    foreach(_guest_dll kernel32 user32 gdi32)
        add_cd_file(FILE "${RC95_WOW64_GUEST_WIN32_DIR}/${_guest_dll}.dll"
                    DESTINATION reactos/syswow64 NAME_ON_CD ${_guest_dll}.dll NO_CAB FOR all)
    endforeach()
endif()
