/*
 * Microsoft x64 adapter and architectural-state capture boundary.
 *
 * Entry ABI: RCX=image physical base, RDX=packet physical address. The
 * adapter saves every GPR and RFLAGS before using scratch registers, then
 * captures control registers, EFER, FS/GS bases, selectors, GDTR/IDTR and the
 * CMOS/NMI index byte into the packet's 256-byte CPU-state slot.
 *
 * A successful transition restores that image and jumps to
 * Rc95LdrBiosAmd64AdapterReturn with the original RSP. A pre-mode-change image
 * return unwinds this adapter frame normally and returns its status in RAX.
 */
#include <asm.inc>
#include "../../include/rc95ldrbiosamd64abi.h"

.code
.code64
IF RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET NE 32
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_TRANSITION_CALLSITE_STACK_ALIGNMENT NE 16
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE NE 176
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 NE 0 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7 NE 16 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8 NE 32 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9 NE 48
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10 NE 64 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11 NE 80 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12 NE 96 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13 NE 112
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14 NE 128 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15 NE 144 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR NE 160 OR RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW NE 164
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE NE 8 OR RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE NE 40
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE NE 128
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE NE 304
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS NE 296
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX NE 272
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15 NE 176
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R14 NE 184
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R13 NE 192
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R12 NE 200
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R11 NE 208
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R10 NE 216
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R9 NE 224
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R8 NE 232
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI NE 240
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI NE 248
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBP NE 256
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBX NE 264
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX NE 272
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX NE 280
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX NE 288
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS NE 296
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI NE 64
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI NE 72
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX NE 96
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX NE 104
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET NE 112
    .ERR
ENDIF
PUBLIC Rc95LdrBiosAmd64CallTransitionImage
Rc95LdrBiosAmd64CallTransitionImage PROC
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

    /* Windows x64 packet argument is the saved RDX in the basic frame. */
    mov rbx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX]
    test rbx, rbx
    jz Amd64BasicPreflightFailure
    test rbx, HEX(0FFF)
    jnz Amd64BasicPreflightFailure
    cmp rbx, HEX(020000)
    jb Amd64BasicPreflightFailure
    cmp rbx, HEX(09F000)
    ja Amd64BasicPreflightFailure

    /* Saved RCX is the image physical base. */
    mov rdx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX]
    test rdx, HEX(0FFF)
    jnz Amd64BasicPreflightFailure
    cmp rdx, HEX(020000)
    jb Amd64BasicPreflightFailure
    cmp rdx, HEX(09F000)
    ja Amd64BasicPreflightFailure

    /*
     * Validate the complete fixed packet before trusting any embedded
     * physical pointer. In particular, do not clear the CPU-state slot until
     * its address has been proven to be this workspace's exact state page.
     */
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE], HEX(34364252)
    jne Amd64BasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE], RC95LDR_BIOS_AMD64_PACKET_SIZE
    jne Amd64BasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION], 1
    jne Amd64BasicPreflightFailure
    mov eax, DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS]
    test eax, 1
    jz Amd64BasicPreflightFailure
    test eax, HEX(0FFFFFFFC)
    jnz Amd64BasicPreflightFailure

    mov r8, QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE]
    test r8, HEX(0FFF)
    jnz Amd64BasicPreflightFailure
    cmp r8, HEX(020000)
    jb Amd64BasicPreflightFailure
    cmp r8, HEX(098000)
    ja Amd64BasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_PACKET_OFFSET]
    cmp rbx, rax
    jne Amd64BasicPreflightFailure
    cmp rdx, r8
    jne Amd64BasicPreflightFailure

    lea rax, [r8 + RC95LDR_BIOS_AMD64_ISLAND_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND], rax
    jne Amd64BasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_STACK_OFFSET + RC95LDR_BIOS_AMD64_STACK_LENGTH]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP], rax
    jne Amd64BasicPreflightFailure
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR], rax
    jne Amd64BasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_STATE_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE], rax
    jne Amd64BasicPreflightFailure
    lea rax, [r8 + RC95LDR_BIOS_AMD64_PACKET_OFFSET + RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET]
    cmp QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS], rax
    jne Amd64BasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET], RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET
    jne Amd64BasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET], RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET
    jne Amd64BasicPreflightFailure
    cmp DWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED], 0
    jne Amd64BasicPreflightFailure
    cmp WORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED + 4], 0
    jne Amd64BasicPreflightFailure
    cmp BYTE PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED + 6], 0
    jne Amd64BasicPreflightFailure

    mov rsi, QWORD PTR [rbx + RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE]

    /* Zero the save image even when SIMD preflight rejects this invocation. */
    mov rdi, rsi
    xor eax, eax
    mov ecx, RC95LDR_BIOS_AMD64_STATE_SIZE / 8
    rep stosq

    /* XMM6-XMM15 and FPU control state are nonvolatile across the Win64 ABI. */
    mov rax, cr0
    test rax, HEX(0C)          ; EM or TS makes SIMD state unavailable.
    jnz Amd64BasicPreflightFailure
    mov rax, cr4
    test rax, HEX(0200)        ; CR4.OSFXSR
    jz Amd64BasicPreflightFailure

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
    lea rdx, [Rc95LdrBiosAmd64AdapterReturn]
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
    mov ecx, HEX(0C0000080)
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_EFER], rax
    mov ecx, HEX(0C0000100)
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE], rax
    mov ecx, HEX(0C0000101)
    rdmsr
    shl rdx, 32
    or rax, rdx
    mov QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE], rax
    mov ecx, HEX(0C0000102)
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
    in al, HEX(070)
    mov BYTE PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX], al
    or DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_PLATFORM

    /* Windows x64 requires the 32-byte shadow area at the call site. */
    mov rcx, QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX] /* image base */
    mov rdx, rbx                  /* packet physical address */
    sub rsp, RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE ; shadow + alignment.
    lea rax, [rcx + RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET]
    call rax
    add rsp, RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE

    /* A normal return is the pre-mode-change error path; return its status. */
    mov QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX], rax
    jmp Amd64UnwindExtended

Amd64UnwindExtended:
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
Amd64UnwindBasic:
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

Amd64BasicPreflightFailure:
    mov QWORD PTR [rsp + RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET], 0
    jmp Amd64UnwindBasic

/* Successful restore jumps here with the original entry RSP. Unwind the
 * extended SIMD frame and private GPR frame only after long mode is restored.
 */
Rc95LdrBiosAmd64AdapterReturn:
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
Rc95LdrBiosAmd64CallTransitionImage ENDP
/* Read the identity-mapped physical byte zero without a C null dereference. */
PUBLIC Rc95LdrBiosReadPhysicalZero
Rc95LdrBiosReadPhysicalZero:
    xor eax, eax
    movzx eax, byte ptr [rax]
    ret

/* Read the identity-mapped BIOS data-area timer. */
PUBLIC Rc95LdrBiosReadClockTick
Rc95LdrBiosReadClockTick:
    mov eax, 046Ch
    mov eax, dword ptr [rax]
    ret
END
