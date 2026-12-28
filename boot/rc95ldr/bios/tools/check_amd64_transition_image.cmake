# Post-link validation of the RT64 v1 flat transition image.
#
# The header is authoritative: the loader copies ImageSize bytes, never the
# linker-only alignment tail. Everything is derived from the header and then
# cross-checked against the fixed ABI offsets so a mis-linked or truncated
# image cannot ship.
if(NOT DEFINED FILE OR NOT EXISTS "${FILE}")
    message(FATAL_ERROR "RT64 image was not produced: ${FILE}")
endif()

set(_rt64_max_size 4096)
set(_rt64_header_size_expected 32)
set(_rt64_entry_expected 32)
set(_rt64_return_expected 256)

file(SIZE "${FILE}" _rt64_file_size)
if(_rt64_file_size LESS 264)
    message(FATAL_ERROR "RT64 image is too small to hold the header, entry stub and return slot: ${_rt64_file_size}")
endif()

# Little-endian u32 at OFFSET -> decimal value in OUT.
function(_rt64_u32 OFFSET OUT)
    file(READ "${FILE}" _hex OFFSET ${OFFSET} LIMIT 4 HEX)
    string(SUBSTRING "${_hex}" 6 2 _b3)
    string(SUBSTRING "${_hex}" 4 2 _b2)
    string(SUBSTRING "${_hex}" 2 2 _b1)
    string(SUBSTRING "${_hex}" 0 2 _b0)
    math(EXPR _value "0x${_b3}${_b2}${_b1}${_b0}")
    set(${OUT} ${_value} PARENT_SCOPE)
endfunction()

# Compare as hex: text-mode file(READ) is not byte-exact across CMake versions.
file(READ "${FILE}" _rt64_signature OFFSET 0 LIMIT 4 HEX)
if(NOT _rt64_signature STREQUAL "52543634")
    message(FATAL_ERROR "RT64 image has an invalid signature")
endif()
_rt64_u32(4 _rt64_header_size)
_rt64_u32(8 _rt64_version)
_rt64_u32(12 _rt64_image_size)
_rt64_u32(16 _rt64_entry)
_rt64_u32(20 _rt64_return)
_rt64_u32(24 _rt64_reloc_offset)
_rt64_u32(28 _rt64_reloc_count)

if(NOT _rt64_header_size EQUAL _rt64_header_size_expected OR
   NOT _rt64_version EQUAL 1 OR
   NOT _rt64_entry EQUAL _rt64_entry_expected OR
   NOT _rt64_return EQUAL _rt64_return_expected OR
   NOT _rt64_reloc_count EQUAL 0)
    message(FATAL_ERROR "RT64 v1 header fields do not match the ABI (header=${_rt64_header_size} version=${_rt64_version} entry=${_rt64_entry} return=${_rt64_return} relocs=${_rt64_reloc_count})")
endif()

# Size: after the fixed return slot, word aligned, within one 4-KiB page.
math(EXPR _rt64_min_size "${_rt64_return} + 4")
math(EXPR _rt64_size_misaligned "${_rt64_image_size} % 4")
if(_rt64_image_size LESS _rt64_min_size OR
   _rt64_image_size GREATER _rt64_max_size OR
   NOT _rt64_size_misaligned EQUAL 0)
    message(FATAL_ERROR "RT64 ImageSize ${_rt64_image_size} is outside [${_rt64_min_size}, ${_rt64_max_size}] or not 4-byte aligned")
endif()

# The empty relocation table sits exactly at ImageSize (no relocation records
# are needed: all 16/32-bit offsets are workspace-relative constants).
if(NOT _rt64_reloc_offset EQUAL _rt64_image_size)
    message(FATAL_ERROR "RT64 empty relocation table must begin at ImageSize (${_rt64_reloc_offset} vs ${_rt64_image_size})")
endif()

# Linker alignment tail: at most 15 bytes of zero/NOP fill, no hidden payload.
math(EXPR _rt64_tail "${_rt64_file_size} - ${_rt64_image_size}")
if(_rt64_tail LESS 0 OR _rt64_tail GREATER 15)
    message(FATAL_ERROR "RT64 image is ${_rt64_file_size} bytes for ImageSize ${_rt64_image_size}; allowed tail is 0..15 bytes")
endif()
if(_rt64_tail GREATER 0)
    file(READ "${FILE}" _rt64_tail_hex OFFSET ${_rt64_image_size} LIMIT ${_rt64_tail} HEX)
    if(NOT _rt64_tail_hex MATCHES "^(00|90)+$")
        message(FATAL_ERROR "RT64 linker alignment tail must contain only zero or NOP padding")
    endif()
endif()

# Entry stub: JMP rel32 whose target lies inside the body, past the reserved
# return slot (the 0x20..0xFF window is too small to hold the body).
file(READ "${FILE}" _rt64_entry_opcode OFFSET 32 LIMIT 1 HEX)
if(NOT _rt64_entry_opcode STREQUAL "e9")
    message(FATAL_ERROR "RT64 entry must be a JMP rel32 (0xE9), got 0x${_rt64_entry_opcode}")
endif()
_rt64_u32(33 _rt64_rel_raw)
if(_rt64_rel_raw GREATER 2147483647)
    math(EXPR _rt64_rel "${_rt64_rel_raw} - 4294967296")
else()
    set(_rt64_rel ${_rt64_rel_raw})
endif()
math(EXPR _rt64_target "37 + ${_rt64_rel}")
if(_rt64_target LESS _rt64_min_size OR _rt64_target GREATER_EQUAL _rt64_image_size)
    message(FATAL_ERROR "RT64 entry jumps to ${_rt64_target}, outside the body [${_rt64_min_size}, ${_rt64_image_size})")
endif()

# Unreachable filler between the stub and the return slot must trap.
file(READ "${FILE}" _rt64_filler OFFSET 37 LIMIT 219 HEX)
if(NOT _rt64_filler MATCHES "^(cc)+$")
    message(FATAL_ERROR "RT64 gap between the entry stub and the return slot must be INT3 filler")
endif()
file(READ "${FILE}" _rt64_return_byte OFFSET 256 LIMIT 1 HEX)
if(NOT _rt64_return_byte STREQUAL "c3")
    message(FATAL_ERROR "RT64 v1 reserved return slot is not RET")
endif()
file(READ "${FILE}" _rt64_return_pad OFFSET 257 LIMIT 3 HEX)
if(NOT _rt64_return_pad STREQUAL "cccccc")
    message(FATAL_ERROR "RT64 return-slot padding must be INT3 filler")
endif()
message(STATUS "RT64 image OK: ImageSize=${_rt64_image_size} body entry at ${_rt64_target}")
