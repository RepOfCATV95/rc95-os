#include "rc95ldrbiosfirmwarestate.h"
#include "rc95ldrbios.h"
#include <assert.h>
#include <string.h>

static uint8_t Memory[0x2000];
static const void *Map(void *Context,uint64_t Address,size_t Length)
{
    (void)Context;
    if(Address>sizeof(Memory)||Length>sizeof(Memory)-(size_t)Address)return 0;
    return Memory+(size_t)Address;
}
static void Put16(uint8_t *p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void Put32(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}

static unsigned ApmCalls;
static RC95LDR_STATUS ApmInterruptStatus;
static uint32_t ApmAx, ApmBx, ApmCx, ApmCarry;

static RC95LDR_STATUS ApmInterrupt(void *Context, uint8_t Int,
    RC95LDR_BIOS_REGISTERS *Registers)
{
    (void)Context;
    assert(Int == 0x15u && Registers->Eax == 0x5300u && !Registers->Ebx);
    ++ApmCalls;
    Registers->Eax = ApmAx;
    Registers->Ebx = ApmBx;
    Registers->Ecx = ApmCx;
    Registers->Eflags = ApmCarry;
    return ApmInterruptStatus;
}

static RC95LDR_STATUS UnusedMap(void *Context, uint32_t Address,
    size_t Length, void **Mapping)
{
    (void)Context; (void)Address; (void)Length; (void)Mapping;
    assert(0); /* No low-memory mapping or connection is needed by 5300h. */
    return Rc95LdrUnsupported;
}

static void UnusedUnmap(void *Context, void *Mapping, size_t Length)
{
    (void)Context; (void)Mapping; (void)Length;
    assert(0);
}

static void TestApmInstallationCheck(void)
{
    RC95LDR_BIOS_SERVICES services;
    uint16_t version, flags;
    memset(&services, 0, sizeof(services));
    services.StructureSize = sizeof(services);
    services.Version = RC95LDR_BIOS_ABI_VERSION;
    services.InvokeInterrupt = ApmInterrupt;
    services.MapLowMemory = UnusedMap;
    services.UnmapLowMemory = UnusedUnmap;
    services.ScratchPhysical = 0x8000;
    services.ScratchLength = 512;
    ApmCalls = 0;
    ApmInterruptStatus = Rc95LdrSuccess;
    ApmAx = 0xabcd0102u;
    ApmBx = 0xffff504du;
    ApmCx = 0x1234000cu;
    ApmCarry = 0;
    assert(Rc95LdrBiosQueryApm(&services, &version, &flags) == Rc95LdrSuccess);
    assert(version == 0x0102 && flags == 0x000c);
    ApmCarry = 1;
    assert(Rc95LdrBiosQueryApm(&services, &version, &flags) == Rc95LdrUnsupported);
    assert(!version && !flags);
    ApmCarry = 0;
    ApmBx = 0x1234;
    assert(Rc95LdrBiosQueryApm(&services, &version, &flags) == Rc95LdrUnsupported);
    ApmBx = 0x504d;
    ApmAx = 0x0200;
    assert(Rc95LdrBiosQueryApm(&services, &version, &flags) == Rc95LdrUnsupported);
    ApmInterruptStatus = Rc95LdrIoError;
    assert(Rc95LdrBiosQueryApm(&services, &version, &flags) == Rc95LdrIoError);
    assert(ApmCalls == 5 && !version && !flags);
    assert(Rc95LdrBiosQueryApm(NULL, &version, &flags) == Rc95LdrInvalidParameter);
    assert(ApmCalls == 5);
}

int main(void)
{
    RC95LDR_BIOS_FIRMWARE_CAPTURE_INPUT in;
    RC95LDR_BIOS_FIRMWARE_STATE state;
    RC95LDR_BIOS_E820_ENTRY e820[2];
    RC95LDR_KERNEL_HANDOFF_CONTEXT handoff;
    TestApmInstallationCheck();
    memset(Memory,0,sizeof(Memory));
    Memory[0x20]=0x34;Memory[0x21]=0x12; /* INT 8 vector offset */
    Put16(Memory+0x400+0x0e,0x9fc0);
    Put16(Memory+0x400+0x10,0x0021);
    Put16(Memory+0x400+0x13,640);
    Memory[0x400+0x49]=3;Put16(Memory+0x400+0x4a,80);
    Memory[0x400+0x62]=1;Put32(Memory+0x400+0x6c,123456);
    memset(&in,0,sizeof(in));in.StructureSize=sizeof(in);
    in.Version=RC95LDR_BIOS_FIRMWARE_STATE_VERSION;in.MapPhysical=Map;
    in.BootDrive=0x80;in.E820=e820;in.E820Count=2;
    e820[0].Base=0;e820[0].Length=0x9f000;e820[0].Type=1;
    e820[1].Base=0x100000;e820[1].Length=0x3f00000;e820[1].Type=1;
    assert(Rc95LdrBiosCaptureFirmwareState(&in,&state,sizeof(state))==Rc95LdrSuccess);
    assert(state.Signature==RC95LDR_BIOS_FIRMWARE_STATE_SIGNATURE);
    assert(state.BootDrive==0x80&&state.EbdaSegment==0x9fc0);
    assert(state.ConventionalMemoryKilobytes==640&&state.EquipmentWord==0x21);
    assert(state.VideoMode==3&&state.VideoColumns==80&&state.ActiveVideoPage==1);
    assert(state.BiosTickCount==123456&&state.E820Count==2);
    assert(state.InterruptVectorTable[0x20]==0x34);
    memset(&handoff,0,sizeof(handoff));handoff.Signature=RC95LDR_HANDOFF_SIGNATURE;
    handoff.StructureSize=sizeof(handoff);handoff.Version=RC95LDR_HANDOFF_VERSION;
    handoff.Firmware=Rc95LdrFirmwareBios;
    assert(Rc95LdrBiosAttachFirmwareState(&in,&state,sizeof(state),&handoff)==Rc95LdrSuccess);
    assert(handoff.BiosFirmwareStateAddress==(uint64_t)(uintptr_t)&state);
    assert(handoff.BiosFirmwareStateSize==sizeof(state));
    assert(handoff.BiosFirmwareStateVersion==RC95LDR_BIOS_FIRMWARE_STATE_VERSION);
    assert(handoff.CompletedRequirements&RC95LDR_HANDOFF_FIRMWARE_STATE);
    e820[1].Base=0x80000;
    assert(Rc95LdrBiosCaptureFirmwareState(&in,&state,sizeof(state))==Rc95LdrInvalidImage);
    return 0;
}
