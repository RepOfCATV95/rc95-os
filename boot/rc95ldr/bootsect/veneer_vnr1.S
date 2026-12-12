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
 * The only sector read goes to 0000:7E00, which remains outside both loaders.
 */
.intel_syntax noprefix
.section .text
.code16

.long 0x31524e56
.word Vnr1Entry

Vnr1Entry:
    pushad
    push ds
    push es
    mov BYTE PTR cs:[Result], 1
    mov BYTE PTR cs:[BootDrive], dl
    mov DWORD PTR cs:[PartitionLba], eax

    mov ah, 0x41
    mov bx, 0x55aa
    int 0x13
    jc .Lreturn
    cmp bx, 0xaa55
    jne .Lreturn
    test cl, 1
    jz .Lreturn

    mov eax, DWORD PTR cs:[PartitionLba]
    add eax, 128
    jc .Lreturn
    mov DWORD PTR cs:[DiskAddressPacket + 8], eax
    mov WORD PTR cs:[DiskAddressPacket + 2], 1
    mov ax, cs
    mov ds, ax
    mov si, OFFSET FLAT:DiskAddressPacket
    mov dl, BYTE PTR cs:[BootDrive]
    mov ah, 0x42
    int 0x13
    jc .Lreturn

    xor ax, ax
    mov es, ax
    cmp DWORD PTR es:[0x7E40], 0x5248425f
    jne .Lreturn
    cmp DWORD PTR es:[0x7E44], 0x4d5f5366
    jne .Lreturn
    cmp DWORD PTR es:[0x7E30], 0x00010000
    jne .Lreturn
    cmp DWORD PTR es:[0x7E34], 0
    jne .Lreturn
    cmp DWORD PTR es:[0x7E88], 1
    jne .Lreturn
    cmp DWORD PTR es:[0x7E8C], 0
    jne .Lreturn
    mov eax, DWORD PTR es:[0x7E94]
    cmp eax, 4096
    jb .Lreturn
    cmp eax, 16384
    ja .Lreturn
    lea ecx, [eax - 1]
    test eax, ecx
    jnz .Lreturn

    mov BYTE PTR cs:[Result], 0

.Lreturn:
    pop es
    pop ds
    popad
    cmp BYTE PTR cs:[Result], 0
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
    .word 1
    .word 0x7E00, 0
    .long 0
    .long 0

.org 0x1fe
    .byte 0x55, 0xaa
