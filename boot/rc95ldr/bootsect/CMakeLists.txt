# RC95LDR BIOS boot sectors (GNU as, Intel syntax). These are flat binaries
# linked at fixed addresses with GNU ld rather than CreateBootSectorTarget
# (whose MSVC variant expects MASM sources). For an MSVC OS build,
# a separate GNU cross-toolchain can assemble/link these 16-bit images.
# MBR/multi-sector images relocate to 0x0600; FAT VBRs run in place at 0x7C00.
set(_bootsect_enabled FALSE)
if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    if(MSVC)
        # Do not send GNU .code16 sources to cl/ml. The three cache entries
        # may also be explicitly set to a matching installed cross-toolchain.
        find_program(RC95LDR_MSVC_BOOTSECT_GCC NAMES i686-w64-mingw32-gcc x86_64-w64-mingw32-gcc i686-elf-gcc gcc)
        find_program(RC95LDR_MSVC_BOOTSECT_LD NAMES i686-w64-mingw32-ld x86_64-w64-mingw32-ld i686-elf-ld ld)
        find_program(RC95LDR_MSVC_BOOTSECT_OBJCOPY NAMES i686-w64-mingw32-objcopy x86_64-w64-mingw32-objcopy i686-elf-objcopy objcopy)
        if(RC95LDR_MSVC_BOOTSECT_GCC AND RC95LDR_MSVC_BOOTSECT_LD AND RC95LDR_MSVC_BOOTSECT_OBJCOPY)
            execute_process(COMMAND ${RC95LDR_MSVC_BOOTSECT_GCC} -dumpmachine
                RESULT_VARIABLE _bootsect_probe OUTPUT_VARIABLE _bootsect_machine
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(_bootsect_probe EQUAL 0 AND _bootsect_machine MATCHES "^(i.86|x86_64).*(mingw|elf|linux)")
                set(_bootsect_cc ${RC95LDR_MSVC_BOOTSECT_GCC})
                set(_bootsect_ld ${RC95LDR_MSVC_BOOTSECT_LD})
                set(_bootsect_objcopy ${RC95LDR_MSVC_BOOTSECT_OBJCOPY})
                set(_bootsect_enabled TRUE)
                if(_bootsect_machine MATCHES "mingw")
                    set(_bootsect_pe TRUE)
                endif()
            endif()
        endif()
        if(NOT _bootsect_enabled)
            message(FATAL_ERROR "RC95LDR: x86 MSVC media requires GNU boot-sector tools. Install MSYS2 UCRT64 GCC and binutils, or set RC95LDR_MSVC_BOOTSECT_{GCC,LD,OBJCOPY} to matching x86 GNU tools. Refusing to generate media without installable BIOS boot sectors.")
        endif()
    else()
        set(_bootsect_cc ${CMAKE_ASM_COMPILER})
        set(_bootsect_ld ${CMAKE_LINKER})
        set(_bootsect_objcopy ${CMAKE_OBJCOPY})
        # Clang's Windows GNU target does not necessarily set MINGW.
        # The assembly tool is GCC for both toolchains, not Clang IAS.
        execute_process(COMMAND ${_bootsect_cc} -dumpmachine
            RESULT_VARIABLE _bootsect_probe OUTPUT_VARIABLE _bootsect_machine
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT _bootsect_probe EQUAL 0)
            message(FATAL_ERROR "RC95LDR: failed to identify GNU boot-sector assembler target")
        endif()
        if(_bootsect_machine MATCHES "mingw")
            set(_bootsect_pe TRUE)
        else()
            set(_bootsect_pe FALSE)
        endif()
        set(_bootsect_enabled TRUE)
    endif()
endif()

if(_bootsect_enabled)
    # Keep the three parallel lists separate: semicolons are CMake list
    # separators, so storing "name;base;size" in one list loses tuple grouping.
    set(_bootsect_names
        regular_mbr
        veneer_mbr
        hybrid_mbr
        etfsmbr
        fat16_mbr
        fat_mbr
        ntfs_mbr
        btrfs_mbr
        veneer_vnr1)
    set(_bootsect_bases
        0600
        0600
        0600
        0600
        7c00
        7c00
        0600
        0600
        0000)
    set(_bootsect_sizes
        512
        512
        512
        2048
        512
        512
        4096
        6144
        512)

    list(LENGTH _bootsect_names _bootsect_count)
    math(EXPR _bootsect_last "${_bootsect_count} - 1")
    set(RC95LDR_BOOTSECT_BINARIES)
    foreach(_index RANGE 0 ${_bootsect_last})
        list(GET _bootsect_names ${_index} _name)
        list(GET _bootsect_bases ${_index} _base)
        list(GET _bootsect_sizes ${_index} _size)
        set(_source ${CMAKE_CURRENT_SOURCE_DIR}/${_name}.S)
        set(_obj ${CMAKE_CURRENT_BINARY_DIR}/${_name}.o)
        set(_linked ${CMAKE_CURRENT_BINARY_DIR}/${_name}.exe)
        set(_bin ${CMAKE_CURRENT_BINARY_DIR}/${_name}.bin)
        if(_name STREQUAL "veneer_vnr1")
            add_custom_command(
                OUTPUT ${_bin}
                COMMAND ${_bootsect_cc} -m32 -x assembler-with-cpp -c
                        ${_source} -o ${_obj}
                COMMAND ${_bootsect_objcopy} -O binary -j .text ${_obj} ${_bin}
                COMMAND ${CMAKE_COMMAND} -DFILE=${_bin} -DSIZE=${_size}
                        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                DEPENDS ${_source} ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                VERBATIM)
        else()
            if(_bootsect_pe)
                # Older RosBE PE linkers lack --disable-reloc-section.
                # Only the statically linked .text is extracted, so any PE
                # base relocation section is irrelevant to the raw image.
                add_custom_command(
                    OUTPUT ${_bin}
                    COMMAND ${_bootsect_cc} -m32 -x assembler-with-cpp -c
                            ${_source} -o ${_obj}
                    COMMAND ${_bootsect_ld} -m i386pe --image-base=0
                            -T ${CMAKE_CURRENT_SOURCE_DIR}/flat_binary.ld
                            --section-start=.text=0x${_base} -e 0
                            -o ${_linked} ${_obj}
                    COMMAND ${_bootsect_objcopy} -O binary --only-section=.text
                            ${_linked} ${_bin}
                    COMMAND ${CMAKE_COMMAND} -DFILE=${_bin} -DSIZE=${_size}
                            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                    DEPENDS ${_source}
                            ${CMAKE_CURRENT_SOURCE_DIR}/flat_binary.ld
                            ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                    VERBATIM)
            else()
                add_custom_command(
                    OUTPUT ${_bin}
                    COMMAND ${_bootsect_cc} -m32 -x assembler-with-cpp -c
                            ${_source} -o ${_obj}
                    COMMAND ${_bootsect_ld} -m elf_i386 -e 0 -Ttext 0x${_base}
                            --oformat binary -o ${_bin} ${_obj}
                    COMMAND ${CMAKE_COMMAND} -DFILE=${_bin} -DSIZE=${_size}
                            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                    DEPENDS ${_source} ${CMAKE_CURRENT_SOURCE_DIR}/check_size.cmake
                    VERBATIM)
            endif()
        endif()
        list(APPEND RC95LDR_BOOTSECT_BINARIES ${_bin})
    endforeach()
    add_custom_target(rc95ldr_bootsect ALL DEPENDS ${RC95LDR_BOOTSECT_BINARIES})
    add_custom_target(rc95ldr_veneer_bios_image
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/veneer_vnr1.bin)
    # ISO hybrid post-processing consumes the native RC95LDR MBR template,
    # not a legacy ReactOS/FreeLoader bootsector.
    add_custom_target(rc95ldr_bios_hybrid_image
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/hybrid_mbr.bin)
endif()
