/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validated i386 RC95 kernel transfer
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */

.intel_syntax noprefix
.code32
#ifdef _WIN32
#define CNAME(x) _##x
#else
#define CNAME(x) x
#endif

.equ I386_FRAME_EAX,       0x00
.equ I386_FRAME_EBX,       0x04
.equ I386_FRAME_ECX,       0x08
.equ I386_FRAME_EDX,       0x0c
.equ I386_FRAME_ESI,       0x10
.equ I386_FRAME_EDI,       0x14
.equ I386_FRAME_EBP,       0x18
.equ I386_FRAME_EIP,       0x1c
.equ I386_FRAME_ESP,       0x20
.equ I386_FRAME_EFLAGS,    0x24
.equ I386_FRAME_SS,        0x2a
.equ I386_FRAME_DS,        0x2c
.equ I386_FRAME_ES,        0x2e
.equ I386_FRAME_FS,        0x30
.equ I386_FRAME_GS,        0x32
.equ I386_PAGING_PAE,      2

.global CNAME(Rc95LdrI386TransferValidated)
CNAME(Rc95LdrI386TransferValidated):
    cli
    cld
    mov ebp, [esp + 4]
    mov esi, [esp + 8]
    mov edi, [esp + 12]
    mov ebx, [esp + 16] /* retained boot descriptor workspace */

    cmp edi, I386_PAGING_PAE
    jne .Li386_transfer_prepare_cr4
    mov ecx, 0xc0000080
    rdmsr
    or eax, 0x800 /* EFER.NXE before any PAE walk */
    wrmsr
.Li386_transfer_prepare_cr4:
    mov eax, cr4
    and eax, 0xffffff7f /* clear PGE before installing the new root */
    cmp edi, I386_PAGING_PAE
    jne .Li386_transfer_non_pae
    or eax, 0x20
    jmp .Li386_transfer_set_cr4
.Li386_transfer_non_pae:
    and eax, 0xffffffdf
.Li386_transfer_set_cr4:
    mov cr4, eax
    mov cr3, esi
    mov eax, cr0
    or eax, 0x80010000
    mov cr0, eax

    /* Cached CS/SS remain flat while the new tables become accessible. */
    lgdt [ebx]
    lidt [ebx + 6]
    mov ax, 0x28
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
    push OFFSET FLAT:CNAME(Rc95LdrI386TransferHalt)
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

.global CNAME(Rc95LdrI386TransferHalt)
CNAME(Rc95LdrI386TransferHalt):
.Li386_transfer_halt_loop:
    cli
    hlt
    jmp .Li386_transfer_halt_loop

.global CNAME(Rc95LdrI386TransferEnd)
CNAME(Rc95LdrI386TransferEnd):

