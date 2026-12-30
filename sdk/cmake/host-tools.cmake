
include(ExternalProject)

function(setup_host_tools)
    list(APPEND HOST_TOOLS asmpp bin2c widl gendib cabman fatten hpp isohybrid mkhive mkisofs obj2bin spec2def geninc mkshelllink txt2nls utf16le wimage windmc xml2sdb)
    if(NOT MSVC)
        list(APPEND HOST_TOOLS pefixup)
        if (ARCH STREQUAL "i386")
            list(APPEND HOST_TOOLS rsym)
        endif()
    endif()
    if ((ARCH STREQUAL "amd64") AND (CMAKE_C_COMPILER_ID STREQUAL "GNU"))
        execute_process(
            COMMAND ${CMAKE_C_COMPILER} --print-file-name=plugin
            OUTPUT_VARIABLE GCC_PLUGIN_DIR)
        string(STRIP ${GCC_PLUGIN_DIR} GCC_PLUGIN_DIR)
        list(APPEND CMAKE_HOST_TOOLS_EXTRA_ARGS -DGCC_PLUGIN_DIR=${GCC_PLUGIN_DIR})
        list(APPEND HOST_MODULES gcc_plugin_seh)
        if (CMAKE_HOST_WIN32)
            list(APPEND HOST_MODULES g++_plugin_seh)
        endif()
    endif()
    list(TRANSFORM HOST_TOOLS PREPEND "${REACTOS_BINARY_DIR}/host-tools/bin/" OUTPUT_VARIABLE HOST_TOOLS_OUTPUT)
    if (CMAKE_HOST_WIN32)
        list(TRANSFORM HOST_TOOLS_OUTPUT APPEND ".exe")
        if(MSVC_IDE)
            set(HOST_EXTRA_DIR "$(ConfigurationName)/")
        endif()
        set(HOST_EXE_SUFFIX ".exe")
        set(HOST_MODULE_SUFFIX ".dll")
    else()
        set(HOST_MODULE_SUFFIX ".so")
    endif()

    # Normalize to the same format as our own ARCH, and add one for the VC shell
    string(TOLOWER "${CMAKE_HOST_SYSTEM_PROCESSOR}" lowercase_CMAKE_HOST_SYSTEM_PROCESSOR)
    if(lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL x86 OR lowercase_CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^i[3456]86$")
        set(HOST_ARCH i386)
        set(VCVARSALL_ARCH x86)
    elseif(lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL x86_64 OR lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL amd64)
        set(HOST_ARCH amd64)
        set(VCVARSALL_ARCH amd64_x86) # x64 host-tools are not happy compiling for x86...
    elseif(lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL arm)
        set(HOST_ARCH arm)
        set(VCVARSALL_ARCH arm)
    # 'aarch64' is used in GNU tools instead of 'arm64'
    elseif(lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL arm64 OR lowercase_CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL aarch64)
        set(HOST_ARCH arm64)
        set(VCVARSALL_ARCH arm64)
    else()
        message(FATAL_ERROR "Unknown host architecture: ${lowercase_CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()

    if(ARCH STREQUAL HOST_ARCH)
        set(HOST_TOOLS_CMAKE_COMMAND "${CMAKE_COMMAND}")
        message("Not cross-compiling, no special host-tools cmake command")
    elseif(MSVC AND CMAKE_HOST_WIN32)
        message("Compiling on ${HOST_ARCH} for ${ARCH} (MSVC)")
        set(HOST_TOOLS_CMAKE_COMMAND "${REACTOS_BINARY_DIR}/host-tools/cmake_shim.cmd")
        if(MSVC_VERSION EQUAL 1900)
            file(WRITE ${HOST_TOOLS_CMAKE_COMMAND}
                "set VSCMD_SKIP_SENDTELEMETRY=1\n"
                "@call \"$ENV{VCINSTALLDIR}\\vcvarsall.bat\" ${VCVARSALL_ARCH}\n"
                "\"${CMAKE_COMMAND}\" %*"
            )
        elseif(MSVC_VERSION GREATER_EQUAL 1910)
            # 2017 and 2019 use the same folder structure
            file(WRITE ${HOST_TOOLS_CMAKE_COMMAND}
                "@set VSCMD_ARG_no_logo=1\n"
                "@call \"$ENV{VCINSTALLDIR}\\Auxiliary\\Build\\vcvarsall.bat\" /clean_env\n"
                "@call \"$ENV{VCINSTALLDIR}\\Auxiliary\\Build\\vcvarsall.bat\" ${VCVARSALL_ARCH}\n"
                "\"${CMAKE_COMMAND}\" %*"
            )
        else()
            message(FATAL "Unable to figure out vcvarsall path")
        endif()
    else()
        set(HOST_TOOLS_CMAKE_COMMAND "${CMAKE_COMMAND}")
        message("Cross-compiling on non-msvc, no special host-tools cmake command")
    endif()

    # On Windows hosts CMake might choose clang if it finds it in the PATH, so prefer cl there.
    # Elsewhere the host tools are built with the native compiler.
    if (MSVC AND CMAKE_HOST_WIN32)
        list(APPEND CMAKE_HOST_TOOLS_EXTRA_ARGS
            -DCMAKE_C_COMPILER=cl
            -DCMAKE_CXX_COMPILER=cl)
    elseif(CMAKE_HOST_WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        if(HOST_ARCH STREQUAL "amd64")
            set(HOST_COMPILER_PREFIX "x86_64-w64-mingw32-")
        elseif(HOST_ARCH STREQUAL "i386")
            set(HOST_COMPILER_PREFIX "i686-w64-mingw32-")
        endif()
        if(HOST_COMPILER_PREFIX)
            # Native Windows toolchains (including RosBE and MSYS2) may
            # expose only unprefixed compiler names. Search the active
            # toolchain directory as well as PATH.
            get_filename_component(_host_cc_hint "${CMAKE_C_COMPILER}" DIRECTORY)
            get_filename_component(_host_cxx_hint "${CMAKE_CXX_COMPILER}" DIRECTORY)
            find_program(HOST_TOOLS_C_COMPILER
                NAMES "${HOST_COMPILER_PREFIX}gcc" gcc
                HINTS "${_host_cc_hint}" "${_host_cxx_hint}"
                NO_CMAKE_FIND_ROOT_PATH)
            find_program(HOST_TOOLS_CXX_COMPILER
                NAMES "${HOST_COMPILER_PREFIX}g++" g++
                HINTS "${_host_cc_hint}" "${_host_cxx_hint}"
                NO_CMAKE_FIND_ROOT_PATH)
            # A 32-bit MinGW compiler can also build runnable host tools
            # on AMD64 Windows. Reject non-Windows or mismatched targets.
            if(HOST_TOOLS_C_COMPILER AND HOST_TOOLS_CXX_COMPILER)
                execute_process(COMMAND "${HOST_TOOLS_C_COMPILER}" -dumpmachine
                    RESULT_VARIABLE _host_cc_result
                    OUTPUT_VARIABLE _host_cc_target OUTPUT_STRIP_TRAILING_WHITESPACE)
                execute_process(COMMAND "${HOST_TOOLS_CXX_COMPILER}" -dumpmachine
                    RESULT_VARIABLE _host_cxx_result
                    OUTPUT_VARIABLE _host_cxx_target OUTPUT_STRIP_TRAILING_WHITESPACE)
                if(HOST_ARCH STREQUAL "amd64")
                    set(_host_target_pattern "^(x86_64|i[3456]86)-.*mingw")
                else()
                    set(_host_target_pattern "^i[3456]86-.*mingw")
                endif()
                if(NOT _host_cc_result STREQUAL "0" OR
                   NOT _host_cxx_result STREQUAL "0" OR
                   NOT _host_cc_target STREQUAL _host_cxx_target OR
                   NOT _host_cc_target MATCHES "${_host_target_pattern}")
                    message(FATAL_ERROR
                        "Incompatible host GCC pair: ${_host_cc_target} / ${_host_cxx_target}. "
                        "Set HOST_TOOLS_C_COMPILER and HOST_TOOLS_CXX_COMPILER to a matching Windows MinGW pair.")
                endif()
            endif()
            if(NOT HOST_TOOLS_C_COMPILER OR NOT HOST_TOOLS_CXX_COMPILER)
                message(FATAL_ERROR
                    "Could not find a Windows GCC/G++ pair for host-tools. Set HOST_TOOLS_C_COMPILER and HOST_TOOLS_CXX_COMPILER, or add MinGW to PATH.")
            endif()
            list(APPEND CMAKE_HOST_TOOLS_EXTRA_ARGS
                -DCMAKE_C_COMPILER:FILEPATH=${HOST_TOOLS_C_COMPILER}
                -DCMAKE_CXX_COMPILER:FILEPATH=${HOST_TOOLS_CXX_COMPILER})
        endif()
    endif()

    if (MSVC_IDE)
        # Required for Bison/Flex wrappers created by /CMakeLists.txt.
        list(APPEND CMAKE_HOST_TOOLS_EXTRA_ARGS
            -DROS_SAVED_BISON_PKGDATADIR=${ROS_SAVED_BISON_PKGDATADIR}
            -DROS_SAVED_M4=${ROS_SAVED_M4}
            )
    endif()

    if(NOT DEFINED HOST_BUILD_TYPE)
        set(HOST_BUILD_TYPE Debug)
    endif()

    ExternalProject_Add(host-tools
        SOURCE_DIR ${REACTOS_SOURCE_DIR}
        PREFIX ${REACTOS_BINARY_DIR}/host-tools
        BINARY_DIR ${REACTOS_BINARY_DIR}/host-tools/bin
        CMAKE_COMMAND ${HOST_TOOLS_CMAKE_COMMAND}
        CMAKE_ARGS
            -UCMAKE_TOOLCHAIN_FILE
            -DARCH:STRING=${ARCH}
            -DCMAKE_INSTALL_PREFIX=${REACTOS_BINARY_DIR}/host-tools
            -DTOOLS_FOLDER=${REACTOS_BINARY_DIR}/host-tools/bin
            -DTARGET_COMPILER_ID=${CMAKE_C_COMPILER_ID}
            -DTARGET_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            "-DRC95_VERSION_BRANCH:STRING=${RC95_VERSION_BRANCH_NAME}"
            "-DRC95_VERSION_COMMIT_COUNT:STRING=${_rc95_count}"
            "-DRC95_VERSION_EPOCH:STRING=${RC95_VERSION_BUILD_EPOCH}"
            "-DRC95_VERSION_COMMIT:STRING=${RC95_VERSION_COMMIT}"
            -DREACTOS_TARGET_NT:STRING=${REACTOS_TARGET_NT}
            -DREACTOS_PRODUCT_BUILD:STRING=${REACTOS_PRODUCT_BUILD}
            -DREACTOS_PRODUCT_QFE:STRING=${REACTOS_PRODUCT_QFE}
            -DREACTOS_TARGET_IE:STRING=${REACTOS_TARGET_IE}
            -DREACTOS_TARGET_D3D_UMD:STRING=${REACTOS_TARGET_D3D_UMD}
            -DREACTOS_TARGET_DXGKDDI:STRING=${REACTOS_TARGET_DXGKDDI}
            -DCMAKE_BUILD_TYPE=${HOST_BUILD_TYPE}
            ${CMAKE_HOST_TOOLS_EXTRA_ARGS}
        BUILD_ALWAYS TRUE
        INSTALL_COMMAND ${CMAKE_COMMAND} -E true
        BUILD_BYPRODUCTS ${HOST_TOOLS_OUTPUT}
    )

    ExternalProject_Get_Property(host-tools INSTALL_DIR)

    foreach(_tool ${HOST_TOOLS})
        add_executable(native-${_tool} IMPORTED)
        set_target_properties(native-${_tool} PROPERTIES IMPORTED_LOCATION ${INSTALL_DIR}/bin/${HOST_EXTRA_DIR}${_tool}${HOST_EXE_SUFFIX})
        add_dependencies(native-${_tool} host-tools ${INSTALL_DIR}/bin/${HOST_EXTRA_DIR}${_tool}${HOST_EXE_SUFFIX})
    endforeach()

    foreach(_module ${HOST_MODULES})
        add_library(native-${_module} MODULE IMPORTED)
        set_target_properties(native-${_module} PROPERTIES IMPORTED_LOCATION ${INSTALL_DIR}/bin/${HOST_EXTRA_DIR}${_module}${HOST_MODULE_SUFFIX})
        add_dependencies(native-${_module} host-tools ${INSTALL_DIR}/bin/${HOST_EXTRA_DIR}${_module}${HOST_MODULE_SUFFIX})
    endforeach()

    set(CMAKE_MC_COMPILER native-windmc PARENT_SCOPE)
endfunction()
