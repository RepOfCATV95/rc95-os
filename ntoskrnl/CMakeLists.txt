
PROJECT(NTOS)

if (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID STREQUAL "Clang")
    # Enable this again. CORE-17637
    add_compile_options(-Wunused-result)
endif()

include(ntos.cmake)

set(NTOSKRNL_SOURCE ${SOURCE})
set(NTOSKRNL_ASM_SOURCE ${ASM_SOURCE})

set(NTKRNLMP_SOURCE ${SOURCE})
set(NTKRNLMP_ASM_SOURCE ${ASM_SOURCE})

spec2def(ntoskrnl.exe ntoskrnl.spec ADD_IMPORTLIB)

# Link GCC stack protector lib
if (STACK_PROTECTOR)
    target_link_libraries(libntoskrnl INTERFACE gcc_ssp_nt)
endif()

add_asm_files(ntoskrnl_asm ${NTOSKRNL_ASM_SOURCE})

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    # Clang optimises strcmp calls to memcmp.
    target_link_libraries(libntoskrnl INTERFACE memcmp)
endif()

if(((CMAKE_C_COMPILER_ID STREQUAL "Clang") OR (CMAKE_C_COMPILER_ID STREQUAL "GNU")) AND
   (ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64"))
    # Enable xsave feature
    add_compile_options(-mxsave)
endif()

list(APPEND PCH_SKIP_SOURCE
    guid.c)

add_executable(ntoskrnl
    ${ntoskrnl_asm}
    ${NTOSKRNL_SOURCE}
    ${PCH_SKIP_SOURCE}
    ntoskrnl.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ntoskrnl.def)
set_module_type(ntoskrnl kernel)

# The kernel also compiles the shared ARC boot-display discovery helper from
# sdk/include. Keep that external source out of the ntoskrnl TREE group.
set(NTOSKRNL_TREE_SOURCES ${NTOSKRNL_SOURCE})
list(REMOVE_ITEM NTOSKRNL_TREE_SOURCES
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers/bootvid/framebuf.c
    ${REACTOS_SOURCE_DIR}/boot/rc95ldr/winload/rc95loaderblockvalidate.c)
source_group(TREE ${REACTOS_SOURCE_DIR}/ntoskrnl PREFIX "Source Files"
    FILES ${NTOSKRNL_TREE_SOURCES})
source_group("Source Files\\BootVideo"
    FILES ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers/bootvid/framebuf.c)
source_group("Source Files\\BootLoader"
    FILES ${REACTOS_SOURCE_DIR}/boot/rc95ldr/winload/rc95loaderblockvalidate.c)

target_link_libraries(ntoskrnl ntoskrnl_vista cportlib csq ${PSEH_LIB} arbiter cmlib ntlsalib rtl rtl_vista ${ROSSYM_LIB} libcntpr setjmp wdmguid poguid ioevent sdbread_km)

if(STACK_PROTECTOR)
    target_link_libraries(ntoskrnl gcc_ssp_nt)
endif()

add_importlibs(ntoskrnl hal kdcom bootvid)
add_pch(ntoskrnl ${REACTOS_SOURCE_DIR}/ntoskrnl/include/ntoskrnl.h "${PCH_SKIP_SOURCE}")
add_dependencies(ntoskrnl psdk asm)
add_cd_file(TARGET ntoskrnl DESTINATION reactos/system32 NO_CAB FOR all)

add_subdirectory(ntkrnlmp)

# The paging ABI is a build-wide IA-32 setting shared by RC95LDR, HAL,
# generated assembler offsets, boot drivers and both kernel configurations.
# Publish the conventional PAE image names from the already-linked kernels;
# do not build a second, potentially incompatible set in the same tree.
if(ARCH STREQUAL "i386" AND RC95_I386_PAE)
    function(rc95_add_pae_kernel_image _target _kernel)
        # Keep the image next to the corresponding kernel, including the
        # configuration-specific directory used by multi-config generators.
        add_custom_target(${_target} ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:${_kernel}>"
                "$<TARGET_FILE_DIR:${_kernel}>/${_target}.exe"
            COMMENT "Creating IA-32 PAE kernel image ${_target}.exe"
            VERBATIM)
        add_dependencies(${_target} ${_kernel})

        # Setup and RC95LDR still consume ntoskrnl.exe / ntkrnlmp.exe.
        # Register the additional image using the linked binary directly,
        # not a generated copy whose path varies with the build generator.
        add_cd_file(TARGET ${_target}
            FILE "$<TARGET_FILE:${_kernel}>"
            NAME_ON_CD "${_target}.exe"
            DESTINATION reactos/system32 NO_CAB FOR all)
    endfunction()

    add_subdirectory(ntkrnlpa)
    add_subdirectory(ntkrlpamp)
endif()

add_asm_files(ntdllsys_asm ntdll.S)
add_library(ntdllsys ${ntdllsys_asm})
set_target_properties(ntdllsys PROPERTIES LINKER_LANGUAGE "C")
add_dependencies(ntdllsys asm)

# NT6 syscalls for ntdll_vista
add_asm_files(ntdllsys_nt6_asm ntdll_nt6.S)
add_library(ntdllsys_nt6 ${ntdllsys_nt6_asm})
set_target_properties(ntdllsys_nt6 PROPERTIES LINKER_LANGUAGE "C")
add_dependencies(ntdllsys_nt6 asm)
