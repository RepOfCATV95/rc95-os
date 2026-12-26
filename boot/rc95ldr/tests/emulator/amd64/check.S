/*
 * harness_checked_call(image_phys, packet_phys) -> adapter return value.
 *
 * Plants sentinels in every GPR (except RSP), XMM6-XMM15, and the FS/GS/
 * KERNEL_GS bases, snapshots the control state, calls the real production
 * adapter Rc95LdrBiosAmd64CallTransitionImage, then snapshots again. C
 * compares harness_snap_before/harness_snap_after field by field: a correct
 * round trip leaves every one bit-identical.
 */
.intel_syntax noprefix
.set MSR_FS_BASE,  0xC0000100
.set MSR_GS_BASE,  0xC0000101
.set MSR_KGS_BASE, 0xC0000102

/* Snapshot layout (byte offsets); mirrored by struct harness_snap in main.c */
.set SNAP_GPR,   0          /* 16 x 8: rax rcx rdx rbx rsp rbp rsi rdi r8..r15 */
.set SNAP_XMM,   128        /* 10 x 16: xmm6..xmm15 */
.set SNAP_CR0,   288
.set SNAP_CR3,   296
.set SNAP_CR4,   304
.set SNAP_EFER,  312
.set SNAP_FSB,   320
.set SNAP_GSB,   328
.set SNAP_KGSB,  336
.set SNAP_RFLAGS,344
.set SNAP_GDTR,  352        /* 10 bytes */
.set SNAP_IDTR,  368        /* 10 bytes */
.set SNAP_SEL,   384        /* cs ss ds es fs gs : 6 x 2 */
.set SNAP_MXCSR, 400
.set SNAP_FCW,   404
.set SNAP_SIZE,  416

.section .bss
.balign 16
.global harness_snap_before, harness_snap_after, harness_last_rax
harness_snap_before: .skip SNAP_SIZE
harness_snap_after:  .skip SNAP_SIZE
harness_last_rax:    .skip 8
saved_callee:        .skip 64

.section .text
.code64

/* SNAPGPR buf: store all GPRs + XMM6-15 using only RIP-relative stores. */
.macro SNAPGPR buf
    mov [rip + \buf + 0],   rax
    mov [rip + \buf + 8],   rcx
    mov [rip + \buf + 16],  rdx
    mov [rip + \buf + 24],  rbx
    mov [rip + \buf + 32],  rsp
    mov [rip + \buf + 40],  rbp
    mov [rip + \buf + 48],  rsi
    mov [rip + \buf + 56],  rdi
    mov [rip + \buf + 64],  r8
    mov [rip + \buf + 72],  r9
    mov [rip + \buf + 80],  r10
    mov [rip + \buf + 88],  r11
    mov [rip + \buf + 96],  r12
    mov [rip + \buf + 104], r13
    mov [rip + \buf + 112], r14
    mov [rip + \buf + 120], r15
    movups [rip + \buf + 128], xmm6
    movups [rip + \buf + 144], xmm7
    movups [rip + \buf + 160], xmm8
    movups [rip + \buf + 176], xmm9
    movups [rip + \buf + 192], xmm10
    movups [rip + \buf + 208], xmm11
    movups [rip + \buf + 224], xmm12
    movups [rip + \buf + 240], xmm13
    movups [rip + \buf + 256], xmm14
    movups [rip + \buf + 272], xmm15
.endm

/* SNAPCTL buf: control state; clobbers RAX/RCX/RDX only. */
.macro SNAPCTL buf
    mov rax, cr0
    mov [rip + \buf + SNAP_CR0], rax
    mov rax, cr3
    mov [rip + \buf + SNAP_CR3], rax
    mov rax, cr4
    mov [rip + \buf + SNAP_CR4], rax
    mov ecx, 0xC0000080
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov [rip + \buf + SNAP_EFER], rax
    mov ecx, MSR_FS_BASE
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov [rip + \buf + SNAP_FSB], rax
    mov ecx, MSR_GS_BASE
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov [rip + \buf + SNAP_GSB], rax
    mov ecx, MSR_KGS_BASE
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov [rip + \buf + SNAP_KGSB], rax
    sgdt [rip + \buf + SNAP_GDTR]
    sidt [rip + \buf + SNAP_IDTR]
    mov ax, cs
    mov [rip + \buf + SNAP_SEL + 0], ax
    mov ax, ss
    mov [rip + \buf + SNAP_SEL + 2], ax
    mov ax, ds
    mov [rip + \buf + SNAP_SEL + 4], ax
    mov ax, es
    mov [rip + \buf + SNAP_SEL + 6], ax
    mov ax, fs
    mov [rip + \buf + SNAP_SEL + 8], ax
    mov ax, gs
    mov [rip + \buf + SNAP_SEL + 10], ax
    stmxcsr [rip + \buf + SNAP_MXCSR]
    fnstcw [rip + \buf + SNAP_FCW]
.endm

.macro SETMSR msr, hi, lo
    mov ecx, \msr
    mov edx, \hi
    mov eax, \lo
    wrmsr
.endm

.global harness_checked_call
harness_checked_call:
    /* SysV callee-saved registers belong to the C caller. */
    mov [rip + saved_callee + 0],  rbx
    mov [rip + saved_callee + 8],  rbp
    mov [rip + saved_callee + 16], r12
    mov [rip + saved_callee + 24], r13
    mov [rip + saved_callee + 32], r14
    mov [rip + saved_callee + 40], r15
    pop rax
    mov [rip + saved_callee + 48], rax      /* return address */
    mov [rip + saved_callee + 56], rsp
    mov r8, rdi                              /* image */
    mov r9, rsi                              /* packet */

    /* Canonical, distinct, non-zero bases (selector loads would clear them). */
    SETMSR MSR_FS_BASE,  0x00007F01, 0x11223344
    SETMSR MSR_GS_BASE,  0x00007F02, 0x55667788
    SETMSR MSR_KGS_BASE, 0x00007F03, 0x99AABBCC
    SNAPCTL harness_snap_before
    /* ... but RFLAGS: record with IF=0 as at the adapter boundary. */
    pushfq
    pop rax
    mov [rip + harness_snap_before + SNAP_RFLAGS], rax

    /* GPR/XMM sentinels last; RDI/RSI carry the real arguments. */
    mov rdi, r8
    mov rsi, r9
    mov rax, 0xA1A1A1A1A1A1A1A1
    mov rcx, 0xC2C2C2C2C2C2C2C2
    mov rdx, 0xD3D3D3D3D3D3D3D3
    mov rbx, 0xB4B4B4B4B4B4B4B4
    mov rbp, 0xB5B5B5B5B5B5B5B5
    mov r8,  0x0808080808080808
    mov r9,  0x0909090909090909
    mov r10, 0x1010101010101010
    mov r11, 0x1111111111111111
    mov r12, 0x1212121212121212
    mov r13, 0x1313131313131313
    mov r14, 0x1414141414141414
    mov r15, 0x1515151515151515
    movq xmm6,  r8
    movq xmm7,  r9
    movq xmm8,  r10
    movq xmm9,  r11
    movq xmm10, r12
    movq xmm11, r13
    movq xmm12, r14
    movq xmm13, r15
    movq xmm14, rax
    movq xmm15, rcx
    SNAPGPR harness_snap_before
    lea rsp, [rsp - 8]                       /* 16-byte aligned at the call */
    call Rc95LdrBiosAmd64CallTransitionImage
    lea rsp, [rsp + 8]
    SNAPGPR harness_snap_after
    mov [rip + harness_last_rax], rax
    /* Control state last: it clobbers RAX/RCX/RDX, already recorded. */
    SNAPCTL harness_snap_after
    pushfq
    pop rax
    mov [rip + harness_snap_after + SNAP_RFLAGS], rax

    mov rax, [rip + harness_last_rax]
    mov rbx, [rip + saved_callee + 0]
    mov rbp, [rip + saved_callee + 8]
    mov r12, [rip + saved_callee + 16]
    mov r13, [rip + saved_callee + 24]
    mov r14, [rip + saved_callee + 32]
    mov r15, [rip + saved_callee + 40]
    mov rcx, [rip + saved_callee + 48]
    mov rsp, [rip + saved_callee + 56]
    jmp rcx

/*
 * harness_call_direct(rcx_value, rdx_value, entry) -> RAX
 * Calls the RT64 entry WITHOUT the adapter, using the normalized entry ABI
 * (RCX=image base, RDX=packet). Only valid for inputs the image must reject
 * before its first mode-changing write: those paths return normally.
 */
.global harness_call_direct
harness_call_direct:
    mov rax, rdx
    mov rdx, rsi
    mov rcx, rdi
    jmp rax
