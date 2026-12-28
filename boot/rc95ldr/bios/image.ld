/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Link map of the flat protected-mode rc95ldr.sys payload
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * The whole payload is one output section, linked at the physical address the
 * B95I manifest loads it to (RC95LDR_BIOS_IMAGE_LOAD, passed with --defsym).
 * Code, read-only data, data and zero-initialized data all live in it, and
 * zero-initialized data is emitted as real bytes, because the Stage-1 loader
 * copies and CRCs only what the flat file holds and the startup descriptor,
 * provider and stack must be inside that range.
 *
 * Order and alignment:
 *   .b95st   RC95LDR_BIOS_STARTUP descriptor     (first page)
 *   .b95pv   platform provider + provider state  (next page)
 *   .b95sk   protected-mode stack                (next page)
 *   code and data
 * The segment length is padded to a whole page (B95I requirement).
 *
 * rc95ldr.sys is entered at Rc95LdrBiosStage1Main with no C runtime, so there
 * is no start-up code, no relocation and no import table to keep.
 */

SECTIONS
{
    . = RC95LDR_BIOS_IMAGE_LOAD;

    .b95 : ALIGN(0x1000)
    {
        KEEP(*(.b95st))
        . = ALIGN(0x1000);
        KEEP(*(.b95pv))
        . = ALIGN(0x1000);
        KEEP(*(.b95sk))
        . = ALIGN(0x1000);

        /* PE/COFF uses $-suffixed COMDAT subsections for per-function
         * and per-object storage; ELF uses dot suffixes. Neither may be
         * orphaned outside the only section extracted into rc95ldr.sys. */
        *(.text .text.* .text$* .gnu.linkonce.t.* .stub)
        . = ALIGN(16);
        *(.rdata .rdata.* .rdata$* .rodata .rodata.* .gnu.linkonce.r.*)
        *(.pdata .pdata.* .pdata$* .xdata .xdata.* .xdata$*)
        . = ALIGN(16);
        *(.data .data.* .data$* .gnu.linkonce.d.*)
        . = ALIGN(16);
        *(.bss .bss.* .bss$* .gnu.linkonce.b.* COMMON)
        . = ALIGN(0x1000);
    }

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame.*)
        *(.debug*)
        *(.rossym)
    }
}

/* B95I segments are page aligned and the manifest holds at most 16 of them;
 * keep the single segment comfortably below the 4 GiB address space and the
 * Stage-1 EDD transfer limits. */
ASSERT(RC95LDR_BIOS_IMAGE_LOAD >= 0x100000, "rc95ldr.sys must load at or above 1 MiB")
ASSERT((RC95LDR_BIOS_IMAGE_LOAD & 0xfff) == 0, "rc95ldr.sys load address must be page aligned")
ASSERT(SIZEOF(.b95) > 0x7000, "rc95ldr.sys lost its startup, provider or stack storage")
ASSERT(SIZEOF(.b95) <= 0x1000000, "rc95ldr.sys exceeds 16 MiB")

ASSERT(ADDR(.b95) == RC95LDR_BIOS_IMAGE_LOAD, "rc95ldr.sys moved away from its manifest address")
