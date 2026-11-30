# Prevent an obsolete 2-KiB ISO loader from being mistaken for the
# complete B95S + real-mode Stage-1 El Torito image.
if(NOT DEFINED BOOT_IMAGES_CMAKE OR NOT EXISTS "${BOOT_IMAGES_CMAKE}")
    message(FATAL_ERROR "BOOT_IMAGES_CMAKE must name boot/boot_images.cmake")
endif()

file(READ "${BOOT_IMAGES_CMAKE}" _contents)

if(NOT _contents MATCHES "TARGET rc95ldr_bios_cd_image")
    message(FATAL_ERROR "ISO rules do not require the complete RC95LDR BIOS CD image target")
endif()

if(NOT _contents MATCHES "rc95ldr_bios/rc95ldr_bios_cd_image\\.bin")
    message(FATAL_ERROR "ISO rules do not stage the generated RC95LDR BIOS CD image")
endif()

if(NOT _contents MATCHES "NAME_ON_CD etfsboot\\.com")
    message(FATAL_ERROR "ISO rules do not stage the RC95LDR El Torito image as etfsboot.com")
endif()

if(NOT _contents MATCHES "-boot-load-seg 0x07C0 -boot-load-size 4")
    message(FATAL_ERROR "ISO rules do not match the CD Stage-0 load segment/initial sector contract")
endif()

if(_contents MATCHES "add_cd_file[ \t\\r\\n]*\\([ \t\\r\\n]*FILE[ \t\\r\\n]+[^)]*etfsmbr")
    message(FATAL_ERROR "Legacy etfsmbr binary must not be staged as the RC95LDR El Torito image")
endif()

if(_contents MATCHES "if[ \t\\r\\n]*\\([ \t]*TARGET rc95ldr_bootsect AND TARGET rc95ldr_bios")
    message(FATAL_ERROR "ISO boot eligibility must not be inferred from a boot-sector target and a library/image target")
endif()

message(STATUS "RC95LDR ISO boot image contract: complete BIOS CD image required")
