#include "rc95ldrwinload.h"
#include "rc95ldrresume.h"
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__i386__) || defined(__x86_64__)
#include <cpuid.h>
#endif

#ifdef RC95LDR_RESUME_SYNTHETIC
extern int Rc95LdrTestCpuid(uint32_t,uint32_t,uint32_t*,uint32_t*);
extern uint64_t Rc95LdrTestEfer(void);
extern uint64_t Rc95LdrTestCr4(void);
#endif

static int ResumeCpuid(uint32_t Leaf, uint32_t Subleaf, uint32_t *C, uint32_t *D)
{
#if defined(RC95LDR_RESUME_SYNTHETIC)
    return Rc95LdrTestCpuid(Leaf,Subleaf,C,D);
#elif defined(_MSC_VER)
    int R[4];
    __cpuid(R, (int)(Leaf & 0x80000000u));
    if ((uint32_t)R[0] < Leaf) return 0;
    __cpuidex(R, (int)Leaf, (int)Subleaf);
    *C=(uint32_t)R[2]; *D=(uint32_t)R[3];
    return 1;
#elif defined(__i386__) || defined(__x86_64__)
    unsigned A,B;
    if (__get_cpuid_max(Leaf & 0x80000000u, 0) < Leaf) return 0;
    __cpuid_count(Leaf,Subleaf,A,B,*C,*D);
    return 1;
#else
    (void)Leaf; (void)Subleaf; (void)C; (void)D;
    return 0;
#endif
}

/* The v4 image does not expose an independently validated saved EFER
 * contract here. Preserve the active NX policy rather than guessing it
 * or changing EFER while executing through the loader's page tables. */
static RC95LDR_STATUS ResumeNxPreflight(uint32_t Machine, uint64_t Cr4)
{
    uint32_t C,D;
    uint64_t Efer;
    if (Machine == RC95LDR_HIBER_MACHINE_I386 && !(Cr4 & (1u<<5)))
        return Rc95LdrSuccess; /* Legacy 32-bit entries have no NX bit. */
    /* PAE predates NX. On IA-32, leave NX unavailable/disabled
       and rely on platform validation of the saved paging entries.
       Never access EFER on processors without advertised NX support. */
    if (!ResumeCpuid(0x80000001u,0,&C,&D) || !(D & (1u<<20)))
        return Machine == RC95LDR_HIBER_MACHINE_I386 ?
            Rc95LdrSuccess : Rc95LdrUnsupported;
    if (!ResumeCpuid(1,0,&C,&D) || !(D & (1u<<5)))
        return Rc95LdrUnsupported; /* MSR instructions */
#if defined(RC95LDR_RESUME_SYNTHETIC)
    Efer = Rc95LdrTestEfer();
#elif defined(_MSC_VER)
    Efer = __readmsr(0xc0000080u);
#elif defined(__i386__) || defined(__x86_64__)
    {
        uint32_t Lo,Hi;
        __asm__ volatile("rdmsr" : "=a"(Lo), "=d"(Hi) : "c"(0xc0000080u));
        Efer = ((uint64_t)Hi<<32) | Lo;
    }
#else
    return Rc95LdrUnsupported;
#endif
    /* Fail before restoring memory if NX entries could be reserved.
       Exact saved NX policy requires a versioned image contract. */
    return (Machine == RC95LDR_HIBER_MACHINE_I386 || (Efer & (1ULL<<11))) ?
        Rc95LdrSuccess : Rc95LdrUnsupported;
}

RC95LDR_STATUS Rc95LdrResumeCapabilityPreflight(uint32_t Machine, uint64_t Cr4, uint32_t Flags)
{
    uint32_t C,D;
    if (!ResumeCpuid(1,0,&C,&D)) return Rc95LdrUnsupported;
    if (((Cr4 & (1u<<4)) && !(D & (1u<<3))) || /* PSE */
        ((Cr4 & (1u<<5)) && !(D & (1u<<6))) || /* PAE */
        ((Cr4 & (1u<<7)) && !(D & (1u<<13))) || /* PGE */
        ((Cr4 & (1u<<9)) && !(D & (1u<<24))) || /* OSFXSR */
        ((Cr4 & (1u<<10)) && !(D & (1u<<25))) || /* OSXMMEXCPT */
        ((Flags & RC95LDR_HIBER_FLAG_HAS_FPU_STATE) && !(D & 1u)) ||
        ((Flags & RC95LDR_HIBER_FLAG_HAS_FX_STATE) &&
         (!(D & (1u<<24)) || !(Cr4 & (1u<<9)))))
        return Rc95LdrUnsupported;
    if (Machine == RC95LDR_HIBER_MACHINE_AMD64) {
        if (!ResumeCpuid(0x80000001u,0,&C,&D) || !(D & (1u<<29)))
            return Rc95LdrUnsupported;
        if ((Cr4 & (1u<<12)) &&
            (!ResumeCpuid(7,0,&C,&D) || !(C & (1u<<16))))
            return Rc95LdrUnsupported;
    } else if (Machine != RC95LDR_HIBER_MACHINE_I386)
        return Rc95LdrUnsupported;
    return ResumeNxPreflight(Machine,Cr4);
}


RC95LDR_STATUS Rc95LdrResumePagingPreflight(uint32_t Machine, uint64_t SavedCr4)
{
    uint64_t ActiveCr4;
    uint64_t Mask;
#if defined(RC95LDR_RESUME_SYNTHETIC)
    if (Machine == RC95LDR_HIBER_MACHINE_I386) Mask=1u<<5;
    else if (Machine == RC95LDR_HIBER_MACHINE_AMD64) Mask=(1u<<12)|(1u<<17);
    else return Rc95LdrUnsupported;
#elif defined(_M_IX86) || defined(__i386__)
    if (Machine != RC95LDR_HIBER_MACHINE_I386) return Rc95LdrUnsupported;
    Mask = 1u << 5;
#elif defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    if (Machine != RC95LDR_HIBER_MACHINE_AMD64) return Rc95LdrUnsupported;
    Mask = (1u << 12) | (1u << 17);
#else
    (void)Machine; (void)SavedCr4;
    return Rc95LdrUnsupported;
#endif
#if defined(RC95LDR_RESUME_SYNTHETIC)
    ActiveCr4=Rc95LdrTestCr4();
#elif defined(_MSC_VER)
    ActiveCr4 = (uintptr_t)__readcr4();
#elif defined(__i386__) || defined(__x86_64__)
    { uintptr_t Value; __asm__ volatile("mov %%cr4, %0" : "=r"(Value)); ActiveCr4=Value; }
#else
    return Rc95LdrUnsupported;
#endif
    return ((ActiveCr4 ^ SavedCr4) & Mask) ? Rc95LdrUnsupported : Rc95LdrSuccess;
}


/*
 * Default architecture callback for RC95LDR WINLOAD platform adapters.
 * All image and processor-state validation is performed by resume.c before
 * this last, deliberately non-returning transition.
 */
#ifndef RC95LDR_RESUME_SYNTHETIC
RC95LDR_STATUS Rc95LdrRestoreProcessorState(
    void *Context,
    uint32_t Machine,
    const void *ProcessorState,
    uint32_t ProcessorStateSize,
    uint32_t Flags,
    uint32_t FxStateOffset,
    uint64_t ResumeFlagPhysicalAddress)
{
    (void)Context;
    (void)ResumeFlagPhysicalAddress;

    if (!ProcessorState)
        return Rc95LdrInvalidParameter;

#if defined(_M_IX86) || defined(_X86_) || defined(__i386__) || defined(i386)
    {
        uint32_t trampolineFlags = 0;
        if (Machine != RC95LDR_HIBER_MACHINE_I386 ||
            ProcessorStateSize != 0x320u)
            return Rc95LdrUnsupported;
        if (Flags & RC95LDR_HIBER_FLAG_HAS_FPU_STATE)
            trampolineFlags |= 0x01u;
        if (Flags & RC95LDR_HIBER_FLAG_HAS_FX_STATE) {
            if (!(Flags & RC95LDR_HIBER_FLAG_HAS_FPU_STATE) ||
                FxStateOffset != 0x320u)
                return Rc95LdrCorruptData;
            trampolineFlags |= 0x02u;
        } else if (FxStateOffset != 0) {
            return Rc95LdrCorruptData;
        }
        Rc95LdrI386ResumeTrampoline(ProcessorState, trampolineFlags);
    }
#elif defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
    if (Machine != RC95LDR_HIBER_MACHINE_AMD64 ||
        ProcessorStateSize != 0x5B0u ||
        (Flags & (RC95LDR_HIBER_FLAG_HAS_FPU_STATE |
                  RC95LDR_HIBER_FLAG_HAS_FX_STATE)) !=
                 (RC95LDR_HIBER_FLAG_HAS_FPU_STATE |
                  RC95LDR_HIBER_FLAG_HAS_FX_STATE) ||
        FxStateOffset != 0x5B0u)
        return Rc95LdrUnsupported;
    Rc95LdrAmd64ResumeTrampoline(ProcessorState, 0x02u);
#else
    (void)Machine;
    (void)ProcessorStateSize;
    (void)Flags;
    (void)FxStateOffset;
    return Rc95LdrUnsupported;
#endif

    /* Reaching this line means the architecture trampoline returned illegally. */
    return Rc95LdrUnsupported;
}

#endif
