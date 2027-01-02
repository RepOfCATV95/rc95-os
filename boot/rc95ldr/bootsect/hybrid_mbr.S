/*
 * PROJECT:     RC95-OS RC95LDR ISO-hybrid MBR
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     BIOS hard-disk entry for ISO images patched by native-isohybrid
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * native-isohybrid requires a complete 512-byte MBR template. It patches the
 * El Torito boot-image LBA and partition metadata beginning at byte 432. The
 * El Torito image carries native Stage 0 and a B95S Stage 1 header.
 * The MBR passes the ISO RBA to Stage 1 via Stage 0 (EBP/EDI).
 *
 * Derived from the ReactOS/FreeLoader isombr implementation; retained here
 * as an RC95LDR-owned boot-sector build artifact.
 */
.intel_syntax noprefix
.text
.code16

.set HYBRID_SIGNATURE, 0x48353952 /* R95H */
.set BOOT_ADDR,        0x7c00
.set RELOC_ADDR,       0x0600
.set BOOT_LBA_PATCH,   RELOC_ADDR + 432
.set RESIDENT_SECTORS, 66 /* 512+512+32768 bytes; no 64 KiB crossing */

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
    mov BYTE PTR [BootDrive], dl
    /* Hybrid boot uses hard-disk EDD, not the El Torito CD protocol. */
    mov ah, 0x41
    mov bx, 0x55aa
    int 0x13
    pushf
    xor ax, ax
    mov ds, ax
    mov es, ax
    popf
    jc ReadError
    cmp bx, 0xaa55
    jne ReadError
    test cl, 1
    jz ReadError
    mov eax, DWORD PTR [BOOT_LBA_PATCH]
    test eax, 3
    jnz InvalidSignature
    test eax, eax
    jz InvalidSignature
    mov DWORD PTR [ReadPacket + 8], eax
    mov si, OFFSET FLAT:ReadPacket
    mov dl, BYTE PTR [BootDrive]
    mov ah, 0x42
    int 0x13
    pushf
    xor ax, ax
    mov ds, ax
    mov es, ax
    popf
    jc ReadError
    cmp WORD PTR [ReadPacket + 2], RESIDENT_SECTORS
    jne ReadError
    cmp WORD PTR [BOOT_ADDR + 510], 0xaa55
    jne InvalidSignature
    cmp DWORD PTR [BOOT_ADDR + 512], 0x53353942
    jne InvalidSignature

    mov ebp, HYBRID_SIGNATURE
    mov edi, DWORD PTR [BOOT_LBA_PATCH]
    shr edi, 2
    mov dl, BYTE PTR [BootDrive]
    .byte 0xea
    .word BOOT_ADDR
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

BootDrive:
    .byte 0
.balign 4
ReadPacket:
    .byte 16, 0
    .word RESIDENT_SECTORS
    .word BOOT_ADDR, 0
    .long 0, 0

/* Identifies the template to isohybrid and the BIOS ISO block adapter. */
.org 428
    .long HYBRID_SIGNATURE
.org 512
