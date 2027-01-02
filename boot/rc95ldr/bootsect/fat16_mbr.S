/*
 * PROJECT:    RC95-OS RC95LDR BIOS boot sector
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    FAT16 volume boot record: load /RC95LDR.SYS and start it
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * The formatter owns bytes 0x03..0x59 (OEM/BPB/EBPB). The installer must
 * preserve those bytes and write the remaining boot code/signature.
 * Contract: 512- or 4096-byte logical sectors, INT 13h EDD, FAT16 fixed root directory and
 * 16-bit FAT entries. Loads the file at physical 0x8000 and enters at 0000:8000.
 * DL is preserved as the BIOS drive. Invalid geometry, read failures,
 * missing loader, and invalid cluster chains halt rather than chain-loading.
 */
.intel_syntax noprefix
.text
.code16
.set B,0x7c00
.set ROOT,0x5000
.set VAR,0x7a00
.set DRIVE,VAR
.set FAT,VAR+4
.set DATA,VAR+8
.set CUR,VAR+12
.set LEFT,VAR+16
.global Rc95LdrFat16Mbr
Rc95LdrFat16Mbr:
    .byte 0xeb,0x58,0x90
    .fill 0x5a-3,1,0
Start:
    xor ax,ax
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov sp,0x7000
    sti
    cld
    mov [DRIVE],dl
    mov ax,[B+0x0b]
    cmp ax,512
    je 1f
    cmp ax,4096
    jne .EarlyFail
1:
    cmp word ptr [B+0x16],0
    je .EarlyFail
    cmp byte ptr [B+0x0d],0
    je .EarlyFail
    jmp .Geometry
.EarlyFail:
    jmp Fail
.Geometry:
    movzx eax,word ptr [B+0x0e]
    add eax,dword ptr [B+0x1c]
    mov [FAT],eax
    movzx ecx,byte ptr [B+0x10]
    /* FAT size is a word; the adjacent word is sectors per track. */
    movzx edx,word ptr [B+0x16]
    imul ecx,edx
    add eax,ecx
    mov [CUR],eax
    movzx eax,word ptr [B+0x11]
    shl eax,5
    call RoundSectors
    mov [LEFT],ax
    add eax,[CUR]
    mov [DATA],eax
    /* Search the fixed-size FAT16 root directory. */
.RootSector:
    mov eax,[CUR]
    mov bx,ROOT
    call ReadSector
    mov si,ROOT
    mov bp,[B+0x0b]
    shr bp,5
.Entry:
    cmp byte ptr [si],0
    je NotFound
    cmp byte ptr [si],0xe5
    je .Next
    test byte ptr [si+11],0x18
    jnz .Next
    push si
    mov di,offset FileName
    mov cx,11
    repe cmpsb
    pop si
    je .Found
.Next:
    add si,32
    dec bp
    jnz .Entry
    inc dword ptr [CUR]
    dec word ptr [LEFT]
    jnz .RootSector
    jmp NotFound
.Found:
    mov eax,dword ptr [si+28]
    test eax,eax
    jz Bad
    cmp eax,0x97000
    ja Bad
    call RoundSectors
    mov [LEFT],ax
    /* Replace the entire register, not the low word of the file size. */
    movzx eax,word ptr [si+26]
    cmp ax,2
    jb Bad
    mov [CUR],eax
    mov ax,0x0800
    mov es,ax
.Load:
    mov eax,[CUR]
    sub eax,2
    movzx ecx,byte ptr [B+0x0d]
    mul ecx
    add eax,[DATA]
.ClusterSector:
    push cx
    push eax
    xor bx,bx
    call ReadSector
    mov ax,es
    mov dx,[B+0x0b]
    shr dx,4
    add ax,dx
    mov es,ax
    pop eax
    pop cx
    inc eax
    dec word ptr [LEFT]
    jz .Done
    loop .ClusterSector
    mov eax,[CUR]
    shl eax,1
    movzx ecx,word ptr [B+0x0b]
    xor edx,edx
    div ecx
    push dx
    add eax,[FAT]
    push es
    xor dx,dx
    mov es,dx
    mov bx,ROOT
    call ReadSector
    pop es
    pop bx
    mov ax,word ptr [ROOT+bx]
    cmp ax,0xfff0
    jae Bad
    cmp ax,2
    jb Bad
    mov [CUR],ax
    jmp .Load
.Done:
    xor ax,ax
    mov es,ax
    mov dl,[DRIVE]
    .byte 0xea
    .word 0x8000
    .word 0
/* EAX = nonzero byte count -> rounded logical sector count. */
RoundSectors:
    movzx ecx,word ptr [B+0x0b]
    lea eax,[eax+ecx-1]
    xor edx,edx
    div ecx
    ret
/* EAX = absolute LBA, ES:BX = logical-sector destination. */
ReadSector:
    push 0
    push 0
    push eax
    push es
    push bx
    push 1
    push 0x10
    mov si,sp
    mov dl,[DRIVE]
    mov ah,0x42
    int 0x13
    jc Fail
    add sp,16
    ret
NotFound:
Bad:
Fail:
.Halt:
    cli
    hlt
    jmp .Halt
FileName: .ascii "RC95LDR SYS"
.org 0x1fe
.byte 0x55,0xaa
