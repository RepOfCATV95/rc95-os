/*
 * PROJECT:    RC95-OS loader filesystems
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Unified RAM disk with WIM support
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldr_ramdisk_wim.h"
#include <string.h>

#define RAMDISK_DEFAULT_BLOCK 512u

int Rc95LdrRamDiskLooksLikeWim(const void *Image,size_t ImageSize)
{
    static const uint8_t Magic[8]={'M','S','W','I','M',0,0,0};
    return Image&&ImageSize>=WIM_HEADER_MIN_SIZE&&memcmp(Image,Magic,8)==0;
}

RC95LDR_STATUS Rc95LdrRamDiskOpen(void *Image,size_t ImageSize,
    const RC95LDR_RAMDISK_OPTIONS *Options,RC95LDR_RAMDISK *R)
{
    RC95LDR_RAMDISK_OPTIONS O;
    RC95LDR_RAMDISK_KIND Kind;
    uint8_t *Payload=(uint8_t *)Image;
    size_t PayloadSize=ImageSize,BlockBytes;
    RC95LDR_STATUS S;
    int FromSdi=0;
    if(!R)return Rc95LdrInvalidParameter;
    memset(R,0,sizeof(*R));
    if(!Image||!ImageSize)return Rc95LdrInvalidParameter;
    memset(&O,0,sizeof(O));
    if(Options)O=*Options;
    if(!O.BlockSize)O.BlockSize=RAMDISK_DEFAULT_BLOCK;
    Kind=O.Kind;
    if(Kind==Rc95LdrRamDiskAuto){
        if(Rc95LdrSdiHasSignature(Image,ImageSize))Kind=Rc95LdrRamDiskSdi;
        else if(Rc95LdrRamDiskLooksLikeWim(Image,ImageSize))Kind=Rc95LdrRamDiskWim;
        else Kind=Rc95LdrRamDiskRaw;
    }
    if(Kind==Rc95LdrRamDiskSdi){
        RC95LDR_SDI_IMAGE_INFO Info;
        S=Rc95LdrSdiParse(Image,ImageSize,O.MaximumSdiSize,&Info);
        if(S!=Rc95LdrSuccess)return S;
        if(Info.RamdiskOffset>(uint64_t)ImageSize||
           Info.RamdiskSize>(uint64_t)ImageSize-Info.RamdiskOffset||
           Info.RamdiskSize>(uint64_t)SIZE_MAX)
            return Rc95LdrCorruptData;
        Payload=(uint8_t *)Image+(size_t)Info.RamdiskOffset;
        PayloadSize=(size_t)Info.RamdiskSize;
        R->Sdi=Info;FromSdi=1;
        if(Info.RamdiskKind==Rc95LdrSdiRamdiskWim){
            if(!Rc95LdrRamDiskLooksLikeWim(Payload,PayloadSize))
                return Rc95LdrInvalidImage; /* WIM blob must hold a WIM */
            Kind=Rc95LdrRamDiskWim;
        }
    }else if(Kind==Rc95LdrRamDiskWim){
        if(!Rc95LdrRamDiskLooksLikeWim(Image,ImageSize))return Rc95LdrInvalidImage;
    }else if(Kind!=Rc95LdrRamDiskRaw){
        return Rc95LdrInvalidParameter;
    }
    if(Kind==Rc95LdrRamDiskWim&&O.Writable)return Rc95LdrUnsupported;
    /* The device covers whole blocks; a WIM keeps its exact byte length for
     * parsing and merely exposes the block-aligned prefix to the device. */
    BlockBytes=PayloadSize-(PayloadSize%O.BlockSize);
    if(!BlockBytes)return Rc95LdrInvalidParameter;
    if(Kind!=Rc95LdrRamDiskWim&&BlockBytes!=PayloadSize)
        return Rc95LdrInvalidParameter; /* raw/SDI disks must be block exact */
    S=Rc95LdrInitializeRamDisk(Payload,BlockBytes,O.BlockSize,
        O.Writable?1:0,&R->Block,&R->Device);
    if(S!=Rc95LdrSuccess){memset(R,0,sizeof(*R));return S;}
    R->Kind=Kind;R->FromSdi=FromSdi?1u:0u;
    R->Payload=Payload;R->PayloadSize=PayloadSize;
    R->Options=O;R->Opened=1u;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS RamDiskEnsureWimOpen(RC95LDR_RAMDISK *R,WIM_HEADER_INFO *H)
{
    WIM_HEADER_INFO Local;
    RC95LDR_STATUS S;
    if(!R||!R->Opened||R->Kind!=Rc95LdrRamDiskWim)return Rc95LdrInvalidParameter;
    if(!R->Options.Allocator)return Rc95LdrInvalidParameter;
    if(R->WimOpen){
        if(H&&!R->Wim.Reader)return Rc95LdrInvalidParameter;
        if(H)*H=R->Wim.Reader->Header;
        return Rc95LdrSuccess;
    }
    S=Rc95LdrWimOpenMemory(&R->Wim,R->Payload,R->PayloadSize,
        R->Options.MaximumResourceSize,R->Options.MaximumFileSize,
        R->Options.Allocator,H?H:&Local);
    if(S==Rc95LdrSuccess)R->WimOpen=1u;
    return S;
}

RC95LDR_STATUS Rc95LdrRamDiskWimInfo(RC95LDR_RAMDISK *R,WIM_HEADER_INFO *Header,
    size_t *ImageCount)
{
    WIM_HEADER_INFO H;
    RC95LDR_STATUS S=RamDiskEnsureWimOpen(R,&H);
    if(S!=Rc95LdrSuccess)return S;
    if(Header)*Header=H;
    if(ImageCount)*ImageCount=H.ImageCount;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS RamDiskRemount(RC95LDR_RAMDISK *R)
{
    /* Rc95LdrWimUnmount tears the whole context down; reopen cleanly. */
    if(R->WimOpen||R->WimMounted)Rc95LdrWimUnmount(&R->Wim);
    R->WimOpen=0;R->WimMounted=0;
    return RamDiskEnsureWimOpen(R,NULL);
}

RC95LDR_STATUS Rc95LdrRamDiskMountWim(RC95LDR_RAMDISK *R,size_t Index,
    RC95LDR_VOLUME *Volume,WIM_IMAGE_INFO *Info)
{
    WIM_HEADER_INFO H;
    RC95LDR_STATUS S;
    if(!R||!Volume)return Rc95LdrInvalidParameter;
    S=RamDiskRemount(R);
    if(S!=Rc95LdrSuccess)return S;
    S=RamDiskEnsureWimOpen(R,&H);
    if(S!=Rc95LdrSuccess)return S;
    if(Index==RC95LDR_RAMDISK_BOOT_IMAGE)Index=H.BootIndex?(size_t)H.BootIndex-1u:0u;
    if(Index>=H.ImageCount){Rc95LdrWimUnmount(&R->Wim);R->WimOpen=0;return Rc95LdrNotFound;}
    S=Rc95LdrWimSelectImage(&R->Wim,Index,Volume,Info);
    if(S!=Rc95LdrSuccess){Rc95LdrWimUnmount(&R->Wim);R->WimOpen=0;return S;}
    R->WimMounted=1u;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrRamDiskMountWimByName(RC95LDR_RAMDISK *R,
    const char *Name,RC95LDR_VOLUME *Volume,WIM_IMAGE_INFO *Info)
{
    size_t Index=0;
    RC95LDR_STATUS S;
    if(!R||!Name||!Volume)return Rc95LdrInvalidParameter;
    S=RamDiskRemount(R);
    if(S!=Rc95LdrSuccess)return S;
    S=Rc95LdrWimFindImageByName(&R->Wim,Name,&Index);
    if(S!=Rc95LdrSuccess){Rc95LdrWimUnmount(&R->Wim);R->WimOpen=0;return S;}
    return Rc95LdrRamDiskMountWim(R,Index,Volume,Info);
}

void Rc95LdrRamDiskClose(RC95LDR_RAMDISK *R)
{
    if(!R)return;
    if(R->WimOpen||R->WimMounted)Rc95LdrWimUnmount(&R->Wim);
    memset(R,0,sizeof(*R));
}
