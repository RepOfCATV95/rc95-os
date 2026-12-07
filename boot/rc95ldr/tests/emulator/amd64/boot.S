/*
 * Freestanding long-mode harness for the RC95LDR AMD64 BIOS bridge.
 *
 * qemu loads this flat image through the Multiboot a.out kludge at 1 MiB and
 * enters it in 32-bit protected mode with SeaBIOS already initialised, so the
 * real-mode IVT/BDA/PIC state a BIOS call needs is present. The stub builds
 * identity page tables (4 KiB pages for the first 2 MiB so individual
 * workspace pages can be marked NX), enables NXE/SSE, enters long mode and
 * calls harness_main().
 */
.intel_syntax noprefix
.set MB_MAGIC,  0x1BADB002
.set MB_FLAGS,  0x00010003
.set LOAD_ADDR, 0x100000

.section .text
.code32
.global _start
_start:
    jmp _start32
    .balign 4
mb_header:
    .long MB_MAGIC
    .long MB_FLAGS
    .long -(MB_MAGIC + MB_FLAGS)
    .long mb_header            /* header_addr (kludge: header is at load_addr + offset) */
    .long LOAD_ADDR            /* load_addr */
    .long _edata               /* load_end_addr */
    .long _end                 /* bss_end_addr */
    .long _start32             /* entry_addr */

_start32:
    cli
    mov esp, offset stack_top
    cld

    /* Zero the four paging pages (do not rely on the loader zeroing .bss). */
    mov edi, offset pml4
    xor eax, eax
    mov ecx, (4 * 4096) / 4
    rep stosd

    /* PT: identity 4 KiB pages for [0, 2 MiB), present+writable. */
    mov edi, offset pt
    xor ecx, ecx
1:  mov eax, ecx
    shl eax, 12
    or eax, 3
    mov [edi + ecx * 8], eax
    inc ecx
    cmp ecx, 512
    jb 1b

    /* PD[0] -> PT; PD[1..7] = 2 MiB pages (harness image/stack live < 16 MiB). */
    mov eax, offset pt
    or eax, 3
    mov [pd], eax
    mov ecx, 1
2:  mov eax, ecx
    shl eax, 21
    or eax, 0x83
    mov [pd + ecx * 8], eax
    inc ecx
    cmp ecx, 8
    jb 2b

    mov eax, offset pd
    or eax, 3
    mov [pdpt], eax
    mov eax, offset pdpt
    or eax, 3
    mov [pml4], eax

    mov eax, cr4
    or eax, 0x00000620          /* PAE | OSFXSR | OSXMMEXCPT */
    mov cr4, eax
    mov eax, offset pml4
    mov cr3, eax
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x00000D01          /* SCE | LME | NXE */
    wrmsr
    mov eax, cr0
    and eax, 0x9FFFFFFB         /* clear CD, NW, EM */
    or eax, 0x80010023          /* PG | WP | NE | MP | PE */
    mov cr0, eax

    lgdt [gdt_ptr]
    .byte 0xEA                  /* ljmp $8, $long_entry */
    .long long_entry
    .word 0x08

.code64
long_entry:
    mov eax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov rsp, offset stack_top
    xor ebp, ebp
    call harness_main
.Lhalt:
    cli
    hlt
    jmp .Lhalt

.balign 8
gdt:
    .quad 0
    .quad 0x00AF9A000000FFFF    /* 0x08 64-bit code */
    .quad 0x00CF92000000FFFF    /* 0x10 data */
gdt_ptr:
    .word gdt_ptr - gdt - 1
    .long gdt

.section .bss
.balign 4096
.global pml4, pdpt, pd, pt
pml4:  .skip 4096
pdpt:  .skip 4096
pd:    .skip 4096
pt:    .skip 4096
.balign 16
    .skip 32768
stack_top:
