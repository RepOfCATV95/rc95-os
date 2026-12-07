# Native BIOS assembly dialect boundary:
# - MSVC selects ASM_MASM (ml/ml64) and the _USE_ML branch of sdk/include/asm/asm.inc.
# - GNU/Clang selects ASM/GAS and the non-_USE_ML branch (Intel syntax plus GAS directives).
# - Do not pass MASM-only declarations in these .S files directly to GNU as.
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
    rc95ldr_fs_wim rc95ldr_veneer rc95ldr_bgfx)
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
                if(MINGW)
                    set(_stage0_link_command
                        ${CMAKE_LINKER} -m i386pe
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
                    COMMAND ${CMAKE_C_COMPILER} -m32 -x assembler-with-cpp -c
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
            # builds B95H, and enters the protected-mode Stage1Main bridge.
            set(_stage1_source arch/i386/gas/stage1.S)
            set(_stage1_object ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.o)
            set(_stage1_elf ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.elf)
            set(_stage1_binary ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_stage1.bin)
            if(MINGW)
                set(_stage1_link_command
                    ${CMAKE_LINKER} -m i386pe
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
                COMMAND ${CMAKE_C_COMPILER} -m32 -x assembler-with-cpp -c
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
                    ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_stage1_size.cmake
                VERBATIM)
            add_custom_target(rc95ldr_bios_stage1_binary ALL
                DEPENDS ${_stage1_binary})
        endif()
    elseif(ARCH STREQUAL "amd64")
        target_sources(rc95ldr_bios_platform PRIVATE
            arch/amd64/gas/module_transfer.S
            arch/amd64/gas/transition.S)
        target_sources(rc95ldr_bios_platform PRIVATE amd64handoff.c)
        target_compile_definitions(rc95ldr_bios_platform PRIVATE
            RC95LDR_BIOS_NATIVE_AMD64=1)
    endif()
endif()

if(ARCH STREQUAL "amd64" AND MSVC)
    add_asm_files(rc95ldr_bios_module_transfer_amd64_asm
        arch/amd64/module_transfer.S)
    add_asm_files(rc95ldr_bios_transition_adapter_amd64_asm
        arch/amd64/transition.S)
    # Assemble the generated RT64 byte twin with ML64 as a dialect/ABI check.
    # The twin carries the same bytes as the GNU-built image (see
    # tools/gen_rt64_masm.py and tests/amd64_rt64_masm_sync_tests.py). The MSVC
    # flat-image packaging/embedding path remains separate work, so an MSVC
    # loader supplies its own RC95LDR_BIOS_AMD64_PLATFORM_OPS images.
    add_asm_files(rc95ldr_bios_transition_image_amd64_asm
        arch/amd64/transition_image.S)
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
    if(MINGW)
        set(_amd64_island_link_command
            ${CMAKE_LINKER} -m i386pe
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
        COMMAND ${CMAKE_C_COMPILER} -m32 -x assembler-with-cpp -c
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
    if(MINGW)
        set(_amd64_transition_image_link_command
            ${CMAKE_LINKER} -m i386pep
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
        COMMAND ${CMAKE_C_COMPILER} -m64 -x assembler-with-cpp -c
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

if(ARCH STREQUAL "i386" AND MSVC)
    # The 16-bit real-mode Stage 1 is assembled by ML and flattened at its
    # linked physical address. Keep the same output name as the GAS path so
    # packagers and downstream targets do not care which assembler was used.
    include(${REACTOS_SOURCE_DIR}/subsystems/mvdm/asm16.cmake)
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
elseif(ARCH STREQUAL "amd64" AND MSVC)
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



# Optional end-to-end BIOS disk and El Torito images. The protected payload is
# a separately linked flat image because its physical layout and B95C
# addresses are build-configuration inputs, not properties of the libraries.
if(ARCH STREQUAL "i386")
    set(RC95LDR_BIOS_IMAGE_PAYLOAD "" CACHE FILEPATH
        "Flat protected-mode RC95LDR payload containing Stage1Main and provider storage")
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

    if(TARGET ${_rc95ldr_bios_stage0_target} AND
       TARGET ${_rc95ldr_bios_cd_stage0_target} AND
       TARGET rc95ldr_bios_stage1_binary AND
       RC95LDR_BIOS_IMAGE_PAYLOAD AND
       RC95LDR_BIOS_IMAGE_ENTRY AND
       RC95LDR_BIOS_IMAGE_STARTUP_ADDRESS AND
       RC95LDR_BIOS_IMAGE_PROVIDER_ADDRESS AND
       RC95LDR_BIOS_IMAGE_STACK_TOP)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(_rc95ldr_bios_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_disk.img)
        set(_rc95ldr_bios_cd_image
            ${CMAKE_CURRENT_BINARY_DIR}/rc95ldr_bios_cd_image.bin)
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
                --stage1-stack-top ${RC95LDR_BIOS_IMAGE_STACK_TOP}
                --stage1-entry-address ${RC95LDR_BIOS_IMAGE_ENTRY}
                ${_rc95ldr_bios_segment_args}
            DEPENDS ${_rc95ldr_bios_stage0_image}
                ${_rc95ldr_bios_cd_stage0_image}
                ${_rc95ldr_bios_stage1_image}
                ${RC95LDR_BIOS_IMAGE_PAYLOAD}
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkrc95biosimage.py
            VERBATIM)
        add_custom_target(rc95ldr_bios_disk_image
            DEPENDS ${_rc95ldr_bios_image})
        add_dependencies(rc95ldr_bios_disk_image
            ${_rc95ldr_bios_stage0_target}
            rc95ldr_bios_stage1_binary)
        add_custom_target(rc95ldr_bios_cd_image
            DEPENDS ${_rc95ldr_bios_cd_image})
        add_dependencies(rc95ldr_bios_cd_image
            ${_rc95ldr_bios_cd_stage0_target}
            rc95ldr_bios_stage1_binary)
    else()
        message(STATUS
            "RC95LDR BIOS image targets disabled: provide the flat payload, entry, startup, provider and stack addresses; disk/CD Stage-0 and Stage-1 binaries must be available")
    endif()
endif()
