#include "rc95ldr.h"
#include <stdint.h>

/* The standalone host suite validates resume parsing and policy, but must
 * never execute a privileged architecture restore trampoline. Production
 * BIOS/UEFI builds link winload/resume_arch.c plus the architecture assembly. */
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
    (void)Machine;
    (void)ProcessorState;
    (void)ProcessorStateSize;
    (void)Flags;
    (void)FxStateOffset;
    (void)ResumeFlagPhysicalAddress;
    return Rc95LdrUnsupported;
}

/* Compile the actual preflight implementation with synthetic registers. */
#define RC95LDR_RESUME_SYNTHETIC 1
#include "../../winload/resume_arch.c"

static uint32_t Leaf1=0xffffffffu, Ext=0xffffffffu, Leaf7=0xffffffffu;
static uint64_t Efer=2048u, Cr4;
static unsigned EferReads;
static int MissingLeaf;
int Rc95LdrTestCpuid(uint32_t leaf,uint32_t sub,uint32_t *c,uint32_t *d)
{
    (void)sub; *c=0; *d=0;
    if(leaf==1 && MissingLeaf!=1)*d=Leaf1;
    else if(leaf==0x80000001u && MissingLeaf!=2)*d=Ext;
    else if(leaf==7 && MissingLeaf!=3)*c=Leaf7;
    else return 0;
    return 1;
}
uint64_t Rc95LdrTestEfer(void){++EferReads;return Efer;}
uint64_t Rc95LdrTestCr4(void){return Cr4;}
void Rc95LdrTestResumeRegisters(uint32_t l1,uint32_t ext,uint32_t l7,
    uint64_t efer,uint64_t cr4,int missing)
{
    Leaf1=l1;Ext=ext;Leaf7=l7;Efer=efer;Cr4=cr4;MissingLeaf=missing;EferReads=0;
}
unsigned Rc95LdrTestResumeEferReads(void){return EferReads;}

#include <stdlib.h>
#if defined(__x86_64__) || defined(_M_AMD64) || defined(_M_X64)
void Rc95LdrHiberEnterEnvironment(uint64_t entry,uint64_t environment)
{
    (void)entry;(void)environment;abort();
}
#elif defined(__i386__) || defined(_M_IX86)
void
#ifdef _MSC_VER
__stdcall
#else
__attribute__((stdcall))
#endif
Rc95LdrHiberEnterEnvironment(uint64_t entry,uint64_t environment)
{
    (void)entry;(void)environment;abort();
}
#endif
