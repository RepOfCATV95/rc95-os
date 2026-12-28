# PROJECT:    RC95-OS BIOS Loader
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Package the linked rc95ldr.sys payload into the BIOS disk and
#             El Torito images using the addresses produced by the link
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# The addresses cannot be known when CMake generates the build, so this runs at
# build time: it reads LAYOUT (extract_image_layout.cmake output) and calls
# mkrc95biosimage.py with them.
foreach(_v PYTHON PACKER LAYOUT PAYLOAD LOAD_ADDRESS BOOT_SECTOR STAGE1
           OUTPUT CD_BOOT_SECTOR CD_BOOT_IMAGE ARCH)
    if(NOT DEFINED ${_v})
        message(FATAL_ERROR "package_bios_image: ${_v} is required")
    endif()
endforeach()
include("${LAYOUT}")
execute_process(
    COMMAND "${PYTHON}" "${PACKER}"
        --boot-sector "${BOOT_SECTOR}"
        --stage1 "${STAGE1}"
        --output "${OUTPUT}"
        --cd-boot-sector "${CD_BOOT_SECTOR}"
        --cd-boot-image "${CD_BOOT_IMAGE}"
        --entry ${RC95LDR_BIOS_IMAGE_LINKED_ENTRY}
        --stage1-startup-address ${RC95LDR_BIOS_IMAGE_LINKED_STARTUP}
        --stage1-provider-address ${RC95LDR_BIOS_IMAGE_LINKED_PROVIDER}
        --arch ${ARCH}
        --stage1-stack-top ${RC95LDR_BIOS_IMAGE_LINKED_STACK_TOP}
        --stage1-entry-address ${RC95LDR_BIOS_IMAGE_LINKED_ENTRY}
        --segment "${LOAD_ADDRESS}:${PAYLOAD}"
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "package_bios_image: mkrc95biosimage.py failed (${_rc})")
endif()
