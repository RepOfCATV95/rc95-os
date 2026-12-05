if(NOT DEFINED FILE OR NOT EXISTS "${FILE}")
    message(FATAL_ERROR "RT64 image was not produced: ${FILE}")
endif()

file(SIZE "${FILE}" _rt64_size)
# GNU PE/COFF linkers round the output .text section up to 16 bytes and may
# fill the linker-only tail with canonical 0x90 NOPs. The RT64 header remains
# authoritative: the loader copies ImageSize (260) bytes, never this tail.
# Accept only zero-fill or NOP-fill alignment bytes; no hidden payload is allowed.
if(_rt64_size LESS 260 OR _rt64_size GREATER 272)
    message(FATAL_ERROR "RT64 v1 image must contain 260 bytes plus at most 15 alignment bytes, got ${_rt64_size}")
endif()
math(EXPR _rt64_padding_size "${_rt64_size} - 260")
if(_rt64_padding_size GREATER 0)
    file(READ "${FILE}" _rt64_padding OFFSET 260 LIMIT ${_rt64_padding_size} HEX)
    if(NOT _rt64_padding MATCHES "^(00|90)+$")
        message(FATAL_ERROR "RT64 v1 linker alignment tail must contain only zero or NOP padding")
    endif()
endif()

file(READ "${FILE}" _rt64_signature OFFSET 0 LIMIT 4)
if(NOT _rt64_signature STREQUAL "RT64")
    message(FATAL_ERROR "RT64 image has an invalid signature")
endif()
file(READ "${FILE}" _rt64_header_size OFFSET 4 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_version OFFSET 8 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_image_size OFFSET 12 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_entry OFFSET 16 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_return OFFSET 20 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_reloc_offset OFFSET 24 LIMIT 4 HEX)
file(READ "${FILE}" _rt64_reloc_count OFFSET 28 LIMIT 4 HEX)
if(NOT _rt64_header_size STREQUAL "20000000" OR
   NOT _rt64_version STREQUAL "01000000" OR
   NOT _rt64_image_size STREQUAL "04010000" OR
   NOT _rt64_entry STREQUAL "20000000" OR
   NOT _rt64_return STREQUAL "00010000" OR
   NOT _rt64_reloc_offset STREQUAL "04010000" OR
   NOT _rt64_reloc_count STREQUAL "00000000")
    message(FATAL_ERROR "RT64 v1 header fields do not match the fail-closed image layout")
endif()

file(READ "${FILE}" _rt64_entry_bytes OFFSET 32 LIMIT 5 HEX)
if(NOT _rt64_entry_bytes STREQUAL "fafcf4ebfd")
    message(FATAL_ERROR "RT64 v1 entry is not the expected fail-stop sequence")
endif()
file(READ "${FILE}" _rt64_return_byte OFFSET 256 LIMIT 1 HEX)
if(NOT _rt64_return_byte STREQUAL "c3")
    message(FATAL_ERROR "RT64 v1 reserved return slot is not RET")
endif()
