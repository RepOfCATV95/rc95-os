/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Unified RAM disk tests: raw, SDI and WIM payloads
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * Unified RAM disk tests: raw, SDI (partition and WIM blob) and WIM payloads.
 * The WIM fixture is produced by libwim's own capture API from a scratch
 * directory, then read back through the production reader.
 */
#include "rc95ldr_ramdisk_wim.h"
#include <libwim/wim_capture.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"ramdisk/WIM test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)

static void *TestAllocate(void *C,size_t N){(void)C;return malloc(N);}
static void TestFree(void *C,void *P){(void)C;free(P);}
static RC95LDR_WIM_ALLOCATOR Alloc={NULL,TestAllocate,TestFree};

static void P32(uint8_t *P,uint32_t V){P[0]=(uint8_t)V;P[1]=(uint8_t)(V>>8);P[2]=(uint8_t)(V>>16);P[3]=(uint8_t)(V>>24);}
static void P64(uint8_t *P,uint64_t V){P32(P,(uint32_t)V);P32(P+4,(uint32_t)(V>>32));}

static int WriteFile(const char *Dir,const char *Rel,const void *Data,size_t N)
{
    char Path[512];FILE *F;
    snprintf(Path,sizeof(Path),"%s/%s",Dir,Rel);
    F=fopen(Path,"wb");if(!F)return 0;
    if(N&&fwrite(Data,1,N,F)!=N){fclose(F);return 0;}
    fclose(F);return 1;
}

static uint8_t *Slurp(const char *Path,size_t *N)
{
    FILE *F=fopen(Path,"rb");long L;uint8_t *B;
    if(!F)return NULL;
    fseek(F,0,SEEK_END);L=ftell(F);fseek(F,0,SEEK_SET);
    B=(uint8_t *)malloc((size_t)L);
    if(!B||fread(B,1,(size_t)L,F)!=(size_t)L){fclose(F);free(B);return NULL;}
    fclose(F);*N=(size_t)L;return B;
}

/* Builds a one-image WIM named "RC95-OS" with a small system tree. */
static uint8_t *BuildWim(size_t *Size,uint8_t *KernelOut,size_t KernelLen)
{
    char Tmp[]="/tmp/rc95wimXXXXXX",Out[600],Sub[600];
    WIM_CAPTURE_OPTIONS O;uint8_t *Bytes;
    if(!mkdtemp(Tmp))return NULL;
    snprintf(Sub,sizeof(Sub),"%s/src",Tmp);mkdir(Sub,0755);
    snprintf(Sub,sizeof(Sub),"%s/src/WINNT",Tmp);mkdir(Sub,0755);
    snprintf(Sub,sizeof(Sub),"%s/src/WINNT/System32",Tmp);mkdir(Sub,0755);
    snprintf(Sub,sizeof(Sub),"%s/src",Tmp);
    {size_t I;for(I=0;I<KernelLen;I++)KernelOut[I]=(uint8_t)(I*31u+7u);}
    if(!WriteFile(Sub,"WINNT/System32/ntoskrnl.exe",KernelOut,KernelLen))return NULL;
    if(!WriteFile(Sub,"WINNT/System32/hello.txt","hello ramdisk",13))return NULL;
    memset(&O,0,sizeof(O));O.StructureSize=sizeof(O);O.ImageName="RC95-OS";
    snprintf(Out,sizeof(Out),"%s/boot.wim",Tmp);
    if(WimCaptureDirectory(Sub,Out,&O)!=WIM_CAPTURE_OK)return NULL;
    Bytes=Slurp(Out,Size);
    return Bytes;
}

static int ReadVolFile(const RC95LDR_VOLUME *V,const char *Path,uint8_t *Out,size_t Cap,uint64_t *Size)
{
    void *H=NULL;uint64_t S=0;
    if(V->FileSystem->OpenRead(V->FileSystem->FileSystemContext,Path,&H,&S)!=Rc95LdrSuccess)return 0;
    if(S>Cap){V->FileSystem->Close(V->FileSystem->FileSystemContext,H);return 0;}
    if(S&&V->FileSystem->ReadAt(V->FileSystem->FileSystemContext,H,0,Out,(size_t)S)!=Rc95LdrSuccess){
        V->FileSystem->Close(V->FileSystem->FileSystemContext,H);return 0;}
    V->FileSystem->Close(V->FileSystem->FileSystemContext,H);*Size=S;return 1;
}

static uint8_t *WrapInSdi(const uint8_t *Payload,size_t N,uint32_t Type,size_t *Total)
{
    size_t Padded=(N+4095u)&~(size_t)4095u;
    uint8_t *S=(uint8_t *)calloc(1,4096u+Padded);
    memcpy(S,"$SDI0001",8);P32(S+8,1u);
    P32(S+1024,Type);P64(S+1024+16,4096u);P64(S+1024+24,Padded);
    memcpy(S+4096,Payload,N);*Total=4096u+Padded;return S;
}

int main(void)
{
    RC95LDR_RAMDISK Rd;RC95LDR_RAMDISK_OPTIONS Opt;RC95LDR_VOLUME Vol;
    WIM_HEADER_INFO H;WIM_IMAGE_INFO Info;size_t Count=0,WimSize=0,SdiSize=0;
    uint8_t Kernel[9000],Got[16384],Block[512],*Wim,*Sdi;uint64_t FileSize=0;

    /* ---- raw ---------------------------------------------------------- */
    {
        uint8_t Disk[4096];
        memset(&Opt,0,sizeof(Opt));memset(Disk,0x5a,sizeof(Disk));
        CHECK(Rc95LdrRamDiskOpen(Disk,sizeof(Disk),&Opt,&Rd)==Rc95LdrSuccess);
        CHECK(Rd.Kind==Rc95LdrRamDiskRaw&&Rd.Device.BlockCount==8u&&!Rd.Device.Write);
        Rc95LdrRamDiskClose(&Rd);
        Opt.Writable=1;
        CHECK(Rc95LdrRamDiskOpen(Disk,sizeof(Disk),&Opt,&Rd)==Rc95LdrSuccess&&Rd.Device.Write);
        memset(Block,0xc3,sizeof(Block));
        CHECK(Rd.Device.Write(Rd.Device.DeviceContext,2,1,Block,512)==Rc95LdrSuccess&&Disk[1024]==0xc3);
        Rc95LdrRamDiskClose(&Rd);
        CHECK(Rc95LdrRamDiskOpen(Disk,4000,&Opt,&Rd)==Rc95LdrInvalidParameter); /* not block exact */
        CHECK(Rc95LdrRamDiskMountWim(&Rd,0,&Vol,NULL)==Rc95LdrInvalidParameter); /* closed */
    }

    /* ---- direct WIM ---------------------------------------------------- */
    Wim=BuildWim(&WimSize,Kernel,sizeof(Kernel));
    CHECK(Wim&&WimSize>WIM_HEADER_MIN_SIZE&&Rc95LdrRamDiskLooksLikeWim(Wim,WimSize));
    memset(&Opt,0,sizeof(Opt));Opt.Allocator=&Alloc;
    CHECK(Rc95LdrRamDiskOpen(Wim,WimSize,&Opt,&Rd)==Rc95LdrSuccess&&Rd.Kind==Rc95LdrRamDiskWim);
    CHECK(Rd.Device.BlockSize==512u&&Rd.Device.BlockCount==WimSize/512u&&!Rd.Device.Write);
    CHECK(Rd.Device.Read(Rd.Device.DeviceContext,0,1,Block,512)==Rc95LdrSuccess&&!memcmp(Block,"MSWIM",5));
    CHECK(Rc95LdrRamDiskWimInfo(&Rd,&H,&Count)==Rc95LdrSuccess&&Count==1);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,RC95LDR_RAMDISK_BOOT_IMAGE,&Vol,&Info)==Rc95LdrSuccess);
    CHECK(ReadVolFile(&Vol,"WINNT\\System32\\ntoskrnl.exe",Got,sizeof(Got),&FileSize));
    CHECK(FileSize==sizeof(Kernel)&&!memcmp(Got,Kernel,sizeof(Kernel)));
    CHECK(ReadVolFile(&Vol,"WINNT\\System32\\hello.txt",Got,sizeof(Got),&FileSize)&&FileSize==13&&!memcmp(Got,"hello ramdisk",13));
    /* image-root paths: one leading separator is accepted (this is how the
       WINLOAD scoped file provider addresses the volume), nothing sloppier */
    CHECK(ReadVolFile(&Vol,"/WINNT/System32/hello.txt",Got,sizeof(Got),&FileSize)&&FileSize==13);
    CHECK(ReadVolFile(&Vol,"\\WINNT\\System32\\hello.txt",Got,sizeof(Got),&FileSize)&&FileSize==13);
    CHECK(!ReadVolFile(&Vol,"//WINNT/System32/hello.txt",Got,sizeof(Got),&FileSize));
    CHECK(!ReadVolFile(&Vol,"/",Got,sizeof(Got),&FileSize));
    CHECK(!ReadVolFile(&Vol,"",Got,sizeof(Got),&FileSize));
    CHECK(!ReadVolFile(&Vol,"/WINNT/../WINNT/System32/hello.txt",Got,sizeof(Got),&FileSize));
    CHECK(!ReadVolFile(&Vol,"/WINNT/System32/",Got,sizeof(Got),&FileSize));
    CHECK(!Vol.FileSystem->OpenWrite); /* WIM volumes are read-only */
    {void *Hd=NULL;uint64_t S=0;CHECK(Vol.FileSystem->OpenRead(Vol.FileSystem->FileSystemContext,"Nope.txt",&Hd,&S)==Rc95LdrNotFound);}
    /* remount by name releases the previous mount */
    CHECK(Rc95LdrRamDiskMountWimByName(&Rd,"RC95-OS",&Vol,NULL)==Rc95LdrSuccess);
    CHECK(ReadVolFile(&Vol,"WINNT\\System32\\hello.txt",Got,sizeof(Got),&FileSize)&&FileSize==13);
    CHECK(Rc95LdrRamDiskMountWimByName(&Rd,"MISSING",&Vol,NULL)!=Rc95LdrSuccess);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,1,&Vol,NULL)==Rc95LdrNotFound);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,0,&Vol,NULL)==Rc95LdrSuccess); /* usable after failures */
    Rc95LdrRamDiskClose(&Rd);
    /* read-only enforcement and missing allocator */
    Opt.Writable=1;
    CHECK(Rc95LdrRamDiskOpen(Wim,WimSize,&Opt,&Rd)==Rc95LdrUnsupported);
    memset(&Opt,0,sizeof(Opt));
    CHECK(Rc95LdrRamDiskOpen(Wim,WimSize,&Opt,&Rd)==Rc95LdrSuccess);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,0,&Vol,NULL)==Rc95LdrInvalidParameter);
    Rc95LdrRamDiskClose(&Rd);
    /* forced WIM on non-WIM bytes */
    Opt.Kind=Rc95LdrRamDiskWim;Opt.Allocator=&Alloc;
    {uint8_t Junk[4096];memset(Junk,1,sizeof(Junk));
     CHECK(Rc95LdrRamDiskOpen(Junk,sizeof(Junk),&Opt,&Rd)==Rc95LdrInvalidImage);}
    /* truncated WIM: header parses nowhere near the resources */
    memset(&Opt,0,sizeof(Opt));Opt.Allocator=&Alloc;
    CHECK(Rc95LdrRamDiskOpen(Wim,1024u,&Opt,&Rd)==Rc95LdrSuccess);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,0,&Vol,NULL)!=Rc95LdrSuccess);
    Rc95LdrRamDiskClose(&Rd);

    /* ---- WIM carried in an SDI ----------------------------------------- */
    Sdi=WrapInSdi(Wim,WimSize,RC95LDR_SDI_TYPE_WIM,&SdiSize);
    {RC95LDR_SDI_IMAGE_INFO SI;
     CHECK(Rc95LdrSdiParse(Sdi,SdiSize,0,&SI)==Rc95LdrSuccess&&SI.RamdiskKind==Rc95LdrSdiRamdiskWim);
     CHECK(SI.RamdiskOffset==4096u&&SI.SectionCount==1u);}
    memset(&Opt,0,sizeof(Opt));Opt.Allocator=&Alloc;
    CHECK(Rc95LdrRamDiskOpen(Sdi,SdiSize,&Opt,&Rd)==Rc95LdrSuccess);
    CHECK(Rd.Kind==Rc95LdrRamDiskWim&&Rd.FromSdi&&Rd.Payload==Sdi+4096u);
    CHECK(Rc95LdrRamDiskMountWim(&Rd,0,&Vol,NULL)==Rc95LdrSuccess);
    CHECK(ReadVolFile(&Vol,"WINNT\\System32\\ntoskrnl.exe",Got,sizeof(Got),&FileSize)&&!memcmp(Got,Kernel,sizeof(Kernel)));
    Rc95LdrRamDiskClose(&Rd);
    free(Sdi);

    /* ---- SDI with a WIM blob that is not a WIM -------------------------- */
    {uint8_t Junk[4096];memset(Junk,0x77,sizeof(Junk));
     Sdi=WrapInSdi(Junk,sizeof(Junk),RC95LDR_SDI_TYPE_WIM,&SdiSize);
     CHECK(Rc95LdrRamDiskOpen(Sdi,SdiSize,&Opt,&Rd)==Rc95LdrInvalidImage);free(Sdi);}

    /* ---- SDI partition ramdisk, writable -------------------------------- */
    {uint8_t Part[8192];memset(Part,0x11,sizeof(Part));
     Sdi=WrapInSdi(Part,sizeof(Part),RC95LDR_SDI_TYPE_PART,&SdiSize);
     memset(&Opt,0,sizeof(Opt));Opt.Writable=1;
     CHECK(Rc95LdrRamDiskOpen(Sdi,SdiSize,&Opt,&Rd)==Rc95LdrSuccess);
     CHECK(Rd.Kind==Rc95LdrRamDiskSdi&&Rd.Sdi.RamdiskKind==Rc95LdrSdiRamdiskPartition&&Rd.Device.BlockCount==16u);
     memset(Block,0xee,sizeof(Block));
     CHECK(Rd.Device.Write(Rd.Device.DeviceContext,0,1,Block,512)==Rc95LdrSuccess&&Sdi[4096]==0xee);
     CHECK(Sdi[0]=='$'); /* header untouched */
     Rc95LdrRamDiskClose(&Rd);free(Sdi);}

    /* ---- SDI validation: WIM + PART is ambiguous ------------------------ */
    {size_t T;uint8_t *S2=WrapInSdi(Wim,WimSize,RC95LDR_SDI_TYPE_WIM,&T);
     RC95LDR_SDI_IMAGE_INFO SI;
     /* add a PART entry that sits after the WIM blob */
     S2=(uint8_t *)realloc(S2,T+4096u);memset(S2+T,0,4096u);
     P32(S2+1024+64,RC95LDR_SDI_TYPE_PART);P64(S2+1024+64+16,T);P64(S2+1024+64+24,4096u);
     CHECK(Rc95LdrSdiParse(S2,T+4096u,0,&SI)==Rc95LdrCorruptData);
     /* size limit */
     CHECK(Rc95LdrSdiParse(S2,T+4096u,8192u,&SI)==Rc95LdrCorruptData);
     free(S2);}

    free(Wim);
    puts("ramdisk/WIM tests passed");
    return 0;
}
