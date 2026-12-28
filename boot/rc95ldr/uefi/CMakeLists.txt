add_library(rc95ldr_uefi_discovery STATIC
    uefidiscover.c
    uedisk.c
    uefivolume.c
    uefinativemounts.c
    uefinativediscovery.c
    uefimemory.c
    uefientry.c
    uefiservices.c
    optical.c
    uefivideo.c
)
target_include_directories(rc95ldr_uefi_discovery PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/reactos/edk2
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/psdk
    ${CMAKE_BINARY_DIR}/sdk/include/psdk)
target_link_libraries(rc95ldr_uefi_discovery PUBLIC
    rc95ldr_core rc95ldr_bcd rc95ldr_winload_policy rc95ldr_fs_fat32 rc95ldr_fs_ntfs_geometry rc95ldr_fs_btrfs rc95ldr_fs_iso9660 rc95ldr_fs_wim rc95ldr_veneer rc95ldr_bgfx rc95ldr_firmware_menu)
set_target_properties(rc95ldr_uefi_discovery PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)

# Firmware-facing WINLOAD orchestration over the concrete native UEFI adapters.
add_library(rc95ldr_winload_uefi_entry STATIC
    winload_entry.c
    winload_flow.c
    winload_provider_attestation.c
    winload_platform.c
    nativeboot.c)
target_include_directories(rc95ldr_winload_uefi_entry PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include)
target_link_libraries(rc95ldr_winload_uefi_entry PUBLIC
    rc95ldr_winload_entry rc95ldr_winload_policy rc95ldr_uefi_discovery)
set_target_properties(rc95ldr_winload_uefi_entry PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)

if(ARCH STREQUAL "amd64" OR ARCH STREQUAL "i386")
    target_sources(rc95ldr_uefi_discovery PRIVATE uefihandoff.c)
endif()
if(ARCH STREQUAL "i386")
    target_compile_definitions(rc95ldr_uefi_discovery PRIVATE RC95LDR_UEFI_NATIVE_I386=1)
    target_compile_definitions(rc95ldr_winload_uefi_entry PRIVATE RC95LDR_UEFI_NATIVE_I386=1)
elseif(ARCH STREQUAL "amd64")
    target_compile_definitions(rc95ldr_uefi_discovery PRIVATE
        RC95LDR_UEFI_NATIVE_AMD64=1)
    target_compile_definitions(rc95ldr_winload_uefi_entry PRIVATE
        RC95LDR_UEFI_NATIVE_AMD64=1)
endif()

# Final EFI applications link this dispatcher and define
# Rc95LdrUefiImageBootConfiguration in their image-specific boot config unit.
add_library(rc95ldr_uefi_image_entry STATIC image_entry.c)
target_include_directories(rc95ldr_uefi_image_entry PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/reactos/edk2
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/psdk
    ${CMAKE_BINARY_DIR}/sdk/include/psdk)
target_link_libraries(rc95ldr_uefi_image_entry PUBLIC
    rc95ldr_winload_uefi_entry rc95ldr_uefi_discovery)
set_target_properties(rc95ldr_uefi_image_entry PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Final EFI applications: rc95ldr.efi, winload.efi, veneer.efi
#
#   rc95ldr_uefi   rc95ldr.efi   Rc95LdrUefiImageEntry
#                                 + image_config.c (platform configuration)
#   winload_uefi   winload.efi   Rc95LdrUefiWinloadImageEntry (module, V2 handoff)
#   veneer_uefi    veneer.efi    Rc95LdrUefiVeneerImageEntry   (module, V2 handoff)
#   mkbtrfs_uefi   mkbtrfs.efi   Rc95LdrUefiMkBtrfsImageEntry  (application, V2 handoff)
#
# All three are EFI_APPLICATION (subsystem 10), carry a base-relocation
# directory (the firmware relocates them) and support native IA-32 and AMD64 kernel handoffs. image_config.c depends on nothing outside
# boot/rc95ldr and the UEFI/NT headers. The image configuration can be replaced
# by pointing RC95LDR_UEFI_IMAGE_CONFIG_SOURCE at another translation unit that
# defines Rc95LdrUefiImageBootConfiguration.
#
# tests/efi_smoke boots these images under OVMF; the link flags below are the
# ones that run exercises.
# ---------------------------------------------------------------------------
set(RC95LDR_UEFI_IMAGE_CONFIG_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/image_config.c" CACHE FILEPATH
    "Source defining Rc95LdrUefiImageBootConfiguration for the final rc95ldr.efi")
# The in-tree configuration explicitly binds the native preparation provider.
# This describes source integration, not successful firmware/kernel boot tests.
# A replacement configuration must establish the same contract independently.
if(RC95LDR_UEFI_IMAGE_CONFIG_SOURCE STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/image_config.c")
    set(RC95LDR_UEFI_NATIVE_PREPARATION ON CACHE INTERNAL
        "In-tree UEFI configuration binds native RC95 preparation" FORCE)
else()
    set(RC95LDR_UEFI_NATIVE_PREPARATION OFF CACHE INTERNAL
        "Native preparation is not attested for the replacement configuration" FORCE)
endif()

set(RC95LDR_UEFI_IMAGE_LIBS
    rc95ldr_uefi_discovery rc95ldr_winload_uefi_entry rc95ldr_winload_entry
    rc95ldr_winload_policy rc95ldr_core rc95ldr_bcd rc95ldr_fs_fat32
    rc95ldr_fs_ntfs_geometry rc95ldr_fs_btrfs rc95ldr_fs_iso9660 rc95ldr_fs_wim
    rc95ldr_veneer rc95ldr_textui rc95ldr_bgfx rc95ldr_firmware_menu
    cportlib libcntpr)

function(rc95ldr_add_efi_image _target _output _entry)
    add_executable(${_target} ${ARGN})
    set_target_properties(${_target} PROPERTIES OUTPUT_NAME "${_output}" SUFFIX ".efi"
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_link_libraries(${_target} ${RC95LDR_UEFI_IMAGE_LIBS})
    if(MSVC AND RUNTIME_CHECKS)
        # Custom EFI executables also bypass set_module_type().
        target_link_libraries(${_target} runtmchk)
    endif()
    if(NOT MSVC AND TARGET libgcc)
        # Both GNU and GNU-target Clang can emit compiler helper calls.
        # Link the matching archive without the SDK target's OS imports.
        get_target_property(_compiler_helpers libgcc IMPORTED_LOCATION)
        target_link_libraries(${_target} "${_compiler_helpers}")
        if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
            target_link_options(${_target} PRIVATE -static-libgcc)
        endif()
    endif()
    set_entrypoint(${_target} ${_entry})
    if(ARCH STREQUAL "i386")
        set_image_base(${_target} 0x400000)
    else()
        set_image_base(${_target} 0x140000000)
    endif()
    if(MSVC)
        # MSVC rejects /DYNAMICBASE for EFI_APPLICATION (LNK1295).
        # Firmware relocation still requires a base-relocation directory.
        set_subsystem(${_target} EFI_APPLICATION)
        target_link_options(${_target} PRIVATE /DYNAMICBASE:NO /FIXED:NO /NXCOMPAT:NO /ignore:4078 /ignore:4254 /DRIVER)
    else()
        set_subsystem(${_target} 10)
        target_link_options(${_target} PRIVATE
            -Wl,--dynamicbase,--gc-sections,--file-alignment,0x200,--section-alignment,0x1000)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_STRIP} --remove-section=.rossym $<TARGET_FILE:${_target}>
            COMMAND ${CMAKE_STRIP} --strip-all $<TARGET_FILE:${_target}>)
    endif()
    add_dependencies(${_target} xdk)
endfunction()

# EFI_PLATFORM_ID is assigned by boot/boot_images.cmake after this directory.
# Use the supported architecture directly when declaring native image targets.
if((ARCH STREQUAL "amd64" OR (ARCH STREQUAL "i386" AND
    NOT (SARCH STREQUAL "pc98" OR SARCH STREQUAL "xbox"))) AND
   COMMAND set_entrypoint AND COMMAND set_subsystem AND COMMAND set_image_base)
    if(NOT EXISTS "${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE}")
        message(FATAL_ERROR
            "RC95LDR_UEFI_IMAGE_CONFIG_SOURCE does not exist: ${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE}")
    endif()
    rc95ldr_add_efi_image(rc95ldr_uefi rc95ldr Rc95LdrUefiImageEntry
        ${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE})
    rc95ldr_add_efi_image(winload_uefi winload Rc95LdrUefiWinloadImageEntry
        winload_module.c)
    rc95ldr_add_efi_image(veneer_uefi veneer Rc95LdrUefiVeneerImageEntry
        veneer_module.c)
    rc95ldr_add_efi_image(mkbtrfs_uefi mkbtrfs Rc95LdrUefiMkBtrfsImageEntry
        ../mkbtrfs/uefi_module.c)
    target_link_libraries(mkbtrfs_uefi
        rc95ldr_mkbtrfs rc95ldr_mkbtrfs_core rc95ldr_mkbtrfs_images
        rc95ldr_textui)
    target_link_libraries(rc95ldr_uefi rc95ldr_uefi_image_entry)
endif()
