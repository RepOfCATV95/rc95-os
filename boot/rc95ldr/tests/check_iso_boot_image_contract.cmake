# Prevent an obsolete 2-KiB ISO loader from being mistaken for the
# complete B95S + real-mode Stage-1 El Torito image.
if(NOT DEFINED BOOT_IMAGES_CMAKE OR NOT EXISTS "${BOOT_IMAGES_CMAKE}")
    message(FATAL_ERROR "BOOT_IMAGES_CMAKE must name boot/boot_images.cmake")
endif()

file(READ "${BOOT_IMAGES_CMAKE}" _contents)

get_filename_component(_boot_source_dir "${BOOT_IMAGES_CMAKE}" DIRECTORY)
get_filename_component(_boot_cmake "${_boot_source_dir}/CMakeLists.txt" ABSOLUTE)
if(NOT EXISTS "${_boot_cmake}")
    message(FATAL_ERROR "Boot CMakeLists.txt is missing: ${_boot_cmake}")
endif()
file(READ "${_boot_cmake}" _boot_cmake_contents)
string(FIND "${_boot_cmake_contents}" "add_subdirectory(rc95ldr)" _rc95ldr_index)
string(FIND "${_boot_cmake_contents}" "include(boot_images.cmake)" _iso_rules_index)
if(_rc95ldr_index LESS 0 OR _iso_rules_index LESS 0 OR
   NOT _rc95ldr_index LESS _iso_rules_index)
    message(FATAL_ERROR
        "RC95LDR image targets must be declared before ISO boot rules inspect them")
endif()

set(_rc95ldr_boot_images "${_boot_source_dir}/rc95ldr/boot_images.cmake")
if(NOT EXISTS "${_rc95ldr_boot_images}")
    message(FATAL_ERROR "RC95LDR boot image rules are missing: ${_rc95ldr_boot_images}")
endif()
file(READ "${_rc95ldr_boot_images}" _rc95ldr_contents)
file(READ "${_boot_source_dir}/create_efisys.cmake" _efisys_contents)

if(NOT _contents MATCHES "TARGET rc95ldr_bios_cd_image")
    message(FATAL_ERROR "ISO rules do not require the complete RC95LDR BIOS CD image target")
endif()

if(NOT _contents MATCHES "rc95ldr/bios/rc95ldr_bios_cd_image\\.bin")
    message(FATAL_ERROR "ISO rules do not stage the generated RC95LDR BIOS CD image")
endif()

if(NOT _rc95ldr_contents MATCHES "NAME_ON_CD etfsboot\\.com")
    message(FATAL_ERROR "ISO rules do not stage the RC95LDR El Torito image as etfsboot.com")
endif()

if(NOT _contents MATCHES "-boot-load-seg 0x07C0 -boot-load-size 68")
    message(FATAL_ERROR "ISO rules do not match the CD Stage-0 load segment/initial sector contract")
endif()

if(_contents MATCHES "add_cd_file[ \t\\r\\n]*\\([ \t\\r\\n]*FILE[ \t\\r\\n]+[^)]*etfsmbr" OR
   _rc95ldr_contents MATCHES "add_cd_file[ \t\\r\\n]*\\([ \t\\r\\n]*FILE[ \t\\r\\n]+[^)]*etfsmbr")
    message(FATAL_ERROR "Legacy etfsmbr binary must not be staged as the RC95LDR El Torito image")
endif()

if(_contents MATCHES "if[ \t\\r\\n]*\\([ \t]*TARGET rc95ldr_bootsect AND TARGET rc95ldr_bios")
    message(FATAL_ERROR "ISO boot eligibility must not be inferred from a boot-sector target and a library/image target")
endif()

# El Torito must point at the boot/ copy of the boot sector, and that copy has
# to actually be staged; otherwise the catalog names a file that is not there.
string(REGEX MATCHALL "-eltorito-boot boot/etfsboot\\.com" _eltorito_boot "${_contents}")
list(LENGTH _eltorito_boot _eltorito_boot_count)
if(NOT _eltorito_boot_count EQUAL 2)
    message(FATAL_ERROR "El Torito entries (ISO and regtest) must both use boot/etfsboot.com")
endif()
if(_contents MATCHES "-eltorito-boot loader/etfsboot\\.com")
    message(FATAL_ERROR "El Torito must not point at the legacy loader/etfsboot.com path")
endif()
if(NOT _rc95ldr_contents MATCHES "DESTINATION boot NAME_ON_CD etfsboot\\.com")
    message(FATAL_ERROR "boot/etfsboot.com is not staged on the ISO")
endif()
if(NOT _efisys_contents MATCHES "EFI/catv95/Boot/BCD")
    message(FATAL_ERROR "efisys.bin must carry EFI/catv95/Boot/BCD")
endif()
if(_rc95ldr_contents MATCHES "TARGET mkbtrfs_bios")
    message(FATAL_ERROR "mkbtrfs.exe must be staged from the real mkbtrfs target")
endif()
if(NOT _rc95ldr_contents MATCHES "TARGET mkbtrfs[ \t\r\n]+DESTINATION boot NO_CAB NAME_ON_CD mkbtrfs\\.exe")
    message(FATAL_ERROR "mkbtrfs.exe is not staged into boot/")
endif()

if(NOT _contents MATCHES "-eltorito-boot boot/efisys\\.bin" OR
   NOT _efisys_contents MATCHES "EFI/catv95/Boot/rc95ldr\\.efi" OR
   NOT _rc95ldr_contents MATCHES "DESTINATION efi/catv95/Boot NO_CAB NAME_ON_CD rc95ldr\\.efi")
    message(FATAL_ERROR "ISO and El Torito FAT image must publish canonical EFI paths")
endif()
if(_rc95ldr_contents MATCHES "DESTINATION loader")
    message(FATAL_ERROR "Deprecated loader directory must not be staged")
endif()

message(STATUS "RC95LDR ISO boot image contract: complete BIOS CD image required")

# Native EFI targets must not depend on EFI_PLATFORM_ID, which is assigned
# only after add_subdirectory(rc95ldr) in the parent boot directory.
file(READ "${_boot_source_dir}/rc95ldr/uefi/CMakeLists.txt" _uefi_contents)
if(_uefi_contents MATCHES "if\\(DEFINED EFI_PLATFORM_ID AND ARCH")
    message(FATAL_ERROR "Native EFI image declarations depend on a late ISO variable")
endif()
foreach(_module IN ITEMS winload veneer mkbtrfs)
    if(NOT _rc95ldr_contents MATCHES "TARGET ${_module}_uefi[ \t\r\n]+DESTINATION efi/rc95ldr NO_CAB NAME_ON_CD ${_module}\\.efi")
        message(FATAL_ERROR "Native EFI module ${_module} is missing from efi/rc95ldr")
    endif()
endforeach()
