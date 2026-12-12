#include "rc95ldrmodule.h"
#include "rc95ldr_appsvc.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static RC95LDR_STATUS RC95LDR_MODULE_ABI WriteConsole(void *C,const char *S)
{ (void)C; (void)S; return Rc95LdrSuccess; }
static RC95LDR_STATUS RC95LDR_MODULE_ABI ReadKey(void *C,uint32_t *K)
{ (void)C; if(!K)return Rc95LdrInvalidParameter; *K=0; return Rc95LdrSuccess; }
static RC95LDR_STATUS RC95LDR_MODULE_ABI GetCount(void *C,uint32_t *N)
{ (void)C; if(!N)return Rc95LdrInvalidParameter; *N=0; return Rc95LdrSuccess; }
static RC95LDR_STATUS RC95LDR_MODULE_ABI GetInfo(void *C,uint32_t N,RC95LDR_APP_BLOCK_DEVICE_INFO *I)
{ (void)C; (void)N; (void)I; return Rc95LdrNotFound; }
static RC95LDR_STATUS RC95LDR_MODULE_ABI ReadBlocks(void *C,uint32_t D,uint64_t L,uint32_t N,void *B,size_t Z)
{ (void)C; (void)D; (void)L; (void)N; (void)B; (void)Z; return Rc95LdrUnsupported; }

int main(void)
{
    uint8_t Image[32];
    RC95LDR_APP_SERVICES App;
    RC95LDR_MODULE_HANDOFF_V2 H;
    memset(Image,0,sizeof(Image));
    memset(&App,0,sizeof(App));
    App.Signature=RC95LDR_APP_SERVICES_SIGNATURE;
    App.StructureSize=sizeof(App);
    App.Version=RC95LDR_APP_SERVICES_VERSION;
    App.Firmware=Rc95LdrModuleBios;
    App.Architecture=sizeof(void*)==8?Rc95LdrModuleAmd64:Rc95LdrModuleI386;
    App.WriteConsole=WriteConsole;
    App.ReadKey=ReadKey;
    App.GetBlockDeviceCount=GetCount;
    App.GetBlockDeviceInfo=GetInfo;
    App.ReadBlocks=ReadBlocks;

    memset(&H,0,sizeof(H));
    H.V1.Signature=RC95LDR_MODULE_SIGNATURE;
    H.V1.StructureSize=sizeof(H);
    H.V1.Version=RC95LDR_MODULE_HANDOFF_V2_VERSION;
    H.V1.ModuleKind=Rc95LdrModuleRc95Ldr;
    H.V1.Firmware=Rc95LdrModuleBios;
    H.V1.Architecture=App.Architecture;
    H.V1.ImageBase=(uint64_t)(uintptr_t)Image;
    H.V1.ImageSize=sizeof(Image);
    H.V1.EntryPoint=(uint64_t)(uintptr_t)Image;
    H.ApplicationServices=(uint64_t)(uintptr_t)&App;
    H.ApplicationServicesSize=sizeof(App);

    assert(Rc95LdrValidateModuleHandoffV2(&H,sizeof(H),
        Rc95LdrModuleRc95Ldr,Rc95LdrModuleBios,App.Architecture)==Rc95LdrSuccess);

    H.V1.Version=RC95LDR_MODULE_HANDOFF_VERSION;
    assert(Rc95LdrValidateModuleHandoffV2(&H,sizeof(H),
        Rc95LdrModuleRc95Ldr,Rc95LdrModuleBios,App.Architecture)==Rc95LdrInvalidParameter);
    H.V1.Version=RC95LDR_MODULE_HANDOFF_V2_VERSION;
    App.Signature=0;
    assert(Rc95LdrValidateModuleHandoffV2(&H,sizeof(H),
        Rc95LdrModuleRc95Ldr,Rc95LdrModuleBios,App.Architecture)==Rc95LdrInvalidParameter);
    App.Signature=RC95LDR_APP_SERVICES_SIGNATURE;
    H.ApplicationServicesSize=sizeof(App)-1u;
    assert(Rc95LdrValidateModuleHandoffV2(&H,sizeof(H),
        Rc95LdrModuleRc95Ldr,Rc95LdrModuleBios,App.Architecture)==Rc95LdrInvalidParameter);
    return 0;
}
