/*
 * PROJECT:     RC95-OS RC95LDR ISO-hybrid MBR
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     BIOS hard-disk entry for ISO images patched by native-isohybrid
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * native-isohybrid requires a complete 512-byte MBR template. It patches the
 * El Torito boot-image LBA and partition metadata beginning at byte 432. The
 * El Torito image must carry
 * the 0x7078C0FB marker at offset 64 and the entry point immediately after it.
 *
 * Derived from the ReactOS/FreeLoader isombr implementation; retained here
 * as an RC95LDR-owned boot-sector build artifact.
 */
.intel_syntax noprefix
.text
.code16

.set HYBRID_SIGNATURE, 0x7078c0fb
.set BOOT_ADDR,        0x7c00
.set RELOC_ADDR,       0x0600
.set BOOT_LBA_PATCH,   RELOC_ADDR + 432
.set HYBRID_MARKER,    BOOT_ADDR + 64
.set HYBRID_ENTRY,     HYBRID_MARKER + 4

.global Rc95LdrIsoHybridMbr
Rc95LdrIsoHybridMbr:
    /* Keep the first opcode compatible with BIOSes expecting this signature. */
    .byte 0x33, 0xc0                 /* xor ax, ax */
    cli
    mov ss, ax
    mov sp, BOOT_ADDR
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    sti

    cld
    mov cx, 128
    mov si, BOOT_ADDR
    mov di, OFFSET FLAT:Rc95LdrIsoHybridMbr
    rep movsd
    .byte 0xea
    .word Relocated
    .word 0

Relocated:
    /* Build an INT 13h extensions DAP for the four 512-byte El Torito sectors. */
    push 0
    push 0
    push DWORD PTR es:[BOOT_LBA_PATCH]
    push es
    push BOOT_ADDR
    push 4
    push 0x10
    mov ah, 0x42
    mov si, sp
    int 0x13
    jc ReadError
    add sp, 16

    xor ax, ax
    mov es, ax
    cmp DWORD PTR es:[HYBRID_MARKER], HYBRID_SIGNATURE
    jne InvalidSignature
    .byte 0xea
    .word HYBRID_ENTRY
    .word 0

ReadError:
    mov si, OFFSET FLAT:MsgReadError
    jmp PrintError

InvalidSignature:
    mov si, OFFSET FLAT:MsgInvalidSignature

PrintError:
    xor ax, ax
    mov ds, ax
    mov sp, BOOT_ADDR
NextCharacter:
    lodsb
    test al, al
    jz Halt
    mov ah, 0x0e
    xor bx, bx
    int 0x10
    jmp NextCharacter
Halt:
    cli
    hlt
    jmp Halt

MsgReadError:
    .asciz "RC95LDR ISO-MBR: read error"
MsgInvalidSignature:
    .asciz "RC95LDR ISO-MBR: invalid boot image"

.org 431
    .byte 0
.org 512
