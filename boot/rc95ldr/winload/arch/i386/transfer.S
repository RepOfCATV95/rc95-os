/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validated i386 RC95 kernel transfer
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */

#include <asm.inc>

#define I386_FRAME_EAX       HEX(00)
#define I386_FRAME_EBX       HEX(04)
#define I386_FRAME_ECX       HEX(08)
#define I386_FRAME_EDX       HEX(0c)
#define I386_FRAME_ESI       HEX(10)
#define I386_FRAME_EDI       HEX(14)
#define I386_FRAME_EBP       HEX(18)
#define I386_FRAME_EIP       HEX(1c)
#define I386_FRAME_ESP       HEX(20)
#define I386_FRAME_EFLAGS    HEX(24)
#define I386_FRAME_CS        HEX(28)
#define I386_FRAME_SS        HEX(2a)
#define I386_FRAME_DS        HEX(2c)
#define I386_FRAME_ES        HEX(2e)
#define I386_FRAME_FS        HEX(30)
#define I386_FRAME_GS        HEX(32)
#define I386_PAGING_PAE      2
#define CR0_PG_WP            HEX(80010000)
#define CR4_PAE              HEX(20)

.code32

PUBLIC _Rc95LdrI386TransferValidated
_Rc95LdrI386TransferValidated PROC
    cli
    cld
    mov ebp, [esp + 4]
    mov esi, [esp + 8]
    mov edi, [esp + 12]
    mov ebx, [esp + 16] /* retained boot descriptor workspace */

    /* Physical aliases are live before and after enabling paging. */
    lidt fword ptr [ebx + HEX(886)]
    lgdt fword ptr [ebx + HEX(880)]
    mov esp, [ebp + I386_FRAME_ESP]
    sub esp, HEX(80000000)
    xor eax, eax
    lldt ax
    mov dr7, eax

    cmp edi, I386_PAGING_PAE
    jne I386TransferPrepareCr4
    mov ecx, HEX(c0000080)
    rdmsr
    or eax, HEX(800) /* EFER.NXE before any PAE walk */
    wrmsr
I386TransferPrepareCr4:
    mov eax, cr4
    and eax, HEX(ffffff6f) /* clear PGE and PSE before installing the new root */
    cmp edi, I386_PAGING_PAE
    jne I386TransferNonPae
    or eax, CR4_PAE
    jmp I386TransferSetCr4
I386TransferNonPae:
    and eax, NOT CR4_PAE
I386TransferSetCr4:
    mov cr4, eax
    mov cr3, esi
    mov eax, cr0
    or eax, CR0_PG_WP
    mov cr0, eax

    /* Switch the identity emergency tables to their final kernel VAs. */
    lgdt fword ptr [ebx]
    lidt fword ptr [ebx + 6]
    mov ax, HEX(28)
    ltr ax

    mov ax, word ptr [ebp + I386_FRAME_DS]
    mov ds, ax
    mov ax, word ptr [ebp + I386_FRAME_ES]
    mov es, ax
    mov ax, word ptr [ebp + I386_FRAME_FS]
    mov fs, ax
    mov ax, word ptr [ebp + I386_FRAME_GS]
    mov gs, ax

    mov edx, [ebp + I386_FRAME_ESP]
    mov ax, word ptr [ebp + I386_FRAME_SS]
    mov ss, ax
    mov esp, edx
    /* Synthetic NTAPI call frame with 16-byte call-site alignment.
       Reload CS from the kernel GDT with a far return. */
    sub esp, 12
    push dword ptr [ebp + I386_FRAME_EAX]
    /* Fetch the relocated halt address from the physical emergency IDT. */
    movzx eax, word ptr [ebx + HEX(80)]
    movzx ecx, word ptr [ebx + HEX(86)]
    shl ecx, 16
    or eax, ecx
    push eax
    movzx eax, word ptr [ebp + I386_FRAME_CS]
    push eax
    push dword ptr [ebp + I386_FRAME_EIP]

    mov eax, [ebp + I386_FRAME_EFLAGS]
    push eax
    popfd
    mov eax, [ebp + I386_FRAME_EAX]
    mov ebx, [ebp + I386_FRAME_EBX]
    mov ecx, [ebp + I386_FRAME_ECX]
    mov edx, [ebp + I386_FRAME_EDX]
    mov esi, [ebp + I386_FRAME_ESI]
    mov edi, [ebp + I386_FRAME_EDI]
    mov ebp, [ebp + I386_FRAME_EBP]
    retf
_Rc95LdrI386TransferValidated ENDP

PUBLIC _Rc95LdrI386TransferHalt
_Rc95LdrI386TransferHalt PROC
I386TransferHaltLoop:
    cli
    hlt
    jmp I386TransferHaltLoop
_Rc95LdrI386TransferHalt ENDP

PUBLIC _Rc95LdrI386TransferEnd
_Rc95LdrI386TransferEnd LABEL BYTE

PUBLIC _Rc95LdrI386UefiEnter
_Rc95LdrI386UefiEnter PROC
    cli
    cld
    mov ebp, [esp + 4]
    mov esi, [esp + 8]
    mov edi, [esp + 12]
    mov ebx, [esp + 16]
    mov edx, [esp + 20]
    lgdt fword ptr [ebx + HEX(880)]
    push 8
    push OFFSET I386UefiFlat
    retf
I386UefiFlat:
    mov ax, HEX(10)
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov esp, [ebp + I386_FRAME_ESP]
    sub esp, HEX(80000000)
    push ebx
    push edi
    push esi
    push ebp
    push 0
    mov eax, cr0
    and eax, HEX(7fffffff)
    mov cr0, eax
    lidt fword ptr [ebx + HEX(886)]
    jmp edx
_Rc95LdrI386UefiEnter ENDP
END
