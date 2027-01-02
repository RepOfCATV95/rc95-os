#include "../../../include/rc95ldrbiosamd64abi.h"

.if RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET != 32
.error "AMD64 transition ABI mismatch: entry offset"
.endif
.if RC95LDR_BIOS_AMD64_TRANSITION_CALLSITE_STACK_ALIGNMENT != 16
.error "AMD64 transition ABI mismatch: stack alignment"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE != 176
.error "AMD64 adapter ABI mismatch: extended-state size"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 != 0 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7 != 16 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8 != 32 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9 != 48
.error "AMD64 adapter ABI mismatch: XMM6-XMM9 save slots"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10 != 64 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11 != 80 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12 != 96 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13 != 112
.error "AMD64 adapter ABI mismatch: XMM10-XMM13 save slots"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14 != 128 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15 != 144 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR != 160 || RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW != 164
.error "AMD64 adapter ABI mismatch: XMM14/XMM15 and FP control slots"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE != 8 || RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE != 40
.error "AMD64 adapter ABI mismatch: platform call reservations"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE != 128
.error "AMD64 adapter ABI mismatch: basic frame size"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE != 304
.error "AMD64 adapter ABI mismatch: frame size"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS != 296
.error "AMD64 adapter ABI mismatch: RFLAGS slot"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI != 248
.error "AMD64 adapter ABI mismatch: SysV packet slot"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15 != 176
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R15"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R14 != 184
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R14"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R13 != 192
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R13"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R12 != 200
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R12"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R11 != 208
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R11"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R10 != 216
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R10"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R9 != 224
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R9"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R8 != 232
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_R8"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI != 240
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RDI"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI != 248
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RSI"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBP != 256
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RBP"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBX != 264
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RBX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX != 272
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RDX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX != 280
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RCX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX != 288
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RAX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS != 296
.error "AMD64 adapter ABI mismatch: ADAPTER_FRAME_OFF_RFLAGS"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI != 64
.error "AMD64 adapter ABI mismatch: ADAPTER_BASIC_OFF_RDI"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI != 72
.error "AMD64 adapter ABI mismatch: ADAPTER_BASIC_OFF_RSI"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX != 96
.error "AMD64 adapter ABI mismatch: ADAPTER_BASIC_OFF_RDX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX != 104
.error "AMD64 adapter ABI mismatch: ADAPTER_BASIC_OFF_RCX"
.endif
.if RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET != 112
.error "AMD64 adapter ABI mismatch: ADAPTER_BASIC_RAX_OFFSET"
.endif

/*
 * System V AMD64 adapter and architectural-state capture boundary.
 *
 * Entry ABI: RCX/RDX on Windows, RDI/RSI on SysV (image and packet). The
 * adapter saves every GPR and RFLAGS before using scratch registers, then
 * captures control registers, EFER, FS/GS bases, selectors, GDTR/IDTR and the
 * CMOS/NMI index byte into the packet's 256-byte CPU-state slot.
 *
 * A successful transition restores that image and jumps to .LAdapterReturn
 * with the original RSP. A pre-mode-change image return unwinds this adapter
 * frame normally and returns the image's status in RAX.
 */
.intel_syntax noprefix
.code64
.text
.p2align 4
.globl Rc95LdrBiosAmd64CallTransitionImage
#ifndef _WIN32
.type Rc95LdrBiosAmd64CallTransitionImage, @function
#endif
Rc95LdrBiosAmd64CallTransitionImage:
    /* Save flags and all GPRs before changing any architectural state. */
    pushfq
    cli
    pushfq
    and QWORD PTR [rsp], -257 /* Clear TF while retaining IF=0. */
    popfq
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    cld

    /* Read the arguments from the saved frame, before using scratch GPRs. */
#ifdef _WIN32
    mov rbx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX]
#else
    mov rbx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI]
#endif
    test rbx, rbx
    jz .LBasicPreflightFailure
    test rbx, 0xFFF
    jnz .LBasicPreflightFailure
    cmp rbx, 0x20000
    jb .LBasicPreflightFailure
    cmp rbx, 0x9F000
    ja .LBasicPreflightFailure

    /* The transition image is a page-aligned conventional-memory image. */
#ifdef _WIN32
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX]
#else
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI]
#endif
    test rdx, 0xFFF
    jnz .LBasicPreflightFailure
    cmp rdx, 0x20000
    jb .LBasicPreflightFailure
    cmp rdx, 0x9F000
    ja .LBasicPreflightFailure

    /*
     * Validate the complete fixed packet before trusting any embedded
     * physical pointer. In particular, do not clear the CPU-state slot until
     * its address has been proven to be this workspace's exact state page.
     */
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE], 0x34364252
    jne .LBasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE], RC95LDR_BIOS_AMD64_PACKET_SIZE
    jne .LBasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION], 1
    jne .LBasicPreflightFailure
    mov eax, DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS]
    test eax, 1
    jz .LBasicPreflightFailure
    test eax, 0xFFFFFFFC
    jnz .LBasicPreflightFailure

    mov r8, QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE]
    test r8, 0xFFF
    jnz .LBasicPreflightFailure
    cmp r8, 0x20000
    jb .LBasicPreflightFailure
    cmp r8, 0x98000
    ja .LBasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_PACKET_OFFSET]
    cmp rbx, rax
    jne .LBasicPreflightFailure
    cmp rdx, r8
    jne .LBasicPreflightFailure

    lea rax, [r8 + RC95LDR_BIOS_AMD64_ISLAND_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND], rax
    jne .LBasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_STACK_OFFSET + RC95LDR_BIOS_AMD64_STACK_LENGTH]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP], rax
    jne .LBasicPreflightFailure
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR], rax
    jne .LBasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_STATE_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE], rax
    jne .LBasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_PACKET_OFFSET + RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS], rax
    jne .LBasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET], RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET
    jne .LBasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET], RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET
    jne .LBasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED], 0
    jne .LBasicPreflightFailure
    cmp WORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED + 4], 0
    jne .LBasicPreflightFailure
    cmp BYTE PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED + 6], 0
    jne .LBasicPreflightFailure

    mov rsi, QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE]

    /* Zero the save image even when SIMD preflight rejects this invocation. */
    mov rdi, rsi
    xor eax, eax
    mov ecx, RC95LDR_BIOS_AMD64_STATE_SIZE / 8
    rep stosq

    /* SSE2 state is part of the platform ABI (XMM6-XMM15/MXCSR). */
    mov rax, cr0
    test rax, 0x0C              /* EM or TS makes SIMD state unavailable. */
    jnz .LBasicPreflightFailure
    mov rax, cr4
    test rax, 0x200             /* CR4.OSFXSR */
    jz .LBasicPreflightFailure

    /* Reserve XMM6-XMM15, MXCSR and x87 control word below the GPR frame. */
    sub rsp, RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6], xmm6
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7], xmm7
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8], xmm8
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9], xmm9
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10], xmm10
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11], xmm11
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12], xmm12
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13], xmm13
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14], xmm14
    movdqu XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15], xmm15
    stmxcsr DWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR]
    fnstcw WORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW]

    /* Capture GPRs in the architectural slot order from the untouched stack. */
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RAX * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RCX * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RDX * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBX]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RBX * 8], rdx
    lea rdx, [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RSP * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBP]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RBP * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RSI * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RDI * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R8]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R8 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R9]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R9 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R10]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R10 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R11]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R11 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R12]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R12 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R13]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R13 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R14]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R14 * 8], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_R15 * 8], rdx
    lea rdx, [rip + .LAdapterReturn]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_RIP], rdx
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS]
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS], rdx
    mov DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_GPRS

    /* Control-register snapshot. */
    mov rdx, cr0
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR0], rdx
    mov rdx, cr2
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR2], rdx
    mov rdx, cr3
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR3], rdx
    mov rdx, cr4
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR4], rdx
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_CONTROL

    /* EFER and the three independent FS/GS base MSRs. */
    mov ecx, 0xC0000080
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_EFER], rax
    mov ecx, 0xC0000100
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE], rax
    mov ecx, 0xC0000101
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE], rax
    mov ecx, 0xC0000102
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_KERNEL_GS_BASE], rax
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_MSR

    /* Visible selectors are separate from the hidden segment caches/MSR bases. */
    mov ax, cs
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CS], ax
    mov ax, ss
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_SS], ax
    mov ax, ds
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_DS], ax
    mov ax, es
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_ES], ax
    mov ax, fs
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FS], ax
    mov ax, gs
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GS], ax
    sldt ax
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_LDTR], ax
    str ax
    mov WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_TR], ax
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_SEGMENTS

    /* Exact ten-byte long-mode GDTR/IDTR images. */
    sgdt [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GDTR]
    sidt [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_IDTR]
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_TABLES

    /* Preserve the CMOS index and NMI-mask bit without changing port 0x70. */
    in al, 0x70
    mov BYTE PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX], al
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_PLATFORM

    /* Invoke the flat image using the normalized RCX/RDX entry contract. */
#ifdef _WIN32
    mov rcx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX]
#else
    mov rcx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI]
#endif
    mov rdx, rbx                  /* packet physical address */
    lea rax, [rcx + RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET]
#ifdef _WIN32
    sub rsp, RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE
    call rax
    add rsp, RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE
#else
    sub rsp, RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE /* Align call. */
    call rax
    add rsp, RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE
#endif

    /* A normal return is the pre-mode-change error path; return its status. */
.LImageReturned:
    mov QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX], rax
    jmp .LUnwindExtended

.LUnwindExtended:
    movdqu xmm6, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6]
    movdqu xmm7, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7]
    movdqu xmm8, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8]
    movdqu xmm9, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9]
    movdqu xmm10, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10]
    movdqu xmm11, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11]
    movdqu xmm12, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12]
    movdqu xmm13, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13]
    movdqu xmm14, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14]
    movdqu xmm15, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15]
    ldmxcsr DWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR]
    fldcw WORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW]
    lea rsp, [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE]
.LUnwindBasic:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    popfq
    ret

.LBasicPreflightFailure:
    mov QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET], 0
    jmp .LUnwindBasic

/* Successful restore jumps here with the original entry RSP. Unwind the
 * extended SIMD frame and private GPR frame only after long mode is restored.
 */
.LAdapterReturn:
    lea rsp, [rsp - RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE]
    movdqu xmm6, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6]
    movdqu xmm7, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7]
    movdqu xmm8, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8]
    movdqu xmm9, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9]
    movdqu xmm10, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10]
    movdqu xmm11, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11]
    movdqu xmm12, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12]
    movdqu xmm13, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13]
    movdqu xmm14, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14]
    movdqu xmm15, XMMWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15]
    ldmxcsr DWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR]
    fldcw WORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW]
    lea rsp, [rsp + RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE]
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    popfq
    ret
#ifndef _WIN32
.size Rc95LdrBiosAmd64CallTransitionImage, .-Rc95LdrBiosAmd64CallTransitionImage
#endif

/* Read the identity-mapped physical byte zero without a C null dereference. */
.global Rc95LdrBiosReadPhysicalZero
Rc95LdrBiosReadPhysicalZero:
    xor eax, eax
    movzx eax, byte ptr [rax]
    ret

/* Read the identity-mapped BIOS data-area timer. */
.global Rc95LdrBiosReadClockTick
Rc95LdrBiosReadClockTick:
    mov eax, 0x46c
    mov eax, dword ptr [rax]
    ret
