# Native BIOS assembly dialect boundary:
# - MSVC selects ASM_MASM (ml/ml64) and the _USE_ML branch of sdk/include/asm/asm.inc.
# - GNU/Clang selects ASM/GAS and the non-_USE_ML branch (Intel syntax plus GAS directives).
# - Do not pass MASM-only declarations in these .S files directly to GNU as.
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND NOT MSVC)
    # Use the actual GAS compiler target; MINGW may be unset for Clang.
    # Both supported GNU toolchains use GCC to assemble the flat images.
    execute_process(COMMAND ${CMAKE_ASM_COMPILER} -dumpmachine
        RESULT_VARIABLE _bios_gas_probe OUTPUT_VARIABLE _bios_gas_machine
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _bios_gas_probe EQUAL 0)
        message(FATAL_ERROR "RC95LDR: failed to identify GNU BIOS assembler target")
    endif()
    if(_bios_gas_machine MATCHES "mingw")
        set(_bios_flat_pe TRUE)
    else()
        set(_bios_flat_pe FALSE)
    endif()
endif()
add_library(rc95ldr_bios_platform STATIC
    bios.c
    biosdisk.c
    bioscd.c
    video.c
    ntfsvalidate.c
    btrfsvalidate.c
    memory.c
    biosfirmwarestate.c
    amd64bridge.c
    platform_provider.c
    module.c
    module_transfer.c
    appsvc.c)
target_include_directories(rc95ldr_bios_platform PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bgfx/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../bcd/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../fs/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/include/psdk
    ${CMAKE_BINARY_DIR}/sdk/include/psdk
    ${CMAKE_BINARY_DIR}/sdk/include/asm)
target_link_libraries(rc95ldr_bios_platform PUBLIC
    rc95ldr_core rc95ldr_winload_policy
    rc95ldr_fs_fat32 rc95ldr_fs_ntfs_geometry rc95ldr_fs_btrfs rc95ldr_fs_iso9660
    rc95ldr_fs_wim rc95ldr_veneer rc95ldr_bgfx rc95ldr_firmware_menu)
set_target_properties(rc95ldr_bios_platform PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)

# The long-mode transition orchestrator is AMD64-only. Keep it out of the
# existing i386 BIOS gateway and its platform build.
if(ARCH STREQUAL "amd64")
    target_sources(rc95ldr_bios_platform PRIVATE amd64transition.c amd64provider.c)
endif()

if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND MSVC)
    # The current startup sources use the Microsoft MASM/asm.inc dialect.
    # Do not feed them to GNU as on Linux; portable policy and host tests are
    # still built there, while the native BIOS assembly is built by MSVC.
    CreateBootSectorTarget(rc95ldr_bios_cd_stage0
        ${CMAKE_CURRENT_SOURCE_DIR}/arch/i386/stage0_cd.S
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_cd_stage0.bin 7c00)
elseif((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND NOT MSVC)
    message(STATUS "RC95LDR: GNU/GAS build selected; using the parallel arch/*/gas implementations")
    if(ARCH STREQUAL "i386")
        # Complete i386 GAS path: gateway, module bridge, stage transition,
        # and the two 512-byte BIOS/El Torito bootstrap sectors.
        target_sources(rc95ldr_bios_platform PRIVATE
            arch/i386/gateway.c
            i386handoff.c
            arch/i386/gas/gateway.S
            arch/i386/gas/module_transfer.S)
        target_compile_definitions(rc95ldr_bios_platform PRIVATE
            RC95LDR_BIOS_NATIVE_I386=1)
    elseif(ARCH STREQUAL "amd64")
        target_sources(rc95ldr_bios_platform PRIVATE
            arch/amd64/gas/module_transfer.S
            arch/amd64/gas/transition.S
            arch/amd64/gas/paging_switch.S)
        target_sources(rc95ldr_bios_platform PRIVATE amd64handoff.c)
        target_compile_definitions(rc95ldr_bios_platform PRIVATE
            RC95LDR_BIOS_NATIVE_AMD64=1)
    endif()

    # Flat boot sectors contain absolute references to labels and embedded
    # data. Link each object at its firmware load address before objcopy;
    # extracting .text directly from the relocatable object leaves those
    # references unresolved in the raw binary.
    if(CMAKE_OBJCOPY)
        foreach(_stage0_kind IN ITEMS disk cd)
            if(_stage0_kind STREQUAL "disk")
                set(_stage0_source arch/i386/gas/stage0.S)
                set(_stage0_name rc95ldr_bios_stage0_gas)
            else()
                set(_stage0_source arch/i386/gas/stage0_cd.S)
                set(_stage0_name rc95ldr_bios_cd_stage0_gas)
            endif()
            set(_stage0_object ${CMAKE_CURRENT_BINARY_DIR}/${_stage0_name}.o)
            set(_stage0_elf ${CMAKE_CURRENT_BINARY_DIR}/${_stage0_name}.elf)
            set(_stage0_binary ${CMAKE_CURRENT_BINARY_DIR}/${_stage0_name}.bin)
            if(_bios_flat_pe)
                set(_stage0_link_command
                    ${CMAKE_LINKER} -m i386pe --image-base=0
                    -T ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld
                    --section-start=.text=0x7c00 -e 0
                    -o ${_stage0_elf} ${_stage0_object})
                set(_stage0_link_dependency
                    ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld)
            else()
                set(_stage0_link_command
                    ${CMAKE_LINKER} -m elf_i386 -e 0 -Ttext 0x7c00
                    -o ${_stage0_elf} ${_stage0_object})
                set(_stage0_link_dependency)
            endif()
            add_custom_command(
                OUTPUT ${_stage0_binary}
                COMMAND ${CMAKE_ASM_COMPILER} -m32 -x assembler-with-cpp -c
                    ${CMAKE_CURRENT_SOURCE_DIR}/${_stage0_source}
                    -o ${_stage0_object}
                COMMAND ${_stage0_link_command}
                COMMAND ${CMAKE_OBJCOPY} -O binary -j .text
                    ${_stage0_elf} ${_stage0_binary}
                COMMAND ${CMAKE_COMMAND} -DFILE=${_stage0_binary} -DSIZE=512
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/check_size.cmake
                DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_stage0_source}
                    ${_stage0_link_dependency}
                    ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/check_size.cmake
                VERBATIM)
            add_custom_target(${_stage0_name}_binary ALL DEPENDS ${_stage0_binary})
        endforeach()

        # Stage 1 is a separate 16-bit EDD loader linked at its BIOS
        # physical address. It reads B95I using EDD 3.0 flat-address DAPs,
        # builds B95H, and enters the protected-mode Stage1Main bridge. For
        # ARCH=amd64 the same source is built with RC95LDR_STAGE1_LONG_MODE:
        # after loading it builds the initial AMD64 page tables and GDT, then
        # continues from protected mode into IA-32e mode and enters the
        # payload in 64-bit mode (include/rc95ldrbiosamd64stage1.h).
        set(_stage1_source arch/i386/gas/stage1.S)
        set(_stage1_definitions)
        if(ARCH STREQUAL "amd64")
            set(_stage1_definitions -DRC95LDR_STAGE1_LONG_MODE=1)
        endif()
        set(_stage1_object ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.o)
        set(_stage1_elf ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.elf)
        set(_stage1_binary ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.bin)
        if(_bios_flat_pe)
            set(_stage1_link_command
                ${CMAKE_LINKER} -m i386pe --image-base=0
                -T ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld
                --section-start=.text=0x8000 -e 0
                -o ${_stage1_elf} ${_stage1_object})
            set(_stage1_link_dependency
                ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld)
        else()
            set(_stage1_link_command
                ${CMAKE_LINKER} -m elf_i386 -e Rc95LdrBiosStage1Entry
                -Ttext 0x8000 -o ${_stage1_elf} ${_stage1_object})
            set(_stage1_link_dependency)
        endif()
        add_custom_command(
            OUTPUT ${_stage1_binary}
            COMMAND ${CMAKE_ASM_COMPILER} -m32 -x assembler-with-cpp
                -I${CMAKE_CURRENT_SOURCE_DIR}/include
                ${_stage1_definitions} -c
                ${CMAKE_CURRENT_SOURCE_DIR}/${_stage1_source}
                -o ${_stage1_object}
            COMMAND ${_stage1_link_command}
            COMMAND ${CMAKE_OBJCOPY} -O binary -j .text
                ${_stage1_elf} ${_stage1_binary}
            COMMAND ${CMAKE_COMMAND} -DFILE=${_stage1_binary}
                -DMAX_SIZE=32768
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_stage1_size.cmake
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_stage1_source}
                ${_stage1_link_dependency}
                ${CMAKE_CURRENT_SOURCE_DIR}/include/rc95ldrbiosamd64stage1.h
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_stage1_size.cmake
            VERBATIM)
        add_custom_target(rc95ldr_bios_stage1_binary ALL
            DEPENDS ${_stage1_binary})
    endif()
endif()

if(ARCH STREQUAL "amd64" AND MSVC)
    add_asm_files(rc95ldr_bios_module_transfer_amd64_asm
        arch/amd64/module_transfer.S)
    add_asm_files(rc95ldr_bios_transition_adapter_amd64_asm
        arch/amd64/transition.S)
    # Assemble the generated RT64 byte twin with ML64 as a dialect/ABI check.
    # The twin carries the same bytes as the GNU-built image (see
    # tools/gen_rt64_masm.py and tests/amd64_rt64_masm_sync_tests.py). The flat
    # image embedded into the platform library is extracted from the same
    # twin by tools/masm_image_to_bin.py (see the MSVC embedding block below).
    add_asm_files(rc95ldr_bios_transition_image_amd64_asm
        arch/amd64/transition_image.S
        arch/amd64/paging_switch.S)
    target_sources(rc95ldr_bios_platform PRIVATE
        ${rc95ldr_bios_module_transfer_amd64_asm}
        ${rc95ldr_bios_transition_adapter_amd64_asm}
        ${rc95ldr_bios_transition_image_amd64_asm}
        amd64handoff.c)
    target_compile_definitions(rc95ldr_bios_platform PRIVATE
        RC95LDR_BIOS_NATIVE_AMD64=1)
endif()

# The AMD64 BIOS bridge's real-mode service island is a separate flat image.
# ML (not ML64) assembles its 16-bit body on MSVC; GAS uses .code16 and an
# ELF32 intermediate. This payload is copied into the reserved low-memory
# workspace by the future transition wrapper; it is not itself a long-mode
# entry/exit trampoline.
if(ARCH STREQUAL "amd64" AND MSVC)
    include(${REACTOS_SOURCE_DIR}/subsystems/mvdm/asm16.cmake)
    include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)
    add_asm16_bin(rc95ldr_bios_amd64_island_flat
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.bin
        0x0
        arch/amd64/island.S)
    add_custom_target(rc95ldr_bios_amd64_island_size_check
        COMMAND ${CMAKE_COMMAND}
            -DFILE=${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.bin
            -DMAX_SIZE=4096
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_island_size.cmake
        VERBATIM)
    add_dependencies(rc95ldr_bios_amd64_island_size_check
        rc95ldr_bios_amd64_island_flat)
elseif(ARCH STREQUAL "amd64" AND NOT MSVC AND CMAKE_OBJCOPY)
    set(_amd64_island_source arch/amd64/gas/island.S)
    set(_amd64_island_object ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.o)
    set(_amd64_island_elf ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.elf)
    set(_amd64_island_binary ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.bin)
    if(_bios_flat_pe)
        set(_amd64_island_link_command
            ${CMAKE_LINKER} -m i386pe --image-base=0
            -T ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld
            --section-start=.text=0 -e 0
            -o ${_amd64_island_elf} ${_amd64_island_object})
        set(_amd64_island_link_dependency
            ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld)
    else()
        set(_amd64_island_link_command
            ${CMAKE_LINKER} -m elf_i386 -e Rc95LdrBiosAmd64IslandEntry -Ttext 0
            -o ${_amd64_island_elf} ${_amd64_island_object})
        set(_amd64_island_link_dependency)
    endif()
    add_custom_command(
        OUTPUT ${_amd64_island_binary}
        COMMAND ${CMAKE_ASM_COMPILER} -m32 -x assembler-with-cpp -c
            ${CMAKE_CURRENT_SOURCE_DIR}/${_amd64_island_source}
            -o ${_amd64_island_object}
        COMMAND ${_amd64_island_link_command}
        COMMAND ${CMAKE_OBJCOPY} -O binary -j .text
            ${_amd64_island_elf} ${_amd64_island_binary}
        COMMAND ${CMAKE_COMMAND}
            -DFILE=${_amd64_island_binary} -DMAX_SIZE=4096
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_island_size.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_amd64_island_source}
            ${_amd64_island_link_dependency}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_island_size.cmake
        VERBATIM)
    add_custom_target(rc95ldr_bios_amd64_island_binary ALL
        DEPENDS ${_amd64_island_binary})
endif()

if(TARGET rc95ldr_bios_amd64_island_size_check)
    add_dependencies(rc95ldr_bios_platform
        rc95ldr_bios_amd64_island_size_check)
elseif(TARGET rc95ldr_bios_amd64_island_binary)
    add_dependencies(rc95ldr_bios_platform
        rc95ldr_bios_amd64_island_binary)
endif()

# The RT64 flat image is a separate executable payload, not an object-file
# adapter. It is embedded into the platform library (see below) together with
# the island image for the default identity-mapped platform ops.
if(ARCH STREQUAL "amd64" AND NOT MSVC AND CMAKE_OBJCOPY)
    set(_amd64_transition_image_source
        arch/amd64/gas/transition_image.S)
    set(_amd64_transition_image_object
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_transition_image.o)
    set(_amd64_transition_image_elf
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_transition_image.elf)
    set(_amd64_transition_image_binary
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_transition_image.bin)
    if(_bios_flat_pe)
        set(_amd64_transition_image_link_command
            ${CMAKE_LINKER} -m i386pep --image-base=0
            -T ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld
            --section-start=.text=0
            -e Rc95LdrBiosAmd64TransitionImageStart
            -o ${_amd64_transition_image_elf}
            ${_amd64_transition_image_object})
        set(_amd64_transition_image_link_dependency
            ${CMAKE_CURRENT_SOURCE_DIR}/../bootsect/flat_binary.ld)
    else()
        set(_amd64_transition_image_link_command
            ${CMAKE_LINKER} -m elf_x86_64
            -Ttext 0 -e Rc95LdrBiosAmd64TransitionImageStart
            -o ${_amd64_transition_image_elf}
            ${_amd64_transition_image_object})
        set(_amd64_transition_image_link_dependency)
    endif()
    add_custom_command(
        OUTPUT ${_amd64_transition_image_binary}
        COMMAND ${CMAKE_ASM_COMPILER} -m64 -x assembler-with-cpp -c
            ${CMAKE_CURRENT_SOURCE_DIR}/${_amd64_transition_image_source}
            -o ${_amd64_transition_image_object}
        COMMAND ${_amd64_transition_image_link_command}
        COMMAND ${CMAKE_OBJCOPY} -O binary -j .text
            ${_amd64_transition_image_elf}
            ${_amd64_transition_image_binary}
        COMMAND ${CMAKE_COMMAND}
            -DFILE=${_amd64_transition_image_binary}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_transition_image.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_amd64_transition_image_source}
            ${_amd64_transition_image_link_dependency}
            ${CMAKE_CURRENT_SOURCE_DIR}/include/rc95ldrbiosamd64abi.h
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_transition_image.cmake
        VERBATIM)
    add_custom_target(rc95ldr_bios_amd64_transition_image ALL
        DEPENDS ${_amd64_transition_image_binary})
    add_dependencies(rc95ldr_bios_platform
        rc95ldr_bios_amd64_transition_image)

    # Embed both flat images so the default identity-mapped platform ops can
    # hand them to the bridge without any runtime file access.
    set(_amd64_embedded_images_source
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_images.c)
    add_custom_command(
        OUTPUT ${_amd64_embedded_images_source}
        COMMAND ${CMAKE_COMMAND}
            -DTRANSITION=${_amd64_transition_image_binary}
            -DISLAND=${_amd64_island_binary}
            -DOUTPUT=${_amd64_embedded_images_source}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_amd64_images.cmake
        DEPENDS ${_amd64_transition_image_binary} ${_amd64_island_binary}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_amd64_images.cmake
        VERBATIM)
    target_sources(rc95ldr_bios_platform PRIVATE
        amd64platform.c ${_amd64_embedded_images_source})
endif()

# MSVC: embed the same two flat images. ML64 cannot assemble the RT64 stages,
# so the MASM twin carries the image as bytes and masm_image_to_bin.py reads
# them back out (the result is byte-identical to the GNU-built image, which
# tests/amd64_rt64_masm_sync_tests.py proves, and passes the same post-link
# check). The island is the ML-assembled flat binary from above. Both are
# verified before they are turned into C arrays, so a truncated, oversized or
# mis-linked image can never ship.
if(ARCH STREQUAL "amd64" AND MSVC)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_amd64_transition_image_binary
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_transition_image.bin)
    set(_amd64_island_binary
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_island.bin)
    set(_amd64_embedded_images_source
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_amd64_images.c)
    add_custom_command(
        OUTPUT ${_amd64_transition_image_binary}
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/masm_image_to_bin.py
            ${CMAKE_CURRENT_SOURCE_DIR}/arch/amd64/transition_image.S
            ${_amd64_transition_image_binary}
        COMMAND ${CMAKE_COMMAND}
            -DFILE=${_amd64_transition_image_binary}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_transition_image.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/arch/amd64/transition_image.S
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/masm_image_to_bin.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_amd64_transition_image.cmake
        VERBATIM)
    add_custom_target(rc95ldr_bios_amd64_transition_image ALL
        DEPENDS ${_amd64_transition_image_binary})
    add_custom_command(
        OUTPUT ${_amd64_embedded_images_source}
        COMMAND ${CMAKE_COMMAND}
            -DTRANSITION=${_amd64_transition_image_binary}
            -DISLAND=${_amd64_island_binary}
            -DOUTPUT=${_amd64_embedded_images_source}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_amd64_images.cmake
        DEPENDS ${_amd64_transition_image_binary} ${_amd64_island_binary}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_amd64_images.cmake
        VERBATIM)
    add_custom_target(rc95ldr_bios_amd64_images
        DEPENDS ${_amd64_embedded_images_source})
    # The island binary is produced by add_asm16_bin; require its size check
    # (which itself waits for the binary) before anything is embedded.
    add_dependencies(rc95ldr_bios_amd64_images
        rc95ldr_bios_amd64_transition_image
        rc95ldr_bios_amd64_island_flat
        rc95ldr_bios_amd64_island_size_check)
    add_dependencies(rc95ldr_bios_platform rc95ldr_bios_amd64_images)
    target_sources(rc95ldr_bios_platform PRIVATE
        amd64platform.c ${_amd64_embedded_images_source})
endif()

if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND MSVC)
    # The 16-bit real-mode Stage 1 is assembled by ML and flattened at its
    # linked physical address. Keep the same output name as the GAS path so
    # packagers and downstream targets do not care which assembler was used.
    # ARCH=amd64 builds the same source with RC95LDR_STAGE1_LONG_MODE (the
    # protected-mode-to-long-mode tail; its 64-bit stub is carried as DB bytes
    # because ML cannot emit 64-bit code) and needs the shared layout header.
    include(${REACTOS_SOURCE_DIR}/subsystems/mvdm/asm16.cmake)
    if(ARCH STREQUAL "amd64")
        include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)
        set_source_files_properties(arch/i386/stage1.S PROPERTIES
            COMPILE_DEFINITIONS RC95LDR_STAGE1_LONG_MODE=1
            OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/include/rc95ldrbiosamd64stage1.h)
    endif()
    add_asm16_bin(rc95ldr_bios_stage1_binary
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.bin
        0x8000
        arch/i386/stage1.S)
    add_custom_target(rc95ldr_bios_stage1_size_check
        COMMAND ${CMAKE_COMMAND}
            -DFILE=${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.bin
            -DMAX_SIZE=32768
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_stage1_size.cmake
        VERBATIM)
    add_dependencies(rc95ldr_bios_stage1_size_check
        rc95ldr_bios_stage1_binary)
endif()

if(ARCH STREQUAL "amd64" AND MSVC)
    # The 512-byte boot sector is pure real-mode code shared by both
    # architectures; only the Stage-1 image differs.
    CreateBootSectorTarget(rc95ldr_bios_stage0_binary
        ${CMAKE_CURRENT_SOURCE_DIR}/arch/i386/stage0.S
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage0.bin 7c00)
endif()

if(ARCH STREQUAL "i386" AND MSVC)
    # Standalone 512-byte BIOS boot sector. Kept out of the protected-mode
    # libraries; the image packager consumes its flat binary as --boot-sector.
    add_asm_files(rc95ldr_bios_stage0_asm arch/i386/stage0.S)
    add_library(rc95ldr_bios_stage0 OBJECT ${rc95ldr_bios_stage0_asm})
    CreateBootSectorTarget(rc95ldr_bios_stage0_binary
        ${CMAKE_CURRENT_SOURCE_DIR}/arch/i386/stage0.S
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage0.bin 7c00)

    add_asm_files(rc95ldr_bios_gateway_asm arch/i386/gateway.S)
    add_asm_files(rc95ldr_bios_entry_asm arch/i386/entry.S)
    add_asm_files(rc95ldr_bios_stage_asm arch/i386/stage.S)
    add_asm_files(rc95ldr_bios_module_transfer_asm arch/i386/module_transfer.S)
    target_sources(rc95ldr_bios_platform PRIVATE
        arch/i386/gateway.c
        i386handoff.c
        ${rc95ldr_bios_gateway_asm}
        ${rc95ldr_bios_module_transfer_asm})
    target_compile_definitions(rc95ldr_bios_platform PRIVATE RC95LDR_BIOS_NATIVE_I386=1)
endif()

# Protected-mode RC95LDR entry and shared WINLOAD dispatch. This is a native
# entry component, not a ROSLOAD/FreeLoader compatibility shim.
add_library(rc95ldr_winload_bios_entry STATIC
    winload_entry.c
    ntfsboot.c
    btrfsboot.c
    startup.c)
if(ARCH STREQUAL "i386" AND MSVC)
    target_sources(rc95ldr_winload_bios_entry PRIVATE
        entry.c
        ${rc95ldr_bios_entry_asm})
    target_compile_definitions(rc95ldr_winload_bios_entry PRIVATE
        RC95LDR_BIOS_NATIVE_I386=1)
elseif(ARCH STREQUAL "amd64" AND MSVC)
    add_asm_files(rc95ldr_bios_entry_amd64_asm arch/amd64/entry.S)
    target_sources(rc95ldr_winload_bios_entry PRIVATE
        entry.c
        ${rc95ldr_bios_entry_amd64_asm})
    target_compile_definitions(rc95ldr_winload_bios_entry PRIVATE
        RC95LDR_BIOS_NATIVE_AMD64=1)
endif()

if(NOT MSVC AND ARCH STREQUAL "i386")
    target_sources(rc95ldr_winload_bios_entry PRIVATE
        entry.c
        arch/i386/gas/entry.S)
    target_compile_definitions(rc95ldr_winload_bios_entry PRIVATE
        RC95LDR_BIOS_NATIVE_I386=1)
elseif(NOT MSVC AND ARCH STREQUAL "amd64")
    target_sources(rc95ldr_winload_bios_entry PRIVATE
        entry.c
        arch/amd64/gas/entry.S)
    target_compile_definitions(rc95ldr_winload_bios_entry PRIVATE
        RC95LDR_BIOS_NATIVE_AMD64=1)
endif()
target_include_directories(rc95ldr_winload_bios_entry PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/include)
target_link_libraries(rc95ldr_winload_bios_entry PUBLIC
    rc95ldr_bios_platform rc95ldr_winload_entry rc95ldr_winload_policy
    rc95ldr_firmware_menu)
set_target_properties(rc95ldr_winload_bios_entry PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)

# The protected-mode coordinator is a separate linkable component.
# The standalone Stage-1 binary above supplies the EDD disk-loading entry,
# while this library validates B95H and dispatches the loaded payload through
# the configured platform provider. Final disk-image packaging remains a
# separate step because the payload addresses are build-configuration inputs.
add_library(rc95ldr_bios_stage STATIC stage.c)
# Building the protected-mode coordinator also builds the real-mode disk
# loader, so an explicit stage-library build cannot silently omit Stage 1.
if(TARGET rc95ldr_bios_stage1_size_check)
    add_dependencies(rc95ldr_bios_stage rc95ldr_bios_stage1_size_check)
elseif(TARGET rc95ldr_bios_stage1_binary)
    add_dependencies(rc95ldr_bios_stage rc95ldr_bios_stage1_binary)
endif()
if(ARCH STREQUAL "i386" AND MSVC)
    target_sources(rc95ldr_bios_stage PRIVATE ${rc95ldr_bios_stage_asm})
    target_compile_definitions(rc95ldr_bios_stage PRIVATE
        RC95LDR_BIOS_NATIVE_I386=1)
elseif(ARCH STREQUAL "i386" AND NOT MSVC)
    target_sources(rc95ldr_bios_stage PRIVATE arch/i386/gas/stage.S)
    target_compile_definitions(rc95ldr_bios_stage PRIVATE
        RC95LDR_BIOS_NATIVE_I386=1)
elseif(ARCH STREQUAL "amd64")
    # MSVC and GNU alike: the B95H execution-mode check expects long mode.
    target_compile_definitions(rc95ldr_bios_stage PRIVATE
        RC95LDR_BIOS_NATIVE_AMD64=1)
endif()
target_include_directories(rc95ldr_bios_stage PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../winload/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../core/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../textui/include)
target_link_libraries(rc95ldr_bios_stage PUBLIC
    rc95ldr_winload_bios_entry rc95ldr_bios_platform)
set_target_properties(rc95ldr_bios_stage PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON)



# ---------------------------------------------------------------------------
# rc95ldr.sys: the flat protected-mode payload the Stage-1 loader enters at
# Rc95LdrBiosStage1Main.
#
# image_config.c supplies what no library can own: the RC95LDR_BIOS_STARTUP
# descriptor, the version-2 platform provider and its context (E820 storage,
# typed native startup configuration, RC95-OS request construction) and the
# protected-mode stack. image.ld links the whole payload as one page-aligned
# segment at RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS with those three objects first.
# The physical addresses the packager needs come out of that link, so they are
# read back from the linked image after it is built (extract_image_layout.cmake)
# instead of being typed into cache variables.
#
# Both architectures link their native Stage-1 entry and platform provider.
# image_config.o is linked as an object, not through an archive, because
# nothing references its storage: the Stage-1 loader finds it by address.
# ---------------------------------------------------------------------------
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND NOT MSVC AND CMAKE_LINKER AND CMAKE_OBJCOPY AND CMAKE_NM)
    set(RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS "0x100000" CACHE STRING
        "4-KiB-aligned physical load address of rc95ldr.sys (at least 1 MiB)")
    if(ARCH STREQUAL "amd64")
        set(RC95LDR_BIOS_PAYLOAD_STACK_SIZE 0x80000)
    else()
        set(RC95LDR_BIOS_PAYLOAD_STACK_SIZE 0x80000)
    endif()

    add_library(rc95ldr_bios_image_config OBJECT image_config.c)
    target_include_directories(rc95ldr_bios_image_config PRIVATE
        $<TARGET_PROPERTY:rc95ldr_bios_platform,INTERFACE_INCLUDE_DIRECTORIES>)
    string(TOUPPER "${ARCH}" _payload_arch)
    target_compile_definitions(rc95ldr_bios_image_config PRIVATE
        RC95LDR_BIOS_NATIVE_${_payload_arch}=1)
    set_target_properties(rc95ldr_bios_image_config PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_dependencies(rc95ldr_bios_image_config rc95ldr_bios_platform)

    set(_payload_libs
        rc95ldr_bios_stage rc95ldr_winload_bios_entry rc95ldr_bios_platform
        rc95ldr_winload_entry rc95ldr_winload_policy rc95ldr_bcd rc95ldr_core
        rc95ldr_textui rc95ldr_bgfx rc95ldr_veneer rc95ldr_firmware_menu
        rc95ldr_fs_fat32 rc95ldr_fs_ntfs_geometry rc95ldr_fs_btrfs
        rc95ldr_fs_iso9660 rc95ldr_fs_wim libwim)
    # libcntpr may be declared later by sdk/lib. Resolve its target file
    # at generation time rather than silently dropping it at configure time.
    set(_payload_archives $<TARGET_FILE:libcntpr>)
    set(_payload_targets libcntpr)
    foreach(_lib IN LISTS _payload_libs)
        if(TARGET ${_lib})
            list(APPEND _payload_archives $<TARGET_FILE:${_lib}>)
            list(APPEND _payload_targets ${_lib})
        endif()
    endforeach()

    if(ARCH STREQUAL "amd64")
        set(_payload_symbol_prefix "")
        if(_bios_flat_pe)
            math(EXPR _payload_image_base "${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS} - 0x1000")
            set(_payload_link_format -m i386pep --image-base=${_payload_image_base})
        else()
            set(_payload_link_format -m elf_x86_64)
        endif()
    elseif(_bios_flat_pe)
        # i386 PE: C symbols carry a leading underscore. The image base sits
        # one page below the segment so the PE headers do not overlap it.
        set(_payload_symbol_prefix "_")
        math(EXPR _payload_image_base "${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS} - 0x1000")
        set(_payload_link_format -m i386pe --image-base=${_payload_image_base})
    else()
        set(_payload_symbol_prefix "")
        set(_payload_link_format -m elf_i386)
    endif()

    # GCC emits compiler-runtime calls even with freestanding C (notably
    # IA-32 64-bit division). The driver also supplies the LTO plugin when
    # LTCG is enabled. Do not pull in the OS CRT, startup code or import libs.
    if(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$")
        # Clang also targets GNU COFF and uses this matching libgcc archive.
        # Use the GCC driver to locate its compiler support library.
        set(_payload_link_command ${CMAKE_ASM_COMPILER} -nostdlib -static-libgcc)
        if(ARCH STREQUAL "amd64")
            list(APPEND _payload_link_command -m64)
        else()
            list(APPEND _payload_link_command -m32)
        endif()
        if(NOT _bios_flat_pe)
            list(APPEND _payload_link_command -no-pie -Wl,--build-id=none)
        else()
            # The payload is extracted from .b95 at its fixed link address;
            # PE base relocation metadata is not part of the flat payload.
            list(APPEND _payload_link_command
                -Wl,--disable-stdcall-fixup,--disable-auto-import,--disable-runtime-pseudo-reloc)
        endif()
        foreach(_flag IN LISTS _payload_link_format)
            list(APPEND _payload_link_command "-Wl,${_flag}")
        endforeach()
        list(APPEND _payload_link_command
            "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/image.ld"
            "-Wl,--defsym=RC95LDR_BIOS_IMAGE_LOAD=${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS}"
            "-Wl,-e,${_payload_symbol_prefix}Rc95LdrBiosStage1Main"
            -Wl,--gc-sections)
        set(_payload_group_start -Wl,--start-group)
        set(_payload_group_end -lgcc -Wl,--end-group)
    else()
        set(_payload_link_command ${CMAKE_LINKER} ${_payload_link_format}
            -T ${CMAKE_CURRENT_SOURCE_DIR}/image.ld
            --defsym=RC95LDR_BIOS_IMAGE_LOAD=${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS}
            -e ${_payload_symbol_prefix}Rc95LdrBiosStage1Main --gc-sections)
        set(_payload_group_start --start-group)
        set(_payload_group_end --end-group)
    endif()

    set(_payload_linked ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_payload.linked)
    set(RC95LDR_BIOS_PAYLOAD_FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr.sys
        CACHE INTERNAL "Flat protected-mode rc95ldr.sys payload")
    set(RC95LDR_BIOS_PAYLOAD_LAYOUT ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_payload_layout.cmake
        CACHE INTERNAL "Addresses read from the linked rc95ldr.sys payload")
    add_custom_command(
        OUTPUT ${RC95LDR_BIOS_PAYLOAD_FILE} ${RC95LDR_BIOS_PAYLOAD_LAYOUT}
        COMMAND ${_payload_link_command} -o ${_payload_linked}
            $<TARGET_OBJECTS:rc95ldr_bios_image_config>
            ${_payload_group_start} ${_payload_archives} ${_payload_group_end}
        COMMAND ${CMAKE_OBJCOPY} -O binary -j .b95
            ${_payload_linked} ${RC95LDR_BIOS_PAYLOAD_FILE}
        COMMAND ${CMAKE_COMMAND}
            -DNM=${CMAKE_NM}
            -DIMAGE=${_payload_linked}
            -DPAYLOAD=${RC95LDR_BIOS_PAYLOAD_FILE}
            -DLOAD_ADDRESS=${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS}
            -DOUTPUT=${RC95LDR_BIOS_PAYLOAD_LAYOUT}
            -DSTACK_SIZE=${RC95LDR_BIOS_PAYLOAD_STACK_SIZE}
            -DSYMBOL_PREFIX=${_payload_symbol_prefix}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/extract_image_layout.cmake
        DEPENDS $<TARGET_OBJECTS:rc95ldr_bios_image_config> ${_payload_targets}
            ${CMAKE_CURRENT_SOURCE_DIR}/image.ld
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/extract_image_layout.cmake
        VERBATIM)
    add_custom_target(rc95ldr_bios ALL DEPENDS ${RC95LDR_BIOS_PAYLOAD_FILE})
    add_dependencies(rc95ldr_bios rc95ldr_bios_image_config ${_payload_targets})
endif()

# MSVC links a fixed-base PE32 or PE32+, then materializes its virtual section layout
# (including BSS) as the flat Stage-1 payload. No external image is required.
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND MSVC AND COMMAND set_entrypoint)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS "0x100000" CACHE STRING
        "Physical base of the fixed BIOS payload")
    set(RC95LDR_BIOS_PAYLOAD_FILE ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr.sys
        CACHE INTERNAL "Flat protected-mode rc95ldr.sys payload")
    set(RC95LDR_BIOS_PAYLOAD_LAYOUT ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_payload_layout.cmake
        CACHE INTERNAL "Addresses from native LINK map")
    add_executable(rc95ldr_bios_linked image_config.c)
    string(TOUPPER "${ARCH}" _payload_arch)
    target_compile_definitions(rc95ldr_bios_linked PRIVATE RC95LDR_BIOS_NATIVE_${_payload_arch}=1)
    target_link_libraries(rc95ldr_bios_linked rc95ldr_bios_stage
        rc95ldr_winload_bios_entry rc95ldr_bios_platform libcntpr)
    # This is a custom firmware executable, not a set_module_type() target.
    # Resolve the real RTC handlers for instrumented Debug archives.
    if(RUNTIME_CHECKS)
        target_link_libraries(rc95ldr_bios_linked runtmchk)
    endif()
    set_entrypoint(rc95ldr_bios_linked Rc95LdrBiosStage1Main)
    set_subsystem(rc95ldr_bios_linked native)
    set_image_base(rc95ldr_bios_linked ${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS})
    set(_payload_map ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_payload.map)
    target_link_options(rc95ldr_bios_linked PRIVATE
        /FIXED /DYNAMICBASE:NO /NODEFAULTLIB /OPT:NOREF "/MAP:${_payload_map}")
    set_target_properties(rc95ldr_bios_linked PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    add_custom_command(
        OUTPUT ${RC95LDR_BIOS_PAYLOAD_FILE} ${RC95LDR_BIOS_PAYLOAD_LAYOUT}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/flatten_msvc_payload.py
            --image $<TARGET_FILE:rc95ldr_bios_linked> --map ${_payload_map}
            --base ${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS} --arch ${ARCH}
            --payload ${RC95LDR_BIOS_PAYLOAD_FILE} --layout ${RC95LDR_BIOS_PAYLOAD_LAYOUT}
        DEPENDS rc95ldr_bios_linked ${CMAKE_CURRENT_SOURCE_DIR}/tools/flatten_msvc_payload.py
        VERBATIM)
    add_custom_target(rc95ldr_bios ALL DEPENDS
        ${RC95LDR_BIOS_PAYLOAD_FILE} ${RC95LDR_BIOS_PAYLOAD_LAYOUT})
endif()

# Optional end-to-end BIOS disk and El Torito images. The protected payload is
# a separately linked flat image because its physical layout and B95C
# addresses are build-configuration inputs, not properties of the libraries.
if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    # Both architectures support their linked payload or an explicitly
    # supplied flat payload. Stage1Main verifies that B95H execution mode
    # matches the architecture of the payload.
    set(RC95LDR_BIOS_IMAGE_PAYLOAD "" CACHE FILEPATH
        "Flat RC95LDR payload (protected-mode on i386, long-mode on amd64) containing Stage1Main and provider storage")
    set(RC95LDR_BIOS_IMAGE_LOAD_ADDRESS "0x100000" CACHE STRING
        "4-KiB-aligned physical load address for the first BIOS payload segment")
    set(RC95LDR_BIOS_IMAGE_ENTRY "" CACHE STRING
        "Physical address of Rc95LdrBiosStage1Main inside the payload")
    set(RC95LDR_BIOS_IMAGE_STARTUP_ADDRESS "" CACHE STRING
        "Physical address of RC95LDR_BIOS_STARTUP inside the payload")
    set(RC95LDR_BIOS_IMAGE_PROVIDER_ADDRESS "" CACHE STRING
        "Physical address of RC95LDR_BIOS_PLATFORM_PROVIDER inside the payload")
    set(RC95LDR_BIOS_IMAGE_STACK_TOP "" CACHE STRING
        "16-byte-aligned protected-mode stack top inside a loaded payload segment")
    set(RC95LDR_BIOS_IMAGE_EXTRA_SEGMENTS "" CACHE STRING
        "Optional semicolon-separated additional LOAD_ADDRESS:FILE payload segments")

    if(MSVC)
        set(_rc95ldr_bios_stage0_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage0.bin)
        set(_rc95ldr_bios_stage0_target rc95ldr_bios_stage0_binary)
        set(_rc95ldr_bios_cd_stage0_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_cd_stage0.bin)
        set(_rc95ldr_bios_cd_stage0_target rc95ldr_bios_cd_stage0)
    else()
        set(_rc95ldr_bios_stage0_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage0_gas.bin)
        set(_rc95ldr_bios_stage0_target rc95ldr_bios_stage0_gas_binary)
        set(_rc95ldr_bios_cd_stage0_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_cd_stage0_gas.bin)
        set(_rc95ldr_bios_cd_stage0_target rc95ldr_bios_cd_stage0_gas_binary)
    endif()
    set(_rc95ldr_bios_stage1_image
        ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.bin)

    # Prefer the native rc95ldr.sys target and derive addresses from its link.
    # External payloads are a bring-up fallback only on unsupported toolchains.
    set(_rc95ldr_bios_explicit_payload FALSE)
    if(NOT TARGET rc95ldr_bios AND
       RC95LDR_BIOS_IMAGE_PAYLOAD AND
       RC95LDR_BIOS_IMAGE_ENTRY AND
       RC95LDR_BIOS_IMAGE_STARTUP_ADDRESS AND
       RC95LDR_BIOS_IMAGE_PROVIDER_ADDRESS AND
       RC95LDR_BIOS_IMAGE_STACK_TOP)
        set(_rc95ldr_bios_explicit_payload TRUE)
    endif()
    set(_rc95ldr_bios_linked_payload FALSE)
    if(NOT _rc95ldr_bios_explicit_payload AND TARGET rc95ldr_bios AND
       RC95LDR_BIOS_PAYLOAD_FILE AND RC95LDR_BIOS_PAYLOAD_LAYOUT)
        set(_rc95ldr_bios_linked_payload TRUE)
    endif()

    if(TARGET ${_rc95ldr_bios_stage0_target} AND
       TARGET ${_rc95ldr_bios_cd_stage0_target} AND
       TARGET rc95ldr_bios_stage1_binary AND
       (_rc95ldr_bios_explicit_payload OR _rc95ldr_bios_linked_payload))
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(_rc95ldr_bios_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_disk.img)
        set(_rc95ldr_bios_cd_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_cd_image.bin)
        if(_rc95ldr_bios_linked_payload)
            add_custom_command(
                OUTPUT ${_rc95ldr_bios_image} ${_rc95ldr_bios_cd_image}
                COMMAND ${CMAKE_COMMAND}
                    -DPYTHON=${Python3_EXECUTABLE}
                    -DARCH=${ARCH}
                    -DPACKER=${CMAKE_CURRENT_SOURCE_DIR}/tools/mkrc95biosimage.py
                    -DLAYOUT=${RC95LDR_BIOS_PAYLOAD_LAYOUT}
                    -DPAYLOAD=${RC95LDR_BIOS_PAYLOAD_FILE}
                    -DLOAD_ADDRESS=${RC95LDR_BIOS_PAYLOAD_LOAD_ADDRESS}
                    -DBOOT_SECTOR=${_rc95ldr_bios_stage0_image}
                    -DSTAGE1=${_rc95ldr_bios_stage1_image}
                    -DOUTPUT=${_rc95ldr_bios_image}
                    -DCD_BOOT_SECTOR=${_rc95ldr_bios_cd_stage0_image}
                    -DCD_BOOT_IMAGE=${_rc95ldr_bios_cd_image}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/package_bios_image.cmake
                DEPENDS ${_rc95ldr_bios_stage0_image}
                    ${_rc95ldr_bios_cd_stage0_image}
                    ${_rc95ldr_bios_stage1_image}
                    ${RC95LDR_BIOS_PAYLOAD_FILE}
                    ${RC95LDR_BIOS_PAYLOAD_LAYOUT}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkrc95biosimage.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/package_bios_image.cmake
                VERBATIM)
        else()
            set(_rc95ldr_bios_segment_args
                --segment
                "${RC95LDR_BIOS_IMAGE_LOAD_ADDRESS}:${RC95LDR_BIOS_IMAGE_PAYLOAD}")
            foreach(_segment IN LISTS RC95LDR_BIOS_IMAGE_EXTRA_SEGMENTS)
                list(APPEND _rc95ldr_bios_segment_args --segment "${_segment}")
            endforeach()
            add_custom_command(
                OUTPUT ${_rc95ldr_bios_image} ${_rc95ldr_bios_cd_image}
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkrc95biosimage.py
                    --boot-sector ${_rc95ldr_bios_stage0_image}
                    --stage1 ${_rc95ldr_bios_stage1_image}
                    --output ${_rc95ldr_bios_image}
                    --cd-boot-sector ${_rc95ldr_bios_cd_stage0_image}
                    --cd-boot-image ${_rc95ldr_bios_cd_image}
                    --entry ${RC95LDR_BIOS_IMAGE_ENTRY}
                    --stage1-startup-address ${RC95LDR_BIOS_IMAGE_STARTUP_ADDRESS}
                    --stage1-provider-address ${RC95LDR_BIOS_IMAGE_PROVIDER_ADDRESS}
                    --arch ${ARCH}
                    --stage1-stack-top ${RC95LDR_BIOS_IMAGE_STACK_TOP}
                    --stage1-entry-address ${RC95LDR_BIOS_IMAGE_ENTRY}
                    ${_rc95ldr_bios_segment_args}
                DEPENDS ${_rc95ldr_bios_stage0_image}
                    ${_rc95ldr_bios_cd_stage0_image}
                    ${_rc95ldr_bios_stage1_image}
                    ${RC95LDR_BIOS_IMAGE_PAYLOAD}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkrc95biosimage.py
                VERBATIM)
        endif()
        add_custom_target(rc95ldr_bios_disk_image
            DEPENDS ${_rc95ldr_bios_image})
        add_dependencies(rc95ldr_bios_disk_image
            ${_rc95ldr_bios_stage0_target}
            rc95ldr_bios_stage1_binary)
        if(_rc95ldr_bios_linked_payload)
            add_dependencies(rc95ldr_bios_disk_image rc95ldr_bios)
        endif()
        add_custom_target(rc95ldr_bios_cd_image
            DEPENDS ${_rc95ldr_bios_cd_image})
        add_dependencies(rc95ldr_bios_cd_image
            ${_rc95ldr_bios_cd_stage0_target}
            rc95ldr_bios_stage1_binary)
        if(_rc95ldr_bios_linked_payload)
            add_dependencies(rc95ldr_bios_cd_image rc95ldr_bios)
        endif()
    else()
        message(STATUS
            "RC95LDR BIOS image targets disabled: build the rc95ldr_bios payload (i386, GNU ld) or provide the flat payload, entry, startup, provider and stack addresses; disk/CD Stage-0 and Stage-1 binaries must be available")
    endif()
endif()

# ---------------------------------------------------------------------------
# BIOS module images, loaded by Rc95LdrBiosLoadAndInvokeModule* with a V2
# module handoff (the same contract as mkbtrfs):
#
#   winload_bios -> winload.exe   entry Rc95WinloadModuleEntry
#   veneer_bios  -> veneer module entry Rc95VeneerModuleEntry (Btrfs discovery)
#
# The loader accepts only an executable (not DLL) PE32 for i386 with a
# relocation directory and no import table; tests/pe_modules builds these two
# images and runs that acceptance check plus the loader's own PE mapper.
#
# veneer_bios is deliberately not staged as loader/veneer.exe: that name is the
# flat VNR1 image the Btrfs boot sectors load (rc95ldr_veneer_bios_image).
# ---------------------------------------------------------------------------
if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND COMMAND set_module_type)
    add_executable(winload_bios winload_module.c)
    target_link_libraries(winload_bios
        rc95ldr_winload_bios_entry rc95ldr_winload_entry rc95ldr_winload_policy
        rc95ldr_bcd rc95ldr_textui rc95ldr_core libcntpr)
    set_module_type(winload_bios nativecui ENTRYPOINT Rc95WinloadModuleEntry)
    set_target_properties(winload_bios PROPERTIES OUTPUT_NAME "winload"
        C_STANDARD 99 C_STANDARD_REQUIRED ON)

    add_executable(veneer_bios ../veneer/module_entry.c)
    target_link_libraries(veneer_bios rc95ldr_veneer rc95ldr_core libcntpr)
    target_include_directories(veneer_bios PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../veneer/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)
    set_module_type(veneer_bios nativecui ENTRYPOINT Rc95VeneerModuleEntry)
    set_target_properties(veneer_bios PROPERTIES OUTPUT_NAME "veneer_module"
        C_STANDARD 99 C_STANDARD_REQUIRED ON)
    if(NOT MSVC AND TARGET libgcc)
        # Both GNU and GNU-target Clang need the matching static helpers,
        # not the SDK target's kernel32 and winpthread dependencies.
        get_target_property(_compiler_helpers libgcc IMPORTED_LOCATION)
        foreach(_module IN ITEMS winload_bios veneer_bios)
            target_link_libraries(${_module} "${_compiler_helpers}")
            if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
                target_link_options(${_module} PRIVATE -static-libgcc)
            endif()
        endforeach()
    endif()
endif()

# AMD64 BIOS provider executable. Its entry contract requires an existing
# long-mode caller with a validated startup descriptor; it is NOT a B95I
# Stage-1 payload and must not be staged as the bootable rc95ldr.sys yet.
if(ARCH STREQUAL "amd64" AND COMMAND set_module_type)
    add_executable(rc95ldr_bios_amd64 entry.c)
    target_link_libraries(rc95ldr_bios_amd64
        rc95ldr_winload_bios_entry rc95ldr_bios_platform libcntpr)
    set_module_type(rc95ldr_bios_amd64 nativecui ENTRYPOINT Rc95LdrBiosAmd64Entry)
    set_target_properties(rc95ldr_bios_amd64 PROPERTIES
        OUTPUT_NAME "rc95ldr_bios_amd64" C_STANDARD 99 C_STANDARD_REQUIRED ON)
    if(NOT MSVC AND TARGET libgcc)
        get_target_property(_compiler_helpers libgcc IMPORTED_LOCATION)
        target_link_libraries(rc95ldr_bios_amd64 "${_compiler_helpers}")
        if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
            target_link_options(rc95ldr_bios_amd64 PRIVATE -static-libgcc)
        endif()
    endif()
endif()

