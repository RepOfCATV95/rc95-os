/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Portable PE image mapping and boot compatibility validation
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldrpe.h"
#include <reactos/rc95ldr/bootcontract.h>
#include <reactos/rc95ldr/loaderblock.h>
#include <string.h>

#define PE_DOS_MAGIC 0x5a4du
#define PE_NT_MAGIC 0x00004550u
#define PE_OPT32_MAGIC 0x010bu
#define PE_OPT64_MAGIC 0x020bu
#define PE_FILE_RELOCS_STRIPPED 0x0001u
#define PE_DLL_DYNAMIC_BASE 0x0040u
#define PE_SCN_EXECUTE 0x20000000u
#define PE_DIRECTORY_RESOURCE 2u
#define PE_REL_ABSOLUTE 0u
#define PE_REL_HIGHLOW 3u
#define PE_REL_DIR64 10u
#define PE_IMPORT_ORDINAL32 0x80000000u
#define PE_IMPORT_ORDINAL64 0x8000000000000000ull
#define PE_IMAGE_EXECUTABLE 0
#define PE_IMAGE_RESOURCE 1
#define PE_IMAGE_LIBRARY 2

static int AddU32(uint32_t a, uint32_t b, uint32_t *r)
{
    if (b > UINT32_MAX - a) return 0;
    *r = a + b; return 1;
}
static int IsPowerOfTwo(uint32_t v) { return v && !(v & (v - 1)); }
static int RangesOverlap32(uint32_t First, uint32_t FirstLength,
                            uint32_t Second, uint32_t SecondLength)
{
    uint32_t FirstEnd, SecondEnd;
    if (!AddU32(First, FirstLength, &FirstEnd) ||
        !AddU32(Second, SecondLength, &SecondEnd))
        return -1;
    return First < SecondEnd && Second < FirstEnd;
}
static int Range32(uint32_t total, uint32_t off, uint32_t len)
{
    return off <= total && len <= total - off;
}
static RC95LDR_STATUS
PeValidateInternal(const void *FileData, size_t FileSize,
                   uint16_t ExpectedMachine, RC95LDR_PE_INFO *Info,
                   int ImageKind)
{
    const uint8_t *f=(const uint8_t *)FileData, *o, *s;
    uint32_t nt, optSize, sectionTable;
    size_t tableBytes;
    uint16_t sections, machine, magic, i;
    uint32_t entry, imageSize, headers, secAlign, fileAlign, dirs, dirOffset, headerPageEnd;
    uint64_t imageBase;
    int entryExecutable=0, hasExecutable=0;
    if (!f || !Info || FileSize < 64 || FileSize > UINT32_MAX)
        return Rc95LdrInvalidParameter;
    if (Rc95LdrReadU16(f)!=PE_DOS_MAGIC) return Rc95LdrInvalidImage;
    nt=Rc95LdrReadU32(f+0x3c);
    if (!Range32((uint32_t)FileSize,nt,24) ||
        Rc95LdrReadU32(f+nt)!=PE_NT_MAGIC) return Rc95LdrInvalidImage;
    machine=Rc95LdrReadU16(f+nt+4);
    sections=Rc95LdrReadU16(f+nt+6);
    optSize=Rc95LdrReadU16(f+nt+20);
    if (!sections || sections>RC95LDR_PE_MAX_SECTIONS ||
        (ExpectedMachine && machine!=ExpectedMachine))
        return Rc95LdrUnsupported;
    if (!Range32((uint32_t)FileSize,nt+24,optSize))
        return Rc95LdrInvalidImage;
    o=f+nt+24; magic=Rc95LdrReadU16(o);
    if (magic==PE_OPT32_MAGIC) {
        if (optSize<96) return Rc95LdrInvalidImage;
        imageBase=Rc95LdrReadU32(o+28); dirs=Rc95LdrReadU32(o+92); dirOffset=96;
    } else if (magic==PE_OPT64_MAGIC) {
        if (optSize<112) return Rc95LdrInvalidImage;
        imageBase=Rc95LdrReadU64(o+24); dirs=Rc95LdrReadU32(o+108); dirOffset=112;
    } else return Rc95LdrInvalidImage;
    if ((machine==RC95LDR_PE_MACHINE_I386 && magic!=PE_OPT32_MAGIC) ||
        (machine==RC95LDR_PE_MACHINE_AMD64 && magic!=PE_OPT64_MAGIC) ||
        (machine!=RC95LDR_PE_MACHINE_I386 && machine!=RC95LDR_PE_MACHINE_AMD64))
        return Rc95LdrUnsupported;
    entry=Rc95LdrReadU32(o+16); secAlign=Rc95LdrReadU32(o+32);
    fileAlign=Rc95LdrReadU32(o+36); imageSize=Rc95LdrReadU32(o+56);
    headers=Rc95LdrReadU32(o+60);
    if (!IsPowerOfTwo(secAlign) || !IsPowerOfTwo(fileAlign) ||
        fileAlign>65536 || secAlign<fileAlign ||
        (secAlign<4096u && secAlign!=fileAlign) || !imageSize ||
        !headers || headers>imageSize || headers>FileSize ||
        !(Rc95LdrReadU16(f+nt+22)&0x0002u) || !imageBase || (imageBase&0xffffu) ||
        (headers%fileAlign)!=0 || (imageSize%secAlign)!=0 ||
        !AddU32(headers,0xfffu,&headerPageEnd))
        return Rc95LdrInvalidImage;
    headerPageEnd &= ~0xfffu;
    if (headerPageEnd > imageSize) return Rc95LdrInvalidImage;
    if (!AddU32(nt,24u,&sectionTable) || !AddU32(sectionTable,optSize,&sectionTable))
        return Rc95LdrInvalidImage;
    if (dirs > (optSize-dirOffset)/8u)
        return Rc95LdrInvalidImage;
    if (!Rc95LdrMultiplySize(sections,40,&tableBytes) ||
        tableBytes>UINT32_MAX || !Range32((uint32_t)FileSize,sectionTable,(uint32_t)tableBytes))
        return Rc95LdrInvalidImage;
    if (sectionTable>headers || tableBytes>headers-sectionTable)
        return Rc95LdrInvalidImage;
    for (i=0;i<sections;i++) {
        uint32_t va,vs,raw,rs,end,rounded,span,roundingAdd;
        s=f+sectionTable+(uint32_t)i*40;
        vs=Rc95LdrReadU32(s+8); va=Rc95LdrReadU32(s+12);
        rs=Rc95LdrReadU32(s+16); raw=Rc95LdrReadU32(s+20);
        if (rs && ((raw%fileAlign)!=0 || !Range32((uint32_t)FileSize,raw,rs)))
            return Rc95LdrInvalidImage;
        if (va%secAlign || (rs && raw<headers)) return Rc95LdrInvalidImage;
        if (rs && (raw%fileAlign)!=0) return Rc95LdrInvalidImage;
        if (vs || rs) {
            uint16_t j;
            span=vs>rs?vs:rs;
            if (!AddU32(va,span,&end) || end>imageSize) return Rc95LdrInvalidImage;
            for (j=0;j<i;j++) {
                const uint8_t *p=f+sectionTable+(uint32_t)j*40;
                uint32_t pva=Rc95LdrReadU32(p+12), pvs=Rc95LdrReadU32(p+8);
                uint32_t prs=Rc95LdrReadU32(p+16), pspan=pvs>prs?pvs:prs, pend;
                uint32_t praw=Rc95LdrReadU32(p+20);
                int RawOverlap;
                if (!AddU32(pva,pspan,&pend)) return Rc95LdrInvalidImage;
                if (span && pspan && va<pend && pva<end) return Rc95LdrInvalidImage;
                RawOverlap = (rs && prs)
                    ? RangesOverlap32(raw,rs,praw,prs) : 0;
                if (RawOverlap != 0) return Rc95LdrInvalidImage;
            }
            if (!AddU32(end,secAlign-1u,&roundingAdd))
                return Rc95LdrInvalidImage;
            rounded=roundingAdd&~(secAlign-1u);
            if (rounded<end || rounded>imageSize) return Rc95LdrInvalidImage;
            if (va<headers) return Rc95LdrInvalidImage;
            /* Hardware protections are page-granular. A byte-disjoint
               section may still share a 4-KiB page with headers or another
               section; reject that image instead of merging permissions. */
            {
                uint32_t pageStart=va&~0xfffu, pageEnd;
                uint32_t headerEnd, previous;
                if (!AddU32(end,0xfffu,&pageEnd)) return Rc95LdrInvalidImage;
                pageEnd &= ~0xfffu;
                if (pageEnd > imageSize) return Rc95LdrInvalidImage;
                if (!AddU32(headers,0xfffu,&headerEnd)) return Rc95LdrInvalidImage;
                headerEnd &= ~0xfffu;
                if (pageStart<headerEnd) return Rc95LdrInvalidImage;
                for (previous=0;previous<i;previous++) {
                    const uint8_t *p=f+sectionTable+previous*40u;
                    uint32_t pva=Rc95LdrReadU32(p+12);
                    uint32_t pspan=Rc95LdrReadU32(p+8);
                    uint32_t prs=Rc95LdrReadU32(p+16), pend, pstart, ppageEnd;
                    pspan=pspan>prs?pspan:prs;
                    if (!pspan) continue;
                    if (!AddU32(pva,pspan,&pend) ||
                        !AddU32(pend,0xfffu,&ppageEnd))
                        return Rc95LdrInvalidImage;
                    pstart=pva&~0xfffu; ppageEnd&=~0xfffu;
                    if (pageStart<ppageEnd && pstart<pageEnd)
                        return Rc95LdrInvalidImage;
                }
            }
        }
        if ((vs || rs) && (Rc95LdrReadU32(s+36)&PE_SCN_EXECUTE))
            hasExecutable=1;
        if (entry>=va && entry-va<(vs>rs?vs:rs) && (Rc95LdrReadU32(s+36)&PE_SCN_EXECUTE))
            entryExecutable=1;
    }
    if (ImageKind == PE_IMAGE_RESOURCE) {
        if (entry != 0) return Rc95LdrInvalidImage;
    } else if (ImageKind == PE_IMAGE_LIBRARY) {
        if (!(Rc95LdrReadU16(f+nt+22)&0x2000u) || !hasExecutable ||
            (entry && (entry>=imageSize || !entryExecutable)))
            return Rc95LdrInvalidImage;
    } else if (!entry || entry>=imageSize || !entryExecutable) {
        return Rc95LdrInvalidImage;
    }
    memset(Info,0,sizeof(*Info));
    Info->Format=magic==PE_OPT32_MAGIC?Rc95LdrPe32:Rc95LdrPe32Plus;
    Info->Machine=machine; Info->SectionCount=sections;
    Info->Characteristics=Rc95LdrReadU16(f+nt+22);
    Info->EntryPointRva=entry; Info->SizeOfImage=imageSize;
    Info->SizeOfHeaders=headers; Info->SectionAlignment=secAlign;
    Info->FileAlignment=fileAlign; Info->PreferredImageBase=imageBase;
    for (i=0;i<sections;i++) {
        const uint8_t *section=f+sectionTable+(uint32_t)i*40u;
        uint32_t virtualSize=Rc95LdrReadU32(section+8);
        uint32_t rawSize=Rc95LdrReadU32(section+16);
        Info->Sections[i].VirtualAddress=Rc95LdrReadU32(section+12);
        Info->Sections[i].VirtualSize=virtualSize;
        Info->Sections[i].MappedSize=virtualSize>rawSize?virtualSize:rawSize;
        Info->Sections[i].Characteristics=Rc95LdrReadU32(section+36);
    }
    if (dirs>PE_DIRECTORY_RESOURCE && optSize>=dirOffset+3*8) {
        Info->ResourceRva=Rc95LdrReadU32(o+dirOffset+PE_DIRECTORY_RESOURCE*8);
        Info->ResourceSize=Rc95LdrReadU32(o+dirOffset+PE_DIRECTORY_RESOURCE*8+4);
    }
    if (dirs>RC95LDR_PE_DIRECTORY_BASERELOC && optSize>=dirOffset+6*8) {
        Info->RelocationRva=Rc95LdrReadU32(o+dirOffset+5*8);
        Info->RelocationSize=Rc95LdrReadU32(o+dirOffset+5*8+4);
    }
    if (dirs>RC95LDR_PE_DIRECTORY_IMPORT && optSize>=dirOffset+2*8) {
        Info->ImportRva=Rc95LdrReadU32(o+dirOffset+8);
        Info->ImportSize=Rc95LdrReadU32(o+dirOffset+12);
    }
    if ((Info->RelocationRva==0)!=(Info->RelocationSize==0) ||
        (Info->ImportRva==0)!=(Info->ImportSize==0) ||
        (Info->ResourceRva==0)!=(Info->ResourceSize==0))
        return Rc95LdrInvalidImage;
    if (Info->RelocationSize &&
        (Info->RelocationRva>=imageSize || Info->RelocationSize>imageSize-Info->RelocationRva))
        return Rc95LdrInvalidImage;
    if (Info->ImportSize &&
        (Info->ImportRva>=imageSize || Info->ImportSize>imageSize-Info->ImportRva))
        return Rc95LdrInvalidImage;
    if (Info->ResourceSize &&
        (Info->ResourceRva>=imageSize || Info->ResourceSize>imageSize-Info->ResourceRva))
        return Rc95LdrInvalidImage;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrPeValidate(const void *FileData, size_t FileSize,
                  uint16_t ExpectedMachine, RC95LDR_PE_INFO *Info)
{
    return PeValidateInternal(FileData,FileSize,ExpectedMachine,Info,PE_IMAGE_EXECUTABLE);
}

RC95LDR_STATUS
Rc95LdrPeValidateResource(const void *FileData, size_t FileSize,
                          uint16_t ExpectedMachine, RC95LDR_PE_INFO *Info)
{
    RC95LDR_STATUS Status = PeValidateInternal(
        FileData,FileSize,ExpectedMachine,Info,PE_IMAGE_RESOURCE);
    if (Status != Rc95LdrSuccess) return Status;
    if (!(Info->Characteristics & 0x2000u) ||
        Info->EntryPointRva != 0 || Info->ImportRva != 0 ||
        Info->ImportSize != 0 || !Info->ResourceRva || !Info->ResourceSize)
        return Rc95LdrInvalidImage;
    return Rc95LdrSuccess;
}


static int ImageString(const uint8_t *Image, uint32_t ImageSize,
                       uint32_t Rva, const char **String)
{
    uint32_t i;
    if (!Image || !String || Rva >= ImageSize) return 0;
    for (i=Rva; i<ImageSize; ++i) {
        uint8_t ch=Image[i];
        if (ch==0) {
            if (i==Rva) return 0;
            *String=(const char *)(Image+Rva);
            return 1;
        }
        if (ch<0x20u || ch>0x7eu) return 0;
    }
    return 0;
}

static RC95LDR_STATUS
ResolveImageImports(uint8_t *Image, uint32_t ImageSize,
                    const RC95LDR_PE_INFO *Info,
                    RC95LDR_PE_IMPORT_RESOLVER Resolver, void *Context, int ValidateOnly)
{
    uint32_t cursor, end, descriptorCount=0;
    uint32_t pointerSize=Info->Format==Rc95LdrPe32Plus?8u:4u;
    if (!Info->ImportSize) return Rc95LdrSuccess;
    if (!Resolver && !ValidateOnly) return Rc95LdrUnsupported;
    if (!Range32(ImageSize,Info->ImportRva,Info->ImportSize) ||
        Info->ImportSize<20u) return Rc95LdrInvalidImage;
    cursor=Info->ImportRva;
    end=cursor+Info->ImportSize;
    for (;;) {
        uint32_t original, nameRva, first, thunkRva, iatRva;
        const char *module;
        if (!Range32(end,cursor,20u)) return Rc95LdrInvalidImage;
        original=Rc95LdrReadU32(Image+cursor);
        nameRva=Rc95LdrReadU32(Image+cursor+12);
        first=Rc95LdrReadU32(Image+cursor+16);
        if (!original && !Rc95LdrReadU32(Image+cursor+4) &&
            !Rc95LdrReadU32(Image+cursor+8) && !nameRva && !first)
            return Rc95LdrSuccess;
        if (!nameRva || !first || ++descriptorCount>Info->ImportSize/20u ||
            !ImageString(Image,ImageSize,nameRva,&module))
            return Rc95LdrInvalidImage;
        thunkRva=original?original:first;
        iatRva=first;
        for (;;) {
            uint64_t thunk, resolved=0;
            const char *symbol=NULL;
            uint16_t ordinal=0;
            int byOrdinal;
            if (!Range32(ImageSize,thunkRva,pointerSize) ||
                !Range32(ImageSize,iatRva,pointerSize))
                return Rc95LdrInvalidImage;
            thunk=pointerSize==8u?Rc95LdrReadU64(Image+thunkRva):
                                  Rc95LdrReadU32(Image+thunkRva);
            if (!thunk) break;
            byOrdinal=pointerSize==8u?
                ((thunk&PE_IMPORT_ORDINAL64)!=0):
                ((thunk&PE_IMPORT_ORDINAL32)!=0);
            if (byOrdinal) {
                uint64_t mask=pointerSize==8u?PE_IMPORT_ORDINAL64:PE_IMPORT_ORDINAL32;
                ordinal=(uint16_t)(thunk&0xffffu);
                if ((thunk&~(mask|0xffffu))!=0) return Rc95LdrInvalidImage;
            } else {
                if (thunk>UINT32_MAX || !Range32(ImageSize,(uint32_t)thunk,3u) ||
                    !ImageString(Image,ImageSize,(uint32_t)thunk+2u,&symbol))
                    return Rc95LdrInvalidImage;
            }
            if (Resolver) {
                RC95LDR_STATUS status=Resolver(Context,module,symbol,ordinal,
                                                byOrdinal,&resolved);
                if (status!=Rc95LdrSuccess) return status;
                /* Mode 1 is discovery; mode 2 resolves without IAT writes. */
                if (ValidateOnly != 1 && (!resolved ||
                    (pointerSize == 4u && resolved > UINT32_MAX)))
                    return Rc95LdrOutOfBounds;
                if (!ValidateOnly) {
                    if (pointerSize==8u) {
                        unsigned k;
                        for(k=0;k<8u;k++) Image[iatRva+k]=(uint8_t)(resolved>>(k*8u));
                    } else {
                        uint32_t value=(uint32_t)resolved;
                        Image[iatRva]=(uint8_t)value;
                        Image[iatRva+1]=(uint8_t)(value>>8);
                        Image[iatRva+2]=(uint8_t)(value>>16);
                        Image[iatRva+3]=(uint8_t)(value>>24);
                    }
                }
            }
            if (thunkRva>UINT32_MAX-pointerSize ||
                iatRva>UINT32_MAX-pointerSize)
                return Rc95LdrInvalidImage;
            thunkRva+=pointerSize;
            iatRva+=pointerSize;
        }
        /* Advance to the next IMAGE_IMPORT_DESCRIPTOR. Without this, the
           same descriptor is resolved repeatedly until the bounds guard fires. */
        cursor+=20u;
    }
}

static RC95LDR_STATUS
PeMapExInternal(const void *FileData, size_t FileSize, const RC95LDR_PE_INFO *Info,
                void *ImageBuffer, size_t ImageBufferSize, uint64_t DestinationBase,
                RC95LDR_PE_IMPORT_RESOLVER Resolver, void *ResolverContext,
                int ImageKind, int DeferImports)
{
    const uint8_t *f=(const uint8_t *)FileData;
    uint8_t *image=(uint8_t *)ImageBuffer;
    RC95LDR_PE_INFO Verified;
    const RC95LDR_PE_INFO *PeInfo;
    uint32_t nt, optSize, sectionTable;
    uint16_t i;
    uint64_t delta;
    if (!f || !Info || !image || FileSize<64 || FileSize>UINT32_MAX)
        return Rc95LdrInvalidParameter;
    if (PeValidateInternal(FileData,FileSize,Info->Machine,&Verified,
                           ImageKind)!=Rc95LdrSuccess)
        return Rc95LdrInvalidImage;
    if (ImageKind == PE_IMAGE_RESOURCE &&
        (!(Verified.Characteristics & 0x2000u) ||
         Verified.EntryPointRva != 0 || Verified.ImportRva != 0 ||
         Verified.ImportSize != 0 || !Verified.ResourceRva ||
         !Verified.ResourceSize))
        return Rc95LdrInvalidImage;
    PeInfo=&Verified;
    if (ImageBufferSize<PeInfo->SizeOfImage) return Rc95LdrBufferTooSmall;
    if (DestinationBase>UINT64_MAX-PeInfo->SizeOfImage ||
        (DestinationBase&(PeInfo->SectionAlignment-1u))!=0)
        return Rc95LdrOutOfBounds;
    /* PE32 images must fit below 4 GiB even when no relocation records
       are needed (a library consisting entirely of relative code). */
    if (PeInfo->Format==Rc95LdrPe32 &&
        (DestinationBase>UINT32_MAX ||
         PeInfo->SizeOfImage-1u>UINT32_MAX-DestinationBase))
        return Rc95LdrOutOfBounds;
    nt=Rc95LdrReadU32(f+0x3c);
    if (!Range32((uint32_t)FileSize,nt,24)) return Rc95LdrInvalidImage;
    optSize=Rc95LdrReadU16(f+nt+20);
    if (!AddU32(nt,24u,&sectionTable) || !AddU32(sectionTable,optSize,&sectionTable))
        return Rc95LdrInvalidImage;
    if (!Range32((uint32_t)FileSize,sectionTable,(uint32_t)PeInfo->SectionCount*40))
        return Rc95LdrInvalidImage;
    memset(image,0,PeInfo->SizeOfImage);
    memcpy(image,f,PeInfo->SizeOfHeaders);
    for (i=0;i<PeInfo->SectionCount;i++) {
        const uint8_t *s=f+sectionTable+(uint32_t)i*40;
        uint32_t va=Rc95LdrReadU32(s+12), raw=Rc95LdrReadU32(s+20);
        uint32_t rs=Rc95LdrReadU32(s+16);
        if (!Range32(PeInfo->SizeOfImage,va,rs) ||
            !Range32((uint32_t)FileSize,raw,rs)) return Rc95LdrInvalidImage;
        if (rs) memcpy(image+va,f+raw,rs);
    }
    if (DestinationBase!=PeInfo->PreferredImageBase) {
    if (!PeInfo->RelocationRva || !PeInfo->RelocationSize) {
        /* A resource-only image contains no executable code, imports, or
           absolute data pointers; its resource directory is RVA-relative.
           AMD64 dynamic-base images can also have no absolute fixups (e.g.
           RIP-relative MSVC support DLLs). IA-32 entryless link
           libraries can likewise contain no absolute addresses (e.g.
           GCC's WMI stubs). Require an explicit dynamic-base linker
           contract; never assume that an arbitrary fixed PE32 is PIC.
           Fixed or stripped images still cannot move. */
        if (ImageKind != PE_IMAGE_RESOURCE &&
            ((PeInfo->Machine != RC95LDR_PE_MACHINE_AMD64 &&
              !(PeInfo->Machine == RC95LDR_PE_MACHINE_I386 &&
                ImageKind == PE_IMAGE_LIBRARY && !PeInfo->EntryPointRva)) ||
             (PeInfo->Characteristics & PE_FILE_RELOCS_STRIPPED) ||
             !(Rc95LdrReadU16(f+nt+24+70)&PE_DLL_DYNAMIC_BASE)))
            return Rc95LdrInvalidImage;
    } else {
    /* PE HIGHLOW and DIR64 relocations add the base difference modulo
       the relocation width. A high canonical AMD64 image base can be
       more than INT64_MAX away from its loader mapping. */
    delta=DestinationBase-PeInfo->PreferredImageBase;
    if (PeInfo->Format==Rc95LdrPe32 &&
        (DestinationBase>UINT32_MAX || PeInfo->PreferredImageBase>UINT32_MAX))
        return Rc95LdrOutOfBounds;
    {
        uint32_t cursor=PeInfo->RelocationRva, end=cursor+PeInfo->RelocationSize;
        while (cursor<end) {
            uint32_t page, blockSize, j;
            if (!Range32(PeInfo->SizeOfImage,cursor,8)) return Rc95LdrInvalidImage;
            page=Rc95LdrReadU32(image+cursor);
            if ((page&0xfffu)!=0 || page>=PeInfo->SizeOfImage)
                return Rc95LdrInvalidImage;
            blockSize=Rc95LdrReadU32(image+cursor+4);
            if (blockSize<8 || (blockSize&1) || blockSize>end-cursor)
                return Rc95LdrInvalidImage;
            for (j=8;j<blockSize;j+=2) {
                uint16_t item=Rc95LdrReadU16(image+cursor+j);
                uint16_t type=item>>12, off=item&0xfff;
                uint32_t target;
                if (type==PE_REL_ABSOLUTE) continue;
                if (!AddU32(page,off,&target)) return Rc95LdrInvalidImage;
                if (PeInfo->Format==Rc95LdrPe32 && type==PE_REL_HIGHLOW) {
                    uint32_t v;
                    if (!Range32(PeInfo->SizeOfImage,target,4)) return Rc95LdrInvalidImage;
                    v=Rc95LdrReadU32(image+target)+(uint32_t)delta;
                    image[target]=(uint8_t)v; image[target+1]=(uint8_t)(v>>8);
                    image[target+2]=(uint8_t)(v>>16); image[target+3]=(uint8_t)(v>>24);
                } else if (PeInfo->Format==Rc95LdrPe32Plus && type==PE_REL_DIR64) {
                    uint64_t v;
                    if (!Range32(PeInfo->SizeOfImage,target,8)) return Rc95LdrInvalidImage;
                    v=Rc95LdrReadU64(image+target)+(uint64_t)delta;
                    { unsigned k; for(k=0;k<8;k++) image[target+k]=(uint8_t)(v>>(k*8)); }
                } else return Rc95LdrUnsupported;
            }
            cursor+=blockSize;
        }
        if (cursor!=end) return Rc95LdrInvalidImage;
    }
    }
    }
    return ResolveImageImports(image,PeInfo->SizeOfImage,PeInfo,Resolver,
                               ResolverContext,DeferImports);
}

RC95LDR_STATUS
Rc95LdrPeMapEx(const void *FileData, size_t FileSize, const RC95LDR_PE_INFO *Info,
               void *ImageBuffer, size_t ImageBufferSize, uint64_t DestinationBase,
               RC95LDR_PE_IMPORT_RESOLVER Resolver, void *ResolverContext)
{
    return PeMapExInternal(FileData,FileSize,Info,ImageBuffer,ImageBufferSize,
                           DestinationBase,Resolver,ResolverContext,PE_IMAGE_EXECUTABLE,0);
}

RC95LDR_STATUS
Rc95LdrPeMapResource(const void *FileData, size_t FileSize,
                     const RC95LDR_PE_INFO *Info, void *ImageBuffer,
                     size_t ImageBufferSize, uint64_t DestinationBase)
{
    return PeMapExInternal(FileData,FileSize,Info,ImageBuffer,ImageBufferSize,
                           DestinationBase,NULL,NULL,PE_IMAGE_RESOURCE,0);
}

RC95LDR_STATUS
Rc95LdrPeMap(const void *FileData, size_t FileSize, const RC95LDR_PE_INFO *Info,
             void *ImageBuffer, size_t ImageBufferSize, uint64_t DestinationBase)
{
    return Rc95LdrPeMapEx(FileData,FileSize,Info,ImageBuffer,ImageBufferSize,
                          DestinationBase,NULL,NULL);
}

/*
 * The image has already been range-validated, copied and relocated. Read
 * its RVA-based directory from the mapped headers (not raw file offsets).
 * All consumers must discard the image on any later binding failure.
 */
static RC95LDR_STATUS
MappedDirectory(const uint8_t *Image, size_t Size, uint32_t Index,
                RC95LDR_PE_FORMAT *Format, uint32_t *Rva, uint32_t *Bytes)
{
    uint32_t Nt, Opt, OptSize, DirOffset, Count, ImageSize, Headers;
    uint16_t Machine, Magic;
    if (!Image || Size < 64u || Size > UINT32_MAX ||
        Rc95LdrReadU16(Image) != PE_DOS_MAGIC)
        return Rc95LdrInvalidImage;
    Nt = Rc95LdrReadU32(Image + 0x3c);
    if (!Range32((uint32_t)Size,Nt,24u) ||
        Rc95LdrReadU32(Image + Nt) != PE_NT_MAGIC)
        return Rc95LdrInvalidImage;
    Machine = Rc95LdrReadU16(Image + Nt + 4);
    OptSize = Rc95LdrReadU16(Image + Nt + 20);
    Opt = Nt + 24u;
    if (OptSize < 96u || !Range32((uint32_t)Size,Opt,OptSize))
        return Rc95LdrInvalidImage;
    Magic = Rc95LdrReadU16(Image + Opt);
    if (Machine == RC95LDR_PE_MACHINE_AMD64 && Magic == PE_OPT64_MAGIC) {
        *Format = Rc95LdrPe32Plus;
        DirOffset = 112u;
    } else if (Machine == RC95LDR_PE_MACHINE_I386 && Magic == PE_OPT32_MAGIC) {
        *Format = Rc95LdrPe32;
        DirOffset = 96u;
    } else return Rc95LdrInvalidImage;
    if (OptSize < DirOffset) return Rc95LdrInvalidImage;
    ImageSize = Rc95LdrReadU32(Image + Opt + 56);
    Headers = Rc95LdrReadU32(Image + Opt + 60);
    Count = Rc95LdrReadU32(Image + Opt + DirOffset - 4u);
    if (ImageSize != Size || Headers > ImageSize ||
        !Range32(Headers,Opt,OptSize) ||
        Count > (OptSize - DirOffset) / 8u)
        return Rc95LdrInvalidImage;
    *Rva = *Bytes = 0;
    if (Index >= Count) return Rc95LdrSuccess;
    *Rva = Rc95LdrReadU32(Image + Opt + DirOffset + Index * 8u);
    *Bytes = Rc95LdrReadU32(Image + Opt + DirOffset + Index * 8u + 4u);
    if ((*Rva == 0) != (*Bytes == 0) ||
        !Range32(ImageSize,*Rva,*Bytes))
        return Rc95LdrInvalidImage;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrPeMapDeferredLibraryImports(const void *FileData,size_t FileSize,
    const RC95LDR_PE_INFO *Info,void *Image,size_t ImageBufferSize,
    uint64_t DestinationBase)
{
    return PeMapExInternal(FileData,FileSize,Info,Image,ImageBufferSize,
                           DestinationBase,NULL,NULL,PE_IMAGE_LIBRARY,1);
}

RC95LDR_STATUS
Rc95LdrPeMapDeferredImports(const void *FileData, size_t FileSize,
    const RC95LDR_PE_INFO *Info, void *Image, size_t ImageBufferSize,
    uint64_t DestinationBase)
{
    return PeMapExInternal(FileData,FileSize,Info,Image,ImageBufferSize,
                           DestinationBase,NULL,NULL,PE_IMAGE_EXECUTABLE,1);
}

RC95LDR_STATUS
Rc95LdrPeResolveMappedImports(void *Image, size_t ImageSize,
    RC95LDR_PE_IMPORT_RESOLVER Resolver, void *Context)
{
    RC95LDR_PE_INFO Info;
    RC95LDR_STATUS Status;
    memset(&Info,0,sizeof(Info));
    Status = MappedDirectory(Image,ImageSize,RC95LDR_PE_DIRECTORY_IMPORT,
                             &Info.Format,&Info.ImportRva,&Info.ImportSize);
    if (Status != Rc95LdrSuccess) return Status;
    return ResolveImageImports(Image,(uint32_t)ImageSize,&Info,Resolver,Context,0);
}

RC95LDR_STATUS
Rc95LdrPeVisitMappedImports(void *Image, size_t ImageSize,
    RC95LDR_PE_IMPORT_RESOLVER Visitor, void *Context)
{
    RC95LDR_PE_INFO Info;
    RC95LDR_STATUS Status;
    if (!Visitor) return Rc95LdrInvalidParameter;
    memset(&Info,0,sizeof(Info));
    Status=MappedDirectory(Image,ImageSize,RC95LDR_PE_DIRECTORY_IMPORT,
        &Info.Format,&Info.ImportRva,&Info.ImportSize);
    if (Status!=Rc95LdrSuccess) return Status;
    return ResolveImageImports(Image,(uint32_t)ImageSize,&Info,Visitor,Context,1);
}

RC95LDR_STATUS
Rc95LdrPePreflightMappedImports(void *Image, size_t ImageSize,
    RC95LDR_PE_IMPORT_RESOLVER Resolver, void *Context)
{
    RC95LDR_PE_INFO Info;
    RC95LDR_STATUS Status;
    if (!Resolver) return Rc95LdrInvalidParameter;
    memset(&Info, 0, sizeof(Info));
    Status = MappedDirectory(Image, ImageSize, RC95LDR_PE_DIRECTORY_IMPORT,
        &Info.Format, &Info.ImportRva, &Info.ImportSize);
    if (Status != Rc95LdrSuccess) return Status;
    return ResolveImageImports(Image, (uint32_t)ImageSize, &Info, Resolver, Context, 2);
}

/* IMAGE_SUBSYSTEM_NATIVE and the COFF machine are public PE fields.
 * Subsystem version is a compatibility floor, not a driver ABI proof. */
RC95LDR_STATUS
Rc95LdrPeCheckMappedNativeImage(const void *Image, size_t Size,
    uint16_t Machine, uint32_t ProductNtddi)
{
    const uint8_t *Data = Image;
    RC95LDR_PE_FORMAT Format;
    uint32_t Rva, Bytes, Nt, Opt, Version;
    RC95LDR_STATUS Status = MappedDirectory(Data, Size, 0, &Format, &Rva, &Bytes);
    if (Status != Rc95LdrSuccess) return Status;
    Nt = Rc95LdrReadU32(Data + 0x3c);
    Opt = Nt + 24u;
    if (Rc95LdrReadU16(Data + Nt + 4u) != Machine ||
        Rc95LdrReadU16(Data + Opt + 68u) != 1u)
        return Rc95LdrInvalidImage;
    Version = ((uint32_t)Rc95LdrReadU16(Data + Opt + 48u) << 16) |
        Rc95LdrReadU16(Data + Opt + 50u);
    /* NTDDI encodes major/minor as bytes rather than PE's USHORTs. */
    if (ProductNtddi && Version > (((ProductNtddi >> 24) << 16) |
                                    ((ProductNtddi >> 16) & 0xffu)))
        return Rc95LdrUnsupported;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrPeFindMappedExportEx(const void *Image, size_t ImageSize,
    uint64_t VirtualBase, const char *Name, uint16_t Ordinal, int ByOrdinal,
    uint64_t *Address, const char **Forwarder)
{
    const uint8_t *Data = Image;
    RC95LDR_PE_FORMAT Format;
    RC95LDR_STATUS Status;
    uint32_t Rva, Bytes, Base, Functions, Names, FunctionTable, NameTable;
    uint32_t OrdinalTable, Index, I, Target;
    if (!Address || (!ByOrdinal && !Name) || !VirtualBase ||
        VirtualBase > UINT64_MAX - ImageSize)
        return Rc95LdrInvalidParameter;
    *Address = 0;
    if (Forwarder) *Forwarder = NULL;
    Status = MappedDirectory(Data,ImageSize,0u,&Format,&Rva,&Bytes);
    if (Status != Rc95LdrSuccess) return Status;
    if (!Bytes) return Rc95LdrNotFound;
    if (Bytes < 40u) return Rc95LdrInvalidImage;
    Base = Rc95LdrReadU32(Data + Rva + 16);
    Functions = Rc95LdrReadU32(Data + Rva + 20);
    Names = Rc95LdrReadU32(Data + Rva + 24);
    FunctionTable = Rc95LdrReadU32(Data + Rva + 28);
    NameTable = Rc95LdrReadU32(Data + Rva + 32);
    OrdinalTable = Rc95LdrReadU32(Data + Rva + 36);
    if (!Functions || !FunctionTable || Functions > ImageSize / 4u ||
        Names > ImageSize / 4u ||
        !Range32((uint32_t)ImageSize,FunctionTable,Functions * 4u) ||
        (Names && (!NameTable || !OrdinalTable)) ||
        !Range32((uint32_t)ImageSize,NameTable,Names * 4u) ||
        !Range32((uint32_t)ImageSize,OrdinalTable,Names * 2u))
        return Rc95LdrInvalidImage;
    if (ByOrdinal) {
        if (Ordinal < Base || (uint32_t)Ordinal - Base >= Functions)
            return Rc95LdrNotFound;
        Index = (uint32_t)Ordinal - Base;
    } else {
        Index = Functions;
        for (I = 0; I < Names; ++I) {
            const char *Export;
            uint32_t Candidate = Rc95LdrReadU16(Data + OrdinalTable + I * 2u);
            if (Candidate >= Functions ||
                !ImageString(Data,(uint32_t)ImageSize,
                             Rc95LdrReadU32(Data + NameTable + I * 4u),&Export))
                return Rc95LdrInvalidImage;
            if (!strcmp(Export,Name)) {
                if (Index != Functions) return Rc95LdrInvalidImage;
                Index = Candidate;
            }
        }
        if (Index == Functions) return Rc95LdrNotFound;
    }
    Target = Rc95LdrReadU32(Data + FunctionTable + Index * 4u);
    if (!Target) return Rc95LdrNotFound;
    if (Target >= ImageSize) return Rc95LdrInvalidImage;
    /* A forwarder is a string, not an executable/data export address. */
    if (Target >= Rva && Target - Rva < Bytes) {
        if (!Forwarder) return Rc95LdrUnsupported;
        if (!ImageString(Data,Rva+Bytes,Target,Forwarder))
            return Rc95LdrInvalidImage;
        return Rc95LdrSuccess;
    }
    *Address = VirtualBase + Target;
    if (Format == Rc95LdrPe32 && *Address > UINT32_MAX) {
        *Address = 0;
        return Rc95LdrOutOfBounds;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
PeCheckRc95Contract(const void *Image, const RC95LDR_PE_INFO *Info,
    uint64_t VirtualBase, uint32_t ExpectedProductNtddi, uint32_t ExpectedPagingMode,
    const char *ExportName, uint32_t Signature)
{
    const uint8_t *Record;
    const char *Forwarder = NULL;
    uint64_t Address, Offset;
    uint32_t I, Rva, Paging, Product;
    RC95LDR_STATUS Status;

    if (!Image || !Info || !Info->SectionCount ||
        Info->SectionCount > RC95LDR_PE_MAX_SECTIONS || !Info->SizeOfImage)
        return Rc95LdrInvalidParameter;
    if ((Info->Machine == RC95LDR_PE_MACHINE_I386 &&
         ExpectedPagingMode != RC95LDR_KERNEL_PAGING_I386 &&
         ExpectedPagingMode != RC95LDR_KERNEL_PAGING_PAE) ||
        (Info->Machine == RC95LDR_PE_MACHINE_AMD64 &&
         ExpectedPagingMode != RC95LDR_KERNEL_PAGING_AMD64) ||
        (Info->Machine != RC95LDR_PE_MACHINE_I386 &&
         Info->Machine != RC95LDR_PE_MACHINE_AMD64))
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrPeFindMappedExportEx(Image, Info->SizeOfImage, VirtualBase,
        ExportName, 0, 0, &Address, &Forwarder);
    if (Status != Rc95LdrSuccess) return Status;
    if (Forwarder || Address < VirtualBase) return Rc95LdrInvalidImage;
    Offset = Address - VirtualBase;
    if (Offset > UINT32_MAX || (Offset & 3u) ||
        !Range32(Info->SizeOfImage, (uint32_t)Offset, RC95LDR_KERNEL_CONTRACT_SIZE))
        return Rc95LdrInvalidImage;
    Rva = (uint32_t)Offset;
    /* Reject header/gap/code exports and records split across sections.
       The export is metadata, never a function or an import forwarder. */
    for (I = 0; I < Info->SectionCount; ++I) {
        const RC95LDR_PE_SECTION_INFO *Section = &Info->Sections[I];
        if (Rva >= Section->VirtualAddress &&
            Range32(Section->MappedSize, Rva - Section->VirtualAddress,
                    RC95LDR_KERNEL_CONTRACT_SIZE)) {
            if (!(Section->Characteristics & RC95LDR_PE_SCN_MEM_READ) ||
                (Section->Characteristics & RC95LDR_PE_SCN_MEM_EXECUTE))
                return Rc95LdrInvalidImage;
            break;
        }
    }
    if (I == Info->SectionCount) return Rc95LdrInvalidImage;
    Record = (const uint8_t *)Image + Rva;
    if (Rc95LdrReadU32(Record) != Signature ||
        Rc95LdrReadU32(Record + 4) != RC95LDR_KERNEL_CONTRACT_SIZE ||
        Rc95LdrReadU32(Record + 16) != Info->Machine)
        return Rc95LdrInvalidImage;
    Paging = Rc95LdrReadU32(Record + 20);
    Product = Rc95LdrReadU32(Record + 24);
    if (!Product ||
        (Info->Machine == RC95LDR_PE_MACHINE_I386 &&
         Paging != RC95LDR_KERNEL_PAGING_I386 && Paging != RC95LDR_KERNEL_PAGING_PAE) ||
        (Info->Machine == RC95LDR_PE_MACHINE_AMD64 && Paging != RC95LDR_KERNEL_PAGING_AMD64))
        return Rc95LdrInvalidImage;
    if (Rc95LdrReadU32(Record + 8) != RC95LDR_KERNEL_CONTRACT_VERSION ||
        Rc95LdrReadU32(Record + 12) != RC95LDR_RC95_LOADER_BLOCK_VERSION ||
        Rc95LdrReadU32(Record + 28) != RC95LDR_KERNEL_ABI_FOR_PRODUCT(Product) ||
        Paging != ExpectedPagingMode ||
        (ExpectedProductNtddi && Product != ExpectedProductNtddi))
        return Rc95LdrUnsupported;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrPeCheckRc95KernelContract(const void *Image, const RC95LDR_PE_INFO *Info,
    uint64_t VirtualBase, uint32_t ExpectedProductNtddi, uint32_t ExpectedPagingMode)
{
    return PeCheckRc95Contract(Image, Info, VirtualBase, ExpectedProductNtddi,
        ExpectedPagingMode, RC95LDR_KERNEL_CONTRACT_EXPORT,
        RC95LDR_KERNEL_CONTRACT_SIGNATURE);
}

/* Parse section metadata from the mapped headers, not caller-provided section
 * pointers. This also permits checking a platform-provided resident HAL. */
RC95LDR_STATUS
Rc95LdrPeCheckRc95HalContract(const void *Image, size_t ImageSize,
    uint64_t VirtualBase, uint16_t Machine, uint32_t ProductNtddi, uint32_t Paging)
{
    const uint8_t *Data = Image;
    RC95LDR_PE_INFO Info;
    RC95LDR_PE_FORMAT Format;
    uint32_t Nt, Opt, Sections, Headers, Rva, Bytes, I;
    RC95LDR_STATUS Status;

    Status = MappedDirectory(Data, ImageSize, 0u, &Format, &Rva, &Bytes);
    if (Status != Rc95LdrSuccess) return Status;
    Nt = Rc95LdrReadU32(Data + 0x3cu);
    Opt = Nt + 24u;
    if (Rc95LdrReadU16(Data + Nt + 4u) != Machine)
        return Rc95LdrInvalidImage;
    memset(&Info, 0, sizeof(Info));
    Info.Machine = Machine;
    Info.SizeOfImage = (uint32_t)ImageSize;
    Info.SectionCount = Rc95LdrReadU16(Data + Nt + 6u);
    Headers = Rc95LdrReadU32(Data + Opt + 60u);
    Sections = Opt + Rc95LdrReadU16(Data + Nt + 20u);
    if (!Info.SectionCount || Info.SectionCount > RC95LDR_PE_MAX_SECTIONS ||
        !Range32(Headers, Sections, (uint32_t)Info.SectionCount * 40u))
        return Rc95LdrInvalidImage;
    for (I = 0; I < Info.SectionCount; ++I) {
        const uint8_t *S = Data + Sections + I * 40u;
        RC95LDR_PE_SECTION_INFO *Out = &Info.Sections[I];
        uint32_t RawSize = Rc95LdrReadU32(S + 16u);
        uint32_t J;
        Out->VirtualSize = Rc95LdrReadU32(S + 8u);
        Out->VirtualAddress = Rc95LdrReadU32(S + 12u);
        Out->MappedSize = RawSize > Out->VirtualSize ? RawSize : Out->VirtualSize;
        Out->Characteristics = Rc95LdrReadU32(S + 36u);
        if (!Out->MappedSize) continue;
        if (Out->VirtualAddress < Headers ||
            !Range32(Info.SizeOfImage, Out->VirtualAddress, Out->MappedSize))
            return Rc95LdrInvalidImage;
        for (J = 0; J < I; ++J) {
            const RC95LDR_PE_SECTION_INFO *Prev = &Info.Sections[J];
            if (Prev->MappedSize &&
                Out->VirtualAddress < Prev->VirtualAddress + Prev->MappedSize &&
                Prev->VirtualAddress < Out->VirtualAddress + Out->MappedSize)
                return Rc95LdrInvalidImage;
        }
    }
    return PeCheckRc95Contract(Image, &Info, VirtualBase, ProductNtddi,
        Paging, RC95LDR_HAL_CONTRACT_EXPORT, RC95LDR_HAL_CONTRACT_SIGNATURE);
}

RC95LDR_STATUS
Rc95LdrPeFindMappedExport(const void *Image, size_t ImageSize,
    uint64_t VirtualBase, const char *Name, uint16_t Ordinal, int ByOrdinal,
    uint64_t *Address)
{
    return Rc95LdrPeFindMappedExportEx(Image, ImageSize, VirtualBase,
        Name, Ordinal, ByOrdinal, Address, NULL);
}

RC95LDR_STATUS
Rc95LdrPeValidateLibrary(const void *FileData, size_t FileSize,
    uint16_t Machine, RC95LDR_PE_INFO *Info)
{
    return PeValidateInternal(FileData,FileSize,Machine,Info,PE_IMAGE_LIBRARY);
}

RC95LDR_STATUS
Rc95LdrPeMapLibrary(const void *FileData, size_t FileSize,
    const RC95LDR_PE_INFO *Info, void *Image, size_t BufferSize,
    uint64_t Base, RC95LDR_PE_IMPORT_RESOLVER Resolver, void *Context)
{
    return PeMapExInternal(FileData,FileSize,Info,Image,BufferSize,Base,
                           Resolver,Context,PE_IMAGE_LIBRARY,0);
}

/* Determine whether a validated mapped image requires a specific library.
   Do not interpret untrusted import names as filesystem paths. */
RC95LDR_STATUS
Rc95LdrPeMappedImportsModule(const void *Image, size_t Size,
    const char *Name, int *Present)
{
    const uint8_t *Data = Image;
    RC95LDR_PE_FORMAT Format;
    RC95LDR_STATUS Status;
    uint32_t Rva, Bytes, End, At;
    if (!Name || !Name[0] || !Present) return Rc95LdrInvalidParameter;
    *Present = 0;
    Status = MappedDirectory(Data,Size,RC95LDR_PE_DIRECTORY_IMPORT,
                             &Format,&Rva,&Bytes);
    if (Status != Rc95LdrSuccess || !Bytes) return Status;
    End = Rva + Bytes;
    for (At = Rva; Range32(End,At,20u); At += 20u) {
        uint32_t NameRva = Rc95LdrReadU32(Data + At + 12);
        const char *Module, *A, *B;
        if (!NameRva && !Rc95LdrReadU32(Data+At) &&
            !Rc95LdrReadU32(Data+At+4) && !Rc95LdrReadU32(Data+At+8) &&
            !Rc95LdrReadU32(Data+At+16))
            return Rc95LdrSuccess;
        if (!NameRva || !ImageString(Data,(uint32_t)Size,NameRva,&Module))
            return Rc95LdrInvalidImage;
        for (A=Module,B=Name; *A && *B; ++A,++B) {
            unsigned char X=(unsigned char)*A,Y=(unsigned char)*B;
            if (X>='A' && X<='Z') X=(unsigned char)(X-'A'+'a');
            if (Y>='A' && Y<='Z') Y=(unsigned char)(Y-'A'+'a');
            if (X!=Y) break;
        }
        if (!*A && !*B) *Present = 1;
    }
    return Rc95LdrInvalidImage;
}

