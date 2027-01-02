# Fails the build if a boot sector binary is not exactly the expected size.
file(SIZE "${FILE}" _actual)
if(NOT _actual EQUAL ${SIZE})
    message(FATAL_ERROR "${FILE}: expected ${SIZE} bytes, got ${_actual}")
endif()

# Installable sectors have the BIOS marker in their first 512 bytes.
# Hybrid MBR metadata is patched later by native-isohybrid; etfsmbr is
# a distinct optical image with a separate boot-image contract.
get_filename_component(_name "${FILE}" NAME_WE)
if(_name STREQUAL "hybrid_mbr")
    file(READ "${FILE}" _marker OFFSET 428 LIMIT 4 HEX)
    if(NOT _marker STREQUAL "52393548")
        message(FATAL_ERROR "${FILE}: missing R95H hybrid marker")
    endif()
elseif(NOT _name STREQUAL "etfsmbr")
    file(READ "${FILE}" _marker OFFSET 510 LIMIT 2 HEX)
    if(NOT _marker STREQUAL "55aa")
        message(FATAL_ERROR "${FILE}: missing BIOS boot signature")
    endif()
endif()
