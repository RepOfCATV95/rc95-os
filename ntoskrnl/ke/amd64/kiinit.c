/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ke/amd64/kiinit.c
 * PURPOSE:         Kernel Initialization for x86 CPUs
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#include <reactos/rc95ldr/loaderblock.h>
#define NDEBUG
#include <debug.h>

#define REQUIRED_FEATURE_BITS (KF_RDTSC|KF_CR4|KF_CMPXCHG8B|KF_XMMI|KF_XMMI64| \
                               KF_LARGE_PAGE|KF_FAST_SYSCALL|KF_GLOBAL_PAGE| \
                               KF_CMOV|KF_PAT|KF_MMX|KF_FXSR|KF_NX_BIT|KF_MTRR)

/* GLOBALS *******************************************************************/

/* Spinlocks used only on X86 */
KSPIN_LOCK KiFreezeExecutionLock;


KIPCR KiInitialPcr;

/* RC95LDR enters long mode with a firmware transition GDT, not an NT GDT
 * or TSS. Keep the replacement in kernel-owned resident storage so later
 * reclamation of loader data cannot invalidate the active descriptors.
 * Selector offsets are the AMD64 KGDT64_* ABI defined in ndk/amd64/ketypes.h.
 */
static DECLSPEC_ALIGN(16) ULONG64 KiRc95BootGdt[14] =
{
    0, 0,
    0x00AF9B000000FFFFULL, /* 0x10: ring 0 64-bit code */
    0x00CF93000000FFFFULL, /* 0x18: ring 0 data */
    0x00CFFB000000FFFFULL, /* 0x20: ring 3 compatibility code */
    0x00CFF3000000FFFFULL, /* 0x28: ring 3 data */
    0x00AFFB000000FFFFULL, /* 0x30: ring 3 64-bit code */
    0,                    /* 0x38: reserved */
    0, 0,                 /* 0x40: 16-byte TSS descriptor */
    0x00CFF3000000FFFFULL, /* 0x50: compatibility TEB */
    0,
    0, 0                  /* 0x60: unused LDT */
};
static DECLSPEC_ALIGN(16) KTSS64 KiRc95BootTss;
static BOOLEAN KiRc95BootTraceEnabled;
static BOOLEAN KiRc95NativeBiosBoot;
static BOOLEAN KiRc95BootVgaMapped;
static PVOID KiRc95RuntimeVga;
extern ULONG KiRc95LoaderValidationDetail;

/* Keep a resident copy: blue-screen display resets the boot video and
 * phase-one INIT code may already have been discarded. */
CHAR KiRc95LastBootPhase[96];

CODE_SEG("INIT")
VOID NTAPI
KiRc95RememberBootPhase(const CHAR *Message)
{
    ULONG i;
    for (i = 0; i < sizeof(KiRc95LastBootPhase) - 1 && Message[i]; ++i)
        KiRc95LastBootPhase[i] = Message[i];
    KiRc95LastBootPhase[i] = '\0';
}

/* No HAL, debugger, pool, or boot video calls are safe at the first C
 * instruction. Leave the progress line intact and write a separate row. */
CODE_SEG("INIT")
VOID NTAPI
KiRc95BootTrace(const CHAR *Message)
{
    volatile USHORT *Screen;
    ULONG i;
    KiRc95RememberBootPhase(Message);
    if (!KiRc95BootTraceEnabled) return;
    if (KiRc95BootVgaMapped)
        Screen = (volatile USHORT *)(ULONG_PTR)RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL;
    else if (KiRc95RuntimeVga)
        Screen = KiRc95RuntimeVga;
    else
        return;
    Screen += 8 * 80;
    for (i = 0; i < 80 && *Message; ++i)
        Screen[i] = (USHORT)(0x0F00 | (UCHAR)*Message++);
    for (; i < 80; ++i)
        Screen[i] = 0x0F20;
}

CODE_SEG("INIT")
BOOLEAN NTAPI
KiRc95IsNativeBiosBoot(VOID)
{
    return KiRc95NativeBiosBoot;
}

CODE_SEG("INIT")
BOOLEAN NTAPI
KiRc95IsBootTraceEnabled(VOID)
{
    return KiRc95BootTraceEnabled;
}

CODE_SEG("INIT")
PVOID NTAPI
KiRc95GetBootVgaAddress(VOID)
{
    return KiRc95BootVgaMapped ?
        (PVOID)(ULONG_PTR)RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL : NULL;
}

/* Leave no debug MMIO mapping in the memory manager's permanent direct map.
 * The native bootstrap installs the recursive four-level PTE mapping. */
CODE_SEG("INIT")
VOID NTAPI
KiRc95ReleaseBootVgaMapping(VOID)
{
    if (KiRc95BootVgaMapped)
    {
        const ULONG64 Va = RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL;
        volatile ULONG64 *Pte = (volatile ULONG64 *)(ULONG_PTR)
            (0xfffff68000000000ULL + ((Va & 0x0000ffffffffffffULL) >> 9));
        *Pte = 0;
        __invlpg((PVOID)(ULONG_PTR)Va);
        KiRc95BootVgaMapped = FALSE;
    }
}

CODE_SEG("INIT")
VOID NTAPI
KiRc95ResumeBootTrace(VOID)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    if (!KiRc95BootTraceEnabled || KiRc95RuntimeVga)
        return;
    PhysicalAddress.QuadPart = RC95LDR_RC95_AMD64_BOOT_VGA_PHYSICAL;
    KiRc95RuntimeVga = MmMapIoSpace(PhysicalAddress, PAGE_SIZE, MmNonCached);

    /* Do not lose diagnostics if the normal mapping cannot be allocated. */
    if (KiRc95RuntimeVga)
        KiRc95ReleaseBootVgaMapping();
}

CODE_SEG("INIT")
VOID NTAPI
KiRc95FinishBootTrace(VOID)
{
    KiRc95ReleaseBootVgaMapping();
    KiRc95BootTraceEnabled = FALSE;
    if (KiRc95RuntimeVga)
    {
        MmUnmapIoSpace(KiRc95RuntimeVga, PAGE_SIZE);
        KiRc95RuntimeVga = NULL;
    }
}

VOID NTAPI KiRc95LoadBootSegments(VOID);

/* Boot and double-fault/NMI/DPC stack */
UCHAR DECLSPEC_ALIGN(16) KiP0BootStackData[KERNEL_STACK_SIZE] = {0};
UCHAR DECLSPEC_ALIGN(16) KiP0DoubleFaultStackData[KERNEL_STACK_SIZE] = {0};
static UCHAR DECLSPEC_ALIGN(16) KiP0NmiStackData[KERNEL_STACK_SIZE] = {0};
static UCHAR DECLSPEC_ALIGN(16) KiP0McheckStackData[KERNEL_STACK_SIZE] = {0};
static UCHAR DECLSPEC_ALIGN(16) KiP0DpcStackData[KERNEL_STACK_SIZE] = {0};
PVOID KiP0BootStack = &KiP0BootStackData[KERNEL_STACK_SIZE];
PVOID KiP0DoubleFaultStack = &KiP0DoubleFaultStackData[KERNEL_STACK_SIZE];

ULONGLONG BootCycles, BootCyclesEnd;

VOID NTAPI KiInitializeSegments(VOID);
VOID NTAPI KiSystemCallEntry64(VOID);
VOID NTAPI KiSystemCallEntry32(VOID);

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
KiInitMachineDependent(VOID)
{
    /* Check for large page support */
    if (KeFeatureBits & KF_LARGE_PAGE)
    {
        /* FIXME: Support this */
        DPRINT("Large Page support detected but not yet taken advantage of!\n");
    }

    /* Check for global page support */
    if (KeFeatureBits & KF_GLOBAL_PAGE)
    {
        /* FIXME: Support this */
        DPRINT("Global Page support detected but not yet taken advantage of!\n");
    }

    /* Check if we have MTRR */
    if (KeFeatureBits & KF_MTRR)
    {
        /* FIXME: Support this */
        DPRINT("MTRR support detected but not yet taken advantage of!\n");
    }

    /* Check for PAT and/or MTRR support */
    if (KeFeatureBits & KF_PAT)
    {
        /* The PAT layout is programmed per CPU by KiInitializeCpu. */
        ASSERT(__readmsr(MSR_PAT) ==
               ((PAT_WB << 0)  | (PAT_WC << 8) | (PAT_UCM << 16) | (PAT_UC << 24) |
                (PAT_WB << 32) | (PAT_WC << 40) | (PAT_UCM << 48) | (PAT_UC << 56)));
    }

//        /* Allocate the IOPM save area */
//        Ki386IopmSaveArea = ExAllocatePoolWithTag(PagedPool,
//                                                  IOPM_SIZE,
//                                                  '  eK');
//        if (!Ki386IopmSaveArea)
//        {
//            /* Bugcheck. We need this for V86/VDM support. */
//            KeBugCheckEx(NO_PAGES_AVAILABLE, 2, IOPM_SIZE, 0, 0);
//        }

}

static
VOID
KiInitializePcr(
    _Out_ PKIPCR Pcr,
    _In_ ULONG ProcessorNumber,
    _In_ PKGDTENTRY64 GdtBase,
    _In_ PKIDTENTRY64 IdtBase,
    _In_ PKTSS64 TssBase,
    _In_ PKTHREAD IdleThread,
    _In_ PVOID DpcStack)
{
    /* Zero out the PCR */
    RtlZeroMemory(Pcr, sizeof(KIPCR));

    /* Set pointers to ourselves */
    Pcr->Self = (PKPCR)Pcr;
    Pcr->CurrentPrcb = &Pcr->Prcb;

    /* Set the PCR Version */
    Pcr->MajorVersion = PCR_MAJOR_VERSION;
    Pcr->MinorVersion = PCR_MINOR_VERSION;

    /* Set the PRCB Version */
    Pcr->Prcb.MajorVersion = PRCB_MAJOR_VERSION;
    Pcr->Prcb.MinorVersion = PRCB_MINOR_VERSION;

    /* Set the Build Type */
    Pcr->Prcb.BuildType = 0;
#ifndef CONFIG_SMP
    Pcr->Prcb.BuildType |= PRCB_BUILD_UNIPROCESSOR;
#endif
#if DBG
    Pcr->Prcb.BuildType |= PRCB_BUILD_DEBUG;
#endif

    /* Set the Processor Number and current Processor Mask */
    Pcr->Prcb.Number = (UCHAR)ProcessorNumber;
    Pcr->Prcb.SetMember = 1ULL << ProcessorNumber;

    /* Set GDT and IDT base */
    Pcr->GdtBase = GdtBase;
    Pcr->IdtBase = IdtBase;

    /* Set TssBase */
    Pcr->TssBase = TssBase;

    Pcr->Prcb.RspBase = Pcr->TssBase->Rsp0; // FIXME

    /* Set DPC Stack */
    Pcr->Prcb.DpcStack = DpcStack;

    /* Setup the processor set */
    Pcr->Prcb.MultiThreadProcessorSet = Pcr->Prcb.SetMember;

    /* Clear DR6/7 to cleanup bootloader debugging */
    Pcr->Prcb.ProcessorState.SpecialRegisters.KernelDr6 = 0;
    Pcr->Prcb.ProcessorState.SpecialRegisters.KernelDr7 = 0;

    /* Initialize MXCSR (all exceptions masked) */
    Pcr->Prcb.MxCsr = INITIAL_MXCSR;

    /* Set the Current Thread */
    Pcr->Prcb.CurrentThread = IdleThread;

    /* Initialize start cycles */
    Pcr->Prcb.StartCycles = __rdtsc();

    /* Start us out at PASSIVE_LEVEL */
    Pcr->Irql = PASSIVE_LEVEL;
}

VOID
NTAPI
KiInitializeCpu(PKIPCR Pcr)
{
    ULONG64 Pat;
    ULONG64 FeatureBits;
    INT CpuInfo[4];

    /* Initialize gs */
    KiInitializeSegments();

    /* Set GS base */
    __writemsr(MSR_GS_BASE, (ULONG64)Pcr);
    __writemsr(MSR_GS_SWAP, (ULONG64)Pcr);

    /* Detect and set the CPU Type */
    KiSetProcessorType();

    /* Get the processor features for this CPU */
    FeatureBits = KiGetFeatureBits();

    /* Check if we support all needed features */
    if ((FeatureBits & REQUIRED_FEATURE_BITS) != REQUIRED_FEATURE_BITS)
    {
        /* The legacy BSP may still have the loader's IDT here.
         * Install the kernel debug-service trap before attempting DPRINT1. */
        if (Pcr->Prcb.Number == 0)
            KeInitExceptions();

        DPRINT1("CPU doesn't have needed features! Has: 0x%I64x, required: 0x%I64x\n",
                FeatureBits, (ULONG64)REQUIRED_FEATURE_BITS);

        /* Preserve the feature masks even when KD is not initialized. */
        KeBugCheckEx(0, (ULONG_PTR)FeatureBits,
                     (ULONG_PTR)REQUIRED_FEATURE_BITS, 0, 0);
    }

    /* Set DEP to always on */
    SharedUserData->NXSupportPolicy = NX_SUPPORT_POLICY_ALWAYSON;
    FeatureBits |= KF_NX_ENABLED;

    /* Save feature bits */
    Pcr->Prcb.FeatureBits = (ULONG)FeatureBits;
    Pcr->Prcb.FeatureBitsHigh = FeatureBits >> 32;

    /* Enable fx save restore support */
    __writecr4(__readcr4() | CR4_FXSR);

    /* Enable XMMI exceptions */
    __writecr4(__readcr4() | CR4_XMMEXCPT);

    /* Enable Write-Protection */
    __writecr0(__readcr0() | CR0_WP);

    /* Disable fpu monitoring */
    __writecr0(__readcr0() & ~CR0_MP);

    /* Disable x87 fpu exceptions */
    __writecr0(__readcr0() & ~CR0_NE);

    /* Check if XSAVE is supported */
    if (FeatureBits & KF_XSTATE)
    {
        /* Enable CR4.OSXSAVE[Bit 18] */
        __writecr4(__readcr4() | CR4_XSAVE);
    }

    /* LDT is unused */
    __lldt(0);

    /* Do not inherit a firmware SYSENTER target. AMD64 native syscalls use
     * LSTAR; a compatibility-mode SYSENTER on SEP-capable CPUs must fault
     * in user mode until an x86 ABI provider can translate it. */
    __cpuid(CpuInfo, 1);
    if (CpuInfo[3] & (1 << 11)) /* CPUID.01H:EDX.SEP */
        __writemsr(0x174, 0); /* IA32_SYSENTER_CS */

    /* Set the systemcall entry points */
    __writemsr(MSR_LSTAR, (ULONG64)KiSystemCallEntry64);
    __writemsr(MSR_CSTAR, (ULONG64)KiSystemCallEntry32);

    __writemsr(MSR_STAR, ((ULONG64)KGDT64_R0_CODE << 32) |
                         ((ULONG64)(KGDT64_R3_CMCODE|RPL_MASK) << 48));

    /* Set the flags to be cleared when doing a syscall */
    __writemsr(MSR_SYSCALL_MASK, EFLAGS_IF_MASK | EFLAGS_TF | EFLAGS_DF | EFLAGS_NESTED_TASK);

    /* Enable syscall instruction and no-execute support */
    __writemsr(MSR_EFER, __readmsr(MSR_EFER) | MSR_SCE | MSR_NXE);

    /* Initialize the PAT */
    Pat = (PAT_WB << 0)  | (PAT_WC << 8) | (PAT_UCM << 16) | (PAT_UC << 24) |
          (PAT_WB << 32) | (PAT_WC << 40) | (PAT_UCM << 48) | (PAT_UC << 56);
    __writemsr(MSR_PAT, Pat);

    /* Initialize MXCSR */
    _mm_setcsr(INITIAL_MXCSR);

    KeSetCurrentIrql(PASSIVE_LEVEL);
}

static
VOID
KiInitializeTss(
    _In_ PKIPCR Pcr,
    _Out_ PKTSS64 Tss,
    _In_ PVOID InitialStack,
    _In_ PVOID DoubleFaultStack,
    _In_ PVOID McheckStack,
    _In_ PVOID NmiStack)
{
    PKGDTENTRY64 TssEntry;

    /* Get pointer to the GDT entry */
    TssEntry = KiGetGdtEntry(Pcr->GdtBase, KGDT64_SYS_TSS);

    /* Initialize the GDT entry */
    KiInitGdtEntry(TssEntry, (ULONG64)Tss, sizeof(KTSS64), AMD64_TSS, 0);

    /* Zero out the TSS */
    RtlZeroMemory(Tss, sizeof(KTSS64));

    /* FIXME: I/O Map? */
    Tss->IoMapBase = sizeof(KTSS64);

    /* Setup ring 0 stack pointer */
    Tss->Rsp0 = (ULONG64)InitialStack;

    /* Setup a stack for Double Fault Traps */
    Tss->Ist[1] = (ULONG64)DoubleFaultStack;

    /* Setup a stack for CheckAbort Traps */
    Tss->Ist[2] = (ULONG64)McheckStack;

    /* Setup a stack for NMI Traps */
    Tss->Ist[3] = (ULONG64)NmiStack;
}

CODE_SEG("INIT")
VOID
KiInitializeProcessorBootStructures(
    _In_ ULONG ProcessorNumber,
    _Out_ PKIPCR Pcr,
    _In_ PKGDTENTRY64 GdtBase,
    _In_ PKIDTENTRY64 IdtBase,
    _In_ PKTSS64 TssBase,
    _In_ PKTHREAD IdleThread,
    _In_ PVOID KernelStack,
    _In_ PVOID DpcStack,
    _In_ PVOID DoubleFaultStack,
    _In_ PVOID McheckStack,
    _In_ PVOID NmiStack)
{
    /* Initialize the PCR */
    KiInitializePcr(Pcr,
                    ProcessorNumber,
                    GdtBase,
                    IdtBase,
                    TssBase,
                    IdleThread,
                    DpcStack);


    /* Setup the TSS descriptor and entries */
    KiInitializeTss(Pcr,
                    TssBase,
                    KernelStack,
                    DoubleFaultStack,
                    McheckStack,
                    NmiStack);
    Pcr->Prcb.RspBase = TssBase->Rsp0;
}

CODE_SEG("INIT")
static
VOID
KiInitializeP0BootStructures(
    _Inout_opt_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ BOOLEAN Rc95Boot)
{
    KDESCRIPTOR GdtDescriptor = {{0},0,0}, IdtDescriptor = {{0},0,0};
    PKGDTENTRY64 TssEntry;
    PKTSS64 TssBase;

    /* Set the initial stack, idle thread and process for processor 0 */
    if (LoaderBlock)
    {
        LoaderBlock->KernelStack = (ULONG_PTR)KiP0BootStack;
        LoaderBlock->Thread = (ULONG_PTR)&KiInitialThread;
        LoaderBlock->Process = (ULONG_PTR)&KiInitialProcess.Pcb;
        LoaderBlock->Prcb = (ULONG_PTR)&KiInitialPcr.Prcb;
    }
    else
    {
        /* The native BSP installs the resident descriptors before validating
         * the loader graph. Boot data fields are assigned after consumption. */
        ASSERT(Rc95Boot);
    }

    if (Rc95Boot)
    {
        /* The transition GDT has only four entries and no TSS. Never read
         * selector 0x40 from it. KeInitExceptions installs the kernel IDT
         * after GS/PCR initialization. */
        GdtDescriptor.Base = KiRc95BootGdt;
        GdtDescriptor.Limit = sizeof(KiRc95BootGdt) - 1;
        TssBase = &KiRc95BootTss;
        TssBase->Rsp0 = (ULONG64)KiP0BootStack;
    }
    else
    {
        __sgdt(&GdtDescriptor.Limit);
        __sidt(&IdtDescriptor.Limit);
        TssEntry = KiGetGdtEntry(GdtDescriptor.Base, KGDT64_SYS_TSS);
        TssBase = KiGetGdtDescriptorBase(TssEntry);
    }

    /* Initialize PCR and TSS */
    KiInitializeProcessorBootStructures(0,
                                        &KiInitialPcr,
                                        GdtDescriptor.Base,
                                        IdtDescriptor.Base,
                                        TssBase,
                                        &KiInitialThread.Tcb,
                                        KiP0BootStack,
                                        &KiP0DpcStackData[KERNEL_STACK_SIZE],
                                        KiP0DoubleFaultStack,
                                        &KiP0McheckStackData[KERNEL_STACK_SIZE],
                                        &KiP0NmiStackData[KERNEL_STACK_SIZE]);

    if (Rc95Boot)
    {
        __lgdt(&GdtDescriptor.Limit);
        KiRc95LoadBootSegments();
        /* KeInitExceptions uses KeGetPcr(). The processor is still running
         * with interrupts disabled; install the kernel IDT before the CPU
         * feature probes or first SharedUserData access can fault. */
        __writemsr(MSR_GS_BASE, (ULONG64)&KiInitialPcr);
        __writemsr(MSR_GS_SWAP, (ULONG64)&KiInitialPcr);
        KeInitExceptions();
    }
}

CODE_SEG("INIT")
VOID
NTAPI
KiInitializeKernelMachineDependent(
    IN PKPRCB Prcb,
    IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    ULONG64 FeatureBits = KeFeatureBits;

    /* Set boot-level flags */
    KeI386CpuType = Prcb->CpuType;
    KeI386CpuStep = Prcb->CpuStep;
    KeProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
    KeProcessorLevel = (USHORT)Prcb->CpuType;
    if (Prcb->CpuID)
        KeProcessorRevision = Prcb->CpuStep;

    /* Set basic CPU Features that user mode can read */
    SharedUserData->ProcessorFeatures[PF_FLOATING_POINT_PRECISION_ERRATA] = FALSE;
    SharedUserData->ProcessorFeatures[PF_FLOATING_POINT_EMULATED] = FALSE;
    SharedUserData->ProcessorFeatures[PF_COMPARE_EXCHANGE_DOUBLE] = TRUE;
    SharedUserData->ProcessorFeatures[PF_MMX_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_MMX) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_XMMI_INSTRUCTIONS_AVAILABLE] =
        ((FeatureBits & KF_FXSR) && (FeatureBits & KF_XMMI)) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_3DNOW_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_3DNOW) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_RDTSC_INSTRUCTION_AVAILABLE] = TRUE;
    SharedUserData->ProcessorFeatures[PF_PAE_ENABLED] = TRUE; // ???
    SharedUserData->ProcessorFeatures[PF_XMMI64_INSTRUCTIONS_AVAILABLE] =
        ((FeatureBits & KF_FXSR) && (FeatureBits & KF_XMMI64)) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_SSE_DAZ_MODE_AVAILABLE] = FALSE; // ???
    SharedUserData->ProcessorFeatures[PF_NX_ENABLED] = TRUE;
    SharedUserData->ProcessorFeatures[PF_SSE3_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_SSE3) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_COMPARE_EXCHANGE128] =
        (FeatureBits & KF_CMPXCHG16B) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_COMPARE64_EXCHANGE128] = FALSE; // ???
    SharedUserData->ProcessorFeatures[PF_CHANNELS_ENABLED] = FALSE; // ???
    SharedUserData->ProcessorFeatures[PF_XSAVE_ENABLED] =
        (FeatureBits & KF_XSTATE) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_SECOND_LEVEL_ADDRESS_TRANSLATION] =
        (FeatureBits & KF_SLAT) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_VIRT_FIRMWARE_ENABLED] =
        (FeatureBits & KF_VIRT_FIRMWARE_ENABLED) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_RDWRFSGSBASE_AVAILABLE] =
        (FeatureBits & KF_RDWRFSGSBASE) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_FASTFAIL_AVAILABLE] = TRUE;
    SharedUserData->ProcessorFeatures[PF_RDRAND_INSTRUCTION_AVAILABLE] =
        (FeatureBits & KF_RDRAND) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_RDTSCP_INSTRUCTION_AVAILABLE] =
        (FeatureBits & KF_RDTSCP) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_RDPID_INSTRUCTION_AVAILABLE] = FALSE; // ???
    SharedUserData->ProcessorFeatures[PF_SSSE3_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_SSSE3) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_SSE4_1_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_SSE4_1) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_SSE4_2_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_SSE4_2) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_AVX_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_AVX) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_AVX2_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_AVX2) ? TRUE : FALSE;
    SharedUserData->ProcessorFeatures[PF_AVX512F_INSTRUCTIONS_AVAILABLE] =
        (FeatureBits & KF_AVX512F) ? TRUE : FALSE;

    /* Set the default NX policy (opt-in) */
    SharedUserData->NXSupportPolicy = NX_SUPPORT_POLICY_OPTIN;

    /* Check if NPX is always on */
    if (strstr(KeLoaderBlock->LoadOptions, "NOEXECUTE=ALWAYSON"))
    {
        /* Set it always on */
        SharedUserData->NXSupportPolicy = NX_SUPPORT_POLICY_ALWAYSON;
        Prcb->FeatureBits |= KF_NX_ENABLED;
    }
    else if (strstr(KeLoaderBlock->LoadOptions, "NOEXECUTE=OPTOUT"))
    {
        /* Set it in opt-out mode */
        SharedUserData->NXSupportPolicy = NX_SUPPORT_POLICY_OPTOUT;
        Prcb->FeatureBits |= KF_NX_ENABLED;
    }
    else if ((strstr(KeLoaderBlock->LoadOptions, "NOEXECUTE=OPTIN")) ||
             (strstr(KeLoaderBlock->LoadOptions, "NOEXECUTE")))
    {
        /* Set the feature bits */
        Prcb->FeatureBits |= KF_NX_ENABLED;
    }
    else if ((strstr(KeLoaderBlock->LoadOptions, "NOEXECUTE=ALWAYSOFF")) ||
             (strstr(KeLoaderBlock->LoadOptions, "EXECUTE")))
    {
        /* Set disabled mode */
        SharedUserData->NXSupportPolicy = NX_SUPPORT_POLICY_ALWAYSOFF;
        Prcb->FeatureBits |= KF_NX_DISABLED;
    }

#if DBG
    /* Print applied kernel features/policies and boot CPU features */
    KiReportCpuFeatures(Prcb);
#endif
}

static LDR_DATA_TABLE_ENTRY LdrCoreEntries[3];

void
KiInitModuleList(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    PLIST_ENTRY Entry;
    ULONG i;

    /* Initialize the list head */
    InitializeListHead(&PsLoadedModuleList);

    /* Loop the first 3 entries */
    for (Entry = LoaderBlock->LoadOrderListHead.Flink, i = 0;
         Entry != &LoaderBlock->LoadOrderListHead && i < 3;
         Entry = Entry->Flink, i++)
    {
        /* Get the data table entry */
        LdrEntry = CONTAINING_RECORD(Entry,
                                     LDR_DATA_TABLE_ENTRY,
                                     InLoadOrderLinks);

        /* Copy the entry */
        LdrCoreEntries[i] = *LdrEntry;

        /* Insert the copy into the list */
        InsertTailList(&PsLoadedModuleList, &LdrCoreEntries[i].InLoadOrderLinks);
    }
}

CODE_SEG("INIT")
DECLSPEC_NORETURN
VOID
NTAPI
KiSystemStartup(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    ULONG Cpu;
    PKTHREAD InitialThread;
    ULONG64 InitialStack;
    PKIPCR Pcr;
    BOOLEAN Rc95Boot = FALSE;

    /* Only the BSP records the beginning of boot. */
    if (!KeNumberProcessors)
        BootCycles = __rdtsc();

    if (*(PULONG)LoaderBlock == RC95LDR_RC95_LOADER_BLOCK_SIGNATURE)
    {
        const RC95LDR_RC95_NATIVE_LOADER_BLOCK *NativeBlock =
            (const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)LoaderBlock;
        Rc95Boot = TRUE;
        KiRc95BootVgaMapped = (NativeBlock->Architecture == 2u &&
            !NativeBlock->FirmwareIsUefi &&
            (NativeBlock->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF)) != 0;
        KiRc95NativeBiosBoot = KiRc95BootVgaMapped;
        KiRc95BootTraceEnabled = KiRc95BootVgaMapped &&
            (NativeBlock->Flags & RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE);
        KiRc95BootTrace("RC95: kernel entry reached; installing GDT, TSS and IDT");
        /* The firmware IDTR and GDT may refer to unmapped low memory now.
         * Do not traverse the native graph or bugcheck before installing
         * resident processor descriptors and GS. */
        KiInitialThread.Tcb.ApcState.Process = &KiInitialProcess.Pcb;
        KiInitializeP0BootStructures(NULL, TRUE);
        KiRc95BootTrace("RC95: kernel descriptors installed; validating loader block");
        LoaderBlock = KiRc95ConsumeLoaderBlock(LoaderBlock);
        if (!LoaderBlock)
        {
            CHAR Message[] = "RC95: kernel rejected translated loader block: 00000000";
            ULONG i, Detail = KiRc95LoaderValidationDetail;
            for (i = 0; i < 8; ++i)
                Message[sizeof(Message) - 9 + i] =
                    "0123456789ABCDEF"[(Detail >> (28 - i * 4)) & 15];
            KiRc95BootTrace(Message);
            /* Report a native block error with resident descriptors installed. */
            KeBugCheckEx(RC95LDR_INVALID_SIGNATURE, RC95LDR_RC95_LOADER_BLOCK_SIGNATURE,
                         Detail, 0, 0);
        }
    }

    /* Get the current CPU number */
    Cpu = KeNumberProcessors;
    if (Cpu >= MAXIMUM_PROCESSORS)
        KeBugCheckEx(MULTIPROCESSOR_CONFIGURATION_NOT_SUPPORTED,
                     Cpu, MAXIMUM_PROCESSORS, 0, 0);
    KeNumberProcessors++;

    /* LoaderBlock initialization for Cpu 0 */
    if (Cpu == 0)
    {
        /* Save the loader block */
        KeLoaderBlock = LoaderBlock;

        /* Native BSP descriptors are already active. Never reinitialize the
         * live PCR/TSS merely to publish them to the consumed NT block. */
        if (Rc95Boot)
        {
            LoaderBlock->KernelStack = (ULONG_PTR)KiP0BootStack;
            LoaderBlock->Thread = (ULONG_PTR)&KiInitialThread;
            LoaderBlock->Process = (ULONG_PTR)&KiInitialProcess.Pcb;
            LoaderBlock->Prcb = (ULONG_PTR)&KiInitialPcr.Prcb;
            KiRc95BootTrace("RC95: loader block accepted; initializing CPU");
        }
        else
            KiInitializeP0BootStructures(LoaderBlock, FALSE);
    }

    /* Get Pcr from loader block */
    Pcr = CONTAINING_RECORD(LoaderBlock->Prcb, KIPCR, Prcb);

    /* The AP is now executing at a resident kernel address. Leave the
     * shared low-memory trampoline page tables before HAL or MM accesses
     * recursive aliases, and before the BSP reuses the low stub. */
    if (Cpu != 0)
        __writecr3(Pcr->Prcb.ProcessorState.SpecialRegisters.Cr3);

    /* Set the PRCB for this Processor */
    KiProcessorBlock[Cpu] = &Pcr->Prcb;

    /* Save the initial thread */
    InitialThread = (PKTHREAD)LoaderBlock->Thread;

    /* Set us as the current process */
    InitialThread->ApcState.Process = (PVOID)LoaderBlock->Process;

    /* Initialize the CPU features */
    KiInitializeCpu(Pcr);

    /* Initial setup for the boot CPU */
    if (Cpu == 0)
    {
        /* Set global feature bits */
        KeFeatureBits = (ULONG64)Pcr->Prcb.FeatureBitsHigh << 32 |
                        Pcr->Prcb.FeatureBits;

        /* Initialize the module list (ntos, hal, kdcom) */
        KiInitModuleList(LoaderBlock);

        /* RC95 initialized its kernel-owned IDT before the CPU probes. */
        if (!Rc95Boot)
            KeInitExceptions();
    }

    /* Acquire lock */
    while (InterlockedBitTestAndSet64((PLONG64)&KiFreezeExecutionLock, 0))
    {
        /* Loop until lock is free */
        while ((*(volatile KSPIN_LOCK*)&KiFreezeExecutionLock) & 1);
    }

    /* Initialize the Processor with HAL */
    if (Cpu == 0) KiRc95BootTrace("RC95: CPU initialized; entering HAL processor setup");
    HalInitializeProcessor(Cpu, KeLoaderBlock);

    /* The BSP must be active during phase zero. APs publish their active
     * bit only after their interrupt and idle-thread state is ready. */
    if (Cpu == 0)
        KeActiveProcessors |= 1ULL;

    /* Release lock */
    InterlockedAnd64((PLONG64)&KiFreezeExecutionLock, 0);

    if (Cpu == 0)
    {
        KiRc95BootTrace("RC95: HAL processor setup complete; initializing debugger");
        /* Initialize debugging system */
        KdInitSystem(0, KeLoaderBlock);

        /* Check for break-in */
        if (KdPollBreakIn()) DbgBreakPointWithStatus(DBG_STATUS_CONTROL_C);
    }

    DPRINT1("Pcr = %p, Gdt = %p, Idt = %p, Tss = %p\n",
           Pcr, Pcr->GdtBase, Pcr->IdtBase, Pcr->TssBase);

    /* Raise to HIGH_LEVEL */
    KfRaiseIrql(HIGH_LEVEL);

    /* Machine specific kernel initialization */
    if (Cpu == 0) KiInitializeKernelMachineDependent(&Pcr->Prcb, LoaderBlock);

    /* Initialize extended state management */
    KiInitializeXStateConfiguration(Cpu);

    /* Calculate the initial stack pointer */
    InitialStack = ALIGN_DOWN_BY(LoaderBlock->KernelStack - KeXStateLength, 64);

    /* Switch to new kernel stack and start kernel bootstrapping */
    if (Cpu == 0) KiRc95BootTrace("RC95: CPU state ready; switching to resident kernel stack");
    KiSwitchToBootStack(InitialStack);
}




