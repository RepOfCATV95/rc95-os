##
## PROJECT:     Republic of CATV 95 OS Loader
## LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
## PURPOSE:     RC95LDR BCD seed and unattended Setup XML template
## COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
##

# Register the canonical BCD seed for registry.inf and expose the same source
# to create_registry_hives() for the BIOS and UEFI BCD targets.
# Setup/BCDBOOT supplies disk-dependent device identities before deployment.
add_registry_inf(hivebcd.inf.in)
set_property(GLOBAL PROPERTY RC95LDR_BCD_TEMPLATE
    "${CMAKE_CURRENT_SOURCE_DIR}/hivebcd.inf.in")

# Ship the answer-file template as plain XML. This does not enable unattended
# installation: Setup must explicitly parse/validate it before using any fields.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/unattend.xml.in"
               "${CMAKE_CURRENT_BINARY_DIR}/unattend.xml" COPYONLY)
add_cd_file(FILE "${CMAKE_CURRENT_BINARY_DIR}/unattend.xml"
            DESTINATION sources NO_CAB FOR bootcd regtest)
