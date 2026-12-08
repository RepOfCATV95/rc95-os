add_library(rc95ldr_uefi_discovery STATIC
    uefidiscover.c
    uedisk.c
    uefivolume.c
    uefinativemounts.c
    uefinativediscovery.c
    uefimemory.c
    uefientry.c
    uefiservices.c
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
    rc95ldr_core rc95ldr_bcd rc95ldr_winload_policy rc95ldr_fs_fat32 rc95ldr_fs_ntfs_geometry rc95ldr_fs_btrfs rc95ldr_fs_wim rc95ldr_veneer rc95ldr_bgfx rc95ldr_firmware_menu)
set_target_properties(rc95ldr_uefi_discovery PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)

# Firmware-facing WINLOAD orchestration over the concrete native UEFI adapters.
add_library(rc95ldr_winload_uefi_entry STATIC
    winload_entry.c
    winload_flow.c
    winload_provider_attestation.c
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

if(ARCH STREQUAL "amd64" AND MSVC)
    target_sources(rc95ldr_uefi_discovery PRIVATE uefihandoff.c)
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
# Final EFI application: rc95ldr.efi (target rc95ldr_uefi)
#
# The link recipe mirrors FreeLoader's uefildr (boot/freeldr/freeldr/uefi.cmake):
# EFI_APPLICATION subsystem, no exported symbols, stripped, low image base on
# AMD64. The one input this tree cannot supply on its own is the image's
# platform configuration: a translation unit that defines the single writable
# Rc95LdrUefiImageBootConfiguration (see include/rc95ldruefiimageboot.h) with a
# WINLOAD startup contract whose Platform carries real memory-map and kernel
# handoff operations. Until RC95LDR_UEFI_IMAGE_CONFIG_SOURCE names such a file
# the target is not declared, and boot/boot_images.cmake refuses to build an
# EFI-capable ISO instead of shipping an image that cannot start Windows.
# winload.efi and veneer.efi have no EFI entry point in this tree yet and are
# therefore not declared here either.
# ---------------------------------------------------------------------------
set(RC95LDR_UEFI_IMAGE_CONFIG_SOURCE "" CACHE FILEPATH
    "Source defining Rc95LdrUefiImageBootConfiguration for the final rc95ldr.efi")
if(DEFINED EFI_PLATFORM_ID AND RC95LDR_UEFI_IMAGE_CONFIG_SOURCE AND
   (ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND
   COMMAND set_entrypoint AND COMMAND set_subsystem)
    if(NOT EXISTS "${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE}")
        message(FATAL_ERROR
            "RC95LDR_UEFI_IMAGE_CONFIG_SOURCE does not exist: ${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE}")
    endif()
    add_executable(rc95ldr_uefi ${RC95LDR_UEFI_IMAGE_CONFIG_SOURCE})
    set_target_properties(rc95ldr_uefi PROPERTIES SUFFIX ".efi")
    target_link_libraries(rc95ldr_uefi
        rc95ldr_uefi_image_entry rc95ldr_winload_uefi_entry cportlib libcntpr)
    set_entrypoint(rc95ldr_uefi Rc95LdrUefiImageEntry)
    if(ARCH STREQUAL "amd64")
        set_image_base(rc95ldr_uefi 0x10000) # keep the image low, as uefildr does
    endif()
    if(MSVC)
        set_subsystem(rc95ldr_uefi EFI_APPLICATION)
        target_link_options(rc95ldr_uefi PRIVATE /NXCOMPAT:NO /ignore:4078 /ignore:4254 /DRIVER)
    else()
        set_subsystem(rc95ldr_uefi 10)
        target_link_options(rc95ldr_uefi PRIVATE
            -Wl,--exclude-all-symbols,--file-alignment,0x200,--section-alignment,0x200)
        add_custom_command(TARGET rc95ldr_uefi POST_BUILD
            COMMAND ${CMAKE_STRIP} --remove-section=.rossym $<TARGET_FILE:rc95ldr_uefi>
            COMMAND ${CMAKE_STRIP} --strip-all $<TARGET_FILE:rc95ldr_uefi>)
    endif()
    add_dependencies(rc95ldr_uefi xdk)
endif()
