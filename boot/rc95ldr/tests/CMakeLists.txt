
add_executable(rc95ldr_baseline_pagetables_tests baseline_pagetables_tests.c)
target_link_libraries(rc95ldr_baseline_pagetables_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_baseline_pagetables_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_baseline_pagetables_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_baseline_pagetables_tests
    COMMAND rc95ldr_baseline_pagetables_tests)

add_executable(rc95ldr_block_io_tests block_io_tests.c)
target_link_libraries(rc95ldr_block_io_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_block_io_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_block_io_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_block_io_tests COMMAND rc95ldr_block_io_tests)

add_executable(rc95ldr_ramdisk_tests ramdisk_tests.c)
target_link_libraries(rc95ldr_ramdisk_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_ramdisk_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_ramdisk_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_ramdisk_tests COMMAND rc95ldr_ramdisk_tests)

add_executable(rc95ldr_bcd_tests bcd_tests.c)
target_link_libraries(rc95ldr_bcd_tests PRIVATE rc95ldr_bcd rc95ldr_winload_policy rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_bcd_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include)
set_target_properties(rc95ldr_bcd_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
# Host regression builds do not generate the SDK's xdk/ntdef.h header.
# Use the same narrow primitive-type shim as the standalone host test project.
target_include_directories(rc95ldr_winload_policy BEFORE PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/host/compat)

add_test(NAME rc95ldr_bcd_tests COMMAND rc95ldr_bcd_tests)
add_test(NAME rc95ldr_bcd_candidate_tests COMMAND rc95ldr_bcd_tests --candidate-only)


add_executable(rc95ldr_readonly_provider_tests readonly_provider_tests.c)
target_link_libraries(rc95ldr_readonly_provider_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_readonly_provider_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_readonly_provider_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_readonly_provider_tests COMMAND rc95ldr_readonly_provider_tests)

add_executable(rc95ldr_discovery_tests discovery_tests.c)
target_link_libraries(rc95ldr_discovery_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_discovery_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_discovery_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_discovery_tests COMMAND rc95ldr_discovery_tests)

add_executable(rc95ldr_textui_tests textui_tests.c)
target_link_libraries(rc95ldr_textui_tests PRIVATE rc95ldr_textui)
target_include_directories(rc95ldr_textui_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include)
set_target_properties(rc95ldr_textui_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_textui_tests COMMAND rc95ldr_textui_tests)

add_executable(rc95ldr_bcd_policy_tests bcd_policy_tests.c)
target_link_libraries(rc95ldr_bcd_policy_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_bcd_policy_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_bcd_policy_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bcd_policy_tests COMMAND rc95ldr_bcd_policy_tests)

# Native UEFI FAT32 mount/write lifecycle, including workspace-owner failure cleanup.
add_executable(rc95ldr_uefi_volume_tests uefi_volume_tests.c)
target_link_libraries(rc95ldr_uefi_volume_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_volume_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include)
set_target_properties(rc95ldr_uefi_volume_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_volume_tests COMMAND rc95ldr_uefi_volume_tests)

add_executable(rc95ldr_uefi_disk_tests uefi_disk_tests.c)
target_link_libraries(rc95ldr_uefi_disk_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_disk_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include)
set_target_properties(rc95ldr_uefi_disk_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_disk_tests COMMAND rc95ldr_uefi_disk_tests)

add_executable(rc95ldr_veneer_btrfs_tests veneer_btrfs_tests.c)
target_link_libraries(rc95ldr_veneer_btrfs_tests PRIVATE rc95ldr_veneer)
target_include_directories(rc95ldr_veneer_btrfs_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include)
set_target_properties(rc95ldr_veneer_btrfs_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_veneer_btrfs_tests COMMAND rc95ldr_veneer_btrfs_tests)

add_executable(rc95ldr_btrfs_volume_tests btrfs_volume_tests.c)
target_link_libraries(rc95ldr_btrfs_volume_tests PRIVATE rc95ldr_fs_btrfs rc95ldr_uefi_discovery rc95ldr_winload_policy rc95ldr_winload_uefi_entry)
target_include_directories(rc95ldr_btrfs_volume_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_btrfs_volume_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_btrfs_volume_tests COMMAND rc95ldr_btrfs_volume_tests)

# Exercise production formatter output, not a parser-authored synthetic leaf.
add_executable(rc95ldr_btrfs_formatter_roundtrip_tests
    btrfs_formatter_roundtrip_tests.c
    ${CMAKE_CURRENT_LIST_DIR}/../mkbtrfs/format.c
    ${CMAKE_CURRENT_LIST_DIR}/../mkbtrfs/diskinfo.c)
target_link_libraries(rc95ldr_btrfs_formatter_roundtrip_tests PRIVATE
    rc95ldr_fs_btrfs rc95ldr_core)
target_include_directories(rc95ldr_btrfs_formatter_roundtrip_tests PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../mkbtrfs
    ${CMAKE_CURRENT_LIST_DIR}/../textui/include)
set_target_properties(rc95ldr_btrfs_formatter_roundtrip_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_btrfs_formatter_roundtrip_tests
    COMMAND rc95ldr_btrfs_formatter_roundtrip_tests)


add_executable(rc95ldr_uefi_provider_attestation_tests uefi_provider_attestation_tests.c)
target_link_libraries(rc95ldr_uefi_provider_attestation_tests PRIVATE rc95ldr_winload_uefi_entry)
target_include_directories(rc95ldr_uefi_provider_attestation_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_uefi_provider_attestation_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_provider_attestation_tests
    COMMAND rc95ldr_uefi_provider_attestation_tests)

add_executable(rc95ldr_winload_btrfs_policy_tests winload_btrfs_policy_tests.c)
target_link_libraries(rc95ldr_winload_btrfs_policy_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_winload_btrfs_policy_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_winload_btrfs_policy_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_winload_btrfs_policy_tests COMMAND rc95ldr_winload_btrfs_policy_tests)

add_executable(rc95ldr_fat32_tests fat32_tests.c)
target_link_libraries(rc95ldr_fat32_tests PRIVATE rc95ldr_fs_fat32)
target_include_directories(rc95ldr_fat32_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_fat32_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_fat32_tests COMMAND rc95ldr_fat32_tests)

foreach(_ntfs_test IN ITEMS ntfs_geometry ntfs_runlist ntfs_record ntfs_index ntfs_volume ntfs_write)
    add_executable(rc95ldr_${_ntfs_test}_tests ${CMAKE_CURRENT_SOURCE_DIR}/${_ntfs_test}_tests.c)
    target_link_libraries(rc95ldr_${_ntfs_test}_tests PRIVATE rc95ldr_fs_ntfs_geometry)
    target_include_directories(rc95ldr_${_ntfs_test}_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
    set_target_properties(rc95ldr_${_ntfs_test}_tests PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_${_ntfs_test}_tests COMMAND rc95ldr_${_ntfs_test}_tests)
endforeach()

# ntfs_volume_tests also exercises the native UEFI mount lifecycle with
# mocked firmware Block I/O, device paths, and pool allocation callbacks.
target_link_libraries(rc95ldr_ntfs_volume_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_ntfs_volume_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)

add_executable(rc95ldr_ntfs_stream_tests ntfs_stream_tests.c)
target_link_libraries(rc95ldr_ntfs_stream_tests PRIVATE rc95ldr_fs_ntfs_geometry)
target_include_directories(rc95ldr_ntfs_stream_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_ntfs_stream_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_ntfs_stream_tests COMMAND rc95ldr_ntfs_stream_tests)


add_executable(rc95ldr_pe_tests pe_tests.c)
target_link_libraries(rc95ldr_pe_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_pe_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_pe_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_pe_tests COMMAND rc95ldr_pe_tests)

add_executable(rc95ldr_ntprepare_tests ntprepare_tests.c)
target_link_libraries(rc95ldr_ntprepare_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_ntprepare_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_ntprepare_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_ntprepare_tests COMMAND rc95ldr_ntprepare_tests)

add_executable(rc95ldr_profile_tests profile_tests.c)
target_link_libraries(rc95ldr_profile_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_profile_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_profile_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_profile_tests COMMAND rc95ldr_profile_tests)

add_executable(rc95ldr_osprepare_tests osprepare_tests.c)
target_link_libraries(rc95ldr_osprepare_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_osprepare_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_osprepare_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_osprepare_tests COMMAND rc95ldr_osprepare_tests)

add_executable(rc95ldr_loaderblock_hive_tests loaderblock_hive_tests.c)
target_link_libraries(rc95ldr_loaderblock_hive_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_loaderblock_hive_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_loaderblock_hive_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_loaderblock_hive_tests COMMAND rc95ldr_loaderblock_hive_tests)

add_executable(rc95ldr_handoff_tests handoff_tests.c)
target_link_libraries(rc95ldr_handoff_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_handoff_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_handoff_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_handoff_tests COMMAND rc95ldr_handoff_tests)


add_executable(rc95ldr_platforminventory_tests platforminventory_tests.c)
target_link_libraries(rc95ldr_platforminventory_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_platforminventory_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_platforminventory_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_platforminventory_tests COMMAND rc95ldr_platforminventory_tests)


add_executable(rc95ldr_hiberdelete_tests hiberdelete_tests.c)
target_link_libraries(rc95ldr_hiberdelete_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_hiberdelete_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_hiberdelete_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_hiberdelete_tests COMMAND rc95ldr_hiberdelete_tests)

add_executable(rc95ldr_resume_tests resume_tests.c)
target_link_libraries(rc95ldr_resume_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_resume_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include)
set_target_properties(rc95ldr_resume_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_resume_tests COMMAND rc95ldr_resume_tests)

add_executable(rc95ldr_hibertopology_tests hibertopology_tests.c)
target_link_libraries(rc95ldr_hibertopology_tests PRIVATE rc95ldr_winload_policy)
set_target_properties(rc95ldr_hibertopology_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_hibertopology_tests COMMAND rc95ldr_hibertopology_tests)

add_executable(rc95ldr_memorymap_tests memorymap_tests.c)
target_link_libraries(rc95ldr_memorymap_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_memorymap_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_memorymap_tests PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_memorymap_tests COMMAND rc95ldr_memorymap_tests)

add_executable(rc95ldr_firmware_menu_tests firmware_menu_tests.c)
target_link_libraries(rc95ldr_firmware_menu_tests PRIVATE rc95ldr_firmware_menu)
target_include_directories(rc95ldr_firmware_menu_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/include)
set_target_properties(rc95ldr_firmware_menu_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_firmware_menu_tests COMMAND rc95ldr_firmware_menu_tests)

add_executable(rc95ldr_serviceorder_tests serviceorder_tests.c)
target_link_libraries(rc95ldr_serviceorder_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_serviceorder_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_serviceorder_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_serviceorder_tests COMMAND rc95ldr_serviceorder_tests)

add_executable(rc95ldr_winload_entry_tests winload_entry_tests.c)
target_link_libraries(rc95ldr_winload_entry_tests PRIVATE
    rc95ldr_winload_bios_entry rc95ldr_winload_uefi_entry
    rc95ldr_winload_entry rc95ldr_winload_policy)
target_include_directories(rc95ldr_winload_entry_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_winload_entry_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_winload_entry_tests COMMAND rc95ldr_winload_entry_tests)


# The AMD64 BIOS provider is enabled, but it must fail closed on unusable
# input (garbage storage, no bridge, an uninitialized bridge).
if(ARCH STREQUAL "amd64")
    add_executable(rc95ldr_bios_amd64_provider_tests
        bios_amd64_provider_tests.c)
    target_link_libraries(rc95ldr_bios_amd64_provider_tests PRIVATE
        rc95ldr_bios_platform)
    target_include_directories(rc95ldr_bios_amd64_provider_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
    set_target_properties(rc95ldr_bios_amd64_provider_tests PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_bios_amd64_provider_tests
        COMMAND rc95ldr_bios_amd64_provider_tests)

    add_executable(rc95ldr_bios_amd64_workspace_tests
        bios_amd64_workspace_tests.c)
    target_link_libraries(rc95ldr_bios_amd64_workspace_tests PRIVATE
        rc95ldr_bios_platform)
    target_include_directories(rc95ldr_bios_amd64_workspace_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
    set_target_properties(rc95ldr_bios_amd64_workspace_tests PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_bios_amd64_workspace_tests
        COMMAND rc95ldr_bios_amd64_workspace_tests)

    # Stage-1 workspace mapper: W^X shape, reference counting and overlap
    # handling against a modelled PT0.
    add_executable(rc95ldr_amd64_stage1_mapper_tests
        amd64_stage1_mapper_tests.c)
    target_link_libraries(rc95ldr_amd64_stage1_mapper_tests PRIVATE
        rc95ldr_bios_platform)
    target_include_directories(rc95ldr_amd64_stage1_mapper_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
    set_target_properties(rc95ldr_amd64_stage1_mapper_tests PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_amd64_stage1_mapper_tests
        COMMAND rc95ldr_amd64_stage1_mapper_tests)
endif()

# BIOS firmware service and startup-contract regression coverage.
add_executable(rc95ldr_bios_firmware_state_tests bios_firmware_state_tests.c)
target_link_libraries(rc95ldr_bios_firmware_state_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_bios_firmware_state_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_bios_firmware_state_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_firmware_state_tests
    COMMAND rc95ldr_bios_firmware_state_tests)

# BIOS BGFX framebuffer descriptor lifecycle and mapping validation.
add_executable(rc95ldr_bios_video_tests bios_video_tests.c)
target_link_libraries(rc95ldr_bios_video_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_bios_video_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include)
set_target_properties(rc95ldr_bios_video_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_video_tests COMMAND rc95ldr_bios_video_tests)

add_executable(rc95ldr_bios_tests bios_tests.c)
target_link_libraries(rc95ldr_bios_tests PRIVATE
    rc95ldr_bios_stage rc95ldr_bios_platform rc95ldr_winload_bios_entry)
target_include_directories(rc95ldr_bios_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_bios_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_tests COMMAND rc95ldr_bios_tests)

add_executable(rc95ldr_bios_disk_recovery_tests bios_disk_recovery_tests.c)
target_link_libraries(rc95ldr_bios_disk_recovery_tests PRIVATE
    rc95ldr_bios_stage rc95ldr_bios_platform rc95ldr_winload_bios_entry)
target_include_directories(rc95ldr_bios_disk_recovery_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_bios_disk_recovery_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_disk_recovery_tests COMMAND rc95ldr_bios_disk_recovery_tests)

if(NOT MSVC)
    # image_config.c is GNU-only (flat link); the host test builds it directly.
    add_executable(rc95ldr_bios_image_config_tests
        bios_image_config_tests.c ../bios/image_config.c)
    target_link_libraries(rc95ldr_bios_image_config_tests PRIVATE
        rc95ldr_bios_platform)
    set_target_properties(rc95ldr_bios_image_config_tests PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_bios_image_config_tests
        COMMAND rc95ldr_bios_image_config_tests)
endif()

add_executable(rc95ldr_bios_disk_tests bios_disk_tests.c)
target_link_libraries(rc95ldr_bios_disk_tests PRIVATE
    rc95ldr_bios_platform rc95ldr_fs_fat32)
target_include_directories(rc95ldr_bios_disk_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_bios_disk_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_disk_tests COMMAND rc95ldr_bios_disk_tests)

# Exercise the host-side BIOS image packager when Python is available.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME rc95ldr_kernel_boot_regression_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/kernel_boot_regression_tests.py)
    add_test(NAME rc95ldr_bios_image_packer_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_image_packer_tests.py)
    add_test(NAME rc95ldr_bios_stage0_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage0_tests.py)
    add_test(NAME rc95ldr_bios_image_layout_tests
        COMMAND ${CMAKE_COMMAND} -E env CMAKE_COMMAND=${CMAKE_COMMAND}
            ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_image_layout_tests.py)
    add_test(NAME rc95ldr_bios_stage1_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage1_tests.py)
    # Execute isolated production Stage-1 routines with synthetic firmware.
    add_test(NAME rc95ldr_bios_stage1_gas_execution_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage1_execution_tests.py
            Stage1ExecutionTests -v)
    add_test(NAME rc95ldr_bios_stage1_masm_execution_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage1_execution_tests.py
            MasmStage1ExecutionTests -v)
    set_tests_properties(
        rc95ldr_bios_stage1_gas_execution_tests
        rc95ldr_bios_stage1_masm_execution_tests
        PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rc95ldr;bios;emulator")
    if(MSVC AND CMAKE_ASM16_COMPILER AND TARGET native-obj2bin)
        set_tests_properties(rc95ldr_bios_stage1_masm_execution_tests PROPERTIES
            ENVIRONMENT "RC95LDR_ML=${CMAKE_ASM16_COMPILER};RC95LDR_OBJ2BIN=$<TARGET_FILE:native-obj2bin>")
    endif()
    if(ARCH STREQUAL "amd64")
        # AMD64 Stage-1 protected-mode -> long-mode path: layout header, both
        # assembler dialects, GAS/MASM stub equivalence, MSVC RT64 extraction
        # and CMake wiring. Skips (77) the binary checks without a GNU toolchain.
        add_test(NAME rc95ldr_amd64_stage1_long_mode_tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/amd64_stage1_long_mode_tests.py)
        set_tests_properties(rc95ldr_amd64_stage1_long_mode_tests PROPERTIES
            SKIP_RETURN_CODE 77)
        # Boots the real Stage 1 under QEMU/SeaBIOS into a 64-bit payload.
        add_test(NAME rc95ldr_amd64_stage1_qemu_boot_tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/emulator/amd64_stage1/run.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../bios
                ${CMAKE_CURRENT_BINARY_DIR}/amd64_stage1_qemu)
        set_tests_properties(rc95ldr_amd64_stage1_qemu_boot_tests PROPERTIES
            SKIP_RETURN_CODE 77)
    endif()
    add_test(NAME rc95ldr_bios_platform_provider_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_platform_provider_tests.py)
    add_test(NAME rc95ldr_rc95_native_hal_contract_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/rc95_native_hal_contract_tests.py)
    add_test(NAME rc95ldr_bios_cd_stage0_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_cd_stage0_tests.py)
    add_test(NAME rc95ldr_bios_stage_transition_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage_transition_tests.py)

    if(ARCH STREQUAL "amd64")
        add_test(NAME rc95ldr_bios_amd64_island_source_tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/amd64_bios_island_source_tests.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/gas/island.S
                ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/island.S)
    endif()
endif()

# El Torito boot-drive identification through the RC95LDR BIOS gateway.
add_executable(rc95ldr_bios_cd_tests bios_cd_tests.c)
target_link_libraries(rc95ldr_bios_cd_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_bios_cd_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include)
set_target_properties(rc95ldr_bios_cd_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_cd_tests COMMAND rc95ldr_bios_cd_tests)

add_executable(rc95ldr_iso9660_tests iso9660_tests.c)
target_link_libraries(rc95ldr_iso9660_tests PRIVATE rc95ldr_fs_iso9660)
target_include_directories(rc95ldr_iso9660_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_iso9660_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_iso9660_tests COMMAND rc95ldr_iso9660_tests)

add_executable(rc95ldr_bgfx_tests bgfx_tests.c)
target_link_libraries(rc95ldr_bgfx_tests PRIVATE rc95ldr_bgfx)
target_include_directories(rc95ldr_bgfx_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include)
set_target_properties(rc95ldr_bgfx_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bgfx_tests COMMAND rc95ldr_bgfx_tests)

# Keep module and firmware-entry integration tests in the full-tree build as
# well as the standalone host build. These targets force the final link step,
# catching missing source registration and unresolved cross-library symbols.
add_executable(rc95ldr_module_services_tests module_services_tests.c)
target_link_libraries(rc95ldr_module_services_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_module_services_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_module_services_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_module_services_tests COMMAND rc95ldr_module_services_tests)

add_executable(rc95ldr_module_handoff_tests module_handoff_tests.c)
target_link_libraries(rc95ldr_module_handoff_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_module_handoff_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_module_handoff_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_module_handoff_tests COMMAND rc95ldr_module_handoff_tests)

add_executable(rc95ldr_uefi_entry_tests uefi_entry_tests.c)
target_link_libraries(rc95ldr_uefi_entry_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_entry_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_entry_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_entry_tests COMMAND rc95ldr_uefi_entry_tests)

add_executable(rc95ldr_uefi_services_tests uefi_services_tests.c)
target_link_libraries(rc95ldr_uefi_services_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_services_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_services_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
if(MSVC)
    # The test deliberately places its backing buffer on an 8-KiB boundary.
    target_link_options(rc95ldr_uefi_services_tests PRIVATE /ALIGN:8192)
endif()
add_test(NAME rc95ldr_uefi_services_tests COMMAND rc95ldr_uefi_services_tests)

add_executable(rc95ldr_uefi_video_tests uefi_video_tests.c)
target_link_libraries(rc95ldr_uefi_video_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_video_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_video_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_video_tests COMMAND rc95ldr_uefi_video_tests)

add_executable(rc95ldr_uefi_memory_tests uefi_memory_tests.c)
target_link_libraries(rc95ldr_uefi_memory_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_memory_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_memory_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_memory_tests COMMAND rc95ldr_uefi_memory_tests)

add_executable(rc95ldr_bios_module_tests bios_module_tests.c)
target_link_libraries(rc95ldr_bios_module_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_bios_module_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_bios_module_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_module_tests COMMAND rc95ldr_bios_module_tests)


# Native UEFI discovery/boot orchestration argument and lifecycle contracts.
add_executable(rc95ldr_uefi_nativeboot_tests uefi_nativeboot_tests.c)
target_link_libraries(rc95ldr_uefi_nativeboot_tests PRIVATE
    rc95ldr_winload_uefi_entry)
target_include_directories(rc95ldr_uefi_nativeboot_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_nativeboot_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_nativeboot_tests COMMAND rc95ldr_uefi_nativeboot_tests)

add_executable(rc95ldr_module_services_v2_tests module_services_v2_tests.c)
target_link_libraries(rc95ldr_module_services_v2_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_module_services_v2_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_module_services_v2_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_module_services_v2_tests COMMAND rc95ldr_module_services_v2_tests)

add_executable(rc95ldr_uefi_image_entry_tests uefi_image_entry_tests.c)
target_link_libraries(rc95ldr_uefi_image_entry_tests PRIVATE
    rc95ldr_uefi_image_entry)
target_include_directories(rc95ldr_uefi_image_entry_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_SOURCE_DIR}/sdk/include/reactos/edk2
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_uefi_image_entry_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_image_entry_tests
    COMMAND rc95ldr_uefi_image_entry_tests)

add_executable(rc95ldr_bios_ntfsboot_tests bios_ntfsboot_tests.c)
target_link_libraries(rc95ldr_bios_ntfsboot_tests PRIVATE
    rc95ldr_winload_bios_entry)
target_include_directories(rc95ldr_bios_ntfsboot_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_bios_ntfsboot_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_ntfsboot_tests
    COMMAND rc95ldr_bios_ntfsboot_tests)

add_executable(rc95ldr_bios_btrfsboot_tests bios_btrfsboot_tests.c)
target_link_libraries(rc95ldr_bios_btrfsboot_tests PRIVATE
    rc95ldr_winload_bios_entry)
target_include_directories(rc95ldr_bios_btrfsboot_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include)
set_target_properties(rc95ldr_bios_btrfsboot_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_btrfsboot_tests
    COMMAND rc95ldr_bios_btrfsboot_tests)

add_executable(rc95ldr_bios_btrfsvalidate_tests bios_btrfsvalidate_tests.c)
target_link_libraries(rc95ldr_bios_btrfsvalidate_tests PRIVATE
    rc95ldr_bios_platform)
target_include_directories(rc95ldr_bios_btrfsvalidate_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include)
set_target_properties(rc95ldr_bios_btrfsvalidate_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bios_btrfsvalidate_tests
    COMMAND rc95ldr_bios_btrfsvalidate_tests)

add_executable(rc95ldr_wim_provider_tests wim_provider_tests.c)
target_link_libraries(rc95ldr_wim_provider_tests PRIVATE rc95ldr_fs_wim)
target_include_directories(rc95ldr_wim_provider_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_wim_provider_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_wim_provider_tests COMMAND rc95ldr_wim_provider_tests)

# WIMBoot: reparse decoding, NTFS pointer-file resolution, libwim store.
add_executable(rc95ldr_wimboot_tests wimboot_tests.c)
target_link_libraries(rc95ldr_wimboot_tests PRIVATE rc95ldr_fs_ntfs_geometry)
target_include_directories(rc95ldr_wimboot_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_wimboot_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_wimboot_tests COMMAND rc95ldr_wimboot_tests)

add_executable(rc95ldr_wimboot_provider_tests wimboot_provider_tests.c)
target_link_libraries(rc95ldr_wimboot_provider_tests PRIVATE rc95ldr_fs_ntfs_geometry)
target_include_directories(rc95ldr_wimboot_provider_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include)
set_target_properties(rc95ldr_wimboot_provider_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_wimboot_provider_tests COMMAND rc95ldr_wimboot_provider_tests)

add_executable(rc95ldr_wimboot_store_tests wimboot_store_tests.c)
target_link_libraries(rc95ldr_wimboot_store_tests PRIVATE rc95ldr_fs_wim)
target_include_directories(rc95ldr_wimboot_store_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_wimboot_store_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_wimboot_store_tests COMMAND rc95ldr_wimboot_store_tests)

add_executable(rc95ldr_rc95nativeprovider_tests rc95nativeprovider_tests.c)
target_link_libraries(rc95ldr_rc95nativeprovider_tests PRIVATE
    rc95ldr_winload_policy)
target_include_directories(rc95ldr_rc95nativeprovider_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_rc95nativeprovider_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_rc95nativeprovider_tests
    COMMAND rc95ldr_rc95nativeprovider_tests)

add_executable(rc95ldr_cpuprobe_tests cpuprobe_tests.c)
target_link_libraries(rc95ldr_cpuprobe_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_cpuprobe_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_cpuprobe_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_cpuprobe_tests COMMAND rc95ldr_cpuprobe_tests)

add_executable(rc95ldr_paewindow_tests paewindow_tests.c)
target_link_libraries(rc95ldr_paewindow_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_paewindow_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_paewindow_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_paewindow_tests COMMAND rc95ldr_paewindow_tests)


# Full UEFI BCD discovery path with a mocked ESP and exact Btrfs osdevice.
add_executable(rc95ldr_uefi_discovery_tests uefi_discovery_tests.c)
target_link_libraries(rc95ldr_uefi_discovery_tests PRIVATE rc95ldr_uefi_discovery)
target_include_directories(rc95ldr_uefi_discovery_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include)
set_target_properties(rc95ldr_uefi_discovery_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_discovery_tests
    COMMAND rc95ldr_uefi_discovery_tests)


add_executable(rc95ldr_bcd_device_tests bcddevice_tests.c)
target_link_libraries(rc95ldr_bcd_device_tests PRIVATE rc95ldr_bcd)
target_include_directories(rc95ldr_bcd_device_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include)
set_target_properties(rc95ldr_bcd_device_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bcd_device_tests COMMAND rc95ldr_bcd_device_tests)


# Host-side executable tests for the exact GPT BCD disk/partition identity
# resolver shared with Setup's production OS-discovery path.
add_executable(rc95ldr_setup_gpt_bcd_identity_tests setup_gpt_bcd_identity_tests.c)
set_target_properties(rc95ldr_setup_gpt_bcd_identity_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_setup_gpt_bcd_identity_tests
    COMMAND rc95ldr_setup_gpt_bcd_identity_tests)

add_executable(rc95ldr_platform_dispatch_tests platform_dispatch_tests.c)
target_link_libraries(rc95ldr_platform_dispatch_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_platform_dispatch_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_platform_dispatch_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_platform_dispatch_tests
    COMMAND rc95ldr_platform_dispatch_tests)

# Additive module handoff V2 keeps module services intact and carries
# application services in a separate extension.
add_executable(rc95ldr_module_handoff_v2_tests module_handoff_v2_tests.c)
target_link_libraries(rc95ldr_module_handoff_v2_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_module_handoff_v2_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_module_handoff_v2_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_module_handoff_v2_tests
    COMMAND rc95ldr_module_handoff_v2_tests)

# RC95LDR application-services ABI validation and bounded block-I/O tests.
add_executable(rc95ldr_appsvc_tests appsvc_tests.c)
target_link_libraries(rc95ldr_appsvc_tests PRIVATE rc95ldr_core)
target_include_directories(rc95ldr_appsvc_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_appsvc_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_appsvc_tests COMMAND rc95ldr_appsvc_tests)

# AMD64 BIOS transition-image format and relocation regression coverage.
add_executable(rc95ldr_amd64bridge_tests amd64bridge_tests.c)
target_link_libraries(rc95ldr_amd64bridge_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_amd64bridge_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)

# The native AMD64 platform library owns amd64transition.c when ARCH=amd64.
# Host-only regression builds do not set ARCH, so link the AMD64 C
# orchestrator directly into the test executable on 64-bit hosts rather than
# adding it to the i386 BIOS platform library.
if(NOT ARCH STREQUAL "amd64" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(rc95ldr_amd64bridge_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../bios/amd64transition.c)
endif()
set_target_properties(rc95ldr_amd64bridge_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_amd64bridge_tests COMMAND rc95ldr_amd64bridge_tests)

# Validate the real flat RT64 artifact emitted by the BIOS assembly target.
if(TARGET rc95ldr_bios_amd64_transition_image AND Python3_Interpreter_FOUND)
    add_dependencies(rc95ldr_amd64bridge_tests
        rc95ldr_bios_amd64_transition_image)
    add_test(NAME rc95ldr_amd64_transition_image_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/amd64_transition_image_tests.py
            ${CMAKE_CURRENT_BINARY_DIR}/../bios/rc95ldr_bios_amd64_transition_image.bin)
endif()

if(Python3_Interpreter_FOUND)
    add_test(NAME rc95ldr_amd64_transition_source_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/amd64_transition_source_tests.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/gas/transition_image.S
            ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/transition_image.S
            ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/gas/transition.S
            ${CMAKE_CURRENT_SOURCE_DIR}/../bios/arch/amd64/transition.S)
endif()

# C compiler layout checks against the same offsets consumed by GAS and MASM.
add_executable(rc95ldr_amd64bridge_abi_tests amd64bridge_abi_tests.c)
target_include_directories(rc95ldr_amd64bridge_abi_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_amd64bridge_abi_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_amd64bridge_abi_tests
    COMMAND rc95ldr_amd64bridge_abi_tests)

# AMD64 active page-table alias, permission, and LA57 regression coverage.
add_executable(rc95ldr_amd64_pagetables_tests amd64_pagetables_tests.c)
target_link_libraries(rc95ldr_amd64_pagetables_tests PRIVATE rc95ldr_bios_platform)
target_include_directories(rc95ldr_amd64_pagetables_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../bios/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_amd64_pagetables_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_amd64_pagetables_tests
    COMMAND rc95ldr_amd64_pagetables_tests)

add_executable(rc95ldr_kernel_switches_tests kernel_switches_tests.c)
target_link_libraries(rc95ldr_kernel_switches_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_kernel_switches_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_kernel_switches_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_kernel_switches_tests COMMAND rc95ldr_kernel_switches_tests)

add_executable(rc95ldr_ramdisk_wim_tests ramdisk_wim_tests.c)
target_link_libraries(rc95ldr_ramdisk_wim_tests PRIVATE rc95ldr_fs_wim)
target_include_directories(rc95ldr_ramdisk_wim_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include)
set_target_properties(rc95ldr_ramdisk_wim_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_ramdisk_wim_tests COMMAND rc95ldr_ramdisk_wim_tests)

add_executable(rc95ldr_sdi_file_tests sdi_file_tests.c)
target_link_libraries(rc95ldr_sdi_file_tests PRIVATE rc95ldr_fs_wim)
target_include_directories(rc95ldr_sdi_file_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include)
set_target_properties(rc95ldr_sdi_file_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME rc95ldr_mksdi_generate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/mksdi.py
                --output ${CMAKE_CURRENT_BINARY_DIR}/boot.sdi)
    set_tests_properties(rc95ldr_mksdi_generate PROPERTIES FIXTURES_SETUP rc95ldr_boot_sdi)
    add_test(NAME rc95ldr_sdi_file_tests
        COMMAND rc95ldr_sdi_file_tests ${CMAKE_CURRENT_BINARY_DIR}/boot.sdi)
    set_tests_properties(rc95ldr_sdi_file_tests PROPERTIES FIXTURES_REQUIRED rc95ldr_boot_sdi)
endif()

# ---- final image entry points, platform and PE modules --------------------
add_executable(rc95ldr_module_entries_tests module_entries_tests.c)
target_link_libraries(rc95ldr_module_entries_tests PRIVATE rc95ldr_winload_entry rc95ldr_veneer)
target_include_directories(rc95ldr_module_entries_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
set_target_properties(rc95ldr_module_entries_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_module_entries_tests COMMAND rc95ldr_module_entries_tests)

add_executable(rc95ldr_uefi_module_images_tests
    uefi_module_images_tests.c ../uefi/winload_module.c ../uefi/veneer_module.c)
target_link_libraries(rc95ldr_uefi_module_images_tests PRIVATE
    rc95ldr_uefi_discovery rc95ldr_winload_entry rc95ldr_veneer)
target_include_directories(rc95ldr_uefi_module_images_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/reactos/edk2 ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include)
set_target_properties(rc95ldr_uefi_module_images_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_uefi_module_images_tests COMMAND rc95ldr_uefi_module_images_tests)

if(ARCH STREQUAL "amd64")
    add_executable(rc95ldr_uefi_winload_platform_tests uefi_winload_platform_tests.c)
    target_compile_definitions(rc95ldr_uefi_winload_platform_tests PRIVATE _AMD64_=1)
    target_link_libraries(rc95ldr_uefi_winload_platform_tests PRIVATE
        rc95ldr_winload_uefi_entry rc95ldr_uefi_discovery rc95ldr_winload_policy)
    target_include_directories(rc95ldr_uefi_winload_platform_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include ${CMAKE_CURRENT_SOURCE_DIR}/../uefi/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/reactos/edk2 ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include)
    set_target_properties(rc95ldr_uefi_winload_platform_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_test(NAME rc95ldr_uefi_winload_platform_tests COMMAND rc95ldr_uefi_winload_platform_tests)
endif()

add_test(NAME rc95ldr_freeldr_free_images
    COMMAND ${CMAKE_COMMAND} -DRC95LDR_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.. -P
            ${CMAKE_CURRENT_SOURCE_DIR}/check_freeldr_free_images.cmake)

# Problem: physical-memory rollback coverage was only registered in the
# standalone host build, so regular RC95LDR CTest omitted the same checks.
# Why: allocation and mapping failure regressions must be visible in both builds.
# How: build the existing production-linked regression in the full test suite.
add_executable(rc95ldr_physmem_rollback_tests physmem_rollback_tests.c)
target_link_libraries(rc95ldr_physmem_rollback_tests PRIVATE rc95ldr_winload_policy)
target_include_directories(rc95ldr_physmem_rollback_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include)
set_target_properties(rc95ldr_physmem_rollback_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_physmem_rollback_tests
    COMMAND rc95ldr_physmem_rollback_tests)

# Boot the actual build-produced BIOS stages from disk through firmware EDD.
if(Python3_Interpreter_FOUND AND TARGET rc95ldr_bios_stage1_binary)
    if(TARGET rc95ldr_bios_stage0_binary)
        set(_production_stage0 rc95ldr_bios_stage0.bin)
    elseif(TARGET rc95ldr_bios_stage0_gas_binary)
        set(_production_stage0 rc95ldr_bios_stage0_gas.bin)
    endif()
    if(DEFINED _production_stage0)
        add_test(NAME rc95ldr_bios_stage1_production_tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage1_production_tests.py
                --stage0 "${CMAKE_CURRENT_BINARY_DIR}/../bios/${_production_stage0}"
                --stage1 "${CMAKE_CURRENT_BINARY_DIR}/../bios/rc95ldr_bios_stage1.bin")
        set_tests_properties(rc95ldr_bios_stage1_production_tests
            PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rc95ldr;bios;emulator")
    endif()
endif()

if(Python3_Interpreter_FOUND AND TARGET rc95ldr_bios_stage1_binary AND DEFINED _production_stage0)
    if(TARGET rc95ldr_bios_cd_stage0)
        set(_production_cd_stage0 rc95ldr_bios_cd_stage0.bin)
    elseif(TARGET rc95ldr_bios_cd_stage0_gas_binary)
        set(_production_cd_stage0 rc95ldr_bios_cd_stage0_gas.bin)
    endif()
    if(DEFINED _production_cd_stage0)
        add_test(NAME rc95ldr_bios_stage1_production_cd_tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/bios_stage1_production_tests.py
                --stage0 "${CMAKE_CURRENT_BINARY_DIR}/../bios/${_production_stage0}"
                --stage1 "${CMAKE_CURRENT_BINARY_DIR}/../bios/rc95ldr_bios_stage1.bin"
                --cd-stage0 "${CMAKE_CURRENT_BINARY_DIR}/../bios/${_production_cd_stage0}")
        set_tests_properties(rc95ldr_bios_stage1_production_cd_tests PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 300 LABELS "rc95ldr;bios;emulator")
    endif()
endif()

# Only register for a build with a linked native executable and disk packaging.
set(RC95LDR_TEST_DISPATCH_STATUS "0" CACHE STRING "Expected native dispatch return status")
if(Python3_Interpreter_FOUND AND TARGET rc95ldr_bios_linked AND
   TARGET rc95ldr_bios_disk_image AND (ARCH STREQUAL "amd64" OR ARCH STREQUAL "i386"))
    add_test(NAME rc95ldr_bios_native_execution_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/bios_native_execution_tests.py
            "${CMAKE_CURRENT_BINARY_DIR}/../bios/rc95ldr_bios_disk.img" --arch "${ARCH}"
            --map "${CMAKE_CURRENT_BINARY_DIR}/../bios/rc95ldr_bios_payload.map"
            --dispatch-status "${RC95LDR_TEST_DISPATCH_STATUS}")
    set_tests_properties(rc95ldr_bios_native_execution_tests PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "rc95ldr;bios;emulator;native")
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME rc95ldr_amd64_paging_switch_sync_tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/./amd64_paging_switch_sync_tests.py
            ${CMAKE_CURRENT_SOURCE_DIR}/./../bios)
    set_tests_properties(rc95ldr_amd64_paging_switch_sync_tests PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()


add_executable(rc95ldr_efi_runtime_width_tests efi_runtime_width_tests.c)
target_include_directories(rc95ldr_efi_runtime_width_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/sdk/include)
set_target_properties(rc95ldr_efi_runtime_width_tests PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_efi_runtime_width_tests COMMAND rc95ldr_efi_runtime_width_tests)

add_executable(rc95ldr_bcd_store_tests bcd_store_tests.c)
target_link_libraries(rc95ldr_bcd_store_tests PRIVATE rc95ldr_bcd)
set_target_properties(rc95ldr_bcd_store_tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
add_test(NAME rc95ldr_bcd_store_tests COMMAND rc95ldr_bcd_store_tests)
