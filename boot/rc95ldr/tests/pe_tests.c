/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PE loading and native kernel compatibility regression tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldrpe.h"
#include <reactos/rc95ldr/bootcontract.h>
#include <reactos/rc95ldr/loaderblock.h>
#include "rc95ldrwinload.h"
#include "rc95ldrprofile.h"
#include "rc95ldrrc95nativeprovider.h"
#include "rc95ldrnativeprepare.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define FILE_BYTES 0x400u
#define CONTRACT_FILE_BYTES 0x600u
#define NT_OFF 0x80u
#define SEC_OFF32 0x178u
#define SEC_OFF64 0x188u
static void W16(uint8_t *p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void W32(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static void W64(uint8_t *p,uint64_t v){W32(p,(uint32_t)v);W32(p+4,(uint32_t)(v>>32));}
static void MakePe(uint8_t *f,int plus)
{
    uint32_t opt=plus?240:224, sec=plus?SEC_OFF64:SEC_OFF32;
    memset(f,0,FILE_BYTES);
    W16(f,0x5a4d); W32(f+0x3c,NT_OFF); W32(f+NT_OFF,0x4550);
    W16(f+NT_OFF+4,plus?RC95LDR_PE_MACHINE_AMD64:RC95LDR_PE_MACHINE_I386);
    W16(f+NT_OFF+6,1); W16(f+NT_OFF+20,(uint16_t)opt);
    W16(f+NT_OFF+22,0x0002);
    W16(f+NT_OFF+24,plus?0x20b:0x10b);
    W32(f+NT_OFF+24+16,0x1000);
    if(plus) W64(f+NT_OFF+24+24,0x400000);
    else W32(f+NT_OFF+24+28,0x400000);
    W32(f+NT_OFF+24+32,0x1000); W32(f+NT_OFF+24+36,0x200);
    W32(f+NT_OFF+24+56,0x2000); W32(f+NT_OFF+24+60,0x200);
    W16(f+NT_OFF+24+68,1); /* IMAGE_SUBSYSTEM_NATIVE */
    W32(f+NT_OFF+24+(plus?108:92),16);
    memcpy(f+sec,".text",5); W32(f+sec+8,0x200); W32(f+sec+12,0x1000);
    W32(f+sec+16,0x200); W32(f+sec+20,0x200); W32(f+sec+36,0x60000020);
    f[0x200]=0xc3;
}
typedef struct _FAKE_PLATFORM {
    uint8_t File[CONTRACT_FILE_BYTES];
    void *Raw[4];
    uint64_t Address[4];
    uint64_t AllocationBytes[4];
    size_t AllocationCount;
    size_t OpenCount;
    size_t AllocateCalls, FailAllocateCall;
    size_t AttestCalls, FailAttestCall;
} FAKE_PLATFORM;
static RC95LDR_STATUS FakeOpen(void *ctx,const uint16_t *path,RC95LDR_WINLOAD_FILE *file)
{
    FAKE_PLATFORM *p=(FAKE_PLATFORM *)ctx;
    (void)path; ++p->OpenCount; file->FileContext=p; file->FileSize=sizeof(p->File);
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS FakeRead(void *ctx,const RC95LDR_WINLOAD_FILE *file,
    uint64_t offset,void *buffer,size_t length)
{
    FAKE_PLATFORM *p=(FAKE_PLATFORM *)ctx;
    (void)file;
    if(offset>sizeof(p->File) || length>sizeof(p->File)-(size_t)offset)
        return Rc95LdrOutOfBounds;
    memcpy(buffer,p->File+(size_t)offset,length);
    return Rc95LdrSuccess;
}
static void FakeClose(void *ctx,RC95LDR_WINLOAD_FILE *file)
{ (void)ctx; (void)file; }
static RC95LDR_STATUS FakeAllocate(void *ctx,uint64_t bytes,uint64_t alignment,uint64_t *address)
{
    FAKE_PLATFORM *p=(FAKE_PLATFORM *)ctx;
    uintptr_t raw,aligned;
    void *allocation;
    if (++p->AllocateCalls == p->FailAllocateCall) {
        *address = 0x1000u; /* no ownership on failure */
        return Rc95LdrInvalidImage;
    }
    if(p->AllocationCount>=4 || !alignment || (alignment&(alignment-1)) ||
       bytes>SIZE_MAX || alignment>SIZE_MAX-bytes)
        return Rc95LdrOutOfMemory;
    allocation=malloc((size_t)(bytes+alignment-1));
    if(!allocation) return Rc95LdrOutOfMemory;
    raw=(uintptr_t)allocation;
    aligned=(raw+(uintptr_t)alignment-1)&~((uintptr_t)alignment-1);
    p->Raw[p->AllocationCount]=allocation;
    p->Address[p->AllocationCount]=(uint64_t)aligned;
    p->AllocationBytes[p->AllocationCount]=bytes;
    ++p->AllocationCount;
    *address=(uint64_t)aligned;
    return Rc95LdrSuccess;
}
static void FakeFree(void *ctx,uint64_t address,uint64_t bytes)
{
    FAKE_PLATFORM *p=(FAKE_PLATFORM *)ctx;
    size_t i;
    (void)bytes;
    assert(address != 0x1000u);
    for(i=0;i<p->AllocationCount;i++) if(p->Address[i]==address) {
        free(p->Raw[i]);
        p->Raw[i]=p->Raw[p->AllocationCount-1];
        p->Address[i]=p->Address[p->AllocationCount-1];
        p->AllocationBytes[i]=p->AllocationBytes[p->AllocationCount-1];
        --p->AllocationCount;
        return;
    }
    assert(!"free of a non-owned extent");
}
static void MakePeWithRelocations(uint8_t *file,int plus)
{
    uint32_t directory=plus?112:96;
    MakePe(file,plus);
    W32(file+NT_OFF+24+directory+5*8,0x1100);
    W32(file+NT_OFF+24+directory+5*8+4,12);
    W32(file+0x300,0x1000); W32(file+0x304,12);
    W16(file+0x308,(uint16_t)(((plus?10:3)<<12)|0x20));
    W16(file+0x30a,0);
    if(plus) W64(file+0x220,0x401234);
    else W32(file+0x220,0x401234);
}
/* Two actual PE sections: executable .text and readable contract data.
   The export table and record use RVAs, not host structure casts. */
static void MakePeWithKernelContract(uint8_t *File, int Plus, uint32_t Paging)
{
    uint32_t Directory = Plus ? 112u : 96u;
    uint32_t Section = (Plus ? SEC_OFF64 : SEC_OFF32) + 40u;
    uint8_t *Export = File + 0x400u;
    uint8_t *Record = File + 0x500u;

    MakePeWithRelocations(File, Plus);
    memset(Export, 0, 0x200u);
    W16(File + NT_OFF + 6u, 2);
    W32(File + NT_OFF + 24u + 56u, 0x3000u);
    W32(File + NT_OFF + 24u + Directory, 0x2000u);
    W32(File + NT_OFF + 24u + Directory + 4u, 0x80u);
    memcpy(File + Section, ".rdata", 6);
    W32(File + Section + 8u, 0x200u);
    W32(File + Section + 12u, 0x2000u);
    W32(File + Section + 16u, 0x200u);
    W32(File + Section + 20u, 0x400u);
    W32(File + Section + 36u, 0x40000040u);
    W32(Export + 16u, 1);
    W32(Export + 20u, 1);
    W32(Export + 24u, 1);
    W32(Export + 28u, 0x2040u);
    W32(Export + 32u, 0x2044u);
    W32(Export + 36u, 0x2048u);
    W32(Export + 0x40u, 0x2100u);
    W32(Export + 0x44u, 0x2050u);
    W16(Export + 0x48u, 0);
    memcpy(Export + 0x50u, RC95LDR_KERNEL_CONTRACT_EXPORT,
           sizeof(RC95LDR_KERNEL_CONTRACT_EXPORT));
    W32(Record, RC95LDR_KERNEL_CONTRACT_SIGNATURE);
    W32(Record + 4u, RC95LDR_KERNEL_CONTRACT_SIZE);
    W32(Record + 8u, RC95LDR_KERNEL_CONTRACT_VERSION);
    W32(Record + 12u, RC95LDR_RC95_LOADER_BLOCK_VERSION);
    W32(Record + 16u, Plus ? RC95LDR_KERNEL_MACHINE_AMD64 : RC95LDR_KERNEL_MACHINE_I386);
    W32(Record + 20u, Paging);
    W32(Record + 24u, 0x06000200u);
    W32(Record + 28u, 0x06000200u);
}

static void TestRc95KernelContract(int Plus, uint32_t Paging)
{
    uint8_t File[CONTRACT_FILE_BYTES], Image[0x3000u];
    RC95LDR_PE_INFO Info;
    const uint64_t Base = 0x400000u;
    uint8_t *Record = Image + 0x2100u;
    size_t I;
    static const struct { uint32_t Offset, Value; RC95LDR_STATUS Status; } Cases[] = {
        {0, 0, Rc95LdrInvalidImage},
        {4, 31, Rc95LdrInvalidImage},
        {8, 1, Rc95LdrUnsupported},
        {12, 0, Rc95LdrUnsupported},
        {16, 0, Rc95LdrInvalidImage},
        {20, 0, Rc95LdrInvalidImage},
        {24, 0x05020200u, Rc95LdrUnsupported},
        {28, 0x05020200u, Rc95LdrUnsupported}
    };
    MakePe(File, Plus);
    assert(Rc95LdrPeValidate(File, FILE_BYTES, 0, &Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(File, FILE_BYTES, &Info, Image, sizeof(Image), Base)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06000200u, Paging)==Rc95LdrNotFound);

    MakePeWithKernelContract(File, Plus, Paging);
    assert(Rc95LdrPeValidate(File, sizeof(File), 0, &Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(File, sizeof(File), &Info, Image, sizeof(Image), Base)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06000200u, Paging)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0, Paging)==Rc95LdrSuccess);
    if (!Plus)
        assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base, 0x06000200u,
            Paging==RC95LDR_KERNEL_PAGING_PAE ? RC95LDR_KERNEL_PAGING_I386 :
            RC95LDR_KERNEL_PAGING_PAE)==Rc95LdrUnsupported);
    for (I=0; I<RC95LDR_ARRAY_COUNT(Cases); ++I) {
        uint32_t Saved = Rc95LdrReadU32(Record + Cases[I].Offset);
        W32(Record + Cases[I].Offset, Cases[I].Value);
        assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
            0x06000200u, Paging)==Cases[I].Status);
        W32(Record + Cases[I].Offset, Saved);
    }
    /* NT 6.1 product compatibility retains the NT 6.0 SP2 private ABI. */
    W32(Record + 24u, 0x06010100u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06010100u, Paging)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06000200u, Paging)==Rc95LdrUnsupported);
    W32(Record + 28u, 0x06010100u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06010100u, Paging)==Rc95LdrUnsupported);
    W32(Record + 28u, 0x05020200u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06010100u, Paging)==Rc95LdrUnsupported);
    W32(Record + 24u, 0x06000200u);
    W32(Record + 28u, 0x06000200u);
    /* Misplaced, unaligned, executable, truncated, and forwarded exports. */
    W32(Image + 0x2040u, 0x2101u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base, 0, Paging)==Rc95LdrInvalidImage);
    W32(Image + 0x2040u, 0x21f0u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base, 0, Paging)==Rc95LdrInvalidImage);
    W32(Image + 0x2040u, 0x1000u);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base, 0, Paging)==Rc95LdrInvalidImage);
    W32(Image + 0x2040u, 0x2070u);
    memcpy(Image + 0x2070u, "other.contract", sizeof("other.contract"));
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base, 0, Paging)==Rc95LdrInvalidImage);
}

static void MakePeWithHalContract(uint8_t *File, int Plus, uint32_t Paging)
{
    MakePeWithKernelContract(File, Plus, Paging);
    memset(File + 0x450u, 0, sizeof(RC95LDR_KERNEL_CONTRACT_EXPORT));
    memcpy(File + 0x450u, RC95LDR_HAL_CONTRACT_EXPORT,
        sizeof(RC95LDR_HAL_CONTRACT_EXPORT));
    W32(File + 0x500u, RC95LDR_HAL_CONTRACT_SIGNATURE);
}

static void TestRc95HalContract(int Plus, uint32_t Paging)
{
    uint8_t File[CONTRACT_FILE_BYTES], Image[0x3000u];
    RC95LDR_PE_INFO Info;
    uint16_t Machine = Plus ? RC95LDR_PE_MACHINE_AMD64 : RC95LDR_PE_MACHINE_I386;
    uint32_t Section = (Plus ? SEC_OFF64 : SEC_OFF32) + 40u;
    const uint64_t Base = 0x400000u;

    MakePeWithHalContract(File, Plus, Paging);
    assert(Rc95LdrPeValidate(File, sizeof(File), Machine, &Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(File, sizeof(File), &Info, Image, sizeof(Image), Base)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06000200u, Paging)==Rc95LdrSuccess);
    assert(Rc95LdrPeCheckMappedNativeImage(Image, sizeof(Image), Machine,
        0x06000200u)==Rc95LdrSuccess);
    W16(Image + NT_OFF + 24u + 68u, 2);
    assert(Rc95LdrPeCheckMappedNativeImage(Image, sizeof(Image), Machine,
        0x06000200u)==Rc95LdrInvalidImage);
    W16(Image + NT_OFF + 24u + 68u, 1);
    W16(Image + NT_OFF + 24u + 48u, 10);
    assert(Rc95LdrPeCheckMappedNativeImage(Image, sizeof(Image), Machine,
        0x06000200u)==Rc95LdrUnsupported);
    W16(Image + NT_OFF + 24u + 48u, 0);
    assert(Rc95LdrPeCheckRc95KernelContract(Image, &Info, Base,
        0x06000200u, Paging)==Rc95LdrNotFound);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x05020200u, Paging)==Rc95LdrUnsupported);
    if (!Plus)
        assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
            0x06000200u, Paging == RC95LDR_KERNEL_PAGING_PAE ?
            RC95LDR_KERNEL_PAGING_I386 : RC95LDR_KERNEL_PAGING_PAE)==Rc95LdrUnsupported);
    W32(Image + 0x2100u + 28u, 0x05020200u);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06000200u, Paging)==Rc95LdrUnsupported);
    W32(Image + 0x2100u + 28u, 0x06000200u);
    W32(Image + 0x2100u + 24u, 0x06010100u);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06010100u, Paging)==Rc95LdrSuccess);
    W32(Image + 0x2100u + 28u, 0x06010100u);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06010100u, Paging)==Rc95LdrUnsupported);
    W32(Image + 0x2100u + 24u, 0x06000200u);
    W32(Image + 0x2100u + 28u, 0x06000200u);
    W32(Image + 0x2100u, RC95LDR_KERNEL_CONTRACT_SIGNATURE);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06000200u, Paging)==Rc95LdrInvalidImage);
    W32(Image + 0x2100u, RC95LDR_HAL_CONTRACT_SIGNATURE);
    W32(Image + Section + 36u, 0x60000040u);
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06000200u, Paging)==Rc95LdrInvalidImage);
    W32(Image + Section + 36u, 0x40000040u);
    W32(Image + Section + 12u, 0x1000u); /* overlapping mapped sections */
    assert(Rc95LdrPeCheckRc95HalContract(Image, sizeof(Image), Base, Machine,
        0x06000200u, Paging)==Rc95LdrInvalidImage);
}

static RC95LDR_STATUS FakeValidateAllocationExtent(void *ctx,uint64_t virtualBase,
    uint64_t physicalBase,uint64_t imageSize,uint64_t allocationSize)
{
    FAKE_PLATFORM *p=(FAKE_PLATFORM *)ctx;
    size_t i;
    if (++p->AttestCalls == p->FailAttestCall) return Rc95LdrInvalidImage;
    if(!virtualBase || virtualBase!=physicalBase || !imageSize || allocationSize<imageSize)
        return Rc95LdrInvalidImage;
    for(i=0;i<p->AllocationCount;i++)
        if(p->Address[i]==physicalBase && p->AllocationBytes[i]==allocationSize)
            return Rc95LdrSuccess;
    return Rc95LdrInvalidImage;
}
static void TestHalLoadAndRollback(void)
{
    FAKE_PLATFORM Fake;
    RC95LDR_WINLOAD_PLATFORM Platform;
    RC95LDR_LOADED_MODULE Module;
    const uint16_t Path[] = {'h','a','l',0};
    uint32_t Product = 0x06000200u;
    uint16_t Machine = RC95LDR_PE_MACHINE_AMD64;
    uint32_t Paging = RC95LDR_KERNEL_PAGING_AMD64;
    int Plus = 1;
    size_t I;
#if !defined(_M_AMD64) && !defined(_M_X64) && !defined(_AMD64_) && !defined(__x86_64__) && !defined(__amd64__)
    Machine = RC95LDR_PE_MACHINE_I386;
#ifdef _X86PAE_
    Paging = RC95LDR_KERNEL_PAGING_PAE;
#else
    Paging = RC95LDR_KERNEL_PAGING_I386;
#endif
    Plus = 0;
#endif
#ifdef REACTOS_TARGET_NTDDI
    Product = REACTOS_TARGET_NTDDI;
#endif
    memset(&Fake, 0, sizeof(Fake));
    memset(&Platform, 0, sizeof(Platform));
    Platform.StructureSize = sizeof(Platform);
    Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;
    Platform.Context = &Fake;
    Platform.OpenFile = FakeOpen;
    Platform.ReadFileAt = FakeRead;
    Platform.CloseFile = FakeClose;
    Platform.AllocatePages = FakeAllocate;
    Platform.FreePages = FakeFree;
    Platform.ValidateAllocationExtent = FakeValidateAllocationExtent;
    Platform.BuildNativePreparation = Rc95LdrRc95NativeBuildPreparation;

    MakePeWithHalContract(Fake.File, Plus, Paging);
    W32(Fake.File + 0x500u + 24u, Product);
    for (I = 1; I <= 2; ++I) {
        Fake.FailAllocateCall = Fake.AllocateCalls + I;
        memset(&Module, 0xa5, sizeof(Module));
        assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
            RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)==Rc95LdrInvalidImage);
        assert(!Fake.AllocationCount && !Module.PhysicalBase && !Module.ImageBase);
    }
    Fake.FailAllocateCall = 0;
    for (I = 1; I <= 2; ++I) {
        Fake.FailAttestCall = Fake.AttestCalls + I;
        assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
            RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)!=Rc95LdrSuccess);
        assert(!Fake.AllocationCount && !Module.PhysicalBase && !Module.ImageBase);
    }
    Fake.FailAttestCall = 0;
    assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
        RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)==Rc95LdrSuccess);
    assert(Fake.AllocationCount == 1);
    assert(Rc95LdrWinloadValidateResidentHal(&Platform, &Module, Machine)==Rc95LdrSuccess);
    W32((uint8_t *)(uintptr_t)Module.PhysicalBase + 0x2100u + 28u, 0);
    assert(Rc95LdrWinloadValidateResidentHal(&Platform, &Module, Machine)==Rc95LdrUnsupported);
    Rc95LdrWinloadReleasePeModule(&Platform, &Module);
    assert(!Fake.AllocationCount);
    W32(Fake.File + 0x500u + 12u, 0);
    assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
        RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)==Rc95LdrUnsupported);
    assert(!Fake.AllocationCount && !Module.PhysicalBase);
    MakePeWithRelocations(Fake.File, Plus);
    if (Rc95LdrWinloadRequiresBootContract(&Platform)) {
        assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
            RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)==Rc95LdrNotFound);
        assert(!Fake.AllocationCount && !Module.PhysicalBase);
    } else {
        assert(Rc95LdrWinloadLoadPeModule(&Platform, Path, Machine,
            RC95LDR_MODULE_HAL, "hal.dll", NULL, NULL, &Module)==Rc95LdrSuccess);
        Rc95LdrWinloadReleasePeModule(&Platform, &Module);
        assert(!Fake.AllocationCount);
    }
}

static RC95LDR_STATUS FakeGetMemoryMap(void *ctx,RC95LDR_WINLOAD_MEMORY_RANGE *ranges,size_t capacity,size_t *count)
{ (void)ctx;(void)ranges;(void)capacity;(void)count;return Rc95LdrUnsupported; }
static RC95LDR_STATUS FakeExitFirmwareAndHandoff(void *ctx,uint64_t entry,uint64_t block,uint64_t size)
{ (void)ctx;(void)entry;(void)block;(void)size;return Rc95LdrUnsupported; }
static RC95LDR_STATUS FakeBuildNativePreparation(void *ctx,const RC95LDR_WINLOAD_REQUEST *request,
    uint64_t virtualBase,uint64_t physicalBase,uint64_t imageSize,uint64_t allocationSize,
    uint64_t entry,struct _RC95LDR_NATIVE_PREPARE_REQUEST *prepareRequest)
{ (void)ctx;(void)virtualBase;(void)physicalBase;(void)imageSize;(void)allocationSize;(void)entry;(void)prepareRequest;
  assert(request && request->KernelPeSections);
  assert(request->KernelPeSectionCount==1u);
  assert(request->KernelPeSizeOfHeaders==0x200u);
  assert(request->KernelPeSections[0].VirtualAddress==0x1000u);
  assert((request->KernelPeSections[0].Characteristics &
      (RC95LDR_PE_SCN_MEM_READ|RC95LDR_PE_SCN_MEM_EXECUTE)) ==
      (RC95LDR_PE_SCN_MEM_READ|RC95LDR_PE_SCN_MEM_EXECUTE));
  return Rc95LdrUnsupported; }
static RC95LDR_STATUS FakeReleaseNativePreparation(void *ctx,struct _RC95LDR_NATIVE_PREPARE_REQUEST *prepareRequest)
{ (void)ctx;(void)prepareRequest; return Rc95LdrSuccess; }

static void TestKernelLoadIntegration(void)
{
    FAKE_PLATFORM fake;
    RC95LDR_WINLOAD_PLATFORM platform;
    RC95LDR_WINLOAD_REQUEST request;
    RC95LDR_WINLOAD_RESULT result;
    RC95LDR_BOOT_CONTEXT boot;
    static RC95LDR_NATIVE_PREPARE_RESULT Workspace;
    const uint16_t kernelPath[]={'\\','k','e','r','n','e','l',0};
#if defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
    const int plus=1;
#else
    const int plus=0;
#endif
    RC95LDR_STATUS status;
    memset(&fake,0,sizeof(fake));
    MakePeWithRelocations(fake.File,plus);
    memset(&platform,0,sizeof(platform));
    platform.StructureSize=sizeof(platform);
    platform.Version=RC95LDR_WINLOAD_ABI_VERSION;
    platform.Context=&fake;
    platform.OpenFile=FakeOpen; platform.ReadFileAt=FakeRead;
    platform.CloseFile=FakeClose; platform.AllocatePages=FakeAllocate;
    platform.FreePages=FakeFree;
    platform.ValidateAllocationExtent=FakeValidateAllocationExtent;
    platform.GetMemoryMap=FakeGetMemoryMap;
    platform.ExitFirmwareAndHandoff=FakeExitFirmwareAndHandoff;
    platform.BuildNativePreparation=FakeBuildNativePreparation;
    platform.ReleaseNativePreparation=FakeReleaseNativePreparation;
    memset(&request,0,sizeof(request));
    request.StructureSize=sizeof(request);
    request.Version=RC95LDR_WINLOAD_ABI_VERSION;
    request.OsFamily=Rc95LdrOsRc95;
    request.Firmware=Rc95LdrFirmwareBios;
    request.BootEntryKind=Rc95LdrEntryRc95Winload;
    request.ResumePolicy=Rc95LdrResumeDisabled;
    request.KernelPath=kernelPath;
    /* A mismatched Windows loader entry must fail before opening any image. */
    request.BootEntryKind=Rc95LdrEntryWindowsWinload;
    memset(&result,0,sizeof(result));
    result.StructureSize=sizeof(result);
    result.Version=RC95LDR_WINLOAD_ABI_VERSION;
    Rc95LdrInitializeContext(&boot,&fake);
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrInvalidParameter);
    assert(fake.OpenCount==0 && fake.AllocationCount==0);
    request.BootEntryKind=Rc95LdrEntryRc95Winload;
    memset(&result,0,sizeof(result));
    result.StructureSize=sizeof(result);
    result.Version=RC95LDR_WINLOAD_ABI_VERSION;
    Rc95LdrInitializeContext(&boot,&fake);
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    if(status!=Rc95LdrUnsupported) fprintf(stderr,"kernel integration status=%d stage=%d detail=%u opens=%lu allocations=%lu\\n",(int)status,(int)boot.CurrentStage,boot.LastError.Detail,(unsigned long)fake.OpenCount,(unsigned long)fake.AllocationCount);
    assert(status==Rc95LdrUnsupported);
    assert(boot.CurrentStage==Rc95LdrStageOsPrepare);
    /* The PE mapped successfully, but native preparation is deliberately\n       unsupported by this host adapter. Failure must release the kernel and\n       publish no stale image or handoff addresses to the caller. */
    assert(fake.OpenCount==1);
    assert(result.ImageCount==0 && result.KernelImageSize==0);
    assert(result.KernelImageBase==0 && result.KernelPhysicalBase==0);
    assert(result.KernelAllocationSize==0 && result.KernelEntryPoint==0);
    assert(result.LoaderBlockAddress==0 && result.LoaderBlockSize==0);
    assert(fake.AllocationCount==0);
    assert(boot.LastError.Detail==0x205u);

    /* The real BIOS screen reported status 2/stage 9/detail 0x204.
       Inject that result on the third allocation (prepare-result pages)
       and then retry without reinitializing the boot context. */
    fake.FailAllocateCall = fake.AllocateCalls + 3u;
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrInvalidImage);
    assert(boot.LastError.Status==status && boot.LastError.Detail==0x204u);
    assert(boot.LastError.Stage==Rc95LdrStageOsPrepare);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase);
    fake.FailAllocateCall = 0;
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrUnsupported);
    assert(boot.LastError.Status==status && boot.LastError.Detail==0x205u);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase);

    /* Production AMD64 BIOS uses image-owned scratch. The exact allocation
       that failed above must not be attempted, validated or freed. */
    platform.NativePrepareWorkspace = &Workspace;
    platform.NativePrepareWorkspaceSize = sizeof(Workspace);
    memset(&Workspace,0xa5,sizeof(Workspace));
    fake.FailAllocateCall = fake.AllocateCalls + 3u;
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrUnsupported && boot.LastError.Detail==0x205u);
    assert(fake.AllocateCalls+1u==fake.FailAllocateCall);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase);
    assert(Workspace.StructureSize==sizeof(Workspace));
    assert(Workspace.Version==RC95LDR_NATIVE_PREPARE_VERSION);
    fake.FailAllocateCall=0;
    platform.NativePrepareWorkspaceSize=sizeof(Workspace)-1u;
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrInvalidParameter && boot.LastError.Detail==0x20fu);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase);

    /* A marked but incompatible kernel must fail during image loading,
       before native preparation, and release both temporary allocations. */
    platform.NativePrepareWorkspaceSize=sizeof(Workspace);
    MakePeWithKernelContract(fake.File, plus, plus ?
        RC95LDR_KERNEL_PAGING_AMD64 : RC95LDR_KERNEL_PAGING_I386);
    W32(fake.File + 0x500u + 12u, 0); /* wrong loader-block version */
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrUnsupported);
    assert(boot.LastError.Detail==0x10bu);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase &&
           !result.KernelImageBase && !result.ImageCount);

#if defined(REACTOS_TARGET_NTDDI) && REACTOS_TARGET_NTDDI >= 0x06000000u
    /* The configured Vista native provider must not accept an older image
       with no contract, even though a custom host adapter can test it. */
    platform.BuildNativePreparation=Rc95LdrRc95NativeBuildPreparation;
    MakePeWithRelocations(fake.File, plus);
    status=Rc95LdrLoadAndBootWindows(&boot,&platform,&request,&result);
    assert(status==Rc95LdrNotFound && boot.LastError.Detail==0x10bu);
    assert(fake.AllocationCount==0 && !result.KernelPhysicalBase &&
           !result.KernelImageBase && !result.ImageCount);
#endif
}

static void TestValidAndMap(int plus)
{
    uint8_t file[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    MakePe(file,plus);
    assert(Rc95LdrPeValidate(file,sizeof(file),0,&info)==Rc95LdrSuccess);
    assert(info.Format==(plus?Rc95LdrPe32Plus:Rc95LdrPe32));
    assert(info.EntryPointRva==0x1000);
    assert(info.SectionCount==1u);
    assert(info.Sections[0].VirtualAddress==0x1000u);
    assert(info.Sections[0].VirtualSize==0x200u);
    assert(info.Sections[0].MappedSize==0x200u);
    assert((info.Sections[0].Characteristics &
        (RC95LDR_PE_SCN_MEM_READ|RC95LDR_PE_SCN_MEM_EXECUTE)) ==
        (RC95LDR_PE_SCN_MEM_READ|RC95LDR_PE_SCN_MEM_EXECUTE));
    assert(Rc95LdrPeMap(file,sizeof(file),&info,image,sizeof(image),
        info.PreferredImageBase)==Rc95LdrSuccess);
    assert(image[0x1000]==0xc3);
}
static void TestRelocations(int plus)
{
    uint8_t file[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    uint32_t dir=plus?112:96;
    MakePe(file,plus);
    W32(file+NT_OFF+24+dir+5*8,0x1100);
    W32(file+NT_OFF+24+dir+5*8+4,12);
    W32(file+0x300,0x1000); W32(file+0x304,12);
    W16(file+0x308,(uint16_t)(((plus?10:3)<<12)|0x20));
    W16(file+0x30a,0);
    if(plus) W64(file+0x220,0x401234);
    else W32(file+0x220,0x401234);
    assert(Rc95LdrPeValidate(file,sizeof(file),0,&info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(file,sizeof(file),&info,image,sizeof(image),
        0x500000)==Rc95LdrSuccess);
    if(plus) assert(Rc95LdrReadU64(image+0x1020)==0x501234);
    else assert(Rc95LdrReadU32(image+0x1020)==0x501234);
}
static void TestResourceOnlyImage(int plus)
{
    uint8_t file[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    uint32_t section=plus?SEC_OFF64:SEC_OFF32;
    uint32_t optional=NT_OFF+24;
    uint32_t directory=plus?112u:96u;

    MakePe(file,plus);
    W32(file+optional+16,0);             /* resource-only DLL has no entry */
    W16(file+NT_OFF+22,0x2002u);         /* executable image + DLL */
    W32(file+optional+directory+2u*8u,0x1000u);
    W32(file+optional+directory+2u*8u+4u,0x200u);
    memcpy(file+section,".rsrc",5);
    W32(file+section+36,0x40000040u);    /* initialized, readable data */
    memset(file+0x200,0,0x200);

    assert(Rc95LdrPeValidate(file,sizeof(file),0,&info)==Rc95LdrInvalidImage);
    assert(Rc95LdrPeValidateResource(file,sizeof(file),
        plus?RC95LDR_PE_MACHINE_AMD64:RC95LDR_PE_MACHINE_I386,&info)==Rc95LdrSuccess);
    assert(info.EntryPointRva==0 && info.ImportRva==0 && info.ImportSize==0);
    /* Resource RVAs remain valid without a relocation directory. */
    assert(Rc95LdrPeMapResource(file,sizeof(file),&info,image,sizeof(image),
        0x500000u)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(file,sizeof(file),&info,image,sizeof(image),
        0x500000u)==Rc95LdrInvalidImage);

    /* A resource-only DLL with an import directory is never accepted. */
    W32(file+optional+directory+8,0x1100);
    W32(file+optional+directory+12,20);
    assert(Rc95LdrPeValidateResource(file,sizeof(file),info.Machine,&info)==
        Rc95LdrInvalidImage);
    /* Nor is an ordinary EXE accepted under the resource-only contract. */
    MakePe(file,plus);
    assert(Rc95LdrPeValidateResource(file,sizeof(file),info.Machine,&info)==
        Rc95LdrInvalidImage);
}

static void TestMalformed(void)
{
    uint8_t f[FILE_BYTES]; RC95LDR_PE_INFO info;
    MakePe(f,0); f[0]=0;
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+0x3c,0xfffffff0u);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+SEC_OFF32+20,0x3f0);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+NT_OFF+24+16,0x1fff);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+NT_OFF+24+32,3);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+NT_OFF+20,95);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+NT_OFF+24+92,17);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W16(f+NT_OFF+4,0xaa64);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrUnsupported);
    MakePe(f,0); W16(f+NT_OFF+6,2);
    memcpy(f+SEC_OFF32+40,f+SEC_OFF32,40);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    /* Two sections may not alias the same bytes in the file image. */
    MakePe(f,0); W16(f+NT_OFF+6,2);
    memcpy(f+SEC_OFF32+40,f+SEC_OFF32,40);
    W32(f+SEC_OFF32+40+8,0x100);
    W32(f+SEC_OFF32+40+12,0x2000);
    W32(f+SEC_OFF32+40+16,0x100);
    W32(f+SEC_OFF32+40+20,0x300);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    /* Byte-disjoint sections that share one hardware page are invalid:
       their independent protections cannot be represented by one PTE. */
    MakePe(f,0); W16(f+NT_OFF+6,2);
    memcpy(f+SEC_OFF32+40,f+SEC_OFF32,40);
    W32(f+NT_OFF+24+32,0x200); /* permit sub-page section alignment */
    W32(f+SEC_OFF32+40+8,0x100);
    W32(f+SEC_OFF32+40+12,0x1200);
    W32(f+SEC_OFF32+40+16,0x100);
    W32(f+SEC_OFF32+40+20,0x300);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
    MakePe(f,0); W32(f+NT_OFF+24+96+5*8,0x1fff);
    W32(f+NT_OFF+24+96+5*8+4,0x100);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrInvalidImage);
}

typedef struct _IMPORT_TEST_CONTEXT {
    unsigned Calls;
    uint64_t Address;
} IMPORT_TEST_CONTEXT;
static RC95LDR_STATUS TestImportResolver(void *context,const char *module,
    const char *symbol,uint16_t ordinal,int byOrdinal,uint64_t *address)
{
    IMPORT_TEST_CONTEXT *test=(IMPORT_TEST_CONTEXT *)context;
    (void)ordinal;
    ++test->Calls;
    if(strcmp(module,"hal.dll")!=0 || byOrdinal || !symbol ||
       strcmp(symbol,"HalQuerySystemInformation")!=0)
        return Rc95LdrNotFound;
    *address=test->Address;
    return Rc95LdrSuccess;
}
static void MakePeWithImport(uint8_t *f,int plus)
{
    uint32_t dir=plus?112u:96u;
    MakePe(f,plus);
    W32(f+NT_OFF+24+dir+8,0x1100);
    W32(f+NT_OFF+24+dir+12,40);
    /* IMAGE_IMPORT_DESCRIPTOR and its all-zero terminator. */
    W32(f+0x300,0x1160);
    W32(f+0x30c,0x1140);
    W32(f+0x310,0x1180);
    memcpy(f+0x340,"hal.dll",8);
    /* The lookup table must include an explicit zero thunk terminator;
       MakePe's nonzero padding otherwise looks like a second import. */
    memset(f+0x360,0,16);
    if(plus) W64(f+0x360,0x11a0);
    else W32(f+0x360,0x11a0);
    /* IMAGE_IMPORT_BY_NAME: hint followed by the exact export name. */
    W16(f+0x3a0,0);
    memcpy(f+0x3a2,"HalQuerySystemInformation",26);
}
static void TestImportBinding(int plus)
{
    uint8_t f[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    IMPORT_TEST_CONTEXT test;
    uint64_t expected=plus?0x1234567887654321ull:0x87654321u;
    memset(&test,0,sizeof(test));
    test.Address=expected;
    MakePeWithImport(f,plus);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrSuccess);
    {
        RC95LDR_STATUS status=Rc95LdrPeMapEx(f,sizeof(f),&info,image,sizeof(image),
            info.PreferredImageBase,TestImportResolver,&test);
        if(status!=Rc95LdrSuccess)
            fprintf(stderr,"PE import map failed: format=%u status=%u calls=%u import=%x/%x\n",
                (unsigned)info.Format,(unsigned)status,test.Calls,
                info.ImportRva,info.ImportSize);
        assert(status==Rc95LdrSuccess);
    }
    assert(test.Calls==1);
    assert((plus?Rc95LdrReadU64(image+0x1180):Rc95LdrReadU32(image+0x1180))==expected);
}
static RC95LDR_STATUS OrdinalImportResolver(void *context,const char *module,
    const char *symbol,uint16_t ordinal,int byOrdinal,uint64_t *address)
{
    unsigned *calls=(unsigned *)context;
    ++*calls;
    if(strcmp(module,"hal.dll")!=0 || symbol || !byOrdinal || ordinal!=7)
        return Rc95LdrNotFound;
    *address=0x12345678u;
    return Rc95LdrSuccess;
}
static void TestOrdinalImport(void)
{
    uint8_t f[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    unsigned calls=0;
    MakePeWithImport(f,0);
    W32(f+0x360,0x80000007u);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapEx(f,sizeof(f),&info,image,sizeof(image),
        info.PreferredImageBase,OrdinalImportResolver,&calls)==Rc95LdrSuccess);
    assert(calls==1 && Rc95LdrReadU32(image+0x1180)==0x12345678u);
}

static RC95LDR_STATUS RejectImportResolver(void *context,const char *module,
    const char *symbol,uint16_t ordinal,int byOrdinal,uint64_t *address)
{
    (void)context;(void)module;(void)symbol;(void)ordinal;(void)byOrdinal;(void)address;
    return Rc95LdrNotFound;
}
static void TestImportFailures(void)
{
    uint8_t f[FILE_BYTES], image[0x2000];
    RC95LDR_PE_INFO info;
    MakePeWithImport(f,0);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(f,sizeof(f),&info,image,sizeof(image),
        info.PreferredImageBase)==Rc95LdrUnsupported);
    assert(Rc95LdrPeMapEx(f,sizeof(f),&info,image,sizeof(image),
        info.PreferredImageBase,RejectImportResolver,NULL)==Rc95LdrNotFound);
    /* The import descriptor's module name must be terminated in-image. */
    W32(f+0x30c,0x2000);
    assert(Rc95LdrPeMapEx(f,sizeof(f),&info,image,sizeof(image),
        info.PreferredImageBase,RejectImportResolver,NULL)==Rc95LdrInvalidImage);
}

static void TestUnsupportedImports(void)
{
    uint8_t f[FILE_BYTES], image[0x2000]; RC95LDR_PE_INFO info;
    MakePe(f,0);
    W32(f+NT_OFF+24+96+8,0x1100);
    W32(f+NT_OFF+24+96+12,20);
    assert(Rc95LdrPeValidate(f,sizeof(f),0,&info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(f,sizeof(f),&info,image,sizeof(image),
        info.PreferredImageBase)==Rc95LdrUnsupported);
}

/* The native kernel and HAL can import each other before either IAT
 * has been bound. Both mapped images already expose their export RVAs. */
typedef struct _LINK_CONTEXT {
    const char *Module;
    const uint8_t *Image;
    uint64_t Base;
} LINK_CONTEXT;

static RC95LDR_STATUS ResolveLinkedExport(void *Context,const char *Module,
    const char *Symbol,uint16_t Ordinal,int ByOrdinal,uint64_t *Address)
{
    LINK_CONTEXT *Link=Context;
    if (strcmp(Link->Module,Module)) return Rc95LdrNotFound;
    return Rc95LdrPeFindMappedExport(Link->Image,0x2000,Link->Base,
        Symbol,Ordinal,ByOrdinal,Address);
}

static void AddExport(uint8_t *File,const char *Name)
{
    W32(File+NT_OFF+24+112,0x1040);
    W32(File+NT_OFF+24+116,0x80);
    W32(File+0x250,7); /* ordinal base */
    W32(File+0x254,1); W32(File+0x258,1);
    W32(File+0x25c,0x1070); W32(File+0x260,0x1074);
    W32(File+0x264,0x1078);
    W32(File+0x270,0x1000); /* export target, outside the directory */
    W32(File+0x274,0x1080); W16(File+0x278,0);
    strcpy((char *)File+0x280,Name);
}

static void TestI386NativePair(void)
{
    uint8_t KernelFile[FILE_BYTES], HalFile[FILE_BYTES];
    uint8_t Kernel[0x2000], Hal[0x2000];
    RC95LDR_PE_INFO Info;
    LINK_CONTEXT HalLink = {"hal.dll", Hal, 0x600000};
    LINK_CONTEXT KernelLink = {"ntoskrnl.exe", Kernel, 0x400000};
    MakePeWithImport(KernelFile, 0);
    AddExport(KernelFile, "KeExample");
    W32(KernelFile + NT_OFF + 24 + 96, 0x1040);
    W32(KernelFile + NT_OFF + 24 + 100, 0x80);
    W32(KernelFile + NT_OFF + 24 + 112, 0);
    W32(KernelFile + NT_OFF + 24 + 116, 0);
    MakePeWithImport(HalFile, 0);
    AddExport(HalFile, "HalQuerySystemInformation");
    W32(HalFile + NT_OFF + 24 + 96, 0x1040);
    W32(HalFile + NT_OFF + 24 + 100, 0x80);
    W32(HalFile + NT_OFF + 24 + 112, 0);
    W32(HalFile + NT_OFF + 24 + 116, 0);
    W32(HalFile + NT_OFF + 24 + 28, 0x600000);
    memset(HalFile + 0x340, 0, 32);
    strcpy((char *)HalFile + 0x340, "ntoskrnl.exe");
    memset(HalFile + 0x3a2, 0, 32);
    strcpy((char *)HalFile + 0x3a2, "KeExample");
    assert(Rc95LdrPeValidate(KernelFile, sizeof(KernelFile),
        RC95LDR_PE_MACHINE_I386, &Info) == Rc95LdrSuccess);
    assert(Rc95LdrPeMapDeferredImports(KernelFile, sizeof(KernelFile), &Info,
        Kernel, sizeof(Kernel), 0x400000) == Rc95LdrSuccess);
    assert(Rc95LdrReadU32(Kernel + 0x1180) == 0);
    assert(Rc95LdrPeValidate(HalFile, sizeof(HalFile),
        RC95LDR_PE_MACHINE_I386, &Info) == Rc95LdrSuccess);
    assert(Rc95LdrPeMapEx(HalFile, sizeof(HalFile), &Info, Hal, sizeof(Hal),
        0x600000, ResolveLinkedExport, &KernelLink) == Rc95LdrSuccess);
    assert(Rc95LdrReadU32(Hal + 0x1180) == 0x401000u);
    assert(Rc95LdrPeResolveMappedImports(Kernel, sizeof(Kernel),
        ResolveLinkedExport, &HalLink) == Rc95LdrSuccess);
    assert(Rc95LdrReadU32(Kernel + 0x1180) == 0x601000u);
}

static RC95LDR_STATUS AttestDeferredBootImage(void *Context,uint64_t Virtual,
    uint64_t Physical,uint64_t Size,uint64_t AllocationSize)
{
    FAKE_PLATFORM *Fake=Context;
    unsigned i;
    for(i=0;i<Fake->AllocationCount;i++)
        if(Fake->Address[i]==Physical && Fake->AllocationBytes[i]==AllocationSize &&
           Size==AllocationSize &&
           (Virtual==0x400000u+i*0x200000u ||
            Virtual==UINT64_C(0xfffff80000400000)+i*0x200000u))
            return Rc95LdrSuccess;
    return Rc95LdrInvalidImage;
}

static RC95LDR_STATUS RejectPlatformImport(void *Context,const char *Module,
    const char *Name,uint16_t Ordinal,int ByOrdinal,uint64_t *Address)
{
    (void)Context;(void)Module;(void)Name;(void)Ordinal;(void)ByOrdinal;
    *Address=0;
    return Rc95LdrNotFound;
}

static RC95LDR_STATUS UnexpectedPlatformImport(void *Context,const char *Module,
    const char *Name,uint16_t Ordinal,int ByOrdinal,uint64_t *Address)
{
    (void)Context; (void)Module; (void)Name; (void)Ordinal; (void)ByOrdinal;
    (void)Address;
    assert(!"production native import escaped its admitted image graph");
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS ObserveStorportImport(void *Context,const char *Module,
    const char *Name,uint16_t Ordinal,int ByOrdinal,uint64_t *Address)
{
    unsigned *Count=Context;
    (void)Ordinal;
    assert(!ByOrdinal && !strcmp(Module,"storport.sys") &&
        !strcmp(Name,"LibraryExport"));
    ++*Count;
    *Address=0;
    return Rc95LdrSuccess;
}

static void TestDeferredBootImages(int plus)
{
    uint8_t DriverFile[FILE_BYTES],LibraryFile[FILE_BYTES];
    uint8_t Driver[0x2000],Library[0x2000];
    RC95LDR_PE_INFO DriverInfo,LibraryInfo;
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Native=calloc(1,sizeof(*Native));
    RC95LDR_WINLOAD_PLATFORM Platform;
    FAKE_PLATFORM Fake;
    RC95LDR_LOADED_MODULE *Module;
    char FailurePath[128];
    unsigned Visits=0;
    uint16_t Machine=plus?RC95LDR_PE_MACHINE_AMD64:RC95LDR_PE_MACHINE_I386;
    uint64_t DriverBase=plus?UINT64_C(0xfffff80000400000):0x400000u;
    uint64_t LibraryBase=DriverBase+0x200000u;
    assert(Native);
    memset(&Platform,0,sizeof(Platform));
    memset(&Fake,0,sizeof(Fake));

    MakePeWithImport(DriverFile,plus);
    AddExport(DriverFile,"DriverExport");
    if (!plus) {
        W32(DriverFile+NT_OFF+24+96,0x1040);
        W32(DriverFile+NT_OFF+24+100,0x80);
        W32(DriverFile+NT_OFF+24+112,0);
        W32(DriverFile+NT_OFF+24+116,0);
    }
    memset(DriverFile+0x340,0,32);
    strcpy((char *)DriverFile+0x340,"storport.sys");
    memset(DriverFile+0x3a2,0,32);
    strcpy((char *)DriverFile+0x3a2,"LibraryExport");

    MakePeWithImport(LibraryFile,plus);
    AddExport(LibraryFile,"LibraryExport");
    if (!plus) {
        W32(LibraryFile+NT_OFF+24+96,0x1040);
        W32(LibraryFile+NT_OFF+24+100,0x80);
        W32(LibraryFile+NT_OFF+24+112,0);
        W32(LibraryFile+NT_OFF+24+116,0);
    }
    W16(LibraryFile+NT_OFF+22,0x2002);
    W32(LibraryFile+NT_OFF+24+16,0);
    if (plus) {
        W64(DriverFile+NT_OFF+24+24,DriverBase);
        W64(LibraryFile+NT_OFF+24+24,LibraryBase);
    } else
        W32(LibraryFile+NT_OFF+24+28,(uint32_t)LibraryBase);
    memset(LibraryFile+0x340,0,32);
    strcpy((char *)LibraryFile+0x340,"bootdisk.sys");
    memset(LibraryFile+0x3a2,0,32);
    strcpy((char *)LibraryFile+0x3a2,"DriverExport");
    assert(Rc95LdrPeValidate(DriverFile,sizeof(DriverFile),Machine,
        &DriverInfo)==Rc95LdrSuccess);
    assert(Rc95LdrPeValidateLibrary(LibraryFile,sizeof(LibraryFile),Machine,
        &LibraryInfo)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapDeferredImports(DriverFile,sizeof(DriverFile),&DriverInfo,
        Driver,sizeof(Driver),DriverBase)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapDeferredLibraryImports(LibraryFile,sizeof(LibraryFile),&LibraryInfo,
        Library,sizeof(Library),LibraryBase)==Rc95LdrSuccess);
    assert(!(plus?Rc95LdrReadU64(Driver+0x1180):Rc95LdrReadU32(Driver+0x1180)) &&
           !(plus?Rc95LdrReadU64(Library+0x1180):Rc95LdrReadU32(Library+0x1180)));

    assert(Rc95LdrPeVisitMappedImports(Driver,sizeof(Driver),ObserveStorportImport,
        &Visits)==Rc95LdrSuccess && Visits==1 && !Rc95LdrReadU32(Driver+0x1180));

    Platform.StructureSize=sizeof(Platform);
    Platform.Context=&Fake;
    Platform.ValidateAllocationExtent=AttestDeferredBootImage;
    Platform.ResolveKernelImport=RejectPlatformImport;
    Native->WinloadPlatform=&Platform;
    Native->BaseInput.Architecture=plus?Rc95LdrNtArchAmd64:Rc95LdrNtArchI386;
    Native->SupportModuleCount=Native->BootDriverCount=1;
    Native->SupportImportsDeferred[0]=1;
    Native->BaseInput.Modules=Native->SupportModules;
    Native->BaseInput.ModuleCount=1;
    Module=&Native->BootDriverModules[0];
    Module->ImageBase=DriverBase;
    Module->PhysicalBase=(uintptr_t)Driver;
    Module->ImageSize=Module->PhysicalSize=sizeof(Driver);
    Module->Path="bootdisk.sys";
    Module->PeSections=DriverInfo.Sections;
    Module->PeSectionCount=DriverInfo.SectionCount;
    Module=&Native->SupportModules[0];
    Module->ImageBase=LibraryBase;
    Module->PhysicalBase=(uintptr_t)Library;
    Module->ImageSize=Module->PhysicalSize=sizeof(Library);
    Module->Path="storport.sys";
    Module->PeSections=LibraryInfo.Sections;
    Module->PeSectionCount=LibraryInfo.SectionCount;
    Fake.AllocationCount=2;
    Fake.Address[0]=(uintptr_t)Driver;Fake.Address[1]=(uintptr_t)Library;
    Fake.AllocationBytes[0]=sizeof(Driver);Fake.AllocationBytes[1]=sizeof(Library);

    /* A later driver's missing export must not partially bind an earlier
       dependency: all images pass a read-only preflight before IAT writes. */
    memcpy(Driver+0x11a2,"MissingExport",sizeof("MissingExport"));
    assert(Rc95LdrRc95NativeBindBootDriverImports(Native,FailurePath,sizeof(FailurePath))
        ==Rc95LdrNotFound);
    assert(!Rc95LdrReadU32(Driver+0x1180) && !Rc95LdrReadU32(Library+0x1180));
    memcpy(Driver+0x11a2,"LibraryExport",sizeof("LibraryExport"));

    /* The support image imports a later boot driver while that driver
       imports the support image. Both were mapped before this pass. */
    assert(Rc95LdrRc95NativeBindBootDriverImports(Native,FailurePath,sizeof(FailurePath))
        ==Rc95LdrSuccess);
    assert((plus?Rc95LdrReadU64(Driver+0x1180):Rc95LdrReadU32(Driver+0x1180))==
        LibraryBase+0x1000u &&
        (plus?Rc95LdrReadU64(Library+0x1180):Rc95LdrReadU32(Library+0x1180))==
        DriverBase+0x1000u && !FailurePath[0]);
    Native->BootDriverCount=0;
    assert(Rc95LdrRc95NativeBindBootDriverImports(Native,FailurePath,sizeof(FailurePath))
        ==Rc95LdrNotFound && strstr(FailurePath,"storport.sys") && strstr(FailurePath,"bootdisk.sys!DriverExport"));
    Platform.BuildNativePreparation=Rc95LdrRc95NativeBuildPreparation;
    if (Rc95LdrWinloadRequiresBootContract(&Platform)) {
        Platform.ResolveKernelImport=UnexpectedPlatformImport;
        assert(Rc95LdrRc95NativeBindBootDriverImports(Native,FailurePath,sizeof(FailurePath))
            ==Rc95LdrNotFound);
    }
    free(Native);
}

static void TestAmd64NativePair(void)
{
    uint8_t KernelFile[FILE_BYTES], HalFile[FILE_BYTES];
    uint8_t Kernel[0x2000], Hal[0x2000];
    RC95LDR_PE_INFO Info;
    LINK_CONTEXT HalLink={"hal.dll",Hal,0x600000};
    LINK_CONTEXT KernelLink={"ntoskrnl.exe",Kernel,0x400000};
    uint64_t Address=0;
    MakePeWithImport(KernelFile,1);
    AddExport(KernelFile,"KeExample");
    MakePeWithImport(HalFile,1);
    AddExport(HalFile,"HalQuerySystemInformation");
    W64(HalFile+NT_OFF+24+24,0x600000);
    memset(HalFile+0x340,0,32);
    strcpy((char *)HalFile+0x340,"ntoskrnl.exe");
    memset(HalFile+0x3a2,0,32);
    strcpy((char *)HalFile+0x3a2,"KeExample");
    assert(Rc95LdrPeValidate(KernelFile,sizeof(KernelFile),
        RC95LDR_PE_MACHINE_AMD64,&Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(KernelFile,sizeof(KernelFile),&Info,Kernel,
        sizeof(Kernel),0x400000)==Rc95LdrUnsupported);
    assert(Rc95LdrPeMapDeferredImports(KernelFile,sizeof(KernelFile),&Info,
        Kernel,sizeof(Kernel),0x400000)==Rc95LdrSuccess);
    assert(Rc95LdrReadU64(Kernel+0x1180)==0);
    assert(Rc95LdrPeValidate(HalFile,sizeof(HalFile),
        RC95LDR_PE_MACHINE_AMD64,&Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapEx(HalFile,sizeof(HalFile),&Info,Hal,sizeof(Hal),
        0x600000,ResolveLinkedExport,&KernelLink)==Rc95LdrSuccess);
    assert(Rc95LdrReadU64(Hal+0x1180)==0x401000);
    assert(Rc95LdrPeResolveMappedImports(Kernel,sizeof(Kernel),
        ResolveLinkedExport,&HalLink)==Rc95LdrSuccess);
    assert(Rc95LdrReadU64(Kernel+0x1180)==0x601000);
    assert(Rc95LdrPeFindMappedExport(Hal,sizeof(Hal),0x600000,NULL,7,1,
        &Address)==Rc95LdrSuccess && Address==0x601000);
    assert(Rc95LdrPeFindMappedExport(Hal,sizeof(Hal),0x600000,"missing",0,0,
        &Address)==Rc95LdrNotFound && Address==0);
    /* Exercise the real RC95 native resolver with allocator attestation,
       not only the generic PE callback above. */
    {
        RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Native=calloc(1,sizeof(*Native));
        RC95LDR_WINLOAD_PLATFORM Platform;
        RC95LDR_LOADED_MODULE Modules[2];
        RC95LDR_PE_INFO KernelInfo;
        FAKE_PLATFORM Fake;
        assert(Native);
        memset(&Platform,0,sizeof(Platform));
        memset(&Modules,0,sizeof(Modules));
        memset(&Fake,0,sizeof(Fake));
        Platform.StructureSize=sizeof(Platform);
        Platform.Context=&Fake;
        Platform.ValidateAllocationExtent=FakeValidateAllocationExtent;
        Native->WinloadPlatform=&Platform;
        Native->BaseInput.Architecture=Rc95LdrNtArchAmd64;
        Native->BaseInput.ModuleCount=2;
        Native->BaseInput.Modules=Modules;
        assert(Rc95LdrPeValidate(KernelFile,sizeof(KernelFile),
            RC95LDR_PE_MACHINE_AMD64,&KernelInfo)==Rc95LdrSuccess);
        Modules[0].ImageBase=Modules[0].PhysicalBase=(uintptr_t)Kernel;
        Modules[0].ImageSize=Modules[0].PhysicalSize=sizeof(Kernel);
        Modules[0].Path="ntoskrnl.exe";
        Modules[0].Flags=RC95LDR_MODULE_KERNEL;
        Modules[0].PeSections=KernelInfo.Sections;
        Modules[0].PeSectionCount=KernelInfo.SectionCount;
        Modules[1].ImageBase=Modules[1].PhysicalBase=(uintptr_t)Hal;
        Modules[1].ImageSize=Modules[1].PhysicalSize=sizeof(Hal);
        Modules[1].Flags=RC95LDR_MODULE_HAL;
        Modules[1].Path="\\system32\\HAL.DLL";
        Modules[1].PeSections=Info.Sections;
        Modules[1].PeSectionCount=Info.SectionCount;
        Fake.AllocationCount=2;
        Fake.Address[0]=Modules[0].PhysicalBase;
        Fake.Address[1]=Modules[1].PhysicalBase;
        Fake.AllocationBytes[0]=sizeof(Kernel);
        Fake.AllocationBytes[1]=sizeof(Hal);
        assert(Rc95LdrRc95NativeBindKernelImports(Native,(uintptr_t)Kernel,
            sizeof(Kernel))==Rc95LdrSuccess);
        assert(Rc95LdrReadU64(Kernel+0x1180)==(uintptr_t)(Hal+0x1000));
        Fake.AllocationCount=1; /* HAL is no longer attested. */
        assert(Rc95LdrRc95NativeBindKernelImports(Native,(uintptr_t)Kernel,
            sizeof(Kernel))==Rc95LdrInvalidImage);
        free(Native);
    }
    W32(Hal+0x1070,0x1080);
    assert(Rc95LdrPeFindMappedExport(Hal,sizeof(Hal),0x600000,NULL,7,1,
        &Address)==Rc95LdrUnsupported && Address==0);
    {
        const char *Forwarder=NULL;
        memcpy(Hal+0x1080,"HAL.KeTest",sizeof("HAL.KeTest"));
        assert(Rc95LdrPeFindMappedExportEx(Hal,sizeof(Hal),0x600000,NULL,7,1,
            &Address,&Forwarder)==Rc95LdrSuccess && Address==0 &&
            !strcmp(Forwarder,"HAL.KeTest"));
    }
    W32(Hal+0x1070,0x2000);
    assert(Rc95LdrPeFindMappedExport(Hal,sizeof(Hal),0x600000,NULL,7,1,
        &Address)==Rc95LdrInvalidImage && Address==0);
    W32(KernelFile+0x30c,0x2000);
    assert(Rc95LdrPeValidate(KernelFile,sizeof(KernelFile),
        RC95LDR_PE_MACHINE_AMD64,&Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapDeferredImports(KernelFile,sizeof(KernelFile),&Info,
        Kernel,sizeof(Kernel),0x400000)==Rc95LdrInvalidImage);
}


/* kdcom and bootvid are kernel DLLs linked with ENTRYPOINT 0. */
static void TestAmd64SupportLibrary(void)
{
    uint8_t File[FILE_BYTES], Image[0x2000];
    RC95LDR_PE_INFO Info;
    IMPORT_TEST_CONTEXT Link;
    int Present;
    memset(&Link,0,sizeof(Link));
    Link.Address=0x1234567887654321ull;
    MakePeWithImport(File,1);
    AddExport(File,"KdExample");
    W16(File+NT_OFF+22,0x2002u);
    W32(File+NT_OFF+24+16,0);
    assert(Rc95LdrPeValidate(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,
        &Info)==Rc95LdrInvalidImage);
    assert(Rc95LdrPeValidateLibrary(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,
        &Info)==Rc95LdrSuccess && Info.EntryPointRva==0);
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        0x400000,TestImportResolver,&Link)==Rc95LdrSuccess);
    assert(Link.Calls==1);
    assert(Rc95LdrPeMappedImportsModule(Image,sizeof(Image),"HAL.DLL",&Present)
        ==Rc95LdrSuccess && Present);
    assert(Rc95LdrPeMappedImportsModule(Image,sizeof(Image),"kdcom.dll",&Present)
        ==Rc95LdrSuccess && !Present);
    W16(File+NT_OFF+22,0x0002u);
    assert(Rc95LdrPeValidateLibrary(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,
        &Info)==Rc95LdrInvalidImage);
}

/* An AMD64 .sys dependency can export symbols without IMAGE_FILE_DLL.
 * It must still be a valid executable image, from the requested machine. */
static void TestAmd64DeferredDriverLibrary(void)
{
    FAKE_PLATFORM Fake;
    RC95LDR_WINLOAD_PLATFORM Platform;
    RC95LDR_LOADED_MODULE Module;
    const uint16_t Path[]={'s','t','o','r','p','o','r','t','.','s','y','s',0};
    memset(&Fake,0,sizeof(Fake));
    memset(&Platform,0,sizeof(Platform));
    MakePeWithImport(Fake.File,1);
    AddExport(Fake.File,"LibraryExport");
    W16(Fake.File+NT_OFF+24+70,0x0040u); /* dynamic base; RIP-relative */
    Platform.StructureSize=sizeof(Platform);
    Platform.Version=RC95LDR_WINLOAD_ABI_VERSION;
    Platform.Context=&Fake;
    Platform.OpenFile=FakeOpen;
    Platform.ReadFileAt=FakeRead;
    Platform.CloseFile=FakeClose;
    Platform.AllocatePages=FakeAllocate;
    Platform.FreePages=FakeFree;
    Platform.ValidateAllocationExtent=FakeValidateAllocationExtent;
    assert(Rc95LdrWinloadLoadDeferredLibrary(&Platform,Path,
        RC95LDR_PE_MACHINE_AMD64,"storport.sys",&Module)==Rc95LdrSuccess);
    assert(Module.Flags==RC95LDR_MODULE_DEPENDENCY && Module.EntryPoint &&
        !Rc95LdrReadU64((const uint8_t *)(uintptr_t)Module.PhysicalBase+0x1180));
    Rc95LdrWinloadReleasePeModule(&Platform,&Module);
    assert(Fake.AllocationCount==0);
    assert(Rc95LdrWinloadLoadDeferredLibrary(&Platform,Path,
        RC95LDR_PE_MACHINE_AMD64,"storport.dll",&Module)==Rc95LdrInvalidImage);
    assert(Fake.AllocationCount==0);
    MakePeWithImport(Fake.File,0);
    assert(Rc95LdrWinloadLoadDeferredLibrary(&Platform,Path,
        RC95LDR_PE_MACHINE_AMD64,"storport.sys",&Module)!=Rc95LdrSuccess);
    assert(Fake.AllocationCount==0);
}

/* MSVC emits no base-relocation directory for RIP-relative DLLs. */
static void TestAmd64EmptyRelocations(void)
{
    uint8_t File[FILE_BYTES], Image[0x2000];
    RC95LDR_PE_INFO Info;
    MakePe(File,1);
    W16(File+NT_OFF+22,0x2022u);
    W16(File+NT_OFF+24+70,0x0040u);
    W32(File+NT_OFF+24+16,0);
    assert(Rc95LdrPeValidateLibrary(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,&Info)==Rc95LdrSuccess);
    assert(!Info.RelocationSize && !Info.RelocationRva);
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        Info.PreferredImageBase+0x10000,NULL,NULL)==Rc95LdrSuccess);
    W16(File+NT_OFF+22,0x2023u); /* IMAGE_FILE_RELOCS_STRIPPED */
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        Info.PreferredImageBase+0x10000,NULL,NULL)==Rc95LdrInvalidImage);
    W16(File+NT_OFF+22,0x2022u);
    W16(File+NT_OFF+24+70,0); /* fixed, not dynamic-base */
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        Info.PreferredImageBase+0x10000,NULL,NULL)==Rc95LdrInvalidImage);
}

static void TestI386EmptyLibraryRelocations(void)
{
    uint8_t File[FILE_BYTES], Image[0x2000];
    RC95LDR_PE_INFO Info;
    const uint64_t High = 0x81000000u;
    MakePe(File,0);
    W16(File+NT_OFF+22,0x2306u); /* GCC IA-32 executable DLL */
    W32(File+NT_OFF+24+16,0);
    assert(Rc95LdrPeValidateLibrary(File,sizeof(File),RC95LDR_PE_MACHINE_I386,
        &Info)==Rc95LdrSuccess);
    assert(!Info.RelocationSize && !Info.RelocationRva);
    /* Reproduce the old GCC release image: fixed, no fixups. */
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        High,NULL,NULL)==Rc95LdrInvalidImage);
    W16(File+NT_OFF+24+70,0x0040u);
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        High,NULL,NULL)==Rc95LdrSuccess);
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        0xfffff000ull,NULL,NULL)==Rc95LdrOutOfBounds);
    W16(File+NT_OFF+22,0x2307u); /* RELOCS_STRIPPED */
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        High,NULL,NULL)==Rc95LdrInvalidImage);
    W16(File+NT_OFF+22,0x2306u);
    W32(File+NT_OFF+24+16,0x1000u);
    assert(Rc95LdrPeMapLibrary(File,sizeof(File),&Info,Image,sizeof(Image),
        High,NULL,NULL)==Rc95LdrInvalidImage);
}

static void TestAmd64HighBaseRelocation(void)
{
    uint8_t File[FILE_BYTES], Image[0x2000];
    RC95LDR_PE_INFO Info;
    const uint64_t High=0xfffff80000400000ull, Low=0x400000ull;
    MakePeWithRelocations(File,1);
    W64(File+NT_OFF+24+24,High);
    W64(File+0x220,High+0x1234);
    assert(Rc95LdrPeValidate(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,
        &Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(File,sizeof(File),&Info,Image,sizeof(Image),Low)
        ==Rc95LdrSuccess);
    assert(Rc95LdrReadU64(Image+0x1020)==Low+0x1234);
    W64(File+NT_OFF+24+24,Low);
    W64(File+0x220,Low+0x1234);
    assert(Rc95LdrPeValidate(File,sizeof(File),RC95LDR_PE_MACHINE_AMD64,
        &Info)==Rc95LdrSuccess);
    assert(Rc95LdrPeMap(File,sizeof(File),&Info,Image,sizeof(Image),High)
        ==Rc95LdrSuccess);
    assert(Rc95LdrReadU64(Image+0x1020)==High+0x1234);
}

int main(void)
{
    TestValidAndMap(0); TestValidAndMap(1);
    TestRelocations(0); TestRelocations(1);
    TestMalformed(); TestUnsupportedImports();
    {
        uint8_t f[FILE_BYTES]; RC95LDR_PE_INFO info;
        size_t n; int plus;
        for(plus=0;plus<=1;++plus){
            MakePe(f,plus);
            for(n=0;n<0x200u;++n)
                if(Rc95LdrPeValidate(f,n,0,&info)==Rc95LdrSuccess){
                    fprintf(stderr,"truncated PE accepted: %lu\n",(unsigned long)n);
                    return 1;
                }
        }
    }
    TestResourceOnlyImage(0); TestResourceOnlyImage(1);
    TestImportBinding(0); TestImportBinding(1); TestOrdinalImport();
    TestImportFailures();
    TestI386NativePair(); TestAmd64NativePair(); TestAmd64HighBaseRelocation();
    TestDeferredBootImages(0); TestDeferredBootImages(1); TestAmd64SupportLibrary(); TestAmd64DeferredDriverLibrary(); TestAmd64EmptyRelocations(); TestI386EmptyLibraryRelocations();
    TestRc95KernelContract(0, RC95LDR_KERNEL_PAGING_I386);
    TestRc95KernelContract(0, RC95LDR_KERNEL_PAGING_PAE);
    TestRc95KernelContract(1, RC95LDR_KERNEL_PAGING_AMD64);
    TestRc95HalContract(0, RC95LDR_KERNEL_PAGING_I386);
    TestRc95HalContract(0, RC95LDR_KERNEL_PAGING_PAE);
    TestRc95HalContract(1, RC95LDR_KERNEL_PAGING_AMD64);
    TestHalLoadAndRollback();
    TestKernelLoadIntegration();
    puts("RC95LDR PE tests passed");
    return 0;
}


