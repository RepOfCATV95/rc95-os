# Reject empty or oversized AMD64 real-mode service-island images.
if(NOT EXISTS "${FILE}")
    message(FATAL_ERROR "AMD64 BIOS island binary not found: ${FILE}")
endif()
file(SIZE "${FILE}" _actual)
if(_actual LESS 1 OR _actual GREATER MAX_SIZE)
    message(FATAL_ERROR "${FILE}: expected 1..${MAX_SIZE} bytes, got ${_actual}")
endif()
if(_actual LESS 1797)
    message(FATAL_ERROR "${FILE}: island is truncated before its 0x700 fault handler (${_actual} bytes)")
endif()

# The .org directives in both assembler dialects pin the entry at 0,
# return continuation at 0x400, and emergency handler at 0x700. Validate
# executable signatures from the linked flat image, not assembler-time
# section-relative expressions (which are not constant in PE/COFF GAS).
file(READ "${FILE}" _entry OFFSET 0 LIMIT 3 HEX)
if(NOT _entry STREQUAL "2e8c06")
    message(FATAL_ERROR "${FILE}: invalid island entry signature (${_entry})")
endif()
file(READ "${FILE}" _return OFFSET 1024 LIMIT 3 HEX)
if(NOT _return STREQUAL "669cfa")
    message(FATAL_ERROR "${FILE}: invalid island return signature at 0x400 (${_return})")
endif()
file(READ "${FILE}" _fault_handler OFFSET 1792 LIMIT 5 HEX)
if(NOT _fault_handler STREQUAL "fafcf4ebfd")
    message(FATAL_ERROR "${FILE}: invalid fail-stop handler at island offset 0x700 (${_fault_handler})")
endif()
