/*
 * PROJECT:    RC95-OS RC95LDR BIOS boot sector
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    VNR1 BIOS shim: validate the active Btrfs superblock
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * Raw image ABI:
 *   +0 dword "VNR1", +4 word entry offset.
 *   Entry: DL = BIOS drive, EAX = partition start LBA, DS = ES = 0.
 *   Returns with CF clear for a supported Btrfs volume, set otherwise.
 * The same image is used from veneer_mbr and the Btrfs VBR. It performs a
 * read-only preflight; the VBR and RC95LDR provide the filesystem reader.
 * Reads the full 4 KiB primary superblock at 0000:2600, outside the
 * relocated boot sectors, loader payload and boot stack.
 */
.intel_syntax noprefix
.section .text
.code16

Vnr1Base:
.long 0x31524e56
.word Vnr1Entry - Vnr1Base

Vnr1Entry:
    pushad
    push ds
    push es
    mov BYTE PTR cs:[Result - Vnr1Base], 1
    mov BYTE PTR cs:[BootDrive - Vnr1Base], dl
    mov DWORD PTR cs:[PartitionLba - Vnr1Base], eax

    add eax, 135
    jc .Lreturn
    mov ah, 0x41
    mov bx, 0x55aa
    int 0x13
    jc .Lreturn
    cmp bx, 0xaa55
    jne .Lreturn
    test cl, 1
    jz .Lreturn

    mov eax, DWORD PTR cs:[PartitionLba - Vnr1Base]
    add eax, 128
    jc .Lreturn
    mov DWORD PTR cs:[DiskAddressPacket - Vnr1Base + 8], eax
    mov WORD PTR cs:[DiskAddressPacket - Vnr1Base + 2], 8
    mov ax, cs
    mov ds, ax
    mov si, DiskAddressPacket - Vnr1Base
    mov dl, BYTE PTR cs:[BootDrive - Vnr1Base]
    mov ah, 0x42
    int 0x13
    jc .Lreturn

    xor ax, ax
    mov es, ax
    cmp DWORD PTR es:[0x2640], 0x5248425f
    jne .Lreturn
    cmp DWORD PTR es:[0x2644], 0x4d5f5366
    jne .Lreturn
    cmp DWORD PTR es:[0x2630], 0x00010000
    jne .Lreturn
    cmp DWORD PTR es:[0x2634], 0
    jne .Lreturn
    cmp DWORD PTR es:[0x2688], 1
    jne .Lreturn
    cmp DWORD PTR es:[0x268C], 0
    jne .Lreturn
    mov eax, DWORD PTR es:[0x2694]
    cmp eax, 4096
    jb .Lreturn
    cmp eax, 16384
    ja .Lreturn
    lea ecx, [eax - 1]
    test eax, ecx
    jnz .Lreturn

    /* Reject unsupported checksum types and incompatible tree layouts. */
    cmp WORD PTR es:[0x26C4], 0
    jne .Lreturn
    mov eax, DWORD PTR es:[0x26BC]
    and eax, 0xfffffebf
    jnz .Lreturn
    cmp DWORD PTR es:[0x26C0], 0
    jne .Lreturn
    /* Full superblock CRC32C, same contract as the native VENEER parser. */
    mov si, 0x2620
    mov cx, 4064
    mov eax, 0xffffffff
.Lcrcbyte:
    xor al, BYTE PTR es:[si]
    inc si
    mov dl, 8
.Lcrcbit:
    shr eax, 1
    jnc .Lcrcnext
    xor eax, 0x82f63b78
.Lcrcnext:
    dec dl
    jnz .Lcrcbit
    loop .Lcrcbyte
    not eax
    cmp eax, DWORD PTR es:[0x2600]
    jne .Lreturn

    mov BYTE PTR cs:[Result - Vnr1Base], 0

.Lreturn:
    pop es
    pop ds
    popad
    cmp BYTE PTR cs:[Result - Vnr1Base], 0
    jne .Lfailure
    clc
    retf
.Lfailure:
    stc
    retf

BootDrive:
    .byte 0
Result:
    .byte 1
PartitionLba:
    .long 0
DiskAddressPacket:
    .byte 0x10, 0
    .word 8
    .word 0x2600, 0
    .long 0
    .long 0

.org 0x1fe
    .byte 0x55, 0xaa
