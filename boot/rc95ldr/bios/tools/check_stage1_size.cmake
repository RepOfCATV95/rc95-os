# Fail if the real-mode Stage-1 image exceeds the Stage-0 32-KiB load window.
if(NOT EXISTS "${FILE}")
    message(FATAL_ERROR "Stage-1 binary not found: ${FILE}")
endif()
file(SIZE "${FILE}" _actual)
if(_actual LESS 1 OR _actual GREATER ${MAX_SIZE})
    message(FATAL_ERROR "${FILE}: expected 1..${MAX_SIZE} bytes, got ${_actual}")
endif()
