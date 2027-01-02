/*
 * PROJECT: RC95LDR
 * PURPOSE: Native x86 CPUID and paging-feature discovery for RC95-OS.
 * No FreeLoader interfaces or platform-specific memory services are used.
 */
#include "include/rc95ldrrc95nativeprovider.h"
#include <string.h>
#include "rc95ldrx86intrin.h"
#if RC95LDR_BUILD_X86
static uint32_t Rc95LdrDecodeFeatures(const RC95LDR_RC95_CPU_INFO *I) {
    uint32_t F=RC95LDR_CPU_FEATURE_CPUID, D=I->Leaf1Edx, C=I->Leaf1Ecx;
    uint32_t Xd=I->ExtendedLeaf1Edx, B7=I->Leaf7Ebx;
    if(D&(1u<<0)) F|=RC95LDR_CPU_FEATURE_FPU;
    if(D&(1u<<4)) F|=RC95LDR_CPU_FEATURE_TSC;
    if(D&(1u<<5)) F|=RC95LDR_CPU_FEATURE_MSR;
    if(D&(1u<<6)) F|=RC95LDR_CPU_FEATURE_PAE;
    if(D&(1u<<8)) F|=RC95LDR_CPU_FEATURE_CX8;
    if(D&(1u<<9)) F|=RC95LDR_CPU_FEATURE_APIC;
    if(D&(1u<<11)) F|=RC95LDR_CPU_FEATURE_SEP;
    if(D&(1u<<12)) F|=RC95LDR_CPU_FEATURE_MTRR;
    if(D&(1u<<13)) F|=RC95LDR_CPU_FEATURE_PGE;
    if(D&(1u<<15)) F|=RC95LDR_CPU_FEATURE_CMOV;
    if(D&(1u<<23)) F|=RC95LDR_CPU_FEATURE_MMX;
    if(D&(1u<<24)) F|=RC95LDR_CPU_FEATURE_FXSR;
    if(D&(1u<<25)) F|=RC95LDR_CPU_FEATURE_SSE;
    if(D&(1u<<26)) F|=RC95LDR_CPU_FEATURE_SSE2;
    if(C&(1u<<0)) F|=RC95LDR_CPU_FEATURE_SSE3;
    if(C&(1u<<9)) F|=RC95LDR_CPU_FEATURE_SSSE3;
    if(C&(1u<<19)) F|=RC95LDR_CPU_FEATURE_SSE41;
    if(C&(1u<<20)) F|=RC95LDR_CPU_FEATURE_SSE42;
    if(C&(1u<<13)) F|=RC95LDR_CPU_FEATURE_CX16;
    if(C&(1u<<25)) F|=RC95LDR_CPU_FEATURE_AES;
    if(C&(1u<<26)) F|=RC95LDR_CPU_FEATURE_XSAVE;
    if(C&(1u<<28)) F|=RC95LDR_CPU_FEATURE_AVX;
    if(C&(1u<<30)) F|=RC95LDR_CPU_FEATURE_RDRAND;
    if(B7&(1u<<5)) F|=RC95LDR_CPU_FEATURE_AVX2;
    if(B7&(1u<<10)) F|=RC95LDR_CPU_FEATURE_INVPCID;
    if(B7&(1u<<7)) F|=RC95LDR_CPU_FEATURE_SMEP;
    if(B7&(1u<<20)) F|=RC95LDR_CPU_FEATURE_SMAP;
    if(Xd&(1u<<20)) F|=RC95LDR_CPU_FEATURE_NX;
    if(Xd&(1u<<29)) F|=RC95LDR_CPU_FEATURE_LONG_MODE;
    if(Xd&(1u<<26)) F|=RC95LDR_CPU_FEATURE_PAGE1G;
    if(Xd&(1u<<27)) F|=RC95LDR_CPU_FEATURE_RDTSCP;
    return F;
}
#endif

RC95LDR_STATUS Rc95LdrQueryX86Cpu(void *Context,
    RC95LDR_NT_TARGET_ARCH Architecture, RC95LDR_RC95_CPU_INFO *Information) {
#if !RC95LDR_BUILD_X86
    (void)Context; (void)Architecture; (void)Information;
    return Rc95LdrUnsupported;
#else
    RC95LDR_RC95_CPU_INFO I;
    uint32_t A,B,C,D,MaxBasic,MaxExtended=0;
    uint32_t BaseFamily,BaseModel,ExtFamily,ExtModel;
    (void)Context;
    if(!Information || (Architecture!=Rc95LdrNtArchI386 &&
       Architecture!=Rc95LdrNtArchAmd64)) return Rc95LdrInvalidParameter;
    if(!Rc95LdrCpuidAvailable()) return Rc95LdrUnsupported;
    memset(&I,0,sizeof(I));
    I.StructureSize=sizeof(I); I.Version=RC95LDR_RC95_CPU_INFO_VERSION;
    Rc95LdrCpuid(0,0,&MaxBasic,&B,&C,&D);
    if(!MaxBasic) return Rc95LdrUnsupported;
    I.MaxBasicLeaf=MaxBasic; I.Vendor[0]=B; I.Vendor[1]=D; I.Vendor[2]=C;
    if(MaxBasic>=1u) {
        Rc95LdrCpuid(1,0,&A,&B,&C,&D);
        I.ProcessorSignature=A; I.Leaf1Ecx=C; I.Leaf1Edx=D;
        I.ProcessorId=(B>>24)&0xffu; I.HardwareId=I.ProcessorId;
        BaseFamily=(A>>8)&0xfu; BaseModel=(A>>4)&0xfu;
        ExtFamily=(A>>20)&0xffu; ExtModel=(A>>16)&0xfu;
        if(BaseFamily==0xfu) BaseFamily+=ExtFamily;
        if(BaseFamily==6u || BaseFamily==0xfu) BaseModel|=ExtModel<<4;
        I.ProcessorFamily=BaseFamily; I.ProcessorModel=BaseModel;
        I.ProcessorStepping=A&0xfu;
    }
    if(MaxBasic>=7u) {
        Rc95LdrCpuid(7,0,&A,&B,&C,&D);
        I.Leaf7Ebx=B; I.Leaf7Ecx=C; I.Leaf7Edx=D;
    }
    Rc95LdrCpuid(0x80000000u,0,&MaxExtended,&B,&C,&D);
    if(MaxExtended>=0x80000000u) I.MaxExtendedLeaf=MaxExtended;
    if(MaxExtended>=0x80000001u) {
        Rc95LdrCpuid(0x80000001u,0,&A,&B,&C,&D);
        I.ExtendedLeaf1Ecx=C; I.ExtendedLeaf1Edx=D;
    }
    if(MaxExtended>=0x80000008u) {
        Rc95LdrCpuid(0x80000008u,0,&A,&B,&C,&D);
        I.PhysicalAddressBits=A&0xffu; I.VirtualAddressBits=(A>>8)&0xffu;
    }
    I.FeatureFlags=Rc95LdrDecodeFeatures(&I);
    if(Architecture==Rc95LdrNtArchAmd64) {
        if(!(I.FeatureFlags&RC95LDR_CPU_FEATURE_PAE) ||
           !(I.FeatureFlags&RC95LDR_CPU_FEATURE_CX8) ||
           !(I.FeatureFlags&RC95LDR_CPU_FEATURE_LONG_MODE) ||
           !(I.FeatureFlags&RC95LDR_CPU_FEATURE_FXSR) ||
           !(I.FeatureFlags&RC95LDR_CPU_FEATURE_SSE2)) return Rc95LdrUnsupported;
        I.PagingMode=RC95LDR_CPU_PAGING_AMD64;
        if(!I.PhysicalAddressBits) I.PhysicalAddressBits=36u;
        if(!I.VirtualAddressBits) I.VirtualAddressBits=48u;
        if(I.PhysicalAddressBits<32u || I.PhysicalAddressBits>52u ||
           I.VirtualAddressBits<48u) return Rc95LdrUnsupported;
    } else if(I.FeatureFlags&RC95LDR_CPU_FEATURE_PAE) {
        if(!(I.FeatureFlags&RC95LDR_CPU_FEATURE_CX8)) return Rc95LdrUnsupported;
        I.PagingMode=RC95LDR_CPU_PAGING_I386_PAE;
        I.VirtualAddressBits=32u;
        if(!I.PhysicalAddressBits) I.PhysicalAddressBits=36u;
        if(I.PhysicalAddressBits<32u || I.PhysicalAddressBits>52u)
            return Rc95LdrUnsupported;
    } else {
        I.PagingMode=RC95LDR_CPU_PAGING_I386_NONPAE;
        I.PhysicalAddressBits=32u; I.VirtualAddressBits=32u;
    }
    *Information=I;
    return Rc95LdrSuccess;
#endif
}

/* Intel SDM: leaf 6 EAX[0] advertises the digital thermal sensor,
 * EAX[6] package thermal management. IA32_THERM_STATUS and
 * IA32_PACKAGE_THERM_STATUS bit 4 is CURRENT critical temperature status.
 * Bit 5 is historical and must never shut down an otherwise cool machine.
 * Do not execute thermal MSRs on other vendors or virtual processors. */
int Rc95LdrThermalCriticalStatus(uint64_t Status)
{
    return (Status & (1u<<4)) != 0;
}

int Rc95LdrNativeCpuThermalCritical(void)
{
#if RC95LDR_BUILD_X86
    uint32_t A,B,C,D,Features;
    uint64_t Status;
#if defined(__GNUC__) || (defined(__clang__) && !defined(_MSC_VER))
    unsigned short CodeSegment;
    __asm__ volatile("mov %%cs,%0" : "=r"(CodeSegment));
    if (CodeSegment & 3u) return 0;
#elif defined(_MSC_VER) && defined(_M_IX86)
    unsigned short CodeSegment;
    __asm {
        mov ax, cs
        mov CodeSegment, ax
    }
    if (CodeSegment & 3u) return 0;
#endif
    if(!Rc95LdrCpuidAvailable()) return 0;
    Rc95LdrCpuid(0,0,&A,&B,&C,&D);
    if(A<6u || B!=0x756e6547u || D!=0x49656e69u || C!=0x6c65746eu) return 0;
    Rc95LdrCpuid(1,0,&A,&B,&C,&D);
    if((C&(1u<<31)) || !(D&(1u<<5))) return 0;
    Rc95LdrCpuid(6,0,&Features,&B,&C,&D);
    if(Features & 1u) {
#if defined(_MSC_VER)
        Status=__readmsr(0x19cu);
#else
        __asm__ volatile("rdmsr":"=a"(A),"=d"(D):"c"(0x19cu));
        Status=((uint64_t)D<<32)|A;
#endif
        if(Rc95LdrThermalCriticalStatus(Status)) return 1;
    }
    if(Features & (1u<<6)) {
#if defined(_MSC_VER)
        Status=__readmsr(0x1b1u);
#else
        __asm__ volatile("rdmsr":"=a"(A),"=d"(D):"c"(0x1b1u));
        Status=((uint64_t)D<<32)|A;
#endif
        if(Rc95LdrThermalCriticalStatus(Status)) return 1;
    }
#endif
    return 0;
}

/* At most five seconds (50 x 100 ms). If the sensor still indicates a
 * critical trip, do not delay power-off waiting for input. Recheck on every
 * iteration and again after reading the key to close the acknowledgement race. */
int Rc95LdrWaitThermalContinue(void *Context, RC95LDR_THERMAL_PROBE Probe,
                             RC95LDR_THERMAL_POLL Poll, RC95LDR_THERMAL_POLL Wait)
{
    unsigned Index;
    if (!Probe || !Poll || !Wait) return 0;
    for (Index=0; Index<50; ++Index)
    {
        RC95LDR_STATUS Status;
        if (Probe(Context)) return 0;
        Status=Poll(Context);
        if (Status==Rc95LdrSuccess) return !Probe(Context);
        if (Status!=Rc95LdrNotFound || Wait(Context)!=Rc95LdrSuccess) return 0;
    }
    return 0;
}

void Rc95LdrHaltThermalShutdown(void)
{
#if RC95LDR_BUILD_X86
#if defined(_MSC_VER)
    _disable();
    for (;;) __halt();
#else
    __asm__ volatile("cli" ::: "memory");
    for (;;) __asm__ volatile("hlt");
#endif
#else
    for (;;) {}
#endif
}
