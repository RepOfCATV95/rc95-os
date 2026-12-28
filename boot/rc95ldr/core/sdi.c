/*
 * PROJECT:    RC95-OS loader core
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    System Deployment Image ($SDI0001) parser
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldr_sdi.h"
#include <string.h>

static uint64_t SdiReadU64(const uint8_t *P)
{
    return (uint64_t)Rc95LdrReadU32(P)|((uint64_t)Rc95LdrReadU32(P+4)<<32);
}
static int SdiRangeValid(uint64_t O,uint64_t N,size_t T)
{
    return N!=0&&O>=RC95LDR_SDI_HEADER_SIZE&&O<=(uint64_t)T&&N<=(uint64_t)T-O;
}

int Rc95LdrSdiHasSignature(const void *Image,size_t ImageSize)
{
    return Image&&ImageSize>=8u&&memcmp(Image,"$SDI0001",8)==0;
}

static RC95LDR_STATUS SdiParseInternal(const void *Image,size_t ImageSize,
    size_t MaximumImageSize,RC95LDR_SDI_IMAGE_INFO *Info)
{
    const uint8_t *B=(const uint8_t*)Image;
    uint32_t I,Type; size_t J; int Part=0,Disk=0,Boot=0,Wim=0;
    if(!Image||!Info)return Rc95LdrInvalidParameter;
    memset(Info,0,sizeof(*Info));
    if(!MaximumImageSize)MaximumImageSize=RC95LDR_SDI_DEFAULT_MAX_IMAGE;
    if(ImageSize<RC95LDR_SDI_HEADER_SIZE||ImageSize>MaximumImageSize)
        return Rc95LdrCorruptData;
    if(memcmp(B,"$SDI0001",8)!=0)return Rc95LdrInvalidImage;
    Info->MemoryType=Rc95LdrReadU32(B+8);
    if(Info->MemoryType!=1u&&Info->MemoryType!=2u)return Rc95LdrCorruptData;
    Info->BootCodeOffset=SdiReadU64(B+16); Info->BootCodeSize=SdiReadU64(B+24);
    if((Info->BootCodeOffset==0)!=(Info->BootCodeSize==0))return Rc95LdrCorruptData;
    if(Info->BootCodeSize&&!SdiRangeValid(Info->BootCodeOffset,Info->BootCodeSize,ImageSize))
        return Rc95LdrCorruptData;
    memcpy(Info->RuntimeGuid,B+80,16);
    Info->PageAlignmentFactor=Rc95LdrReadU32(B+112);
    if(Info->PageAlignmentFactor>0x10000u)return Rc95LdrCorruptData;
    for(I=0;I<RC95LDR_SDI_TOC_ENTRIES;++I){
        const uint8_t *E=B+RC95LDR_SDI_TOC_OFFSET+(size_t)I*RC95LDR_SDI_TOC_ENTRY_SIZE;
        RC95LDR_SDI_SECTION *S=&Info->Sections[I];
        Type=Rc95LdrReadU32(E); S->Type=Type; S->Attributes=Rc95LdrReadU32(E+8);
        S->Offset=SdiReadU64(E+16); S->Size=SdiReadU64(E+24);
        if(!Type){if(S->Offset||S->Size||S->Attributes)return Rc95LdrCorruptData;continue;}
        if(Type!=RC95LDR_SDI_TYPE_BOOT&&Type!=RC95LDR_SDI_TYPE_LOAD&&
           Type!=RC95LDR_SDI_TYPE_PART&&Type!=RC95LDR_SDI_TYPE_DISK&&
           Type!=RC95LDR_SDI_TYPE_WIM)
            return Rc95LdrUnsupported;
        if(!SdiRangeValid(S->Offset,S->Size,ImageSize))return Rc95LdrCorruptData;
        if(Type==RC95LDR_SDI_TYPE_BOOT)Boot=1;
        if(Type==RC95LDR_SDI_TYPE_PART){
            if(Part)return Rc95LdrCorruptData;
            Part=1;
            Info->RamdiskOffset=S->Offset;Info->RamdiskSize=S->Size;
            Info->RamdiskKind=Rc95LdrSdiRamdiskPartition;Info->RamdiskPartitionType=E[32];
        }
        if(Type==RC95LDR_SDI_TYPE_DISK){
            if(Disk)return Rc95LdrCorruptData;
            Disk=1;
            if(!Part){Info->RamdiskOffset=S->Offset;Info->RamdiskSize=S->Size;
                Info->RamdiskKind=Rc95LdrSdiRamdiskDisk;}
        }
        if(Type==RC95LDR_SDI_TYPE_WIM){
            if(Wim)return Rc95LdrCorruptData;
            Wim=1;
            Info->RamdiskOffset=S->Offset;Info->RamdiskSize=S->Size;
            Info->RamdiskKind=Rc95LdrSdiRamdiskWim;
        }
        for(J=0;J<I;++J){
            const RC95LDR_SDI_SECTION *P=&Info->Sections[J];
            if(P->Type&&S->Offset<P->Offset+P->Size&&P->Offset<S->Offset+S->Size)
                return Rc95LdrCorruptData;
        }
    }
    if(Wim&&(Part||Disk))return Rc95LdrCorruptData; /* ambiguous ramdisk payload */
    if(!Info->RamdiskSize)return Rc95LdrCorruptData;
    if(Info->BootCodeSize){
        int Found=0;
        for(I=0;I<RC95LDR_SDI_TOC_ENTRIES;++I)if(Info->Sections[I].Type==RC95LDR_SDI_TYPE_BOOT&&
            Info->Sections[I].Offset==Info->BootCodeOffset&&
            Info->Sections[I].Size==Info->BootCodeSize)Found=1;
        if(!Found)return Rc95LdrCorruptData;
    }else if(Boot)return Rc95LdrCorruptData;
    for(I=0;I<RC95LDR_SDI_TOC_ENTRIES;++I)if(Info->Sections[I].Type)++Info->SectionCount;
    return Rc95LdrSuccess;
}

/* Publish parsed metadata only after every section has been validated. */
RC95LDR_STATUS Rc95LdrSdiParse(const void *Image,size_t ImageSize,
    size_t MaximumImageSize,RC95LDR_SDI_IMAGE_INFO *Info)
{
    RC95LDR_SDI_IMAGE_INFO Candidate;
    RC95LDR_STATUS Status;
    if(!Info)return Rc95LdrInvalidParameter;
    memset(Info,0,sizeof(*Info));
    Status=SdiParseInternal(Image,ImageSize,MaximumImageSize,&Candidate);
    if(Status==Rc95LdrSuccess)*Info=Candidate;
    return Status;
}
