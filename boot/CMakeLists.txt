
include(boot_images.cmake)

add_subdirectory(bootdata)
add_subdirectory(rc95ldr)
include(rc95ldr/boot_images.cmake)
# Keep FreeLoader during the remaining Setup migration. BIOS Setup can now
# deploy RC95LDR/WINLOAD and update an existing BCD store, but installation
# discovery still enumerates legacy NTLDR/FreeLoader entries; fresh BCD-store
# creation and UEFI Setup integration remain incomplete. RC95LDR BIOS/UEFI ISO
# entries are emitted only when final linked executable targets are available;
# the current subdirectories still provide libraries and boot-sector components,
# not those final image targets.
add_subdirectory(freeldr)
add_subdirectory(rtl)

add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/remaster.cmd DESTINATION loader NO_CAB FOR bootcd)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/remaster.sh DESTINATION loader NO_CAB FOR bootcd)
