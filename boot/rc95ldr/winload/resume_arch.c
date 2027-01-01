#include "rc95ldrwinload.h"
#include "rc95ldrresume.h"
#include "rc95ldrhiberstage.h"
#include <reactos/hibersmpformat.h>
#include <string.h>
#include "rc95ldrx86intrin.h"

#ifdef RC95LDR_RESUME_SYNTHETIC
extern int Rc95LdrTestCpuid(uint32_t,uint32_t,uint32_t*,uint32_t*);
extern uint64_t Rc95LdrTestEfer(void);
extern uint64_t Rc95LdrTestCr4(void);
#endif

static int ResumeCpuid(uint32_t Leaf, uint32_t Subleaf, uint32_t *C, uint32_t *D)
{
#if defined(RC95LDR_RESUME_SYNTHETIC)
    return Rc95LdrTestCpuid(Leaf,Subleaf,C,D);
#elif RC95LDR_BUILD_X86
    uint32_t A, B;
    return Rc95LdrCpuidQuery(Leaf, Subleaf, &A, &B, C, D);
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
static RC95LDR_STATUS PrepareSealedEnvironment(RC95LDR_HIBER_STAGE *stage,
    uint64_t *entry,uint64_t *environment)
{
    RC95LDR_STATUS status;
    uint64_t cr4=0;
    unsigned mode;
    uintptr_t copyStart,copyEnd,resumeStart,resumeEnd;
    if(!entry||!environment)return Rc95LdrInvalidParameter;
    *entry=*environment=0;
    if(!stage||!stage->Sealed)return Rc95LdrInvalidParameter;
#if defined(_M_IX86) || defined(__i386__)
    {uint32_t value;memcpy(&value,stage->State+0x2d8,4);cr4=value;}
    if(cr4&32u)return Rc95LdrUnsupported;
    mode=2;
    copyStart=(uintptr_t)Rc95LdrHiberCopy32Start;
    copyEnd=(uintptr_t)Rc95LdrHiberCopy32End;
    resumeStart=(uintptr_t)Rc95LdrI386ResumeTrampoline;
    resumeEnd=(uintptr_t)Rc95LdrI386ResumeTrampolineEnd;
#elif defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    memcpy(&cr4,stage->State+0x18,8);
    if(cr4&((1u<<17)|(1u<<18)))return Rc95LdrUnsupported;
    mode=(cr4&4096u)?5:4;
    copyStart=(uintptr_t)Rc95LdrHiberCopy64Start;
    copyEnd=(uintptr_t)Rc95LdrHiberCopy64End;
    resumeStart=(uintptr_t)Rc95LdrAmd64ResumeTrampoline;
    resumeEnd=(uintptr_t)Rc95LdrAmd64ResumeTrampolineEnd;
#else
    return Rc95LdrUnsupported;
#endif
    status=Rc95LdrResumeCapabilityPreflight(stage->Machine,cr4,stage->Flags);
    if(status!=Rc95LdrSuccess)return status;
    status=Rc95LdrResumePagingPreflight(stage->Machine,cr4);
    if(status!=Rc95LdrSuccess)return status;
    if(copyEnd<=copyStart||resumeEnd<=resumeStart)return Rc95LdrCorruptData;
    return Rc95LdrHiberPrepareCopyEnvironment(stage,mode,
        (const void*)copyStart,copyEnd-copyStart,
        (const void*)resumeStart,resumeEnd-resumeStart,entry,environment);
}

RC95LDR_STATUS Rc95LdrPrepareNativeHiberEnvironment(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request,
    RC95LDR_HIBER_STAGE *stage,uint64_t *entry,uint64_t *environment)
{
    RC95LDR_STATUS s;
    if(!entry||!environment)return Rc95LdrInvalidParameter;
    *entry=*environment=0;
    s=Rc95LdrStageHibernationImage(p,request,stage);
    return s==Rc95LdrSuccess?PrepareSealedEnvironment(stage,entry,environment):s;
}

RC95LDR_STATUS Rc95LdrTryNativeHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request)
{
    RC95LDR_HIBER_STAGE stage;
    RC95LDR_STATUS s;
    uint64_t entry=0,env=0;
    /* No native provider may enter this route just by offering an
       allocator. A certified final transfer callback is mandatory. */
    if(!p||p->StructureSize<sizeof(*p)||!p->ExitHiberFirmwareAndTransfer||
       !p->HiberMaxPhysical)return Rc95LdrUnsupported;
    s=Rc95LdrAcquireHiberStage(p,request,RC95_HIBER_RESTORE_RESERVED_BYTES,p->HiberMaxPhysical,&stage);
    if(s!=Rc95LdrSuccess)return s;
    s=PrepareSealedEnvironment(&stage,&entry,&env);
    if(s==Rc95LdrSuccess)
        s=p->ExitHiberFirmwareAndTransfer(p->HiberFirmwareContext,entry,env);
    /* Returning is only allowed before any irreversible handoff. */
    Rc95LdrReleaseHiberStage(p,&stage);
    return s==Rc95LdrSuccess?Rc95LdrUnsupported:s;
}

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

#ifdef RC95LDR_RESUME_SYNTHETIC
RC95LDR_STATUS Rc95LdrTryNativeHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request)
{
    (void)p;(void)request;
    return Rc95LdrUnsupported;
}
#endif
