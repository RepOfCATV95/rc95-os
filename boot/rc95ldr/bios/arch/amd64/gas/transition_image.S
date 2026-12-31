/*
 * RC95LDR AMD64 RT64 transition image (GAS).
 *
 * Flat, position-independent image copied to the page-aligned low workspace
 * base B (workspace offset 0). It is entered by the platform call adapter
 * (transition.S) in 64-bit long mode and performs one complete round trip:
 *
 *   long mode -> compatibility mode -> 32-bit protected (PG=0) ->
 *   16-bit protected -> real mode -> BIOS service island -> real mode ->
 *   32-bit protected -> long mode (original CR4/CR3/EFER/CR0) -> caller.
 *
 * Entry ABI (after the adapter): RCX = B, RDX = packet physical address,
 * IF=0, DF=0, TF=0, caller RSP with the adapter return address at [RSP].
 * The adapter has already captured the complete CPU save image and owns the
 * caller's GPR/RFLAGS frame; this image therefore may clobber every GPR.
 *
 * Failure policy (design doc, "Safety constraints"):
 *   - Before the first mode-changing write (the NMI-mask OUT) every check
 *     returns normally with a RT64_ERR_* code in RAX and META_OFF_ERROR.
 *     CPU mode, paging, descriptor tables and the stack are untouched.
 *   - From the NMI-mask write onward nothing may return. Any fault vectors
 *     through the temporary fail-stop IDT to the island's CLI/HLT handler.
 *   - Success is published ONLY by PHASE==RESTORED plus the completion token
 *     in the metadata page, written after the caller's long-mode context is
 *     restored; the adapter restores the caller's RAX so RAX carries no status.
 *
 * Segment/descriptor model: the temporary GDT (builder in amd64bridge.c)
 * has flat CODE32/DATA32/CODE64/DATA64 at bases 0 and 16-bit CODE16/DATA16
 * whose BASE IS THE WORKSPACE BASE B and whose limits are 64 KiB, byte
 * granular. 16-bit offsets are therefore image/workspace relative constants
 * and no relocation records are required. DATA16 is also what real mode
 * inherits as hidden segment state (SDM 9.9.2).
 *
 * Register conventions across mode changes: EBX holds B throughout.
 */
#include "../../../include/rc95ldrbiosamd64abi.h"

/* ---- Build-time ABI guards (mirrored in the MASM twin by a sync test) --- */
.if RC95LDR_BIOS_AMD64_STATE_OFFSET != 0x5000
.error "RT64 ABI mismatch: state page"
.endif
.if RC95LDR_BIOS_AMD64_META_OFFSET != 0x6000
.error "RT64 ABI mismatch: metadata page"
.endif
.if RC95LDR_BIOS_AMD64_STACK_OFFSET + RC95LDR_BIOS_AMD64_STACK_LENGTH != RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET
.error "RT64 ABI mismatch: stack must end where the descriptor page begins"
.endif
.if RC95LDR_BIOS_AMD64_SEL_CODE32 != 8 || RC95LDR_BIOS_AMD64_SEL_DATA32 != 16 || RC95LDR_BIOS_AMD64_SEL_CODE64 != 24 || RC95LDR_BIOS_AMD64_SEL_DATA64 != 32 || RC95LDR_BIOS_AMD64_SEL_CODE16 != 40 || RC95LDR_BIOS_AMD64_SEL_DATA16 != 48
.error "RT64 ABI mismatch: selectors"
.endif
.if RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET != 2304 || RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET != 2314
.error "RT64 ABI mismatch: descriptor pseudo-descriptors"
.endif
.if RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET != 0 || RC95LDR_BIOS_AMD64_PACKET_OFFSET != 0x4000
.error "RT64 ABI mismatch: island entry or packet offset"
.endif

.if RC95LDR_BIOS_AMD64_EFER_LME != 0x100 || RC95LDR_BIOS_AMD64_EFER_LMA != 0x400 || RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY != 1
.error "RT64 ABI mismatch: EFER/BUSY masks"
.endif
/* GNU as intel syntax cannot apply ~ to a macro constant; keep the inverted
 * masks as literals, pinned to the ABI values by the guard above. */
.equ NOT_EFER_LME,  0xFFFFFEFF
.equ NOT_EFER_LMA,  0xFFFFFBFF
.equ NOT_BUSY,      0xFFFFFFFE

/* Workspace-relative addresses used by every mode (B + constant). */
.equ W_STACK_TOP,   RC95LDR_BIOS_AMD64_STACK_OFFSET + RC95LDR_BIOS_AMD64_STACK_LENGTH
.equ W_GDTR,        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET + RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET
.equ W_IDTR,        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET + RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET
.equ W_PHASE,       RC95LDR_BIOS_AMD64_META_OFFSET + RC95LDR_BIOS_AMD64_META_OFF_PHASE
.equ W_COMPLETION,  RC95LDR_BIOS_AMD64_META_OFFSET + RC95LDR_BIOS_AMD64_META_OFF_COMPLETION
.equ W_ERROR,       RC95LDR_BIOS_AMD64_META_OFFSET + RC95LDR_BIOS_AMD64_META_OFF_ERROR
.equ W_PKT_FLAGS,   RC95LDR_BIOS_AMD64_PACKET_OFFSET + RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS
.equ S_BASE,        RC95LDR_BIOS_AMD64_STATE_OFFSET
.equ S_CMOS,        RC95LDR_BIOS_AMD64_STATE_OFFSET + RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX

.equ MSR_EFER,      0xC0000080
.equ MSR_FS_BASE,   0xC0000100
.equ MSR_GS_BASE,   0xC0000101
.equ MSR_KGS_BASE,  0xC0000102

.section .text
.code64
/* The image is copied to a page-aligned base; do not raise section alignment. */
.balign 1
.global Rc95LdrBiosAmd64TransitionImageStart
.global Rc95LdrBiosAmd64TransitionImageEntry
.global Rc95LdrBiosAmd64TransitionImageReturn
.global Rc95LdrBiosAmd64TransitionImageEnd

Rc95LdrBiosAmd64TransitionImageStart:
    /* Serialized RT64 v1 header; all fields are little-endian. */
    .ascii "RT64"
    .long RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE
    .long RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION
    .long Rc95LdrBiosAmd64TransitionImageEnd - Rc95LdrBiosAmd64TransitionImageStart
    .long RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
    .long RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET
    .long Rc95LdrBiosAmd64TransitionRelocations - Rc95LdrBiosAmd64TransitionImageStart
    .long 0                         /* relocation count */

    .org RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
Rc95LdrBiosAmd64TransitionImageEntry:
    /* The fixed 0x20..0xFF window is too small for the body; branch to it. */
    jmp Rt64Main

    /* Unreachable filler: trap, never fall into the reserved return slot. */
    .org RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET, 0xCC
Rc95LdrBiosAmd64TransitionImageReturn:
    /* Reserved ABI slot; the adapter returns through its own restore stub. */
    ret
    .balign 4, 0xCC

/* ======================================================================== */
/* Phase A: 64-bit preflight (may return) and departure from long mode.     */
/* ======================================================================== */
.intel_syntax noprefix
Rt64Main:
    /* The image must execute at the workspace it was staged for. */
    lea rax, [rip + Rc95LdrBiosAmd64TransitionImageStart]
    cmp rax, rcx
    jne .LErrBase
    test ecx, 0xFFF
    jnz .LErrBase
    cmp rcx, 0x20000
    jb .LErrBase
    cmp rcx, 0x98000
    ja .LErrBase

    lea rax, [rcx + RC95LDR_BIOS_AMD64_PACKET_OFFSET]
    cmp rdx, rax
    jne .LErrPacket
    cmp DWORD PTR [rdx + RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE], 0x34364252
    jne .LErrPacket
    mov eax, DWORD PTR [rdx + RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS]
    test eax, 1                       /* BUSY must be owned by this call */
    jz .LErrPacket

    lea rsi, [rcx + S_BASE]
    cmp DWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS], RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED
    jne .LErrState

    /* Mode policy. Everything below is a documented, fail-before-change
     * rejection of environments this transition cannot restore exactly. */
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR0]
    and eax, RC95LDR_BIOS_AMD64_CR0_PE | RC95LDR_BIOS_AMD64_CR0_PG | 0x0C
    cmp eax, RC95LDR_BIOS_AMD64_CR0_PE | RC95LDR_BIOS_AMD64_CR0_PG
    jne .LErrMode                     /* needs PE+PG, and EM=TS=0 */
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR4]
    mov rdi, rax
    shr rdi, 32
    jnz .LErrMode                     /* CR4 above bit 31 is unrestorable via MOV r32 */
    test eax, RC95LDR_BIOS_AMD64_CR4_PAE
    jz .LErrMode
    test eax, RC95LDR_BIOS_AMD64_CR4_PCIDE | RC95LDR_BIOS_AMD64_CR4_VMXE | RC95LDR_BIOS_AMD64_CR4_CET
    jnz .LErrMode                     /* PG cannot be cleared with PCIDE; VMX/CET unsupported */
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_EFER]
    and eax, RC95LDR_BIOS_AMD64_EFER_LME | RC95LDR_BIOS_AMD64_EFER_LMA
    cmp eax, RC95LDR_BIOS_AMD64_EFER_LME | RC95LDR_BIOS_AMD64_EFER_LMA
    jne .LErrMode
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR3]
    shr rax, 32
    jnz .LErrMode                     /* 32-bit MOV CR3 cannot reload a root >= 4 GiB */
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR0]
    shr rax, 32
    jnz .LErrMode

    /* The saved state is accepted. STATE_SAVED is the last recoverable phase. */
    mov DWORD PTR [rcx + W_PHASE], RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED

    /* ---- FIRST MODE-CHANGING WRITE: mask NMI. No normal return after. ---- */
    mov al, BYTE PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX]
    or al, RC95LDR_BIOS_AMD64_CMOS_NMI_MASK
    out RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT, al

    mov ebx, ecx                      /* EBX = B for every later mode */
    lgdt [rbx + W_GDTR]               /* 10-byte long-mode GDTR image */
    lea rsp, [rbx + W_STACK_TOP]      /* dedicated low stack; caller stack untouched */
    push RC95LDR_BIOS_AMD64_SEL_CODE32
    lea rax, [rip + Rt64Compat]
    push rax
    .byte 0x48, 0xCB                  /* REX.W RETF (RETFQ): CS=CODE32, RIP=Rt64Compat */

.LErrBase:
    /* RCX is untrusted here: report through RAX only and never store to a
     * metadata slot derived from it. */
    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_BASE
    ret
.LErrPacket:
    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_PACKET
    jmp .LReject
.LErrState:
    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_STATE
    jmp .LReject
.LErrMode:
    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_MODE
.LReject:
    /* Pre-mode-change return. The base was proven to be the image's own
     * address above, so the metadata slot is a valid store. The adapter
     * unwinds its frame and returns RAX to the C wrapper. */
    lea rcx, [rip + Rc95LdrBiosAmd64TransitionImageStart]
    mov DWORD PTR [rcx + W_ERROR], eax
    ret

/* ======================================================================== */
/* Phase B: compatibility mode -> legacy protected -> real mode.            */
/* ======================================================================== */
.code32
Rt64Compat:
    mov eax, RC95LDR_BIOS_AMD64_SEL_DATA32
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    lea esp, [ebx + W_STACK_TOP]
    lidt [ebx + W_IDTR]               /* fail-stop gates; 6-byte form in compat mode */
    mov DWORD PTR [ebx + W_PHASE], RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY

    /* PG may only be cleared from compatibility mode, executing from the
     * identity-mapped page. CR4.PCIDE was rejected in preflight. */
    mov eax, cr0
    and eax, 0x7FFFFFFF
    mov cr0, eax                      /* PG=0: LMA clears, still PE=1 */

    /* Only now, with paging off, drop LME so firmware cannot re-enter IA-32e. */
    mov ecx, MSR_EFER
    rdmsr
    and eax, NOT_EFER_LME
    wrmsr

    /* Far jump to the 16-bit protected CODE16 segment (base B). */
    .byte 0xEA                        /* JMP ptr16:32 */
    .long Rt64Pm16 - Rc95LdrBiosAmd64TransitionImageStart
    .word RC95LDR_BIOS_AMD64_SEL_CODE16

.code16
Rt64Pm16:
    /* Load 64 KiB byte-granular data limits before PE is cleared (SDM 9.9.2). */
    mov ax, RC95LDR_BIOS_AMD64_SEL_DATA16
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, W_STACK_TOP
    mov eax, cr0
    and eax, 0xFFFFFFFE
    mov cr0, eax                      /* PE=0: real mode, CS still the CODE16 cache */

    /* Reload CS with the real-mode value B>>4 (far return). */
    mov eax, ebx
    shr eax, 4
    push ax
    .byte 0x68                        /* PUSH imm16: real-mode continuation offset */
    .word Rt64Real - Rc95LdrBiosAmd64TransitionImageStart
    .byte 0xCB                        /* RETF (16-bit) */

Rt64Real:
    /* CS = B>>4. Establish the island's documented entry contract:
     * CS=island, ES=SS=B>>4, DS=0, SP=0x3000, DI=packet offset. */
    mov ax, cs
    mov ss, ax
    mov es, ax
    mov sp, W_STACK_TOP
    xor ax, ax
    mov ds, ax
    mov fs, ax
    mov gs, ax
    /* Fixed instruction encodings with assembly-time displacements:
     * LLVM's Intel parser rejects two symbols in a memory operand. */
    .byte 0x2e, 0x0f, 0x01, 0x1e     /* LIDT CS:[disp16] */
    .word Rt64RealIdt - Rc95LdrBiosAmd64TransitionImageStart
    mov DWORD PTR es:[W_PHASE], RC95LDR_BIOS_AMD64_PHASE_REAL_MODE

    /* NMI policy: re-open NMI only if the caller had it open. Done after the
     * real-mode IVT and stack exist so firmware's NMI vector can run. */
    mov al, BYTE PTR es:[S_CMOS]
    test al, RC95LDR_BIOS_AMD64_CMOS_NMI_MASK
    jnz .LKeepNmiMasked
    out RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT, al
.LKeepNmiMasked:
    mov di, RC95LDR_BIOS_AMD64_PACKET_OFFSET

    /* Far-call the island: push our return CS:IP, then retf into island:0. */
    mov ax, cs
    push ax
    .byte 0x68
    .word Rt64RealReturn - Rc95LdrBiosAmd64TransitionImageStart
    mov eax, ebx
    add eax, RC95LDR_BIOS_AMD64_ISLAND_OFFSET
    shr eax, 4
    push ax
    .byte 0x6A, 0x00                  /* PUSH imm8 0 (sign-extended to 16 bits): IP=0 */
    .byte 0xCB                        /* RETF -> island entry */

/* ======================================================================== */
/* Phase C: island returned. Real mode -> protected -> long mode.           */
/* ======================================================================== */
Rt64RealReturn:
    cli
    cld
    mov ax, cs                        /* BIOS registers are untrusted; rederive B */
    mov ds, ax
    mov es, ax
    movzx ebx, ax
    shl ebx, 4

    /* Mask NMI again before replacing any table or paging state. */
    mov al, BYTE PTR ds:[S_CMOS]
    or al, RC95LDR_BIOS_AMD64_CMOS_NMI_MASK
    out RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT, al

    mov ax, cs                        /* AL was clobbered by the CMOS byte */
    mov ss, ax
    mov sp, W_STACK_TOP
    .byte 0x66
    lgdt ds:[W_GDTR]                  /* 32-bit operand size: full 32-bit base */
    .byte 0x66
    lidt ds:[W_IDTR]

    /* Precompute the 32-bit protected target, then set PE and transfer
     * immediately: PUSH dword CODE32; PUSH dword (B + Rt64Pm32); RETFD. */
    mov eax, ebx
    .byte 0x66, 0x05                 /* ADD EAX, imm32 */
    .long Rt64Pm32 - Rc95LdrBiosAmd64TransitionImageStart
    .byte 0x66, 0x6A, RC95LDR_BIOS_AMD64_SEL_CODE32     /* PUSH dword imm8 */
    .byte 0x66, 0x50                                    /* PUSH eax */
    mov edx, cr0
    or edx, 1
    mov cr0, edx                      /* PE=1 (PG still 0) */
    .byte 0x66, 0xCB                  /* RETFD: CS=CODE32, EIP=B+Rt64Pm32 */

.code32
Rt64Pm32:
    mov eax, RC95LDR_BIOS_AMD64_SEL_DATA32
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    lea esp, [ebx + W_STACK_TOP]
    mov DWORD PTR [ebx + W_PHASE], RC95LDR_BIOS_AMD64_PHASE_RETURN_PROTECTED

    /* Reconstruct IA-32e paging in the architecturally required order:
     * CR4 (PAE, LA57 as saved) -> CR3 -> EFER.LME -> CR0.PG. All four values
     * were proven representable in 32 bits by the preflight. */
    mov eax, DWORD PTR [ebx + S_BASE + RC95LDR_BIOS_AMD64_STATE_OFF_CR4]
    mov cr4, eax
    mov eax, DWORD PTR [ebx + S_BASE + RC95LDR_BIOS_AMD64_STATE_OFF_CR3]
    mov cr3, eax
    mov ecx, MSR_EFER
    mov eax, DWORD PTR [ebx + S_BASE + RC95LDR_BIOS_AMD64_STATE_OFF_EFER]
    mov edx, DWORD PTR [ebx + S_BASE + RC95LDR_BIOS_AMD64_STATE_OFF_EFER + 4]
    and eax, NOT_EFER_LMA             /* LMA is read-only/status */
    wrmsr
    .byte 0x8d, 0x93                 /* LEA EDX, [EBX+disp32] */
    .long Rt64Long - Rc95LdrBiosAmd64TransitionImageStart
    push RC95LDR_BIOS_AMD64_SEL_CODE64
    push edx
    mov eax, DWORD PTR [ebx + S_BASE + RC95LDR_BIOS_AMD64_STATE_OFF_CR0]
    mov cr0, eax                      /* PG=1 with LME=1: IA-32e active (compat) */
    retf                              /* CS=CODE64, EIP=B+Rt64Long */

.code64
Rt64Long:
    /* Upper halves of GPRs are undefined across the mode switch. */
    mov ebx, ebx
    lea rsp, [rbx + W_STACK_TOP]
    lea rsi, [rbx + S_BASE]
    mov DWORD PTR [rbx + W_PHASE], RC95LDR_BIOS_AMD64_PHASE_RETURN_LONG_MODE

    /* Caller's address space is back; now restore the caller's tables.
     * Selector loads precede base-MSR writes: a selector load rewrites the
     * hidden FS/GS base. */
    lgdt [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GDTR]
    lidt [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_IDTR]
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_DS]
    mov ds, ax
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_ES]
    mov es, ax
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FS]
    mov fs, ax
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GS]
    mov gs, ax
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_SS]
    mov ss, ax

    /* Reload the caller's CS; continue at the identity alias of Rt64Final. */
    movzx eax, WORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CS]
    push rax
    lea rax, [rip + Rt64Final]
    push rax
    .byte 0x48, 0xCB                  /* RETFQ */

Rt64Final:
    mov ecx, MSR_FS_BASE
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ecx, MSR_GS_BASE
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ecx, MSR_KGS_BASE
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_KERNEL_GS_BASE]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CR2]
    mov cr2, rax

    /* Publish success only now, then release the packet. */
    and DWORD PTR [rbx + W_PKT_FLAGS], NOT_BUSY
    mov DWORD PTR [rbx + W_PHASE], RC95LDR_BIOS_AMD64_PHASE_RESTORED
    mov DWORD PTR [rbx + W_COMPLETION], RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN

    /* Hand the exact saved CMOS index/NMI-mask byte back to the caller. */
    mov al, BYTE PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX]
    out RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT, al

    /* Original entry RSP, then the adapter's restore stub, which unwinds the
     * private frame (GPRs, XMM6-15, MXCSR, x87 CW) and restores RFLAGS. */
    mov rsp, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_GPR + RC95LDR_BIOS_AMD64_GPR_RSP * 8]
    mov rax, QWORD PTR [rsi + RC95LDR_BIOS_AMD64_STATE_OFF_RIP]
    jmp rax

/* Real-mode IVT pseudo-descriptor: limit 0x3FF, base 0 (read via CS). */
    .balign 4
Rt64RealIdt:
    .word 0x03FF
    .long 0x00000000

    .balign 4
Rc95LdrBiosAmd64TransitionRelocations:
Rc95LdrBiosAmd64TransitionImageEnd:
/* The post-link checker validates symbol-derived offsets and final size. */
