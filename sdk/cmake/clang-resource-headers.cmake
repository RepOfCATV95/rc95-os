# PROJECT:    RC95-OS build system
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Locate the target Clang compiler's intrinsic headers
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

# The SDK provides the OS headers. Keep the compiler's resource directory
# available *after* those headers even when -nostdinc is in effect. Do not
# restore the host C library include paths.
function(rc95_add_clang_resource_headers)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        return()
    endif()

    if(MSVC)
        set(_query /clang:-print-resource-dir)
        set(_include_prefix /clang:-isystem)
    else()
        set(_query -print-resource-dir)
        set(_include_prefix -isystem)
    endif()

    foreach(_language C CXX)
        execute_process(
            COMMAND "${CMAKE_${_language}_COMPILER}" ${_query}
            RESULT_VARIABLE _result
            OUTPUT_VARIABLE _resource_dir
            ERROR_VARIABLE _error
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT _result STREQUAL "0" OR
           NOT EXISTS "${_resource_dir}/include/mmintrin.h" OR
           NOT EXISTS "${_resource_dir}/include/xmmintrin.h" OR
           NOT EXISTS "${_resource_dir}/include/emmintrin.h" OR
           NOT EXISTS "${_resource_dir}/include/pmmintrin.h" OR
           NOT EXISTS "${_resource_dir}/include/mm_malloc.h")
            message(FATAL_ERROR "Unable to locate ${_language} Clang intrinsic headers in '${_resource_dir}': ${_error}")
        endif()
        add_compile_options("$<$<COMPILE_LANGUAGE:${_language}>:${_include_prefix}${_resource_dir}/include>")
    endforeach()
endfunction()
