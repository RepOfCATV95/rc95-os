#include "rc95ldrrc95nativeprovider.h"
#include <assert.h>
#include <string.h>
typedef struct {
    unsigned Probes, Polls, Waits, KeyAfter, CriticalAt;
    RC95LDR_STATUS DelayStatus;
} THERMAL_FIXTURE;
static int Probe(void *Context) {
    THERMAL_FIXTURE *F=Context;
    return ++F->Probes>=F->CriticalAt;
}
static RC95LDR_STATUS Poll(void *Context) {
    THERMAL_FIXTURE *F=Context;
    return ++F->Polls>=F->KeyAfter?Rc95LdrSuccess:Rc95LdrNotFound;
}
static RC95LDR_STATUS Delay(void *Context) {
    THERMAL_FIXTURE *F=Context;
    ++F->Waits;
    return F->DelayStatus;
}
static void TestThermalContinuation(void) {
    THERMAL_FIXTURE F={0,0,0,2,100,Rc95LdrSuccess};
    assert(Rc95LdrWaitThermalContinue(&F,Probe,Poll,Delay));
    assert(F.Polls==2 && F.Waits==1);
    memset(&F,0,sizeof(F)); F.KeyAfter=1; F.CriticalAt=1;
    assert(!Rc95LdrWaitThermalContinue(&F,Probe,Poll,Delay));
    assert(F.Polls==0 && F.Waits==0);
    memset(&F,0,sizeof(F)); F.KeyAfter=1; F.CriticalAt=2;
    assert(!Rc95LdrWaitThermalContinue(&F,Probe,Poll,Delay));
    memset(&F,0,sizeof(F)); F.KeyAfter=100; F.CriticalAt=200;
    assert(!Rc95LdrWaitThermalContinue(&F,Probe,Poll,Delay) && F.Waits==50);
    memset(&F,0,sizeof(F)); F.KeyAfter=100; F.CriticalAt=200; F.DelayStatus=Rc95LdrUnsupported;
    assert(!Rc95LdrWaitThermalContinue(&F,Probe,Poll,Delay) && F.Waits==1);
}
int main(void) {
    RC95LDR_RC95_CPU_INFO Cpu;
    RC95LDR_STATUS Status;
    TestThermalContinuation();
    assert(!Rc95LdrThermalCriticalStatus(0));
    assert(!Rc95LdrThermalCriticalStatus(0x20));
    assert(Rc95LdrThermalCriticalStatus(0x10));
    assert(Rc95LdrThermalCriticalStatus(0x30));
    memset(&Cpu,0,sizeof(Cpu));
    Status=Rc95LdrQueryX86Cpu(NULL,Rc95LdrNtArchAmd64,&Cpu);
    if(Status==Rc95LdrUnsupported) return 0;
    assert(Status==Rc95LdrSuccess);
    assert(Cpu.StructureSize==sizeof(Cpu));
    assert(Cpu.Version==RC95LDR_RC95_CPU_INFO_VERSION);
    assert(Cpu.FeatureFlags&RC95LDR_CPU_FEATURE_CPUID);
    assert(Cpu.FeatureFlags&RC95LDR_CPU_FEATURE_CX8);
    assert(Cpu.FeatureFlags&RC95LDR_CPU_FEATURE_PAE);
    assert(Cpu.FeatureFlags&RC95LDR_CPU_FEATURE_LONG_MODE);
    assert(Cpu.PagingMode==RC95LDR_CPU_PAGING_AMD64);
    assert(Cpu.PhysicalAddressBits>=32u && Cpu.PhysicalAddressBits<=52u);
    {
        RC95LDR_RC95_CPU_INFO I386;
        RC95LDR_STATUS I386Status;
        memset(&I386,0,sizeof(I386));
        I386Status=Rc95LdrQueryX86Cpu(NULL,Rc95LdrNtArchI386,&I386);
        if(I386Status==Rc95LdrSuccess) {
            assert(I386.FeatureFlags&RC95LDR_CPU_FEATURE_CPUID);
            assert(I386.FeatureFlags&RC95LDR_CPU_FEATURE_CX8);
            if(I386.PagingMode==RC95LDR_CPU_PAGING_I386_NONPAE)
                assert(I386.PhysicalAddressBits==32u);
            else {
                assert(I386.PagingMode==RC95LDR_CPU_PAGING_I386_PAE);
                assert(I386.FeatureFlags&RC95LDR_CPU_FEATURE_PAE);
                assert(I386.VirtualAddressBits==32u);
            }
        } else assert(I386Status==Rc95LdrUnsupported);
    }
    return 0;
}
