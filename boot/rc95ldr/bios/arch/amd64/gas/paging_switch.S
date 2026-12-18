/*
 * Standalone non-returning paging switch image, copied below 4 GiB.
 * Caller must validate both page-table hierarchies, identity mapping
 * of this entire image and stack, and install a suitable GDT and fail-stop
 * exception environment. Interrupts and NMI must already be masked.
 * Entry: EDI = target root physical address (4 KiB aligned),
 * ESI = target CR4 (PAE set, PCIDE clear), RDX = low 32-bit continuation,
 * RCX = low identity-mapped stack top. Selectors: CODE32=8, CODE64=24.
 * Continuation receives no preserved ABI registers; RSP is the low stack.
 * This image is not a callable firmware service.
 */
.intel_syntax noprefix
.section .text
.code64
.global Rc95LdrPagingSwitchStart
.global Rc95LdrPagingSwitchEnd
Rc95LdrPagingSwitchStart:
    cli
    mov rax, cr4
    test eax, 0x20000
    jnz .Lstop64
    test esi, 0x20000
    jnz .Lstop64
    test esi, 0x20
    jz .Lstop64
    test edi, edi
    jz .Lstop64
    test edi, 0xfff
    jnz .Lstop64
    mov rax, rcx
    shr rax, 32
    jnz .Lstop64
    test ecx, ecx
    jz .Lstop64
    /* CPUID clobbers ECX and EDX; preserve the continuation and stack. */
    test esi, 0x1000
    jz .Lready
    mov r8, rdx
    mov r9, rcx
    xor eax, eax
    cpuid
    cmp eax, 7
    jb .Lstop64
    mov eax, 7
    xor ecx, ecx
    cpuid
    test ecx, 0x10000
    jz .Lstop64
    mov rdx, r8
    mov rcx, r9
.Lready:
    /* The 32-bit compatibility-mode bridge cannot represent a high target. */
    mov rax, rdx
    shr rax, 32
    jnz .Lstop64
    test edx, edx
    jz .Lstop64
    mov rsp, rcx
    push rdx
    lea rax, [rip + .Lcompat]
    push 8
    push rax
    .byte 0x48, 0xcb
.Lstop64:
    cli
    hlt
    jmp .Lstop64
.code32
.Lcompat:
    mov eax, cr0
    and eax, 0x7fffffff
    mov cr0, eax
    mov cr4, esi
    mov cr3, edi
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax
    /* Compute the flat linear address without link-time relocations. */
    call .Lhere
.Lhere:
    pop eax
    add eax, .Llong - .Lhere
    push 24
    push eax
    retf
.code64
.Llong:
    pop rax
    jmp rax
Rc95LdrPagingSwitchEnd:
