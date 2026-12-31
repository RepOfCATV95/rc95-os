/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Native AMD64 cold-boot CPU and paging transition
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
/*
 * Native AMD64 cold-boot transfer.
 *
 * RCX = validated RC95LDR_AMD64_REGISTER_FRAME
 * RDX = validated physical CR3 root
 * R8D = nonzero when EFER.NXE must be enabled before loading CR3
 * R9D = native BIOS text mode permits VGA transition breadcrumbs
 *
 * Preconditions are enforced by Rc95LdrAmd64TransferKernel and the platform:
 * long mode is active; usable segment state is installed (RC95 replaces
 * the firmware GDT at BSP entry); the frame, target stack, transfer code,
 * kernel and loader block are mapped in the new address space.
 * Interrupts are disabled before changing CR3. This stub deliberately does
 * not interpret or construct any Windows loader-block ABI.
 */
#include <asm.inc>

#define AMD64_FRAME_RAX       HEX(00)
#define AMD64_FRAME_RBX       HEX(08)
#define AMD64_FRAME_RCX       HEX(10)
#define AMD64_FRAME_RDX       HEX(18)
#define AMD64_FRAME_RSI       HEX(20)
#define AMD64_FRAME_RDI       HEX(28)
#define AMD64_FRAME_RBP       HEX(30)
#define AMD64_FRAME_RSP       HEX(38)
#define AMD64_FRAME_R8        HEX(40)
#define AMD64_FRAME_R9        HEX(48)
#define AMD64_FRAME_R10       HEX(50)
#define AMD64_FRAME_R11       HEX(58)
#define AMD64_FRAME_R12       HEX(60)
#define AMD64_FRAME_R13       HEX(68)
#define AMD64_FRAME_R14       HEX(70)
#define AMD64_FRAME_R15       HEX(78)
#define AMD64_FRAME_RIP       HEX(80)
#define IA32_EFER_MSR         HEX(C0000080)
#define EFER_NXE              HEX(0800)

/* Written in the toolchain-neutral dialect of <asm.inc> (labels, HEX(), C
   comments only: ';' separates statements under GNU as) so that one source
   assembles with both ml64 and GNU as. */
.code64

PUBLIC Rc95LdrAmd64TransferValidated
Rc95LdrAmd64TransferValidated:
    cli
    /* Firmware may leave TS, EM, global TLB entries or a nonzero CR8.
       The C kernel uses SSE even before its normal CPU initialization. */
    push 2
    popfq
    cld
    mov r11d, r9d
    mov r9, rcx
    mov r10, rdx
    test r11d, r11d
    jz Amd64BeginCpuState
    mov edx, HEX(B8460)
    mov word ptr [rdx], HEX(0F54) /* T: transfer started, old CR3 */
Amd64BeginCpuState:
    test r8d, r8d
    jz Amd64NxReady
    mov ecx, IA32_EFER_MSR
    rdmsr
    or eax, EFER_NXE
    wrmsr
Amd64NxReady:
    mov rax, cr0
    and eax, HEX(FFFFFFF3) /* clear EM and TS */
    or eax, HEX(22)       /* MP and NE */
    mov cr0, rax
    /* UEFI may have enabled PCID, SMEP or SMAP. PCIDE cannot be
       cleared with a nonzero current PCID; first select PCID zero using
       the current root. The target kernel owns these policies. */
    mov rax, cr4
    test eax, HEX(20000)
    jz Amd64NoPcid
    mov rcx, cr3
    and rcx, -4096
    mov cr3, rcx
Amd64NoPcid:
    /* Firmware can also enable protection keys and CET shadow stacks.
       A RET onto the new kernel stack cannot use a firmware shadow stack.
       Drop those policies before loading CR3 or abandoning the old stack. */
    and eax, HEX(FE0DFF7F) /* clear PGE, PCIDE, SMEP, SMAP, PKE, CET, PKS */
    or eax, HEX(600)       /* OSFXSR and OSXMMEXCPT */
    mov cr4, rax
    xor eax, eax
    mov cr8, rax
    fninit
    sub rsp, 8
    mov dword ptr [rsp], HEX(1F80)
    ldmxcsr dword ptr [rsp]
    add rsp, 8
    mov rax, r9
    mov cr3, r10
    test r11d, r11d
    jz Amd64AfterCr3
    mov rdx, HEX(FFFFF800000B8460)
    mov word ptr [rdx + 2], HEX(0F50) /* P: new page tables running */
Amd64AfterCr3:

    /* Frame.Rsp is a 16-byte-aligned stack top, not a C entry RSP.
       Reserve the Microsoft x64 home area, install a fatal return address,
       and stage RIP for RET. Kernel entry observes RSP = top - 40, exactly
       as after a CALL, with all 32 home bytes inside the allocation. */
    mov r10, qword ptr [rax + AMD64_FRAME_RSP]
    mov rsp, r10
    sub rsp, 32
#ifdef _USE_ML
    lea r10, [Rc95LdrAmd64HaltForever]
#else
    lea r10, [rip + Rc95LdrAmd64HaltForever]
#endif
    push r10
    push qword ptr [rax + AMD64_FRAME_RIP]
    test r11d, r11d
    jz Amd64RestoreRegisters
    mov rdx, HEX(FFFFF800000B8460)
    mov word ptr [rdx + 4], HEX(0F4A) /* J: kernel stack and target staged */
Amd64RestoreRegisters:

    mov rbx, qword ptr [rax + AMD64_FRAME_RBX]
    mov rbp, qword ptr [rax + AMD64_FRAME_RBP]
    mov rsi, qword ptr [rax + AMD64_FRAME_RSI]
    mov rdi, qword ptr [rax + AMD64_FRAME_RDI]
    mov r8,  qword ptr [rax + AMD64_FRAME_R8]
    mov r9,  qword ptr [rax + AMD64_FRAME_R9]
    mov r10, qword ptr [rax + AMD64_FRAME_R10]
    mov r11, qword ptr [rax + AMD64_FRAME_R11]
    mov r12, qword ptr [rax + AMD64_FRAME_R12]
    mov r13, qword ptr [rax + AMD64_FRAME_R13]
    mov r14, qword ptr [rax + AMD64_FRAME_R14]
    mov r15, qword ptr [rax + AMD64_FRAME_R15]
    mov rdx, qword ptr [rax + AMD64_FRAME_RDX]
    mov rcx, qword ptr [rax + AMD64_FRAME_RCX]
    mov rax, qword ptr [rax + AMD64_FRAME_RAX]
    ret

PUBLIC Rc95LdrAmd64DisableInterrupts
Rc95LdrAmd64DisableInterrupts:
    cli
    cld
    ret

PUBLIC Rc95LdrAmd64ReadCr4
Rc95LdrAmd64ReadCr4:
    mov rax, cr4
    ret

PUBLIC Rc95LdrAmd64HaltForever
Rc95LdrAmd64HaltForever:
    cli
Amd64HaltLoop:
    hlt
    jmp Amd64HaltLoop

/* Exclusive end of the identity-mapped transition and fatal return code. */
PUBLIC Rc95LdrAmd64TransferEnd
Rc95LdrAmd64TransferEnd:
END


