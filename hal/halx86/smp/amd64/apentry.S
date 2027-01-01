/*
 * PROJECT:     ReactOS HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AMD64 Application Processor (AP) real-mode/long-mode trampoline
 *
 * The SIPI vector enters HalpAPEntry16 with CS:IP = physical-page:0000.
 * HalStartNextProcessor copies this complete block to a page below 1 MB and
 * fills HALP_AP_ENTRY_DATA. PageTableRoot must be a PML4 that contains the
 * kernel mappings and an identity mapping for the low-stub pages.
 *
 * The low-memory data layout is deliberately fixed; keep it synchronized
 * with HALP_AP_ENTRY_DATA in spinup.c:
 *   00 Jump64Offset       ULONG  physical address of HalpAPEntry32
 *   04 Jump64Selector     USHORT (8)
 *   06 Reserved           USHORT
 *   08 PageTableRoot      ULONG  physical PML4 address (below 4 GB)
 *   0C GdtrPad            USHORT
 *   0E GdtrLimit          USHORT
 *   10 GdtrBase           ULONG  physical address of GDT
 *   14 BootstrapCr4       ULONG  CR4.PAE (plus CR4.LA57 for 5-level paging)
 *   18 ProcessorState     ULONG64 KPROCESSOR_STATE pointer
 *   20 LoaderBlock        ULONG64 LOADER_PARAMETER_BLOCK pointer
 *   28 PcrBase            ULONG64 base address for IA32_GS_BASE
 *   30 Gdt                three 64-bit descriptors
 *   48 RestartEntry       resident resume entry or zero for cold startup
 *
 * The temporary root (PML4 or PML5 for LA57) remains active after the
 * transition. It must preserve the kernel's normal high-half mappings while
 * adding the low-stub identity mapping, because execution continues in this
 * copied page until the final jump to KiSystemStartup.
 */

#include <asm.inc>
#include <ksamd64.inc>

#ifdef _USE_ML
#define AP_EMIT8 DB
#define AP_EMIT16 DW
#define AP_EMIT32 DD
#define AP_EMIT64 DQ
#define AP_ALIGN ALIGN
#else
#define AP_EMIT8 .byte
#define AP_EMIT16 .short
#define AP_EMIT32 .long
#define AP_EMIT64 .quad
#define AP_ALIGN .align
#endif


#define ZERO_OFFSET(f) (f - HalpAPEntry16)

PUBLIC HalpAPEntry16
PUBLIC HalpAPEntryData
PUBLIC HalpAPEntry32
PUBLIC HalpAPEntry16End
PUBLIC HalpHiberAPEntry64


/*
 * This part is copied verbatim to the SIPI page. Use instruction bytes for
 * 16-bit real mode because this source is assembled in the AMD64 code mode.
 */
.code
HalpAPEntry16:
    AP_EMIT8 HEX(FA)                                   /* cli */
    AP_EMIT8 HEX(FC)                                   /* cld */
    AP_EMIT8 HEX(8C), HEX(C8)                          /* mov ax, cs */
    AP_EMIT8 HEX(8E), HEX(D8)                          /* mov ds, ax */

    /* Load the temporary GDT (base is a physical address below 1 MB). */
    AP_EMIT8 HEX(66), HEX(0F), HEX(01), HEX(16)        /* lgdt fword ptr [disp16] */
    AP_EMIT16 ZERO_OFFSET(HalpAPEntryData + HEX(0E))

    /* Enable PAE (and LA57 when requested via BootstrapCr4) while CR0.PG = 0
     * before loading CR3 and activating long-mode paging. */
    AP_EMIT8 HEX(0F), HEX(20), HEX(E0)                 /* mov eax, cr4 */
    AP_EMIT8 HEX(66), HEX(0B), HEX(06)                 /* or eax, dword ptr [BootstrapCr4] */
    AP_EMIT16 ZERO_OFFSET(HalpAPEntryData + HEX(14))
    AP_EMIT8 HEX(66), HEX(0D)                          /* or eax, CR4.PAE */
    AP_EMIT32 HEX(20)
    AP_EMIT8 HEX(0F), HEX(22), HEX(E0)                 /* mov cr4, eax */

    AP_EMIT8 HEX(66), HEX(A1)                          /* mov eax, [PageTableRoot] */
    AP_EMIT16 ZERO_OFFSET(HalpAPEntryData + HEX(08))
    AP_EMIT8 HEX(0F), HEX(22), HEX(D8)                 /* mov cr3, eax */

    /* Enable long mode and NX support. */
    AP_EMIT8 HEX(66), HEX(B9)                          /* mov ecx, MSR_EFER */
    AP_EMIT32 HEX(C0000080)
    AP_EMIT8 HEX(0F), HEX(32)                          /* rdmsr */
    AP_EMIT8 HEX(66), HEX(0D)                          /* or eax, EFER_LME | EFER_NXE */
    AP_EMIT32 HEX(900)
    AP_EMIT8 HEX(0F), HEX(30)                          /* wrmsr */

    /* Paging and protected mode activate long mode with LME already set. */
    AP_EMIT8 HEX(0F), HEX(20), HEX(C0)                 /* mov eax, cr0 */
    AP_EMIT8 HEX(66), HEX(0D)                          /* or eax, CR0_PG | CR0_PE */
    AP_EMIT32 HEX(80000001)
    AP_EMIT8 HEX(0F), HEX(22), HEX(C0)                 /* mov cr0, eax */

    /* Far jump through the low-memory pointer into the 64-bit code segment. */
    AP_EMIT8 HEX(66), HEX(FF), HEX(2E)                 /* jmp fword ptr [disp16] */
    AP_EMIT16 ZERO_OFFSET(HalpAPEntryData)

AP_ALIGN 8

HalpAPEntryData:
    AP_EMIT32 0                                         /* Jump64Offset */
    AP_EMIT16 8                                        /* Jump64Selector */
    AP_EMIT16 0                                        /* Reserved */
    AP_EMIT32 0                                         /* PageTableRoot */
    AP_EMIT16 0                                        /* GdtrPad */
    AP_EMIT16 0                                        /* GdtrLimit */
    AP_EMIT32 0                                         /* GdtrBase */
    AP_EMIT32 HEX(20)                                   /* BootstrapCr4 */
    AP_EMIT64 0                                         /* ProcessorState */
    AP_EMIT64 0                                         /* LoaderBlock */
    AP_EMIT64 0                                         /* PcrBase */
    AP_EMIT64 0                                         /* GDT: null descriptor */
    AP_EMIT64 HEX(00209A0000000000)                     /* GDT: 64-bit ring-0 code */
    AP_EMIT64 HEX(0000920000000000)                     /* GDT: ring-0 data */
    AP_EMIT64 0                                        /* RestartEntry */

AP_ALIGN 16

/*
 * Long-mode entry. The low stub is identity mapped by PageTableRoot.
 * RSP and the first argument are loaded from the KPROCESSOR_STATE context
 * created by KeStartAllProcessors.
 */
.code64
HalpAPEntry32:
    cli
    cld

#ifdef _USE_ML
    lea rbx, [HalpAPEntryData]
#else
    lea rbx, [rip + HalpAPEntryData]
#endif
    mov rsi, qword ptr [rbx + HEX(18)]                 /* KPROCESSOR_STATE */
    test rsi, rsi
    jz HalpAPHalt

    /* SIPI does not establish a usable stack. Install the already mapped
     * private stack before descriptor loads, exceptions or any PUSH. */
    mov rsp, qword ptr [rsi + PsContextFrame + CxRsp]
    test rsp, rsp
    jz HalpAPHalt

    /* A resume AP must leave the SIPI identity page before switching CR3. */
    mov rax, qword ptr [rbx + HEX(48)]
    test rax, rax
    jnz HalpAPResumeJump
    jmp HalpAPColdEntry
HalpAPResumeJump:
    jmp rax
HalpAPColdEntry:
    /* Load the AP's private descriptor tables. KDESCRIPTOR's hardware
     * pseudo-descriptor starts at the Limit field (structure offset + 6).
     */
    lgdt lXdtPrefix [rsi + PsGdtr + 6]
    lidt lXdtPrefix [rsi + PsIdtr + 6]

    /* Re-load the cloned kernel page tables with the low stub mapped. */
    mov eax, dword ptr [rbx + HEX(08)]
    test eax, eax
    jz HalpAPHalt
    mov cr3, rax

    /* CR4.LA57 cannot change while CR0.PG is set. Fail closed if the active
     * paging mode disagrees with the BSP's saved CR4 before writing CR4. */
    mov rax, cr4
    xor rax, qword ptr [rsi + PsCr4]
    test eax, HEX(1000)
    jnz HalpAPHalt

    /* Keep PAE (and LA57 when active) enabled with the BSP's CR4 policy. */
    mov rax, qword ptr [rsi + PsCr4]
    or eax, HEX(20)
    mov cr4, rax

    mov rax, qword ptr [rsi + PsCr0]
    and eax, HEX(FFFFFFF3)                          /* clear EM and TS */
    or eax, HEX(80000023)                          /* PG, PE, MP and NE */
    mov cr0, rax

    /* Restore the processor's debug registers. */
    mov rax, qword ptr [rsi + PsKernelDr0]
    mov dr0, rax
    mov rax, qword ptr [rsi + PsKernelDr1]
    mov dr1, rax
    mov rax, qword ptr [rsi + PsKernelDr2]
    mov dr2, rax
    mov rax, qword ptr [rsi + PsKernelDr3]
    mov dr3, rax
    mov rax, qword ptr [rsi + PsKernelDr6]
    mov dr6, rax
    mov rax, qword ptr [rsi + PsKernelDr7]
    mov dr7, rax

    /* Install the AP's PCR in the architectural GS base before any kernel
     * code can access GS:[...] (the startup code uses the PCR immediately).
     */
    mov rax, qword ptr [rbx + HEX(28)]
    test rax, rax
    jz HalpAPHalt
    mov ecx, HEX(C0000101)                          /* IA32_GS_BASE */
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ecx, HEX(C0000102)                          /* IA32_KERNEL_GS_BASE */
    xor eax, eax
    xor edx, edx
    wrmsr

    /* Initialize the floating-point/SSE control state before entering C. */
    fninit
    ldmxcsr dword ptr [rsi + PsMxCsr]

    /* Install the AP's task and local descriptor registers. */
    mov ax, word ptr [rsi + PsTr]
    ltr ax
    mov ax, word ptr [rsi + PsLdtr]
    lldt ax

    /* Far return loads the AP's kernel code selector from its context. */
    movzx eax, word ptr [rsi + PsContextFrame + CxSegCs]
    push rax
#ifdef _USE_ML
    lea rax, [HalpAPSegmentsReady]
#else
    lea rax, [rip + HalpAPSegmentsReady]
#endif
    push rax
    AP_EMIT8 HEX(48), HEX(CB)                         /* retfq */

HalpAPSegmentsReady:
    /* Load the data selectors only after the AP's GDT is active. */
    mov ax, word ptr [rsi + PsContextFrame + CxSegDs]
    mov ds, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegEs]
    mov es, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegFs]
    mov fs, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegGs]
    mov gs, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegSs]
    mov ss, ax

    /* Loading GS can replace the hidden base. Restore the PCR address
     * after loading the final selectors, before entering the C kernel. */
    mov rax, qword ptr [rbx + HEX(28)]
    mov ecx, HEX(C0000101)
    mov rdx, rax
    shr rdx, 32
    wrmsr

    /* The far return consumed its temporary stack entries. */
    mov r11, qword ptr [rsi + PsContextFrame + CxRip]
    mov rcx, qword ptr [rsi + PsContextFrame + CxRcx]

    /* Enter KiSystemStartup with interrupts still disabled. Other volatile
     * registers are unspecified at this kernel entry point.
     */
    mov eax, dword ptr [rsi + PsContextFrame + CxEFlags]
    push rax
    popfq

    xor eax, eax
    xor edx, edx
    xor ebx, ebx
    xor ebp, ebp
    xor r8, r8
    xor r9, r9
    xor r10, r10
    xor r12, r12
    xor r13, r13
    xor r14, r14
    xor r15, r15
    jmp r11

HalpAPHalt:
    cli
HalpAPHaltLoop:
    hlt
    jmp HalpAPHaltLoop

HalpAPEntry16End:

/* Resident high-half continuation. RSI points at the saved state; no
 * instruction or data in the shared low page is accessed from here on. */
HalpHiberAPEntry64:
    mov rax, [rsi + PsCr3]
    mov cr3, rax
    mov rax, [rsi + PsCr4]
    mov cr4, rax
    mov rax, [rsi + PsCr0]
    and eax, HEX(FFFFFFF3)
    mov cr0, rax
    mov rax, [rsi + PsCr2]
    mov cr2, rax
    mov rax, [rsi + PsCr8]
    mov cr8, rax
    lgdt lXdtPrefix [rsi + PsGdtr + 6]
    lidt lXdtPrefix [rsi + PsIdtr + 6]
    mov rax, [rsi + PsGdtr + 8]
    movzx ecx, word ptr [rsi + PsTr]
    and byte ptr [rax + rcx + 5], HEX(FD)
    ltr cx
    lldt word ptr [rsi + PsLdtr]
    mov ax, word ptr [rsi + PsContextFrame + CxSegDs]
    mov ds, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegEs]
    mov es, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegFs]
    mov fs, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegGs]
    mov gs, ax
    mov ax, word ptr [rsi + PsContextFrame + CxSegSs]
    mov ss, ax
    mov ecx, HEX(C0000101)
    mov rax, [rsi + PsSpecialRegisters + SrMsrGsBase]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ecx, HEX(C0000102)
    mov rax, [rsi + PsSpecialRegisters + SrMsrGsSwap]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    ldmxcsr [rsi + PsContextFrame + CxMxCsr]
    movaps xmm0, [rsi + PsContextFrame + CxXmm0]
    movaps xmm1, [rsi + PsContextFrame + CxXmm1]
    movaps xmm2, [rsi + PsContextFrame + CxXmm2]
    movaps xmm3, [rsi + PsContextFrame + CxXmm3]
    movaps xmm4, [rsi + PsContextFrame + CxXmm4]
    movaps xmm5, [rsi + PsContextFrame + CxXmm5]
    movaps xmm6, [rsi + PsContextFrame + CxXmm6]
    movaps xmm7, [rsi + PsContextFrame + CxXmm7]
    movaps xmm8, [rsi + PsContextFrame + CxXmm8]
    movaps xmm9, [rsi + PsContextFrame + CxXmm9]
    movaps xmm10, [rsi + PsContextFrame + CxXmm10]
    movaps xmm11, [rsi + PsContextFrame + CxXmm11]
    movaps xmm12, [rsi + PsContextFrame + CxXmm12]
    movaps xmm13, [rsi + PsContextFrame + CxXmm13]
    movaps xmm14, [rsi + PsContextFrame + CxXmm14]
    movaps xmm15, [rsi + PsContextFrame + CxXmm15]

    /* Build the long-mode IRET frame below the saved stack pointer. */
    mov rsp, [rsi + PsContextFrame + CxRsp]
    movzx eax, word ptr [rsi + PsContextFrame + CxSegSs]
    push rax
    push qword ptr [rsi + PsContextFrame + CxRsp]
    mov eax, [rsi + PsContextFrame + CxEFlags]
    push rax
    movzx eax, word ptr [rsi + PsContextFrame + CxSegCs]
    push rax
    push qword ptr [rsi + PsContextFrame + CxRip]
    mov rbx, [rsi + PsContextFrame + CxRbx]
    mov rbp, [rsi + PsContextFrame + CxRbp]
    mov rdi, [rsi + PsContextFrame + CxRdi]
    mov r8, [rsi + PsContextFrame + CxR8]
    mov r9, [rsi + PsContextFrame + CxR9]
    mov r10, [rsi + PsContextFrame + CxR10]
    mov r11, [rsi + PsContextFrame + CxR11]
    mov r12, [rsi + PsContextFrame + CxR12]
    mov r13, [rsi + PsContextFrame + CxR13]
    mov r14, [rsi + PsContextFrame + CxR14]
    mov r15, [rsi + PsContextFrame + CxR15]
    mov rdx, [rsi + PsContextFrame + CxRdx]
    mov rcx, [rsi + PsContextFrame + CxRcx]
    mov rax, [rsi + PsContextFrame + CxRax]
    mov rsi, [rsi + PsContextFrame + CxRsi]
    iretq

END
