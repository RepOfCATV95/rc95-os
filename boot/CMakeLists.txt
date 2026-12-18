
# Declare RC95LDR image targets before configuring the ISO rules so their
# presence can control EFI System Partition and El Torito boot entries.
add_subdirectory(rc95ldr)

include(boot_images.cmake)

add_subdirectory(bootdata)
include(rc95ldr/boot_images.cmake)
# Keep FreeLoader during the remaining Setup migration. BIOS Setup can now
# deploy RC95LDR/WINLOAD and update an existing BCD store, but installation
# discovery still enumerates legacy NTLDR/FreeLoader entries; fresh BCD-store
# creation and UEFI Setup integration remain incomplete. RC95LDR BIOS/UEFI ISO
# entries are enabled only by their final linked executable/image targets.
add_subdirectory(freeldr)
add_subdirectory(rtl)

add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/remaster.cmd DESTINATION loader NO_CAB FOR bootcd)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/remaster.sh DESTINATION loader NO_CAB FOR bootcd)
