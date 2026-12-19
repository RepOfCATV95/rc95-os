#include "rc95ldr_appsvc.h"
#include <string.h>

static int RangeValid(const RC95LDR_APP_BLOCK_DEVICE_INFO *I,uint64_t L,uint32_t N,size_t Z)
{
    uint64_t B;

    if ( (!I) || (!I->BlockSize) || (!N) || (L>I->BlockCount) 
        || ((uint64_t)N>I->BlockCount-L) || ((uint64_t)N>UINT64_MAX/I->BlockSize))
    {
        return 0;
    }
    B=(uint64_t)N*I->BlockSize;

    return (B<=(uint64_t)SIZE_MAX && (size_t)B==Z);
}

RC95LDR_STATUS Rc95LdrValidateAppServices(const RC95LDR_APP_SERVICES*S,size_t A,uint32_t F,uint32_t R)
{
    if ( (!S) || (A < sizeof(*S)) || (A > RC95LDR_MODULE_MAX_SERVICES_SIZE) 
        || (S->Signature !=RC95LDR_APP_SERVICES_SIGNATURE) 
        || (S->StructureSize < sizeof(*S)) 
        || (S->StructureSize>A)
        || (S->Version != RC95LDR_APP_SERVICES_VERSION) 
        || (S->Firmware != F) 
        || (S->Architecture != R) 
        || (S->Capabilities&~RC95LDR_APP_CAPABILITIES) 
        || !S->WriteConsole || !S->ReadKey || !S->GetBlockDeviceCount || !S->GetBlockDeviceInfo || !S->ReadBlocks)
    {
        return Rc95LdrInvalidParameter;
    }

    if ((F != Rc95LdrModuleBios && F!=Rc95LdrModuleUefi)||(R!=Rc95LdrModuleI386&&R!=Rc95LdrModuleAmd64))
    {
        return Rc95LdrUnsupported;
    }

    if ( !!(S->Capabilities&RC95LDR_APP_CAP_BLOCK_WRITE) != !!S->WriteBlocks ||
         !!(S->Capabilities&RC95LDR_APP_CAP_BLOCK_FLUSH) != !!S->FlushBlocks || 
         ((S->Capabilities&RC95LDR_APP_CAP_BLOCK_FLUSH) && !(S->Capabilities&RC95LDR_APP_CAP_BLOCK_WRITE)) ) 
    {
        return Rc95LdrInvalidParameter;
    }

    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrValidateAppBlockDeviceInfo(const RC95LDR_APP_BLOCK_DEVICE_INFO*I,size_t A)
{
    if ( (!I) || (A<sizeof(*I)) || (I->StructureSize < sizeof(*I)) || (I->StructureSize>A) || (I->Version!=RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION) || (!I->BlockCount) 
        || (I->BlockSize < 512) 
        || (I->BlockSize>65536) 
        || (I->BlockSize&(I->BlockSize-1)) || (I->Flags&~RC95LDR_APP_DEVICE_VALID_FLAGS))
    {
        return Rc95LdrInvalidParameter;
    }

    if( (I->BlockCount>UINT64_MAX/I->BlockSize) )
    {
        return Rc95LdrOutOfBounds;
    }

    return Rc95LdrSuccess;
}
RC95LDR_STATUS Rc95LdrAppGetBlockDeviceInfo(const RC95LDR_APP_SERVICES*S,uint32_t N,RC95LDR_APP_BLOCK_DEVICE_INFO*I)
{
    uint32_t C=0;
    RC95LDR_APP_BLOCK_DEVICE_INFO Candidate;
    RC95LDR_STATUS T;

    if(I)memset(I,0,sizeof(*I));
    if( (!S) || (!I) )
       return Rc95LdrInvalidParameter;
   T=Rc95LdrValidateAppServices(S,S->StructureSize,S->Firmware,S->Architecture);
   if (T)
   {
       return T;
   }

   T=S->GetBlockDeviceCount(S->Context,&C);
   if (T)
   {
       return T;
   }

   if (N>=C)
   {
       return Rc95LdrNotFound;
   }

   memset(&Candidate,0,sizeof(Candidate));
   Candidate.StructureSize=sizeof(Candidate);
   Candidate.Version=RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION;
   T=S->GetBlockDeviceInfo(S->Context,N,&Candidate);
   if(T)return T;
   T=Rc95LdrValidateAppBlockDeviceInfo(&Candidate,sizeof(Candidate));
   if(!T)*I=Candidate;
   return T;
}

RC95LDR_STATUS Rc95LdrAppReadBlocks(const RC95LDR_APP_SERVICES*S,uint32_t N,uint64_t L,uint32_t C,void*B,size_t Z)
{
    RC95LDR_APP_BLOCK_DEVICE_INFO I;
    RC95LDR_STATUS T;
    if ( !B )
        return Rc95LdrInvalidParameter;
    T=Rc95LdrAppGetBlockDeviceInfo(S,N,&I);
    if ( T )
        return T;
    if ( !RangeValid(&I,L,C,Z) )
        return Rc95LdrOutOfBounds;
    return S->ReadBlocks(S->Context,N,L,C,B,Z);
}

RC95LDR_STATUS Rc95LdrAppWriteBlocks(const RC95LDR_APP_SERVICES*S,uint32_t N,uint64_t L,uint32_t C,const void*B,size_t Z)
{
    RC95LDR_APP_BLOCK_DEVICE_INFO I;
    RC95LDR_STATUS T;
    if ( (!S) || (!B) )
        return Rc95LdrInvalidParameter;
    T=Rc95LdrValidateAppServices(S,S->StructureSize,S->Firmware,S->Architecture);
    if ( T )
        return T;
    if (!(S->Capabilities&RC95LDR_APP_CAP_BLOCK_WRITE) || (!S->WriteBlocks))
        return Rc95LdrUnsupported;
    T=Rc95LdrAppGetBlockDeviceInfo(S,N,&I);
    if ( T )
        return T;
    if ( !(I.Flags&RC95LDR_APP_DEVICE_WRITABLE) )
        return Rc95LdrUnsupported;
    if( !RangeValid(&I,L,C,Z) )
        return Rc95LdrOutOfBounds;
    return S->WriteBlocks(S->Context,N,L,C,B,Z);
}

RC95LDR_STATUS Rc95LdrAppFlushBlocks(const RC95LDR_APP_SERVICES*S,uint32_t N)
{
    RC95LDR_APP_BLOCK_DEVICE_INFO I;
    RC95LDR_STATUS T;
    if ( !S )
        return Rc95LdrInvalidParameter;
    T=Rc95LdrValidateAppServices(S,S->StructureSize,S->Firmware,S->Architecture);
    if ( T )
        return T;
    if (!(S->Capabilities&RC95LDR_APP_CAP_BLOCK_FLUSH)||!S->FlushBlocks)
        return Rc95LdrUnsupported;
    T=Rc95LdrAppGetBlockDeviceInfo(S,N,&I);
    if(T)return T;
    if(!(I.Flags&RC95LDR_APP_DEVICE_WRITABLE))return Rc95LdrUnsupported;
    return S->FlushBlocks(S->Context,N);
}
