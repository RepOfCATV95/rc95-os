# Native loader C code does not have a hosted C runtime. Use GNU-style
# freestanding semantics before creating the BIOS/UEFI libraries.
if(NOT MSVC AND CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$" AND
   (ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64"))
    # Firmware entry paths run without a hosted CRT. In particular, Clang
    # may use SIMD even for integer structure copies and zero-initialization.
    # Keep shared BIOS/UEFI code independent of firmware FP/SIMD state.
    add_compile_options("$<$<COMPILE_LANGUAGE:C>:-ffreestanding>"
                        "$<$<COMPILE_LANGUAGE:C>:-mgeneral-regs-only>"
                        "$<$<COMPILE_LANGUAGE:C>:-fno-stack-protector>")
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND ARCH STREQUAL "i386")
        # SDK intrinsic headers define unused inline MMX functions. GCC
        # diagnoses their vector return ABI even when never emitted. Keep the
        # integer-only firmware restriction and suppress just that ABI note.
        add_compile_options("$<$<COMPILE_LANGUAGE:C>:-Wno-psabi>")
    endif()
endif()

add_subdirectory(core)
add_subdirectory(veneer)
add_subdirectory(bcd)
add_subdirectory(textui)
add_subdirectory(bgfx)
add_subdirectory(fs)
add_subdirectory(winload)
# Declare the shared BIOS images before mkbtrfs so embedding is based on the
# actual target, including MSVC OS builds with a separate GNU cross-toolchain.
add_subdirectory(bootsect)
add_subdirectory(mkbtrfs)
# Firmware menu is a shared dependency of both UEFI and BIOS entry paths.
# Define it before those targets so CMake records a target dependency rather
# than a bare linker-library name.
add_subdirectory(firmware)
add_subdirectory(uefi)
add_subdirectory(bios)

option(RC95LDR_BUILD_TESTS "Build host-side RC95LDR regression tests" OFF)
if(RC95LDR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Guard the native source tree against accidental reintroduction of the
# FreeLoader entry, interrupt, ARC filesystem, or link dependencies.
if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_dependency_boundary
        COMMAND ${CMAKE_COMMAND}
            -DRC95LDR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dependency_boundary.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_btrfs_provider_dependency_boundary
        COMMAND ${CMAKE_COMMAND}
            -DRC95LDR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_btrfs_provider_boundary.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_freeldr_isolation
        COMMAND ${CMAKE_COMMAND}
            -DFREELDR_SOURCE_DIR=${CMAKE_SOURCE_DIR}/boot/freeldr
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_freeldr_isolation.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_iso_boot_image_contract
        COMMAND ${CMAKE_COMMAND}
            -DBOOT_IMAGES_CMAKE=${CMAKE_SOURCE_DIR}/boot/boot_images.cmake
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_iso_boot_image_contract.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_rc95_nt_abi_boundary
        COMMAND ${CMAKE_COMMAND}
            -DRC95LDR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_rc95_nt_abi_boundary.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_bios_btrfs_winload_contract
        COMMAND ${CMAKE_COMMAND}
            -DRC95LDR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_bios_btrfs_winload_contract.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME rc95ldr_hivebcd_contract
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_hivebcd_contract.py
                ${CMAKE_SOURCE_DIR}/bootloader/bootdata/hivebcd.inf.in)
    endif()
    add_test(NAME rc95ldr_wim_root_layout
        COMMAND ${CMAKE_COMMAND}
            -S ${CMAKE_CURRENT_SOURCE_DIR}/tests/wim_layout
            -B ${CMAKE_CURRENT_BINARY_DIR}/wim_layout
            -DSOURCE_ROOT=${CMAKE_SOURCE_DIR})
    foreach(_layout_arch IN ITEMS i386 amd64)
        add_test(NAME rc95ldr_iso_layout_${_layout_arch}
            COMMAND ${CMAKE_COMMAND}
                -S ${CMAKE_CURRENT_SOURCE_DIR}/tests/iso_layout
                -B ${CMAKE_CURRENT_BINARY_DIR}/iso_layout_${_layout_arch}
                -DBOOT_DIR=${CMAKE_SOURCE_DIR}/boot -DARCH=${_layout_arch})
    endforeach()
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_setup_bcd_install_contract
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_setup_bcd_install_contract.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_setup_bcd_os_discovery_contract
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_setup_bcd_os_discovery_contract.cmake)
endif()

if(RC95LDR_BUILD_TESTS)
    add_test(NAME rc95ldr_setup_gpt_bcd_identity_contract
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_ROOT=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_setup_gpt_bcd_identity_contract.cmake)
endif()
