
include(../ntos.cmake)

include_directories(${REACTOS_SOURCE_DIR}/ntoskrnl)
set(NTKRNLMP_DEF ntkrnlmp)
if(ARCH STREQUAL "i386" AND RC95_I386_PAE)
    set(NTKRNLMP_DEF ntkrpamp)
elseif(ARCH STREQUAL "amd64" AND RC95_AMD64_LA57)
    set(NTKRNLMP_DEF ntkrla57mp)
endif()
spec2def(${NTKRNLMP_DEF}.exe ../ntoskrnl.spec)

if(ARCH STREQUAL "i386")
    # MSVC preprocesses .S/.s files in add_asm_files before the executable
    # target exists. Directory definitions reach that invocation for both
    # Ninja and Visual Studio; target_compile_definitions alone do not.
    # Keep the UP directory free of CONFIG_SMP.
    add_compile_definitions(CONFIG_SMP)
elseif(MSVC_IDE)
    set_source_files_properties(${NTKRNLMP_ASM_SOURCE} PROPERTIES COMPILE_DEFINITIONS "CONFIG_SMP")
endif()

add_asm_files(ntkrnlmp_asm ${NTKRNLMP_ASM_SOURCE})

if(ARCH STREQUAL "i386")
    list(APPEND NTKRNLMP_SOURCE
        ${REACTOS_SOURCE_DIR}/ntoskrnl/ke/i386/mproc.c)
elseif(ARCH STREQUAL "amd64")
    list(APPEND NTKRNLMP_SOURCE
        ${REACTOS_SOURCE_DIR}/ntoskrnl/ke/amd64/mproc.c)
elseif(ARCH STREQUAL "arm")
    #TBD
endif()

list(APPEND NTKRNLMP_PCH_SKIP_SOURCE
    ${REACTOS_SOURCE_DIR}/ntoskrnl/guid.c)

add_executable(ntkrnlmp
    ${ntkrnlmp_asm}
    ${NTKRNLMP_SOURCE}
    ${NTKRNLMP_PCH_SKIP_SOURCE}
    ${REACTOS_SOURCE_DIR}/ntoskrnl/ntoskrnl.rc
    ${CMAKE_CURRENT_BINARY_DIR}/${NTKRNLMP_DEF}.def)
set_module_type(ntkrnlmp kernel)
target_compile_definitions(ntkrnlmp PRIVATE CONFIG_SMP)

# dynamic analysis switches
if(STACK_PROTECTOR)
    target_link_libraries(ntkrnlmp gcc_ssp_nt)
endif()

target_link_libraries(ntkrnlmp ntoskrnl_vista cportlib csq ${PSEH_LIB} arbiter cmlib ntlsalib rtl rtl_vista ${ROSSYM_LIB} libcntpr setjmp wdmguid poguid ioevent sdbread_km)
add_importlibs(ntkrnlmp hal kdcom bootvid)
add_pch(ntkrnlmp ${REACTOS_SOURCE_DIR}/ntoskrnl/include/ntoskrnl.h "${NTKRNLMP_PCH_SKIP_SOURCE}")
add_dependencies(ntkrnlmp psdk asm)
if(ARCH STREQUAL "amd64" AND RC95_AMD64_LA57)
    rc95_register_kernel_image(ntkrnlmp ntkrla57mp)
else()
    rc95_register_kernel_image(ntkrnlmp ntkrpamp)
endif()
