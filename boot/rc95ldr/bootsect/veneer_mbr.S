/*
 * PROJECT:    RC95-OS RC95LDR BIOS boot sector
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    VENEER MBR: load VENEER.EXE, run it, then start the active VBR
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * An MBR cannot parse a filesystem, so VENEER.EXE is stored as a raw run of
 * sectors in the post-MBR gap. The installer patches the 8-byte block at 0x1B0:
 *     +0 dword  VeneerLba      first sector of the image (default 1)
 *     +4 word   VeneerSectors  image length in sectors (exactly 1 for VNR1, 0 = absent)
 *     +6 word   reserved
 *
 * VENEER.EXE image contract (flat, 16-bit real mode):
 *     +0 dword  signature 'VNR1' (0x31524E56)
 *     +4 word   entry offset within the image (< image size)
 *   Loaded at 1000:0000. Entered by FAR CALL with DL = boot drive,
 *   EAX = active partition start LBA, DS = ES = 0. It must preserve
 *   0000:0600..0000:07FF (the relocated MBR) and return with RETF, CF clear
 *   on success. CF set = fatal.
 *
 * After it returns, this MBR finds the active partition and starts its VBR with
 * DL = boot drive, DS:SI -> partition entry, as regular_mbr.S does.
 * Errors print "E<code>" and halt: A no active partition, B bad boot flag,
 * C disk read error, D VBR lacks 55AA, E no INT13 ext, F VENEER absent,
 * G VENEER header invalid, H VENEER returned failure.
 * Link at 0x0600, flat binary, 512 bytes. EDD is mandatory here (no CHS path).
 */
.intel_syntax noprefix
.text
.code16

.set RELOC_ADDR, 0x0600
.set LOAD_ADDR,  0x7c00
.set VENEER_SEG, 0x1000

.global Rc95LdrVeneerMbr
Rc95LdrVeneerMbr:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, LOAD_ADDR
    sti
    cld
    mov si, LOAD_ADDR
    mov di, RELOC_ADDR
    mov cx, 256
    rep movsw
    .byte 0xea                      /* jmp far 0000:Relocated */
    .word Relocated
    .word 0

Relocated:
    mov BYTE PTR [BootDrive], dl

    /* Find the active partition before calling VENEER; EAX is its start LBA. */
    mov si, OFFSET FLAT:PartitionTable
    mov cx, 4
    xor bx, bx
.Lscan:
    mov al, BYTE PTR [si]
    test al, al
    jz .Lnext
    cmp al, 0x80
    jne .Linvalid
    test bx, bx
    jnz .Linvalid
    /* Reject an empty/extended/protective entry instead of booting its metadata. */
    mov al, BYTE PTR [si + 4]
    test al, al
    jz .Linvalid
    cmp al, 0x05
    je .Linvalid
    cmp al, 0x0f
    je .Linvalid
    cmp al, 0x85
    je .Linvalid
    cmp al, 0xee
    je .Linvalid
    mov eax, DWORD PTR [si + 8]
    test eax, eax
    jz .Linvalid
    mov edx, DWORD PTR [si + 12]
    test edx, edx
    jz .Linvalid
    dec edx
    add eax, edx
    jc .Linvalid
    mov bx, si
.Lnext:
    add si, 16
    loop .Lscan
    test bx, bx
    jz .Lnoactive
    mov si, bx
    jmp .Lfound
.Lnoactive:
    mov al, 'A'
    jmp Fail
.Linvalid:
    mov al, 'B'
    jmp Fail
.Lfound:
    mov WORD PTR [ActiveEntry], si
    mov eax, DWORD PTR [si + 8]
    mov DWORD PTR [PartitionLba], eax

    /* EDD is required to read the VENEER image. */
    mov dl, BYTE PTR [BootDrive]
    mov ah, 0x41
    mov bx, 0x55aa
    push bp
    push ds
    push es
    int 0x13
    pop es
    pop ds
    pop bp
    jc .Lnoedd
    cmp bx, 0xaa55
    jne .Lnoedd
    test cl, 1
    jz .Lnoedd

    mov ax, WORD PTR [VeneerSectors]
    cmp ax, 1
    jne .Lnoveneer
    cmp DWORD PTR [VeneerLba], 1
    jne .Lnoveneer
    /* Fixed one-sector VNR1 contract: no relocation-loop arithmetic. */
    push 0
    push 0
    push DWORD PTR [VeneerLba]
    push VENEER_SEG
    push 0
    push 1
    push 0x10
    mov si, sp
    mov ah, 0x42
    mov dl, BYTE PTR [BootDrive]
    push bp
    push ds
    push es
    int 0x13
    pop es
    pop ds
    pop bp
    jc .Lioerr
    add sp, 16

    /* Validate the image header, then far-call it. */
    mov ax, VENEER_SEG
    mov es, ax
    cmp DWORD PTR es:[0], 0x31524e56
    jne .Lbadveneer
    mov ax, WORD PTR es:[4]
    cmp WORD PTR es:[510], 0xaa55
    jne .Lbadveneer
    cmp ax, 6
    jb .Lbadveneer
    cmp ax, 510
    jae .Lbadveneer
    mov WORD PTR [VeneerEntry], ax
    xor ax, ax
    mov es, ax
    mov dl, BYTE PTR [BootDrive]
    mov eax, DWORD PTR [PartitionLba]
    .byte 0xff, 0x1e                 /* call far m16:16 */
    .word VeneerEntry
    jc .Lveneerfail
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, LOAD_ADDR
    sti

    /* EDD was verified before VENEER; the VBR read has no CHS fallback. */
    mov bp, WORD PTR [ActiveEntry]
    /* EDD read of one sector. DAP is built on the stack. */
    push 0
    push 0
    push DWORD PTR [bp + 8]          /* start LBA (low 32 bits) */
    push 0                           /* buffer segment */
    push LOAD_ADDR                   /* buffer offset */
    push 1                           /* sector count */
    push 0x10                        /* DAP size */
    mov si, sp
    mov ah, 0x42
    mov dl, BYTE PTR [BootDrive]
    push bp
    push ds
    push es
    int 0x13
    pop es
    pop ds
    pop bp
    jc .Lioerr
    add sp, 16

.Lcheck:
    cmp WORD PTR [LOAD_ADDR + 510], 0xaa55
    jne .Lnoos
    mov dl, BYTE PTR [BootDrive]
    mov si, bp
    .byte 0xea                      /* jmp far 0000:7C00 */
    .word LOAD_ADDR
    .word 0

.Lioerr:
    mov al, 'C'
    jmp Fail
.Lnoedd:
    mov al, 'E'
    jmp Fail
.Lnoveneer:
    mov al, 'F'
    jmp Fail
.Lbadveneer:
    mov al, 'G'
    jmp Fail
.Lveneerfail:
    mov al, 'H'
    jmp Fail
.Lnoos:
    mov al, 'D'

Fail:                               /* AL = error code, prints "E<code>" */
    mov cl, al
    mov al, 'E'
    mov ah, 0x0e
    xor bx, bx
    int 0x10
    mov al, cl
    mov ah, 0x0e
    int 0x10
.Lhalt:
    cli
    hlt
    jmp .Lhalt

BootDrive:   .byte 0
ActiveEntry: .word 0
PartitionLba: .long 0
VeneerEntry: .word 0, VENEER_SEG

.org 0x1b0
VeneerLba:       .long 1
VeneerSectors:   .word 0
                 .word 0
DiskSignature:   .long 0
                 .word 0
PartitionTable:  .fill 64, 1, 0
.org 0x1fe
    .byte 0x55, 0xaa
