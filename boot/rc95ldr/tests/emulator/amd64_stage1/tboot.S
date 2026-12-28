/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Test boot sector: loads Stage 1 + B95I with INT 13h and jumps past the EDD loads
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
.intel_syntax noprefix
.code16
.global _start
_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    sti
    mov [0x7bf0], dl
    # Stage-1 image (LBA 2..6 -> CHS sector 3..7) to 0000:8000
    mov bx, 0x8000
    mov ax, 0x0200 + S1SECT
    mov cx, 0x0003
    xor dh, dh
    int 0x13
    jc bad
    # B95I manifest (LBA 7..8) to 0000:7000
    mov bx, 0x7000
    mov ax, 0x0202
    mov cx, MANSECT
    mov dl, [0x7bf0]
    xor dh, dh
    int 0x13
    jc bad
    mov dl, [0x7bf0]
    mov byte ptr [0x8000 + BOOTDRIVE_OFF], dl
    cli
    # A20 on (fast gate), as Stage 1 does before its payload reads
    in al, 0x92
    or al, 2
    and al, 0xfe
    out 0x92, al
    .byte 0xea
    .word TARGET
    .word 0
bad:
    mov ax, 0x0e21
    int 0x10
    hlt
.org 510
.word 0xaa55
