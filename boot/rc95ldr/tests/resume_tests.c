#include "rc95ldrwinload.h"
#include "rc95ldrhiberstage.h"
#include "rc95ldrmemorymap.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <reactos/hibersmpformat.h>

#define TEST_HIBER_SIG 0x72626968u
#define TEST_HIBER_PAGE 4096u
#define TEST_HIBER_FX 0x10u
#define TEST_HIBER_FPU 0x20u
#define TEST_HIBER_CPU 0x04u
#define TEST_HIBER_UP 0x08u
#define TEST_HIBER_COMPLETE 0x02u

typedef struct _TEST_HIBER_HEADER {
    uint32_t Signature,Version,HeaderSize,MachineType,PageSize;
    uint32_t PageCountLow,PageCountHigh,PayloadSizeLow,PayloadSizeHigh;
    uint32_t Flags,CheckSum,RtcTime[8];
    uint32_t CpuStateVersion,CpuStateSize,ProcessorCount;
    uint32_t FxStateOffset,FxStateSize,Reserved;
    uint64_t ResumeFlagPhysicalAddress;
    uint8_t CpuState[2048];
} TEST_HIBER_HEADER;
typedef struct _TEST_HIBER_CHUNK {
    uint64_t PhysicalAddress; uint32_t Length,CheckSum;
} TEST_HIBER_CHUNK;

static uint8_t Image[262144];
static uint8_t Page[TEST_HIBER_PAGE];
static size_t ImageSize;
static unsigned MapCalls,RestoreCalls,CloseCalls,PathCalls,FailMapAt;
static const uint16_t HiberPath[]={'\\','h','i','b','e','r','f','i','l','.','s','y','s',0};

static uint32_t XorWords(const void *data,size_t bytes)
{
    const uint8_t *p=(const uint8_t *)data; uint32_t x=0,word; size_t i;
    for(i=0;i<bytes/4;i++){memcpy(&word,p+i*4,sizeof(word));x^=word;}
    return x;
}
static void EmitMatch(uint8_t *out,size_t *pos,unsigned length)
{
    uint16_t code=(uint16_t)((length-3u)<<12);
    out[(*pos)++]=(uint8_t)code; out[(*pos)++]=(uint8_t)(code>>8);
}
static size_t BuildCompressedZeroPage(uint8_t *out)
{
    size_t n=0; unsigned g,t;
    out[n++]=0xFE; out[n++]=0; /* literal zero, followed by seven matches */
    for(t=0;t<7;t++)EmitMatch(out,&n,18);
    for(g=0;g<27;g++) {
        out[n++]=0xFF;
        for(t=0;t<8;t++)EmitMatch(out,&n,18);
    }
    out[n++]=0x1F;
    for(t=0;t<4;t++)EmitMatch(out,&n,18);
    EmitMatch(out,&n,9);
    return n;
}
static void AppendPage(uint64_t base,const void *data)
{
    TEST_HIBER_CHUNK ch;
    ch.PhysicalAddress=base;ch.Length=TEST_HIBER_PAGE;
    ch.CheckSum=(uint32_t)base^TEST_HIBER_PAGE^XorWords(data,TEST_HIBER_PAGE);
    memcpy(Image+ImageSize,&ch,sizeof(ch));ImageSize+=sizeof(ch);
    memcpy(Image+ImageSize,data,TEST_HIBER_PAGE);ImageSize+=TEST_HIBER_PAGE;
}
static int BuildImage(int mode,int raw)
{
    TEST_HIBER_HEADER *h=(TEST_HIBER_HEADER *)Image;
    TEST_HIBER_CHUNK *ch=(TEST_HIBER_CHUNK *)(Image+sizeof(*h));
    uint8_t *stored=(uint8_t *)(ch+1);
    size_t stream;
    uint32_t original=TEST_HIBER_PAGE;
    uint32_t machine;
    uint64_t table[512];
    unsigned level,levels;
    uint32_t cr3=0x4000;
    memset(Image,0,sizeof(Image)); memset(Page,0xCC,sizeof(Page));
    stream=BuildCompressedZeroPage(stored+4);
#if defined(_M_AMD64)||defined(_M_X64)||defined(_AMD64_)||defined(__x86_64__)||defined(__amd64__)
    machine=RC95LDR_HIBER_MACHINE_AMD64;
    h->CpuStateSize=0x5B0u; h->Flags=TEST_HIBER_FX|TEST_HIBER_FPU;
    h->FxStateOffset=0x5B0u; h->FxStateSize=512u;
    { uint64_t a=cr3,cr0=0x80000001u,cr4=0x220u,ip=0x1000,sp=0x2000;
      if(mode==1)cr4|=4096u;
      memcpy(h->CpuState,&cr0,8);memcpy(h->CpuState+0x10,&a,8);
      memcpy(h->CpuState+0x18,&cr4,8);memcpy(h->CpuState+0x1d8,&ip,8);
      memcpy(h->CpuState+0x178,&sp,8);levels=mode==1?5:4; }
#else
    machine=RC95LDR_HIBER_MACHINE_I386;
    h->CpuStateSize=0x320u;
    { uint32_t cr0=0x80000001u,cr4=mode==1?32u:0u,ip=0x1000,sp=0x2000;
      memcpy(h->CpuState+0x2cc,&cr0,4);memcpy(h->CpuState+0x2d4,&cr3,4);
      memcpy(h->CpuState+0x2d8,&cr4,4);memcpy(h->CpuState+0xb8,&ip,4);
      memcpy(h->CpuState+0xc4,&sp,4);levels=mode==1?3:2; }
#endif
    memcpy(stored,&original,sizeof(original));
    ch->PhysicalAddress=0x3000;
    ch->Length=0x80000000u+(uint32_t)(stream+4);
    ch->CheckSum=(uint32_t)ch->PhysicalAddress ^ TEST_HIBER_PAGE;
    h->Signature=TEST_HIBER_SIG; h->Version=4;
    h->HeaderSize=sizeof(*h); h->MachineType=machine; h->PageSize=TEST_HIBER_PAGE;
    h->PageCountLow=1; h->PayloadSizeLow=(uint32_t)(sizeof(*ch)+stream+4);
    h->Flags|=TEST_HIBER_COMPLETE|TEST_HIBER_CPU|TEST_HIBER_UP;
    h->CpuStateVersion=1; h->ProcessorCount=1;
    h->ResumeFlagPhysicalAddress=0x3000;
    h->CheckSum=0; h->CheckSum=XorWords(h,sizeof(*h));
    ImageSize=sizeof(*h)+sizeof(*ch)+stream+4;
    if(raw) {
        memset(stored,0,TEST_HIBER_PAGE);
        ch->Length=TEST_HIBER_PAGE;
        ImageSize=sizeof(*h)+sizeof(*ch)+TEST_HIBER_PAGE;
    }
    for(level=0;level<levels;level++) {
        uint32_t next=cr3+(level+1u)*TEST_HIBER_PAGE;
        memset(table,0,sizeof(table));
        if(machine==RC95LDR_HIBER_MACHINE_I386 && mode!=1) {
            uint32_t entry=(level+1==levels)?0x3003u:next|3u;
            memcpy((uint8_t*)table+(level+1==levels?4:0),&entry,4);
        } else if(level+1==levels) {
            table[1]=0x3003u;
            if(mode==2 && machine==RC95LDR_HIBER_MACHINE_AMD64)
                table[1]|=1ULL<<63;
            if(mode==3)table[1]=0;
            if(mode==4)table[1]&=~2ULL;
        } else table[0]=next|((machine==RC95LDR_HIBER_MACHINE_I386 && level==0)?1u:3u);
        AppendPage(cr3+level*TEST_HIBER_PAGE,table);
    }
    h->PageCountLow=1+levels;
    h->PayloadSizeLow=(uint32_t)(ImageSize-sizeof(*h));
    h->CheckSum=0;h->CheckSum=XorWords(h,sizeof(*h));
    return 1;
}
static RC95LDR_STATUS OpenFile(void *ctx,const uint16_t *path,RC95LDR_WINLOAD_FILE *file)
{
    size_t i;
    (void)ctx;
    for(i=0;HiberPath[i]&&path[i]==HiberPath[i];++i) {}
    if(HiberPath[i]||path[i]) return Rc95LdrInvalidParameter;
    PathCalls++;
    file->FileContext=Image;file->FileSize=ImageSize;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS ReadFile(void *ctx,const RC95LDR_WINLOAD_FILE *file,
    uint64_t offset,void *buffer,size_t length)
{
    (void)ctx;
    if(offset>file->FileSize||length>file->FileSize-offset)return Rc95LdrOutOfBounds;
    memcpy(buffer,(const uint8_t *)file->FileContext+(size_t)offset,length);
    return Rc95LdrSuccess;
}
static void CloseFile(void *ctx,RC95LDR_WINLOAD_FILE *file)
{(void)ctx;(void)file;CloseCalls++;}
static RC95LDR_STATUS ValidateRange(void *ctx,uint64_t base,uint64_t length)
{(void)ctx;return (base&&length)?Rc95LdrSuccess:Rc95LdrOutOfBounds;}
static RC95LDR_STATUS MapRange(void *ctx,uint64_t base,uint64_t length,void **mapping)
{
    (void)ctx;(void)base;
    if(length!=TEST_HIBER_PAGE)return Rc95LdrOutOfBounds;
    MapCalls++;
    if(FailMapAt && MapCalls==FailMapAt)return Rc95LdrIoError;
    *mapping=Page;return Rc95LdrSuccess;
}
static void UnmapRange(void *ctx,void *mapping,uint64_t length)
{(void)ctx;(void)mapping;(void)length;}
static RC95LDR_STATUS ValidateCpu(void *ctx,uint32_t machine,const void *state,
    uint32_t size,uint32_t flags,uint32_t fxOffset,uint32_t fxSize)
{(void)ctx;(void)machine;(void)state;(void)size;(void)flags;(void)fxOffset;(void)fxSize;return Rc95LdrSuccess;}
extern void Rc95LdrTestResumeRegisters(uint32_t,uint32_t,uint32_t,uint64_t,uint64_t,int);
extern unsigned Rc95LdrTestResumeEferReads(void);
extern RC95LDR_STATUS Rc95LdrResumeCapabilityPreflight(uint32_t,uint64_t,uint32_t);
extern RC95LDR_STATUS Rc95LdrResumePagingPreflight(uint32_t,uint64_t);

static int TestCapabilities(void)
{
    static const struct {
        uint32_t machine,cr4,flags,l1,ext,l7;
        uint64_t efer,active;
        int missing,cap,paging,reads;
    } cases[]={
        {RC95LDR_HIBER_MACHINE_I386,0,0,~0u,0,0,0,0,2,1,1,0},
        {RC95LDR_HIBER_MACHINE_I386,32,0,~0u,0,0,0,32,2,1,1,0},
        {RC95LDR_HIBER_MACHINE_I386,32,0,~0u,0,0,0,0,0,1,0,0},
        {RC95LDR_HIBER_MACHINE_I386,32,0,~64u,0,0,0,32,0,0,1,0},
        {RC95LDR_HIBER_MACHINE_I386,32,0,~0u,~0u,0,0,32,0,1,1,1},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~0u,~0u,2048,32,0,1,1,1},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~0u,~0u,0,32,0,0,1,1},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~(1u<<20),~0u,0,32,0,0,1,0},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~(1u<<29),~0u,2048,32,0,0,1,0},
        {RC95LDR_HIBER_MACHINE_AMD64,4128,0,~0u,~0u,0,2048,4128,0,0,1,0},
        {RC95LDR_HIBER_MACHINE_AMD64,4128,0,~0u,~0u,~0u,2048,32,0,1,0,1},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~0u,~0u,2048,32|131072,0,1,0,1},
        {RC95LDR_HIBER_MACHINE_AMD64,32,0,~0u,~0u,~0u,2048,32,1,0,1,0},
        {RC95LDR_HIBER_MACHINE_I386,32,0,~32u,~0u,0,0,32,0,0,1,0},
        {RC95LDR_HIBER_MACHINE_I386,512,TEST_HIBER_FX,~(1u<<24),0,0,0,0,0,0,1,0}
    };
    unsigned i;
    for(i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        Rc95LdrTestResumeRegisters(cases[i].l1,cases[i].ext,cases[i].l7,
            cases[i].efer,cases[i].active,cases[i].missing);
        if((Rc95LdrResumeCapabilityPreflight(cases[i].machine,cases[i].cr4,cases[i].flags)==Rc95LdrSuccess)!=cases[i].cap ||
           (Rc95LdrResumePagingPreflight(cases[i].machine,cases[i].cr4)==Rc95LdrSuccess)!=cases[i].paging ||
           Rc95LdrTestResumeEferReads()!=(unsigned)cases[i].reads) {
            printf("synthetic CPU case %u failed\n",i);return 0;
        }
    }
    return 1;
}
/* Insert actual encoder output before the existing physical chunks. */
static int BuildSmpImage(unsigned count, unsigned corrupt)
{
    TEST_HIBER_HEADER *h;
    RC95_HIBER_SMP_TABLE table;
    RC95_HIBER_SMP_RECORD record;
    uint32_t size=Rc95HiberSmpTableSize(count);
    unsigned i;
    if (!size || !BuildImage(0,0)) return 0;
    h=(TEST_HIBER_HEADER *)Image;
    if (ImageSize+size>sizeof(Image)) return 0;
    memmove(Image+sizeof(*h)+size,Image+sizeof(*h),ImageSize-sizeof(*h));
    if (!Rc95HiberSmpEncodeTable(&table,count,4,0xfee00000u,0)) return 0;
    if(corrupt==1) table.Checksum^=1;
    if(corrupt==2) {
        table.TableSize--;
        table.Checksum=Rc95HiberSmpChecksum(&table,sizeof(table),
            offsetof(RC95_HIBER_SMP_TABLE,Checksum));
    }
    memcpy(Image+sizeof(*h),&table,sizeof(table));
    for(i=1;i<count;i++) {
        if(!Rc95HiberSmpEncodeRecord(&record,i,10+i,h->CpuState,h->CpuStateSize,
                                    h->CpuState+h->CpuStateSize)) return 0;
        if(memcmp(record.State,h->CpuState,h->CpuStateSize+512u)) return 0;
        if(corrupt==3 && i==1) record.State[0]^=1;
        if(corrupt==4 && i==1) record.ApicId=4;
        if(corrupt==5 && i==1) record.ProcessorNumber=0;
        if(corrupt==6 && i==1) record.FxSize=511;
        if(corrupt==7 && i==1) record.State[sizeof(record.State)-1]=1;
        if(corrupt==10 && i==2) record.ApicId=11;
        if(corrupt>=4 && corrupt<=10)
            record.Checksum=Rc95HiberSmpChecksum(&record,sizeof(record),
                offsetof(RC95_HIBER_SMP_RECORD,Checksum));
        memcpy(Image+sizeof(*h)+sizeof(table)+(i-1)*sizeof(record),&record,sizeof(record));
    }
    ImageSize+=size;
    h->Version=RC95_HIBER_SMP_VERSION;
    h->Flags=(h->Flags&~TEST_HIBER_UP)|RC95_HIBER_SMP_FLAG|TEST_HIBER_FX|TEST_HIBER_FPU;
    h->FxStateOffset=h->CpuStateSize; h->FxStateSize=512;
    h->ProcessorCount=count; h->Reserved=size;
    h->PayloadSizeLow=(uint32_t)(ImageSize-sizeof(*h));
    if(corrupt==8) h->Reserved--;
    if(corrupt==9) h->ProcessorCount=65;
    if(corrupt==11) h->Flags|=TEST_HIBER_UP;
    if(corrupt==12) h->Flags&=~TEST_HIBER_COMPLETE;
    if(corrupt==13) {
        ImageSize=sizeof(*h)+size-1;
        h->PayloadSizeLow=(uint32_t)(ImageSize-sizeof(*h));
    }
    if(corrupt==14) ImageSize+=512; /* preallocated tail */
    if(corrupt==15) h->PayloadSizeLow+=1; /* declared beyond EOF */
    h->CheckSum=0; h->CheckSum=XorWords(h,sizeof(*h));
    return 1;
}

static int RunTest(int corrupt,int mode)
{
    RC95LDR_WINLOAD_PLATFORM p;
    RC95LDR_WINLOAD_REQUEST q;
    RC95LDR_STATUS s;
    TEST_HIBER_CHUNK *ch;
    TEST_HIBER_HEADER *h;
    static const uint16_t root[]={'C',':','\\','W','i','n','d','o','w','s',0};
    memset(&p,0,sizeof(p));memset(&q,0,sizeof(q));
    if(corrupt>=100) {
        if(!BuildSmpImage(mode,(unsigned)(corrupt-100))) return 0;
    } else BuildImage(mode,corrupt==-1);
    h=(TEST_HIBER_HEADER *)Image;
    ch=(TEST_HIBER_CHUNK *)(Image+sizeof(*h));
    if(corrupt>0 && corrupt<100 && corrupt<=8) {
        if(corrupt == 1) {
            ch->CheckSum^=1u;
        } else if(corrupt==2) {
            /* The first match follows one literal. Force offset 4096 when
               only one output byte exists; the decoder must reject it. */
            ((uint8_t *)(ch+1))[6]=0xFF;
            ((uint8_t *)(ch+1))[7]=0x0F;
        } else if(corrupt==3) {
            uint32_t stored=ch->Length&0x7FFFFFFFu;
            /* Set an unused token bit after the output page is complete. */
            ((uint8_t *)(ch+1))[stored-11u]|=0x80u;
        } else if(corrupt==4) {
            /* Header checksum corruption must be rejected before mapping. */
            h->CheckSum^=1u;
        } else if(corrupt==5) {
            /* One control byte cannot produce a 4 KiB output page. */
            ch->Length=0x80000005u;
        } else if(corrupt==6) {
            uint32_t invalidPlain=TEST_HIBER_PAGE+1u;
            memcpy(ch+1,&invalidPlain,sizeof(invalidPlain));
        } else if(corrupt==7) {
            h->Flags|=0x80000000u;
            h->CheckSum=0;h->CheckSum=XorWords(h,sizeof(*h));
        } else if(corrupt==8) {
            h->PageCountLow--;
            h->CheckSum=0;h->CheckSum=XorWords(h,sizeof(*h));
        }
    } else {
        /* These are structurally checksummed images. Test the CPU
           contract rather than accidentally testing checksum rejection. */
        if(corrupt==14) h->ProcessorCount=0;
        if(corrupt==15) h->ProcessorCount=2;
        if(corrupt==9) h->Flags&=~TEST_HIBER_UP;
        if(corrupt==10) { h->ProcessorCount=2; h->Flags&=~TEST_HIBER_UP; }
        if(corrupt==11) h->Flags|=0x40u;
        if(corrupt==12) h->Reserved=1;
        if(corrupt==13) h->ProcessorCount=UINT32_MAX;
        h->CheckSum=0; h->CheckSum=XorWords(h,sizeof(*h));
    }
    if(corrupt==-3) {
        /* Kernel preallocates a larger file; bytes beyond PayloadSize are stale. */
        memset(Image+ImageSize,0xA5,256);
        ImageSize+=256;
    }
    p.StructureSize=sizeof(p);p.Version=RC95LDR_WINLOAD_ABI_VERSION;
    p.OpenFile=OpenFile;p.ReadFileAt=ReadFile;p.CloseFile=CloseFile;
    p.ValidateResumeRange=ValidateRange;p.MapPhysicalRange=MapRange;
    p.UnmapPhysicalRange=UnmapRange;p.ValidateResumeProcessorState=ValidateCpu;
    q.StructureSize=sizeof(q);q.Version=RC95LDR_WINLOAD_ABI_VERSION;
    q.OsFamily=Rc95LdrOsRc95;q.ResumePolicy=Rc95LdrResumeInsideWinload;
    q.SystemRoot=root;
    q.HiberFilePath=corrupt>0?NULL:HiberPath;
    MapCalls=RestoreCalls=CloseCalls=PathCalls=0;
    FailMapAt=(corrupt==-2)?1u:0u;
    { uint64_t cr4=0;
      if(h->MachineType==RC95LDR_HIBER_MACHINE_AMD64)memcpy(&cr4,h->CpuState+0x18,8);
      else {uint32_t v;memcpy(&v,h->CpuState+0x2d8,4);cr4=v;}
      Rc95LdrTestResumeRegisters(~0u,~0u,~0u,2048,cr4,0);
    }
    if(corrupt==-4) {
        int complete=0;
        if(Rc95LdrProbeHibernationImage(&p,HiberPath,&complete)!=Rc95LdrSuccess || !complete)
            return 0;
        h->Flags&=~TEST_HIBER_COMPLETE;
        h->CheckSum=0;h->CheckSum=XorWords(h,sizeof(*h));
        if(Rc95LdrProbeHibernationImage(&p,HiberPath,&complete)!=Rc95LdrSuccess || complete)
            return 0;
        return CloseCalls==2 && MapCalls==0;
    }
    s=Rc95LdrResumeFromHibernation(&p,&q);
    FailMapAt=0;
    if(corrupt>=100)
        return s==((corrupt==100||corrupt==114)?Rc95LdrUnsupported:Rc95LdrCorruptData) &&
               MapCalls==0 && RestoreCalls==0 && CloseCalls==1 && PathCalls==1;
    if(corrupt==-2)
        return s==Rc95LdrIoError && MapCalls==1 && RestoreCalls==0 &&
               CloseCalls==1 && PathCalls==1;
    if(corrupt>0 || mode>=2)
        return s==Rc95LdrCorruptData && MapCalls==0 && RestoreCalls==0 && CloseCalls==1 && PathCalls==1;
    return s==Rc95LdrUnsupported && MapCalls==h->PageCountLow+1u && RestoreCalls==0 &&
           CloseCalls==1 && PathCalls==1 && Page[0]==1 && Page[1]==0 && Page[2]==0 && Page[3]==0;
}
static uint64_t ScopedPosition;
static unsigned InspectTopologyCalls;
static RC95LDR_STATUS TopologyStatus;
static RC95LDR_STATUS InspectTopology(void *ctx,const uint32_t *ids,uint32_t count,uint64_t base)
{
    unsigned i;
    (void)ctx; ++InspectTopologyCalls;
    if(count!=4||ids[0]!=4||base!=0xfee00000u)return Rc95LdrCorruptData;
    for(i=1;i<count;++i)if(ids[i]!=10+i)return Rc95LdrCorruptData;
    return TopologyStatus;
}
static RC95LDR_STATUS ScopedOpen(void *ctx,const char *path,void **handle)
{
    (void)ctx;
    if(strcmp(path,"/hiberfil.sys"))return Rc95LdrNotFound;
    ++PathCalls; *handle=Image;return Rc95LdrSuccess;
}
static RC95LDR_STATUS ScopedInfo(void *ctx,void *handle,RC95LDR_FILE_INFORMATION *info)
{
    (void)ctx;(void)handle;info->Size=ImageSize;return Rc95LdrSuccess;
}
static RC95LDR_STATUS ScopedSeek(void *ctx,void *handle,uint64_t pos)
{
    (void)ctx;(void)handle;ScopedPosition=pos;return Rc95LdrSuccess;
}
static RC95LDR_STATUS ScopedRead(void *ctx,void *handle,void *buf,size_t len,size_t *done)
{
    (void)ctx;
    if(ScopedPosition>ImageSize||len>ImageSize-ScopedPosition)return Rc95LdrOutOfBounds;
    memcpy(buf,(uint8_t*)handle+ScopedPosition,len); ScopedPosition+=len;*done=len;
    return Rc95LdrSuccess;
}
static void ScopedClose(void *ctx,void *handle){(void)ctx;(void)handle;++CloseCalls;}
static int TestNativeInspection(void)
{
    RC95LDR_WINLOAD_PLATFORM p;
    RC95LDR_WINLOAD_REQUEST q;
    RC95LDR_FILE_PROVIDER provider;
    RC95LDR_FILE_PROVIDER_SCOPE scope;
    RC95LDR_STATUS s;
    TEST_HIBER_HEADER *h=(TEST_HIBER_HEADER*)Image;
    RC95_HIBER_SMP_RECORD record;
    uint8_t *recordBytes=Image+sizeof(*h)+sizeof(RC95_HIBER_SMP_TABLE);
    unsigned i;
    int committed;
    memset(&p,0,sizeof(p));memset(&q,0,sizeof(q));
    memset(&provider,0,sizeof(provider));memset(&scope,0,sizeof(scope));
    p.StructureSize=sizeof(p);p.Version=RC95LDR_WINLOAD_ABI_VERSION;
    p.OpenFile=OpenFile;p.ReadFileAt=ReadFile;p.CloseFile=CloseFile;
    p.InspectHiberRange=ValidateRange;p.InspectHiberTopology=InspectTopology;
    /* Deliberately no writable mappings or native processor restore. */
    q.StructureSize=sizeof(q);q.Version=RC95LDR_WINLOAD_ABI_VERSION;
    q.OsFamily=Rc95LdrOsRc95;q.ResumePolicy=Rc95LdrResumeInspectOnly;
    provider.StructureSize=sizeof(provider);provider.VolumeContext=&provider;
    provider.Open=ScopedOpen;provider.GetFileInformation=ScopedInfo;
    provider.Seek=ScopedSeek;provider.Read=ScopedRead;provider.Close=ScopedClose;
    if(Rc95LdrBeginFileProviderScope(&provider,&scope)!=Rc95LdrSuccess)return 0;
    MapCalls=RestoreCalls=CloseCalls=PathCalls=InspectTopologyCalls=0;
    for(i=0;i<6;i++) {
        if(!BuildSmpImage(4,0))goto Fail;
        TopologyStatus=Rc95LdrSuccess;
        if(i==1)TopologyStatus=Rc95LdrUnsupported;
        if(i==2)Image[ImageSize-1]^=1; /* RAM checksum, not processor prefix */
        if(i==3) {
            memcpy(&record,recordBytes,sizeof(record));
            memset(record.State+(h->MachineType==RC95LDR_HIBER_MACHINE_AMD64?0x1d8:0xb8),0,
                   h->MachineType==RC95LDR_HIBER_MACHINE_AMD64?8:4);
            record.Checksum=Rc95HiberSmpChecksum(&record,sizeof(record),
                offsetof(RC95_HIBER_SMP_RECORD,Checksum));
            memcpy(recordBytes,&record,sizeof(record));
        }
        if(i==4) { /* UP inspection and preallocated tail */
            BuildImage(0,0);ImageSize+=512;
        }
        if(i==5) { /* prefix of preallocated incomplete hiberfile is not a commitment */
            h->Flags&=~TEST_HIBER_COMPLETE;
        }
        if(Rc95LdrProbeCommittedHibernation(&p,NULL,&committed)!=Rc95LdrSuccess||
           committed!=(i!=5))goto Fail;
        if(i==5)continue;
        s=Rc95LdrInspectHibernation(&p,&q);
        if(s!=(i==0||i==4?Rc95LdrSuccess:i==1?Rc95LdrUnsupported:Rc95LdrCorruptData))
            goto Fail;
    }
    /* Even a complete v5 preflight through the writable legacy contract
       cannot enter the destructive pass without an AP restart implementation. */
    if(!BuildSmpImage(4,0))goto Fail;
    {
        uint64_t cr4=0;
        if(h->MachineType==RC95LDR_HIBER_MACHINE_AMD64)memcpy(&cr4,h->CpuState+0x18,8);
        else {uint32_t v;memcpy(&v,h->CpuState+0x2d8,4);cr4=v;}
        Rc95LdrTestResumeRegisters(~0u,~0u,~0u,2048,cr4,0);
    }
    p.ValidateResumeRange=ValidateRange;p.MapPhysicalRange=MapRange;
    p.UnmapPhysicalRange=UnmapRange;p.ValidateResumeProcessorState=ValidateCpu;
    q.ResumePolicy=Rc95LdrResumeInsideWinload;
    if(Rc95LdrResumeFromHibernation(&p,&q)!=Rc95LdrUnsupported)goto Fail;
    if(MapCalls||RestoreCalls||PathCalls!=12||CloseCalls!=12||InspectTopologyCalls!=5)goto Fail;
    return Rc95LdrEndFileProviderScope(&scope)==Rc95LdrSuccess;
Fail:
    (void)Rc95LdrEndFileProviderScope(&scope);
    return 0;
}

static int TestIsolatedStage(void)
{
    static uint64_t arena[512*1024/sizeof(uint64_t)];
    RC95LDR_HIBER_STAGE stage;
    RC95LDR_WINLOAD_PLATFORM p;
    RC95LDR_WINLOAD_REQUEST q;
    const RC95LDR_HIBER_COPY *r;
    uint64_t root, entry, address, envAddress, bridge;
    RC95LDR_HIBER_COPY_ENV env;
    static const uint8_t dummyCode[]={0x90,0xf4};
    uint32_t flag=0;
    unsigned level, mode, i;
    memset(&p,0,sizeof(p));memset(&q,0,sizeof(q));memset(&stage,0,sizeof(stage));
    p.StructureSize=sizeof(p);p.Version=RC95LDR_WINLOAD_ABI_VERSION;
    p.OpenFile=OpenFile;p.ReadFileAt=ReadFile;p.CloseFile=CloseFile;
    p.InspectHiberRange=ValidateRange;p.InspectHiberTopology=InspectTopology;
    q.StructureSize=sizeof(q);q.Version=RC95LDR_WINLOAD_ABI_VERSION;
    q.OsFamily=Rc95LdrOsRc95;q.ResumePolicy=Rc95LdrResumeInspectOnly;
    stage.Mapping=arena;stage.PhysicalBase=0x1000000;
    stage.Capacity=sizeof(arena);stage.Reserved=128*1024;
    stage.RecordCapacity=128;
    MapCalls=RestoreCalls=0;
    TopologyStatus=Rc95LdrSuccess;
    if(!BuildSmpImage(4,0))return 0;
    if(Rc95LdrStageHibernationImage(&p,&q,&stage)!=Rc95LdrSuccess ||
       !stage.Sealed || !stage.Count || MapCalls || RestoreCalls)return 0;
    r=Rc95LdrHiberStageRecords(&stage);
    if(!r)return 0;
    for(i=0;i<stage.Count;i++) {
        if(stage.ResumeFlag>=r[i].Destination &&
           stage.ResumeFlag-r[i].Destination<r[i].Length)
            memcpy(&flag,(uint8_t*)arena+r[i].Source-stage.PhysicalBase+
                   stage.ResumeFlag-r[i].Destination,4);
    }
    if(flag!=1)return 0;
    /* Walk each private root to ensure the arena and image destination
       actually resolve to the required identity mappings. */
    for(mode=2;mode<=5;mode++) {
        if(mode==3)continue;
        if(Rc95LdrHiberBuildCopyRoot(&stage,mode,4096,stage.Reserved-4096,&root)
           !=Rc95LdrSuccess)return 0;
        for(i=0;i<2;i++) {
            address=i?stage.PhysicalBase:r[0].Destination;
            entry=root;
            for(level=mode;level;--level) {
                size_t off=(size_t)((entry&~4095ULL)-stage.PhysicalBase);
                if(off>=stage.Reserved)return 0;
                if(mode==2)entry=((uint32_t*)((uint8_t*)arena+off))
                    [(address>>(12+10*(level-1)))&1023u];
                else entry=((uint64_t*)((uint8_t*)arena+off))
                    [(address>>(12+9*(level-1)))&511u];
                if(!(entry&1u))return 0;
            }
            if((entry&~4095ULL)!=address)return 0;
        }
    }
    if(Rc95LdrHiberBuildCopyRoot(&stage,4,0,4096,&root)!=Rc95LdrBufferTooSmall || root)
        return 0;
    mode=stage.Machine==RC95LDR_HIBER_MACHINE_AMD64?4:2;
    if(Rc95LdrHiberPrepareCopyEnvironment(&stage,mode,dummyCode,sizeof(dummyCode),
       dummyCode,sizeof(dummyCode),&entry,&envAddress)!=Rc95LdrSuccess ||
       entry!=stage.PhysicalBase+4096 || envAddress!=stage.PhysicalBase)return 0;
    memcpy(&env,arena,sizeof(env));bridge=0;
    if(mode==4)memcpy(&bridge,(uint8_t*)arena+64+0x10,8);
    else {uint32_t value;memcpy(&value,(uint8_t*)arena+64+0x2d4,4);bridge=value;}
    if(!bridge||bridge==env.Root||env.Count!=stage.Count||
       env.Records!=stage.PhysicalBase+stage.Reserved)return 0;
    /* Original saved kernel virtual 0x1000 still translates to 0x3000
       using the staged tables where they were not cloned by the bridge. */
    entry=bridge;
    for(level=mode;level;--level) {
        uint64_t pa=entry&~4095ULL;
        const uint8_t *table=NULL;
        if(pa>=stage.PhysicalBase&&pa-stage.PhysicalBase<stage.Reserved)
            table=(const uint8_t*)arena+pa-stage.PhysicalBase;
        else for(i=0;i<stage.Count;i++) {
            if(pa>=r[i].Destination&&pa-r[i].Destination<r[i].Length)
                table=(const uint8_t*)arena+r[i].Source-stage.PhysicalBase+pa-r[i].Destination;
        }
        if(!table)return 0;
        if(mode==2){uint32_t v;memcpy(&v,table+(level==1?4:0),4);entry=v;}
        else memcpy(&entry,table+(level==1?8:0),8);
        if(!(entry&1u))return 0;
    }
    if((entry&~4095ULL)!=0x3000)return 0;
    /* Full arena must be disjoint even if a collision lies outside data. */
    stage.PhysicalBase=0x3000;
    if(Rc95LdrStageHibernationImage(&p,&q,&stage)!=Rc95LdrOutOfBounds ||
       stage.Sealed || stage.Count || MapCalls || RestoreCalls)return 0;
    stage.PhysicalBase=0x1000000;stage.RecordCapacity=1;
    if(Rc95LdrStageHibernationImage(&p,&q,&stage)!=Rc95LdrBufferTooSmall ||
       stage.Sealed || MapCalls || RestoreCalls)return 0;
    stage.RecordCapacity=128;Image[ImageSize-1]^=1;
    if(Rc95LdrStageHibernationImage(&p,&q,&stage)!=Rc95LdrCorruptData ||
       stage.Sealed || stage.Count || MapCalls || RestoreCalls)return 0;
    return 1;
}

static int ApplyRelocation(const RC95LDR_HIBER_STAGE *stage,uint8_t *ram,
                           size_t ramSize)
{
    const RC95LDR_HIBER_COPY *plan;
    size_t i,count;
    plan=Rc95LdrHiberStagePlan(stage,&count);
    if(!plan)return 0;
    for(i=0;i<count;i++) {
        uint8_t *dest;
        const uint8_t *src;
        uint64_t d=plan[i].Destination,bounce=stage->PhysicalBase+4u*4096;
        uint64_t a=plan[i].Source;
        if(plan[i].Length!=4096)return 0;
        if(d==bounce)dest=(uint8_t*)stage->Mapping+4u*4096;
        else {if(d>ramSize-4096)return 0;dest=ram+d;}
        if(!a){memset(dest,0,4096);continue;}
        if(a==bounce)src=(uint8_t*)stage->Mapping+4u*4096;
        else {if(a>ramSize-4096)return 0;src=ram+a;}
        memmove(dest,src,4096);
    }
    return 1;
}

static int TestRelocation(void)
{
    static uint64_t arena[128*1024/sizeof(uint64_t)],memory[64*1024/sizeof(uint64_t)];
    static uint8_t expected[4*4096],page[4096];
    RC95LDR_HIBER_STAGE stage;
    RC95LDR_HIBER_COPY *r;
    const RC95LDR_HIBER_COPY *plan;
    RC95LDR_WINLOAD_PLATFORM p;
    RC95LDR_WINLOAD_REQUEST q;
    uint8_t *ram=(uint8_t*)memory;
    RC95LDR_HIBER_REQUIREMENTS req;
    RC95LDR_WINLOAD_MEMORY_RANGE ranges[]={
        {0x100000,0x200000,Rc95LdrFirmwareMemoryAvailable,0},
        {0x100000,0x10000,Rc95LdrFirmwareMemoryReserved,0}
    };
    uint64_t tmp;
    uint32_t one=1;
    size_t count,bytes,i;
    memset(&stage,0,sizeof(stage));
    stage.Mapping=arena;stage.PhysicalBase=0x1000000;stage.Capacity=sizeof(arena);
    stage.Reserved=64*1024;stage.RecordCapacity=16;stage.Relocate=1;
    stage.DataMapping=ram+0x3000;stage.DataBase=0x3000;stage.DataCapacity=0x5000;
    stage.ResumeFlag=0x3004;
    if(Rc95LdrHiberRelocationBytes(16,stage.Reserved,&bytes)!=Rc95LdrSuccess ||
       bytes>stage.Capacity || Rc95LdrHiberStageBegin(&stage)!=Rc95LdrSuccess)return 0;
    memset(page,0x11,sizeof(page));
    if(Rc95LdrHiberStageAppend(&stage,0x3000,page,4096)!=Rc95LdrSuccess)return 0;
    memset(page,0x22,sizeof(page));
    if(Rc95LdrHiberStageAppend(&stage,0x4000,page,4096)!=Rc95LdrSuccess)return 0;
    memset(page,0,sizeof(page));
    if(Rc95LdrHiberStageAppend(&stage,0x5000,page,4096)!=Rc95LdrSuccess)return 0;
    memset(page,0x33,sizeof(page));
    if(Rc95LdrHiberStageAppend(&stage,0x6000,page,4096)!=Rc95LdrSuccess)return 0;
    if(stage.DataUsed!=3*4096)return 0;
    r=(RC95LDR_HIBER_COPY*)((uint8_t*)arena+stage.Reserved);
    /* Swap the two sources to force a genuine cycle; the zero page also
       overlaps the third source, so zero-fill must happen after the copy. */
    tmp=r[0].Source;r[0].Source=r[1].Source;r[1].Source=tmp;
    memset(expected,0x22,4096);memcpy(expected+4,&one,4);
    memset(expected+4096,0x11,4096);
    memset(expected+8192,0,4096);memset(expected+12288,0x33,4096);
    if(Rc95LdrHiberStageSeal(&stage,4,0x3004)!=Rc95LdrSuccess)return 0;
    plan=Rc95LdrHiberStagePlan(&stage,&count);
    if(!plan||count!=5||!ApplyRelocation(&stage,ram,sizeof(memory))||
       memcmp(ram+0x3000,expected,sizeof(expected)))return 0;
    /* Use the actual v5 decoder with overlapping data allocation. */
    memset(&p,0,sizeof(p));memset(&q,0,sizeof(q));
    p.StructureSize=sizeof(p);p.Version=RC95LDR_WINLOAD_ABI_VERSION;
    p.OpenFile=OpenFile;p.ReadFileAt=ReadFile;p.CloseFile=CloseFile;
    p.InspectHiberRange=ValidateRange;p.InspectHiberTopology=InspectTopology;
    q.StructureSize=sizeof(q);q.Version=RC95LDR_WINLOAD_ABI_VERSION;
    TopologyStatus=Rc95LdrSuccess;
    MapCalls=RestoreCalls=0;
    stage.DataMapping=ram+0x4000;stage.DataBase=0x4000;stage.DataCapacity=0x9000;
    if(!BuildSmpImage(4,0))return 0;
    if(Rc95LdrQueryHiberRequirements(&p,&q,ranges,2,stage.Reserved,
        0x100000,0x300000,&req)!=Rc95LdrSuccess||req.ArenaBase!=0x110000||
        MapCalls||RestoreCalls)return 0;
    if(Rc95LdrStageHibernationImage(&p,&q,&stage)!=Rc95LdrSuccess||!stage.Sealed)
        return 0;
    if(req.DataBytes!=stage.DataUsed||req.Pages!=stage.Count||
       req.ArenaBytes>stage.Capacity)return 0;
    {
        RC95_HIBER_SMP_RECORD record;
        TEST_HIBER_HEADER *h=(TEST_HIBER_HEADER*)Image;
        uint8_t *loc=Image+sizeof(*h)+sizeof(RC95_HIBER_SMP_TABLE);
        size_t off=h->MachineType==RC95LDR_HIBER_MACHINE_AMD64?0x10:0x2d4;
        memcpy(&record,loc,sizeof(record));
        record.State[off+1]^=0x10;
        record.Checksum=Rc95HiberSmpChecksum(&record,sizeof(record),
            offsetof(RC95_HIBER_SMP_RECORD,Checksum));
        memcpy(loc,&record,sizeof(record));
        if(Rc95LdrInspectHibernation(&p,&q)!=Rc95LdrUnsupported)return 0;
        if(!BuildSmpImage(4,0))return 0;
        memcpy(&record,loc,sizeof(record));
        off=h->MachineType==RC95LDR_HIBER_MACHINE_AMD64?0x124:0xc0;
        record.State[off+1]|=2;
        record.Checksum=Rc95HiberSmpChecksum(&record,sizeof(record),
            offsetof(RC95_HIBER_SMP_RECORD,Checksum));
        memcpy(loc,&record,sizeof(record));
        if(Rc95LdrInspectHibernation(&p,&q)!=Rc95LdrCorruptData)return 0;
        if(!BuildSmpImage(4,0))return 0;
    }
    if(Rc95LdrQueryHiberRequirements(&p,&q,ranges,2,stage.Reserved,
        0x100000,0x110000,&req)!=Rc95LdrOutOfMemory||req.ArenaBase)return 0;
    r=(RC95LDR_HIBER_COPY*)Rc95LdrHiberStageRecords(&stage);
    for(i=0;i<stage.Count;i++) {
        if(r[i].Destination>sizeof(memory)-4096)return 0;
    }
    if(!ApplyRelocation(&stage,ram,sizeof(memory)))return 0;
    memcpy(&one,ram+stage.ResumeFlag,4);
    if(one!=1)return 0;
    return 1;
}



int main(void)
{
    unsigned i;
    if(sizeof(RC95_HIBER_SMP_TABLE)!=40 || sizeof(RC95_HIBER_SMP_RECORD)!=2080 ||
       Rc95HiberSmpTableSize(64)!=131080 || Rc95HiberSmpTableSize(65) ||
       Rc95HiberSmpTableSize(1) || Rc95HiberSmpTableSize(0)) {
        puts("SMP wire layout or bounds failed");return 1;
    }
    if(!TestCapabilities())return 1;
    if(!TestRelocation()){puts("overlap/zero relocation failed");return 1;}
    if(!TestIsolatedStage()){puts("isolated memory staging failed");return 1;}
    if(!TestNativeInspection()){puts("native scoped inspection failed");return 1;}
    if(!RunTest(100,2)||!RunTest(100,4)||!RunTest(100,64)) {
        puts("valid v5 SMP prefix was not recognized safely");return 1;
    }
    for(i=1;i<=15;i++) {
        if(!RunTest(100+(int)i,4)) {
            printf("malformed SMP prefix case %u failed\n",i); return 1;
        }
    }
    if(!RunTest(0,0)){puts("compressed hibernation restore test failed");return 1;}
    if(!RunTest(1,0)){puts("hibernation checksum rejection test failed");return 1;}
    if(!RunTest(2,0)){puts("invalid LZ back-reference rejection test failed");return 1;}
    if(!RunTest(3,0)){puts("unused LZ control-bit rejection test failed");return 1;}
    if(!RunTest(4,0)){puts("hibernation header checksum rejection test failed");return 1;}
    if(!RunTest(5,0)){puts("truncated LZ stream rejection test failed");return 1;}
    if(!RunTest(6,0)){puts("invalid decoded chunk length rejection test failed");return 1;}
    if(!RunTest(7,0)){puts("unknown hibernation flags rejection failed");return 1;}
    if(!RunTest(8,0)){puts("incorrect page count rejection failed");return 1;}
    if(!RunTest(9,0)){puts("missing UP contract flag rejection failed");return 1;}
    if(!RunTest(10,0)){puts("unsupported SMP image rejection failed");return 1;}
    if(!RunTest(11,0)){puts("unknown processor flags rejection failed");return 1;}
    if(!RunTest(12,0)){puts("reserved CPU contract field rejection failed");return 1;}
    if(!RunTest(13,0)){puts("oversized processor count rejection failed");return 1;}
    if(!RunTest(14,0)){puts("zero-processor image rejection failed");return 1;}
    if(!RunTest(15,0)){puts("inconsistent UP processor count rejection failed");return 1;}
    if(!RunTest(-3,0)){puts("preallocated hibernation file restore failed");return 1;}
    if(!RunTest(-4,0)){puts("committed image detection failed");return 1;}
    if(!RunTest(-1,0)){puts("uncompressed hibernation restore test failed");return 1;}
    if(!RunTest(-2,0)){puts("physical mapping failure propagation test failed");return 1;}
    if(!RunTest(0,1)){puts("alternate paging mode restore failed");return 1;}
#if defined(_M_AMD64)||defined(_M_X64)||defined(_AMD64_)||defined(__x86_64__)||defined(__amd64__)
    if(!RunTest(0,2)){puts("NX execution rejection failed");return 1;}
    if(!RunTest(0,3)){puts("missing execution mapping rejection failed");return 1;}
    if(!RunTest(0,4)){puts("read-only stack rejection failed");return 1;}
#endif
    puts("RC95 hibernation resume tests passed");
    return 0;
}
