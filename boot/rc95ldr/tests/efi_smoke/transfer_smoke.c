/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Executes Rc95LdrAmd64TransferValidated under real firmware
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * EFI test application (smoke build only). It exercises the GNU-assembler build
 * of winload/arch/amd64/transfer.S for real: it fills a register frame with
 * distinct values, hands the routine the *current* CR3 (UEFI identity maps all
 * memory, so the "kernel" stub is reachable), and the stub verifies on arrival
 * that every general-purpose register and the stack pointer are exactly what
 * the frame asked for, that interrupts are off, and that EFER.NXE is set. The
 * result goes to QEMU's debug console (port 0xE9) and the VM is then stopped.
 */
#include <stdint.h>
#include "rc95ldrarchprepare.h"

extern void Rc95LdrAmd64TransferValidated(const RC95LDR_AMD64_REGISTER_FRAME *Frame,
                                          uint64_t Cr3, uint32_t EnableNx,
                                          uint32_t TextTrace);

static void Out(char C) { __asm__ volatile("outb %0, $0xe9" : : "a"(C)); }
static void Str(const char *S) { while (*S) Out(*S++); }

#define M(n) (0x1111111111111100ull + (n))

/* The stub runs with the frame's registers live. It is plain assembly so no
 * compiler-generated instruction can touch a register before it is captured:
 * every GPR is stored first, then flags and EFER are read. */
uint64_t SeenRegs[16];
uint64_t ExpectedRsp;
uint64_t SeenFlagsRaw, SeenEferRaw;
void KernelStub(void);
__asm__(
    ".text\n"
    ".globl KernelStub\n"
    "KernelStub:\n"
    "  mov %rax, SeenRegs+0(%rip)\n"
    "  mov %rbx, SeenRegs+8(%rip)\n"
    "  mov %rcx, SeenRegs+16(%rip)\n"
    "  mov %rdx, SeenRegs+24(%rip)\n"
    "  mov %rsi, SeenRegs+32(%rip)\n"
    "  mov %rdi, SeenRegs+40(%rip)\n"
    "  mov %rbp, SeenRegs+48(%rip)\n"
    "  mov %rsp, SeenRegs+56(%rip)\n"
    "  mov %r8,  SeenRegs+64(%rip)\n"
    "  mov %r9,  SeenRegs+72(%rip)\n"
    "  mov %r10, SeenRegs+80(%rip)\n"
    "  mov %r11, SeenRegs+88(%rip)\n"
    "  mov %r12, SeenRegs+96(%rip)\n"
    "  mov %r13, SeenRegs+104(%rip)\n"
    "  mov %r14, SeenRegs+112(%rip)\n"
    "  mov %r15, SeenRegs+120(%rip)\n"
    "  pushfq\n"
    "  pop %rax\n"
    "  mov %rax, SeenFlagsRaw(%rip)\n"
    "  mov $0xC0000080, %ecx\n"
    "  rdmsr\n"
    "  shl $32, %rdx\n"
    "  or %rdx, %rax\n"
    "  mov %rax, SeenEferRaw(%rip)\n"
    "  jmp KernelStubDone\n");

__attribute__((used, noreturn)) void KernelStubDone(void)
{
    unsigned I, Bad = 0;
    /* RSP is the frame's value exactly (the staged return address was consumed
     * by RET); the other fifteen are the distinct patterns. */
    for (I = 0; I < 16; ++I) {
        uint64_t Want = I == 7 ? ExpectedRsp : M(I + 1u);
        if (SeenRegs[I] != Want) Bad |= 1u << I;
    }
    if (SeenFlagsRaw & 0x200u) Bad |= 0x20000u;    /* IF must be clear */
    if (!(SeenEferRaw & 0x800u)) Bad |= 0x40000u;  /* NXE set by the routine */
    Str(Bad ? "TRANSFER FAIL mask=" : "TRANSFER OK");
    if (Bad) { int S; for (S = 20; S >= 0; S -= 4) Out("0123456789abcdef"[(Bad >> S) & 15u]); }
    Out('\n');
    __asm__ volatile("outl %0, %1" : : "a"((uint32_t)0), "Nd"((uint16_t)0xf4)); /* isa-debug-exit */
    for (;;) __asm__ volatile("hlt");
}

typedef struct { uint64_t Signature; } EFI_TABLE_HEADER_STUB;

__attribute__((aligned(16))) static uint8_t NewStack[16384];

uint64_t EfiMain(void *ImageHandle, void *SystemTable)
{
    static RC95LDR_AMD64_REGISTER_FRAME Frame;
    uint64_t Cr3;
    (void)ImageHandle; (void)SystemTable;
    Str("TRANSFER START\n");
    Frame.Rax = M(1); Frame.Rbx = M(2); Frame.Rcx = M(3); Frame.Rdx = M(4); Frame.Rsi = M(5);
    Frame.Rdi = M(6); Frame.Rbp = M(7);
    Frame.Rsp = (uint64_t)(uintptr_t)(NewStack + sizeof(NewStack) - 8u);  /* 8 mod 16, like a call target */
    Frame.R8 = M(9); Frame.R9 = M(10); Frame.R10 = M(11); Frame.R11 = M(12); Frame.R12 = M(13);
    Frame.R13 = M(14); Frame.R14 = M(15); Frame.R15 = M(16);
    ExpectedRsp = Frame.Rsp;
    Frame.Rip = (uint64_t)(uintptr_t)KernelStub;
    __asm__ volatile("mov %%cr3, %0" : "=r"(Cr3));
    Rc95LdrAmd64TransferValidated(&Frame, Cr3, 1u, 0u);
    Str("TRANSFER RETURNED\n");          /* must never happen */
    for (;;) __asm__ volatile("hlt");
}
