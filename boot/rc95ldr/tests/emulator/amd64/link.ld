ENTRY(_start)
SECTIONS
{
    . = 0x100000;
    .text : { *(.text .text.*) *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    _edata = .;
    .bss  : { *(.bss .bss.*) *(COMMON) }
    _end = .;
    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
