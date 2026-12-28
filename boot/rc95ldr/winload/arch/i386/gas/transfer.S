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
.equ I386_FRAME_CS,        0x28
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

    /* Leave the temporary BIOS stack now. Both aliases of the retained
       stack and the physical descriptor workspace were validated in C. */
    lidt [ebx + 0x886]
    lgdt [ebx + 0x880]
    mov esp, [ebp + I386_FRAME_ESP]
    sub esp, 0x80000000
    xor eax, eax
    lldt ax
    mov dr7, eax

    cmp edi, I386_PAGING_PAE
    jne .Li386_transfer_prepare_cr4
    mov ecx, 0xc0000080
    rdmsr
    or eax, 0x800 /* EFER.NXE before any PAE walk */
    wrmsr
.Li386_transfer_prepare_cr4:
    mov eax, cr4
    and eax, 0xffffff6f /* clear PGE and PSE before installing the new root */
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

    /* The identity emergency IDT remains valid across CR0.PG. Now
       retire the physical pseudo-descriptors in favor of kernel VAs. */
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
    /* NTAPI entry: [ESP] is the return sentinel, [ESP+4] is the
       loader block. Align the synthetic call site to 16 bytes for GCC,
       while retaining the same stdcall layout for MSVC. Far return
       refreshes the CS descriptor cache from the kernel GDT. */
    sub esp, 12
    push dword ptr [ebp + I386_FRAME_EAX]
    /* The emergency IDT supplies the position-independent return sentinel. */
    movzx eax, word ptr [ebx + 0x80]
    movzx ecx, word ptr [ebx + 0x86]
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

.global CNAME(Rc95LdrI386TransferHalt)
CNAME(Rc95LdrI386TransferHalt):
.Li386_transfer_halt_loop:
    cli
    hlt
    jmp .Li386_transfer_halt_loop

.global CNAME(Rc95LdrI386TransferEnd)
CNAME(Rc95LdrI386TransferEnd):

/* UEFI may arrive with paging enabled and arbitrary flat selectors.
   This original, identity-mapped firmware code runs only before CR3
   changes. The copied transfer body is executable once PG is cleared. */
.global CNAME(Rc95LdrI386UefiEnter)
CNAME(Rc95LdrI386UefiEnter):
    cli
    cld
    mov ebp, [esp + 4]
    mov esi, [esp + 8]
    mov edi, [esp + 12]
    mov ebx, [esp + 16]
    mov edx, [esp + 20]
    lgdt [ebx + 0x880]
    push 0x08
    push OFFSET FLAT:.Li386_uefi_flat
    retf
.Li386_uefi_flat:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov esp, [ebp + I386_FRAME_ESP]
    sub esp, 0x80000000
    /* Set up the cdecl frame on the retained physical stack. */
    push ebx
    push edi
    push esi
    push ebp
    push 0
    mov eax, cr0
    and eax, 0x7fffffff
    mov cr0, eax
    /* Install the physical IDT only when its copied halt target can execute. */
    lidt [ebx + 0x886]
    jmp edx

