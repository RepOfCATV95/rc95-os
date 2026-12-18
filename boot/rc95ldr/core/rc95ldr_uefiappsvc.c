#include "rc95ldr_appsvc.h"
#include <string.h>

static const RC95LDR_UEFI_APP_DEVICE *Find(void *Opaque,uint32_t Index)
{
    RC95LDR_UEFI_APP_CONTEXT *C=Opaque;
    return C && C->Devices && Index<C->DeviceCount ? &C->Devices[Index] : NULL;
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Console(void *Opaque,const char *Text)
{
    RC95LDR_UEFI_APP_CONTEXT *C=Opaque;
    if(!C||!C->WriteConsole||!Text)return Rc95LdrInvalidParameter;
    return C->WriteConsole(C->ConsoleContext,Text);
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Key(void *Opaque,uint32_t *Value)
{
    RC95LDR_UEFI_APP_CONTEXT *C=Opaque;
    if(!Value)return Rc95LdrInvalidParameter;
    *Value=0;
    if(!C||!C->ReadKey)return Rc95LdrInvalidParameter;
    return C->ReadKey(C->ConsoleContext,Value);
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Count(void *Opaque,uint32_t *Value)
{
    RC95LDR_UEFI_APP_CONTEXT *C=Opaque;
    if(!Value)return Rc95LdrInvalidParameter;
    *Value=0;
    if(!C)return Rc95LdrInvalidParameter;
    *Value=C->DeviceCount;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Info(void *Opaque,uint32_t Index,
    RC95LDR_APP_BLOCK_DEVICE_INFO *Value)
{
    const RC95LDR_UEFI_APP_DEVICE *D=Find(Opaque,Index);
    RC95LDR_APP_BLOCK_DEVICE_INFO I;
    if(!Value)return Rc95LdrInvalidParameter;
    memset(Value,0,sizeof(*Value));
    if(!D||!D->Device)return Rc95LdrNotFound;
    memset(&I,0,sizeof(I));
    I.StructureSize=sizeof(I);I.Version=RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION;
    I.BlockCount=D->Device->BlockCount;I.BlockSize=D->Device->BlockSize;
    I.DeviceId=D->DeviceId;
    if(D->Removable)I.Flags|=RC95LDR_APP_DEVICE_REMOVABLE;
    if(D->Device->Write)I.Flags|=RC95LDR_APP_DEVICE_WRITABLE;
    if(Rc95LdrValidateAppBlockDeviceInfo(&I,sizeof(I))!=Rc95LdrSuccess)
        return Rc95LdrInvalidParameter;
    *Value=I;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Read(void *C,uint32_t I,uint64_t L,
    uint32_t N,void *B,size_t Z)
{
    const RC95LDR_UEFI_APP_DEVICE *D=Find(C,I);
    if(!D||!D->Device)return Rc95LdrNotFound;
    return Rc95LdrReadBlocks(D->Device,L,N,B,Z);
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Write(void *C,uint32_t I,uint64_t L,
    uint32_t N,const void *B,size_t Z)
{
    const RC95LDR_UEFI_APP_DEVICE *D=Find(C,I);
    if(!D||!D->Device)return Rc95LdrNotFound;
    return Rc95LdrWriteBlocks(D->Device,L,N,B,Z);
}
static RC95LDR_STATUS RC95LDR_MODULE_ABI Flush(void *C,uint32_t I)
{
    const RC95LDR_UEFI_APP_DEVICE *D=Find(C,I);
    if(!D||!D->Device)return Rc95LdrNotFound;
    if(!D->Device->Write||!D->Device->Flush)return Rc95LdrUnsupported;
    return D->Device->Flush(D->Device->DeviceContext);
}
RC95LDR_STATUS Rc95LdrInitializeUefiAppServices(
    RC95LDR_UEFI_APP_CONTEXT *C,uint32_t Architecture,RC95LDR_APP_SERVICES *S)
{
    RC95LDR_APP_SERVICES T;
    uint32_t I;
    if(!S)return Rc95LdrInvalidParameter;
    memset(S,0,sizeof(*S));
    if(!C||!C->WriteConsole||!C->ReadKey||(C->DeviceCount&&!C->Devices))
        return Rc95LdrInvalidParameter;
    memset(&T,0,sizeof(T));
    T.Signature=RC95LDR_APP_SERVICES_SIGNATURE;
    T.StructureSize=sizeof(T);T.Version=RC95LDR_APP_SERVICES_VERSION;
    T.Firmware=Rc95LdrModuleUefi;T.Architecture=Architecture;T.Context=C;
    T.WriteConsole=Console;T.ReadKey=Key;T.GetBlockDeviceCount=Count;
    T.GetBlockDeviceInfo=Info;T.ReadBlocks=Read;
    for(I=0;I<C->DeviceCount;++I){
        RC95LDR_APP_BLOCK_DEVICE_INFO D;
        if(Info(C,I,&D)!=Rc95LdrSuccess||!C->Devices[I].Device->Read)
            return Rc95LdrInvalidParameter;
        if(C->Devices[I].Device->Write){
            T.Capabilities|=RC95LDR_APP_CAP_BLOCK_WRITE;T.WriteBlocks=Write;
            if(C->Devices[I].Device->Flush){
                T.Capabilities|=RC95LDR_APP_CAP_BLOCK_FLUSH;T.FlushBlocks=Flush;
            }
        }
    }
    if(Rc95LdrValidateAppServices(&T,sizeof(T),T.Firmware,Architecture)!=Rc95LdrSuccess)
        return Rc95LdrInvalidParameter;
    *S=T;
    return Rc95LdrSuccess;
}
