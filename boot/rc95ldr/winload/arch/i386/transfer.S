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

    cmp edi, I386_PAGING_PAE
    jne I386TransferPrepareCr4
    mov ecx, HEX(c0000080)
    rdmsr
    or eax, HEX(800) /* EFER.NXE before any PAE walk */
    wrmsr
I386TransferPrepareCr4:
    mov eax, cr4
    and eax, HEX(ffffff7f) /* clear PGE before installing the new root */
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

    /* Cached CS/SS remain flat while the new tables become accessible. */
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
    /* NTAPI KiSystemStartup(LoaderBlock): a real stack argument and a
       non-returning sentinel, in addition to the RC95 EAX convention. */
    push dword ptr [ebp + I386_FRAME_EAX]
    push OFFSET _Rc95LdrI386TransferHalt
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
    ret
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
END
