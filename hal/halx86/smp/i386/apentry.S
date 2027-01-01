/*
 * PROJECT:     ReactOS HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     i386 Application Processor (AP) spinup setup
 * COPYRIGHT:   Copyright 2021 Victor Perevertkin <victor.perevertkin@reactos.org>
 *              Copyright 2021-2023 Justin Miller <justin.miller@reactos.org>
 */

#include <asm.inc>
#include <ks386.inc>

#define ZERO_OFFSET(f) (f - _HalpAPEntry16)
#define PS(f) (f - _HalpAPEntryData)

PUBLIC _HalpAPEntry16
PUBLIC _HalpAPEntryData
PUBLIC _HalpAPEntry32
PUBLIC _HalpAPEntry16End
PUBLIC _HalpHiberAPEntry32

.code16
_HalpAPEntry16:
    cli
    cld

    /* Calculate the flat base address, the upper half of ebp is not defined by a move from cs */
    xor ebp, ebp
    mov bp, cs
    shl ebp, 4

    /* Use flat addressing */
    xor eax, eax
    mov ds, eax

#ifdef _USE_ML
    data32 lgdt fword ptr cs:[ZERO_OFFSET(Gdtr)]
    data32 lidt fword ptr cs:[ZERO_OFFSET(Idtr)]
#else
    /* CS override, operand-size override, LGDT/LIDT disp16. */
    .byte HEX(2e), HEX(66), HEX(0f), HEX(01), HEX(16)
    .short ZERO_OFFSET(Gdtr)
    .byte HEX(2e), HEX(66), HEX(0f), HEX(01), HEX(1e)
    .short ZERO_OFFSET(Idtr)
#endif

#ifdef _X86PAE_
    /* Every AP starts with its own CR4 and EFER reset. NX must be enabled
       before the first page walk through the BSP's kernel mappings. */
    mov eax, 1
    cpuid
    and edx, HEX(00000171) /* FPU | TSC | MSR | PAE | CMPXCHG8B */
    cmp edx, HEX(00000171)
    jne PaeApUnsupported
    mov eax, HEX(80000000)
    cpuid
    cmp eax, HEX(80000001)
    jb PaeApUnsupported
    mov eax, HEX(80000001)
    cpuid
    test edx, HEX(00100000)
    jz PaeApUnsupported
    mov ecx, HEX(c0000080)
    rdmsr
    or eax, HEX(800)
    wrmsr
    jmp PaeApReady
PaeApUnsupported:
    cli
    hlt
    jmp PaeApUnsupported
PaeApReady:
#endif

    /* Install the required paging controls before loading the temporary
       CR3. PAE interprets CR3 as a PDPT, not a page directory. */
#ifdef _USE_ML
    mov eax, cs:[ZERO_OFFSET(BootstrapCr4)]
#else
    /* MOV EAX, moffs16, with CS and operand-size overrides. */
    .byte HEX(2e), HEX(66), HEX(a1)
    .short ZERO_OFFSET(BootstrapCr4)
#endif
    mov cr4, eax
#ifdef _USE_ML
    mov eax, cs:[ZERO_OFFSET(PageTableRoot)]
#else
    /* MOV EAX, moffs16, with CS and operand-size overrides. */
    .byte HEX(2e), HEX(66), HEX(a1)
    .short ZERO_OFFSET(PageTableRoot)
#endif
    mov cr3, eax

    mov eax, cr0
    or eax, HEX(80000001) /* CR0_PG | CR0_PE */
    mov cr0, eax

.align 4
    /* Long jump, 32bit address */
    .byte HEX(66)
    .byte HEX(EA)
_HalpAPEntryData:
_APEntryJump32Offset:
    .long 0
_APEntryJump32Segment:
    .long 8
SelfPtr:
    .long 0
PageTableRoot:
    .long 0
BootstrapCr4:
    .long 0
ProcessorState:
    .long 0
Gdtr_Pad:
    .short 0 // Pad
Gdtr:
    .short 0 // Limit
    .long 0 // Base
Idtr_Pad:
    .short 0 // Pad
Idtr:
    .short 0 // Limit
    .long 0 // Base
_HalpAPEntry16End:
.endcode16

.code32
_HalpAPEntry32:
    /* Set the Ring 0 DS/ES/SS Segment */
    mov ax, HEX(10)
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov gs, ax

    /* Load ProcessorState pointer */
#ifdef _USE_ML
    mov esi, [ebp + ZERO_OFFSET(ProcessorState)]
#else
    /* MOV ESI, [EBP + disp32]. */
    .byte HEX(8b), HEX(b5)
    .long ZERO_OFFSET(ProcessorState)
#endif

    mov eax, [esi + PsContextFrame + CsSegDs]
    mov ds, eax
    mov eax, [esi + PsContextFrame + CsSegEs]
    mov es, eax
    mov eax, [esi + PsContextFrame + CsSegSs]
    mov ss, eax
    mov eax, [esi + PsContextFrame + CsSegFs]
    mov fs, eax
    mov eax, [esi + PsContextFrame + CsSegGs]
    mov gs, eax

    /* Write CR registers with ProcessorState values */
    mov eax, [esi + PsSpecialRegisters + SrCr3]
    mov cr3, eax
    mov eax, [esi + PsSpecialRegisters + SrCr4]
    mov cr4, eax

    /* The AP starts with caches disabled (CD/NW), use the BSP's settings */
    mov eax, [esi + PsSpecialRegisters + SrCr0]
    or eax, HEX(80000001) /* CR0_PG | CR0_PE */
    mov cr0, eax

    /* Load debug registers */
    mov eax, [esi + PsSpecialRegisters + SrKernelDr0]
    mov dr0, eax
    mov eax, [esi + PsSpecialRegisters + SrKernelDr1]
    mov dr1, eax
    mov eax, [esi + PsSpecialRegisters + SrKernelDr2]
    mov dr2, eax
    mov eax, [esi + PsSpecialRegisters + SrKernelDr3]
    mov dr3, eax
    mov eax, [esi + PsSpecialRegisters + SrKernelDr6]
    mov dr6, eax
    mov eax, [esi + PsSpecialRegisters + SrKernelDr7]
    mov dr7, eax

    /* Load TSS */
    ltr word ptr [esi + PsSpecialRegisters + SrTr]

    /* Load AP Stack */
    mov esp, [esi + PsContextFrame + CsEsp]

    /* Load flags (the stack is valid now) */
    mov eax, [esi + PsContextFrame + CsEflags]
    push eax
    popfd

    /* Load Eip and push it as a "return" address */
    mov eax, [esi + PsContextFrame + CsEip]
    push eax

    /* Set up all GP registers */
    xor edi, edi
    xor esi, esi
    xor ebp, ebp
    xor ebx, ebx
    xor edx, edx
    xor ecx, ecx
    xor eax, eax

    /* Jump into the kernel */
    ret
/* High-half resume entry, selected directly by the SIPI far jump. */
_HalpHiberAPEntry32:
    mov ax, HEX(10)
    mov ds, ax
    mov es, ax
    mov ss, ax
#ifdef _USE_ML
    mov esi, [ebp + ZERO_OFFSET(ProcessorState)]
#else
    .byte HEX(8b), HEX(b5)
    .long ZERO_OFFSET(ProcessorState)
#endif
    mov eax, [esi + PsSpecialRegisters + SrCr3]
    mov cr3, eax
    mov eax, [esi + PsSpecialRegisters + SrCr4]
    mov cr4, eax
    mov eax, [esi + PsSpecialRegisters + SrCr0]
    and eax, HEX(FFFFFFF3)
    mov cr0, eax
    mov eax, [esi + PsSpecialRegisters + SrCr2]
    mov cr2, eax
    mov esp, [esi + PsContextFrame + CsEsp]
    mov eax, [esi + PsSpecialRegisters + SrGdtr + 4]
    movzx ecx, word ptr [esi + PsSpecialRegisters + SrTr]
    and byte ptr [eax + ecx + 5], HEX(FD)
    ltr cx
    lldt word ptr [esi + PsSpecialRegisters + SrLdtr]
    mov ax, word ptr [esi + PsContextFrame + CsSegDs]
    mov ds, ax
    mov ax, word ptr [esi + PsContextFrame + CsSegEs]
    mov es, ax
    mov ax, word ptr [esi + PsContextFrame + CsSegFs]
    mov fs, ax
    mov ax, word ptr [esi + PsContextFrame + CsSegGs]
    mov gs, ax
    mov ax, word ptr [esi + PsContextFrame + CsSegSs]
    mov ss, ax
    push dword ptr [esi + PsContextFrame + CsEflags]
    movzx eax, word ptr [esi + PsContextFrame + CsSegCs]
    push eax
    push dword ptr [esi + PsContextFrame + CsEip]
    mov edi, [esi + PsContextFrame + CsEdi]
    mov ebp, [esi + PsContextFrame + CsEbp]
    mov ebx, [esi + PsContextFrame + CsEbx]
    mov edx, [esi + PsContextFrame + CsEdx]
    mov ecx, [esi + PsContextFrame + CsEcx]
    mov eax, [esi + PsContextFrame + CsEax]
    mov esi, [esi + PsContextFrame + CsEsi]
    iretd
END
