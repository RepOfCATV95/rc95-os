/*
 * RC95-OS native hibernation reader. This code restores hiberfil.sys directly
 * from winload; it never resolves or launches winresume.exe/winresume.efi.
 */
#include "rc95ldrwinload.h"
#include "rc95ldrhiberstage.h"
#include "rc95ldrmemorymap.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <reactos/hibersmpformat.h>

#define H_SIG 0x72626968u
#define H_VER 4u
#define H_KNOWN_FLAGS 0x3fu
#define H_CPU_VER 1u
#define H_CPU_MAX 2048u
#define H_PAGE 4096u
#define H_CHUNK_BYTES (64u * 1024u)
#define H_COMPRESSED 0x80000000u
#define H_LENGTH 0x7fffffffu
#define H_STORED_MAX (H_CHUNK_BYTES + H_CHUNK_BYTES / 8u + 20u)
#define H_PATH_MAX 1024u
#if defined(_M_AMD64)||defined(_M_X64)||defined(_AMD64_)||defined(__x86_64__)||defined(__amd64__)
#define H_PROCESSOR_STATE_SIZE 0x5B0u
#elif defined(_M_IX86)||defined(_X86_)||defined(__i386__)||defined(i386)
#define H_PROCESSOR_STATE_SIZE 0x320u
#else
#define H_PROCESSOR_STATE_SIZE 0u
#endif

typedef struct _H_HEADER {
    uint32_t Signature, Version, HeaderSize, MachineType, PageSize;
    uint32_t PageCountLow, PageCountHigh, PayloadSizeLow, PayloadSizeHigh;
    uint32_t Flags, CheckSum, RtcTime[8];
    uint32_t CpuStateVersion, CpuStateSize, ProcessorCount;
    uint32_t FxStateOffset, FxStateSize, Reserved;
    uint64_t ResumeFlagPhysicalAddress;
    uint8_t CpuState[H_CPU_MAX];
} H_HEADER;
typedef struct _H_CHUNK { uint64_t PhysicalAddress; uint32_t Length, CheckSum; } H_CHUNK;

#if defined(_MSC_VER)
__declspec(align(16)) static H_HEADER g_Header;
#else
static H_HEADER g_Header __attribute__((aligned(16)));
#endif
#if defined(_MSC_VER)
__declspec(align(16)) static uint8_t g_ResumeState[H_CPU_MAX];
#else
static uint8_t g_ResumeState[H_CPU_MAX] __attribute__((aligned(16)));
#endif
static uint8_t g_Stored[H_STORED_MAX];
static uint8_t g_Decoded[H_CHUNK_BYTES];
/* The reader already owns a single image's global staging buffers.
 * Inspection is synchronous and is never allowed to enter the write pass. */
static int g_InspectOnly;
static uint64_t HDataStart(void)
{
    return sizeof(g_Header)+(g_Header.Version==RC95_HIBER_SMP_VERSION?g_Header.Reserved:0u);
}

static uint32_t HChecksum(const void *p, size_t n)
{
    const uint8_t *bytes=(const uint8_t *)p;
    uint32_t v=0, word; size_t i;
    for(i=0;i<n/4u;i++) {
        memcpy(&word,bytes+i*4u,sizeof(word));
        v^=word;
    }
    return v;
}
static uint32_t HHeaderChecksum(const H_HEADER *h)
{
    const uint8_t *bytes=(const uint8_t *)h;
    size_t skip=offsetof(H_HEADER,CheckSum), i;
    uint32_t v=0, word;
    /* Read the packed on-disk bytes with memcpy.  Casting the structure to
       uint32_t* can violate effective-type/aliasing rules for CpuState[]. */
    for(i=0;i<sizeof(*h);i+=sizeof(word)) {
        if(i==skip) continue;
        memcpy(&word,bytes+i,sizeof(word));
        v^=word;
    }
    return v;
}
static int HRead(const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_FILE *f,
                 uint64_t off,void *b,size_t n)
{
    if(off>f->FileSize || (uint64_t)n>f->FileSize-off) return 0;
    return Rc95LdrWinloadFileReadAt(p,f,off,b,n)==Rc95LdrSuccess;
}

/* Validate the complete bounded prefix, then optionally attest firmware
 * identity. A valid prefix alone does not authorize a destructive restore. */
static RC95LDR_STATUS HValidateSmpPrefix(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *file, uint64_t payload)
{
    RC95_HIBER_SMP_TABLE table;
    RC95_HIBER_SMP_RECORD record;
    uint8_t seen[255]={0};
    uint32_t ids[RC95_HIBER_SMP_MAX_CPUS], i, size=g_Header.Reserved;
    uint64_t offset=sizeof(g_Header);
    const uint32_t required=RC95LDR_HIBER_FLAG_IMAGE_COMPLETE |
        RC95LDR_HIBER_FLAG_HAS_CPU_STATE | RC95LDR_HIBER_FLAG_HAS_FPU_STATE |
        RC95LDR_HIBER_FLAG_HAS_FX_STATE | RC95_HIBER_SMP_FLAG;
    if ((g_Header.Flags & required)!=required ||
        (g_Header.Flags & ~(required | RC95LDR_HIBER_FLAG_HAS_RTC_TIME)) ||
        g_Header.CpuStateVersion!=H_CPU_VER ||
        !H_PROCESSOR_STATE_SIZE || g_Header.CpuStateSize!=H_PROCESSOR_STATE_SIZE ||
        g_Header.FxStateOffset!=g_Header.CpuStateSize || g_Header.FxStateSize!=512u ||
        (g_Header.ResumeFlagPhysicalAddress&3u) || !g_Header.ResumeFlagPhysicalAddress ||
        !size || size!=Rc95HiberSmpTableSize(g_Header.ProcessorCount) ||
        payload<=size || payload-size<sizeof(H_CHUNK)+1u ||
        !HRead(p,file,offset,&table,sizeof(table)) ||
        !Rc95HiberSmpTableValid(&table,g_Header.ProcessorCount,size))
        return Rc95LdrCorruptData;
    seen[table.BspApicId]=1; ids[0]=table.BspApicId;
    offset+=sizeof(table);
    for (i=1;i<table.ProcessorCount;++i,offset+=sizeof(record)) {
        if (!HRead(p,file,offset,&record,sizeof(record)) ||
            !Rc95HiberSmpRecordValid(&record,i,g_Header.CpuStateSize) ||
            seen[record.ApicId])
            return Rc95LdrCorruptData;
        seen[record.ApicId]=1; ids[i]=record.ApicId;
    }
    if(p->StructureSize>=sizeof(*p) && p->InspectHiberTopology)
        return p->InspectHiberTopology(p->HiberInspectionContext,ids,
            table.ProcessorCount,((uint64_t)table.ApicBaseHigh<<32)|table.ApicBaseLow);
    return Rc95LdrUnsupported;
}

/* A retained, preallocated hiberfile is not itself a resume request. */
RC95LDR_STATUS Rc95LdrProbeHibernationImage(
    const RC95LDR_WINLOAD_PLATFORM *p, const uint16_t *path, int *complete)
{
    static const uint16_t defaultPath[]={'\\','h','i','b','e','r','f','i','l','.','s','y','s',0};
    RC95LDR_WINLOAD_FILE file;
    RC95LDR_STATUS status;
    if(!p || !complete) return Rc95LdrInvalidParameter;
    *complete=0;
    memset(&file,0,sizeof(file));
    status=Rc95LdrWinloadFileOpen(p,path?path:defaultPath,&file);
    if(status==Rc95LdrNotFound) return Rc95LdrSuccess;
    if(status!=Rc95LdrSuccess) return status;
    /* Read only the fixed prefix here: a truncated committed image must
       still block cold boot rather than be mistaken for an absent image. */
    if(file.FileSize>=offsetof(H_HEADER,Flags)+sizeof(g_Header.Flags)) {
        if(!HRead(p,&file,0,&g_Header,offsetof(H_HEADER,Flags)+sizeof(g_Header.Flags)))
            status=Rc95LdrIoError;
        else if(g_Header.Signature==H_SIG &&
                (g_Header.Flags&RC95LDR_HIBER_FLAG_IMAGE_COMPLETE))
            *complete=1; /* Even an incompatible/corrupt complete image blocks cold boot. */
    }
    Rc95LdrWinloadFileClose(p,&file);
    return status;
}

/* Exact inverse of PopHiberLzCompress in ntoskrnl/po/hiber.c. */
static int HLzDecode(const uint8_t *in,size_t inLen,uint8_t *out,size_t outLen)
{
    size_t ip=0,op=0;
    if(!in||!out||!inLen||!outLen) return 0;
    while(ip<inLen && op<outLen) {
        uint8_t control=in[ip++]; unsigned token;
        for(token=0;token<8 && op<outLen;token++) {
            if(control&(1u<<token)) {
                uint16_t code; size_t offset,length,i;
                if(inLen-ip<2) return 0;
                code=(uint16_t)(in[ip]|((uint16_t)in[ip+1]<<8)); ip+=2;
                offset=(size_t)(code&0x0fffu)+1u;
                length=(size_t)(code>>12)+3u;
                if(offset>op || length>outLen-op) return 0;
                for(i=0;i<length;i++) out[op+i]=out[op+i-offset];
                op+=length;
            } else {
                if(ip>=inLen) return 0;
                out[op++]=in[ip++];
            }
            /* The kernel encoder zeroes unused control bits in the final
               token group. Reject hidden tokens beyond the declared output. */
            if(op==outLen && token<7 &&
               (control & (uint8_t)(0xFFu << (token+1u)))!=0)
                return 0;
        }
    }
    return ip==inLen && op==outLen;
}
/* Secondary guard for restore-window mappings that alias live staging
   storage directly. Physical aliases must still be excluded by the
   platform's ValidateResumeRange implementation. */
static int HOverlap(const void *Mapping, size_t Length,
                    const void *Buffer, size_t BufferLength)
{
    uintptr_t A=(uintptr_t)Mapping, B=(uintptr_t)Buffer;
    if(!Length || !BufferLength) return 0;
    if(Length-1u>UINTPTR_MAX-A || BufferLength-1u>UINTPTR_MAX-B)
        return 1;
    return A<=B ? B-A<Length : A-B<BufferLength;
}

static int HStagingOverlap(const void *Mapping, size_t Length)
{
    return HOverlap(Mapping,Length,&g_Header,sizeof(g_Header)) ||
           HOverlap(Mapping,Length,g_ResumeState,sizeof(g_ResumeState)) ||
           HOverlap(Mapping,Length,g_Stored,sizeof(g_Stored)) ||
           HOverlap(Mapping,Length,g_Decoded,sizeof(g_Decoded));
}

static int HRange(const RC95LDR_WINLOAD_PLATFORM *p,uint64_t base,uint32_t len)
{
    if(!len || (base&(H_PAGE-1u)) || (len&(H_PAGE-1u)) ||
       base>UINT64_MAX-len) return 0;
#if defined(_M_IX86) || defined(_X86_) || defined(__i386__) || defined(i386)
    if(base>=0x100000000ULL || (uint64_t)len>0x100000000ULL-base) return 0;
#elif defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
    if(base>=(1ULL<<40) || (uint64_t)len>(1ULL<<40)-base) return 0;
#endif
    if(g_InspectOnly)
        return p->InspectHiberRange(p->HiberInspectionContext,base,len)==Rc95LdrSuccess;
    return p->ValidateResumeRange(p->Context,base,len)==Rc95LdrSuccess;
}
/* Canonicality depends on the saved paging mode, not the build target. */
static int HCanonical(uint64_t Address, unsigned Bits)
{
    uint64_t Upper = Address >> (Bits - 1u);
    return Upper == 0 || Upper == (UINT64_MAX >> (Bits - 1u));
}

extern RC95LDR_STATUS Rc95LdrResumeCapabilityPreflight(uint32_t Machine, uint64_t Cr4, uint32_t Flags);
extern RC95LDR_STATUS Rc95LdrResumePagingPreflight(uint32_t Machine, uint64_t SavedCr4);

static int HNativeStateValid(const RC95LDR_WINLOAD_PLATFORM *p,uint32_t machine,
    const uint8_t *state,uint32_t size,uint32_t f,uint32_t fxOffset,uint32_t fxSize)
{
    if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
        uint64_t cr3, cr4, rip, rsp, cr0;
        unsigned Bits;
        if(size!=0x5b0u ||
           (f&(RC95LDR_HIBER_FLAG_HAS_FPU_STATE|RC95LDR_HIBER_FLAG_HAS_FX_STATE)) !=
           (RC95LDR_HIBER_FLAG_HAS_FPU_STATE|RC95LDR_HIBER_FLAG_HAS_FX_STATE))
            return 0;
        memcpy(&cr0,state,sizeof(cr0));
        memcpy(&cr3,state+0x10,sizeof(cr3));
        memcpy(&cr4,state+0x18,sizeof(cr4));
        memcpy(&rsp,state+0x178,sizeof(rsp));
        memcpy(&rip,state+0x1d8,sizeof(rip));
        Bits = (cr4 & (1ULL << 12)) ? 57u : 48u;
        if ((cr4 & (1ULL << 17)) || /* PCID restore is not implemented. */
            !(cr0 & (1ULL << 31)) || !(cr0 & 1u) ||
            !(cr4 & (1ULL << 5)) || !rip || rsp < 40u ||
            !HCanonical(rip,Bits) || !HCanonical(rsp,Bits) ||
            !HCanonical(rsp-40u,Bits) ||
            (cr3 & 0xfe7ULL) || !(cr3 & ~4095ULL) ||
            !HRange(p,cr3 & ~4095ULL,H_PAGE)) return 0;
        /* Platform processor-state validation must also attest that the
           active paging mode matches, or provide a safe transition. */
    } else {
        uint32_t cr0, cr3, cr4, root;
        if(size!=0x320u) return 0;
        memcpy(&cr0,state+0x2cc,sizeof(cr0));
        memcpy(&cr3,state+0x2d4,sizeof(cr3));
        memcpy(&cr4,state+0x2d8,sizeof(cr4));
        /* IA-32 requires protected paging; LA57 and PCID are not
           supported by the 32-bit resume trampoline. */
        if((cr0 & 0x80000001u)!=0x80000001u ||
           (cr4 & ((1u<<12)|(1u<<17)))) return 0;
        /* CR3 PWT/PCD are legal in both modes. PAE roots are
           32-byte aligned, legacy roots are 4-KiB aligned. */
        if(cr4 & (1u<<5)) {
            if(cr3 & 7u) return 0;
            root=cr3 & ~31u;
        } else {
            if(cr3 & 0xfe7u) return 0;
            root=cr3 & ~4095u;
        }
        if(!root || !HRange(p,root & ~4095u,H_PAGE)) return 0;
    }
    if(f&RC95LDR_HIBER_FLAG_HAS_FX_STATE) {
        if(!(f&RC95LDR_HIBER_FLAG_HAS_FPU_STATE) ||
           fxSize!=512u ||
           fxOffset!=size ||
           fxOffset>H_CPU_MAX ||
           fxSize>H_CPU_MAX-fxOffset)
            return 0;
    } else if(fxOffset || fxSize) return 0;
    if(g_InspectOnly) return 1;
    return p->ValidateResumeProcessorState(p->Context,machine,state,
        size,f,fxOffset,fxSize)
        ==Rc95LdrSuccess;
}

static int HStateValid(const RC95LDR_WINLOAD_PLATFORM *p,uint32_t machine)
{
    uint32_t f=g_Header.Flags;
    const uint32_t common=RC95LDR_HIBER_FLAG_HAS_RTC_TIME |
        RC95LDR_HIBER_FLAG_IMAGE_COMPLETE | RC95LDR_HIBER_FLAG_HAS_CPU_STATE |
        RC95LDR_HIBER_FLAG_HAS_FX_STATE | RC95LDR_HIBER_FLAG_HAS_FPU_STATE;
    if(g_Header.CpuStateVersion!=H_CPU_VER ||
       g_Header.CpuStateSize!=H_PROCESSOR_STATE_SIZE || !H_PROCESSOR_STATE_SIZE ||
       !(f&RC95LDR_HIBER_FLAG_HAS_CPU_STATE) ||
       (g_Header.ResumeFlagPhysicalAddress&3u) ||
       !g_Header.ResumeFlagPhysicalAddress)
        return 0;
    if(g_Header.Version==H_VER) {
        if((f&~(common|RC95LDR_HIBER_FLAG_UNIPROCESSOR)) || g_Header.Reserved ||
           g_Header.ProcessorCount!=1 || !(f&RC95LDR_HIBER_FLAG_UNIPROCESSOR))
            return 0;
    } else if((f&~(common|RC95_HIBER_SMP_FLAG)) || !(f&RC95_HIBER_SMP_FLAG))
        return 0;
    return HNativeStateValid(p,machine,g_Header.CpuState,g_Header.CpuStateSize,
        f,g_Header.FxStateOffset,g_Header.FxStateSize);
}

static RC95LDR_STATUS HChunk(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t *offset,uint64_t remain,
    H_CHUNK *chunk,uint32_t *plainLen)
{
    uint32_t stored,plain; int compressed;
    if(remain<sizeof(*chunk)||!HRead(p,f,*offset,chunk,sizeof(*chunk)))
        return Rc95LdrCorruptData;
    *offset+=sizeof(*chunk); remain-=sizeof(*chunk);
    compressed=(chunk->Length&H_COMPRESSED)!=0;
    stored=chunk->Length&H_LENGTH;
    if(!stored||stored>H_STORED_MAX||stored>remain) return Rc95LdrCorruptData;
    if(!HRead(p,f,*offset,g_Stored,stored)) return Rc95LdrIoError;
    *offset+=stored;
    if(compressed) {
        if(stored<4) return Rc95LdrCorruptData;
        memcpy(&plain,g_Stored,4);
        if(!plain||plain>H_CHUNK_BYTES||(plain&(H_PAGE-1u))||
           !HLzDecode(g_Stored+4,stored-4,g_Decoded,plain))
            return Rc95LdrCorruptData;
    } else {
        plain=stored;
        if(plain>H_CHUNK_BYTES||(plain&(H_PAGE-1u))) return Rc95LdrCorruptData;
        memcpy(g_Decoded,g_Stored,plain);
    }
    if((((uint32_t)chunk->PhysicalAddress ^
         (uint32_t)(chunk->PhysicalAddress>>32) ^ plain ^
         HChecksum(g_Decoded,plain)) != chunk->CheckSum))
        return Rc95LdrCorruptData;
    *plainLen=plain; return Rc95LdrSuccess;
}
static uint32_t HProgress(uint64_t done,uint64_t total,uint32_t base,uint32_t span)
{
    uint64_t unit=total/span, percent;
    if(!total)return base;
    percent=unit?done/unit:(done*span)/total;
    if(percent>span)percent=span;
    return base+(uint32_t)percent;
}
typedef struct _H_LAYOUT {
    const RC95LDR_WINLOAD_MEMORY_RANGE *Ranges;
    size_t Count, Reserved;
    uint64_t Min, Max;
    RC95LDR_HIBER_REQUIREMENTS *Result;
} H_LAYOUT;

/* Find a page-aligned slice in an image gap, within current conventional
 * RAM and outside every contradictory non-available firmware descriptor.
 * The native exact allocator independently rechecks live allocations. */
static void HConsiderGap(H_LAYOUT *l,uint64_t lo,uint64_t hi)
{
    size_t i,j;
    uint64_t need=l->Result->ArenaBytes;
    if(l->Result->ArenaBase||lo>=hi)return;
    if(lo<l->Min)lo=l->Min;
    if(hi>l->Max)hi=l->Max;
    for(i=0;i<l->Count;++i) {
        const RC95LDR_WINLOAD_MEMORY_RANGE *r=&l->Ranges[i];
        uint64_t base,end;
        if(r->Type!=Rc95LdrFirmwareMemoryAvailable)continue;
        base=lo>r->Base?lo:r->Base;
        end=hi<r->Base+r->Length?hi:r->Base+r->Length;
        if(base>UINT64_MAX-(H_PAGE-1u))continue;
        base=(base+H_PAGE-1u)&~(uint64_t)(H_PAGE-1u);
        while(base<end&&need<=end-base) {
            uint64_t next=base;
            for(j=0;j<l->Count;++j) {
                const RC95LDR_WINLOAD_MEMORY_RANGE *o=&l->Ranges[j];
                if(o->Type!=Rc95LdrFirmwareMemoryAvailable&&
                   base<o->Base+o->Length&&o->Base<base+need&&
                   o->Base+o->Length>next)next=o->Base+o->Length;
            }
            if(next==base) {
                if(!l->Result->ArenaBase||base<l->Result->ArenaBase)
                    l->Result->ArenaBase=base;
                break;
            }
            if(next>UINT64_MAX-(H_PAGE-1u))break;
            base=(next+H_PAGE-1u)&~(uint64_t)(H_PAGE-1u);
        }
    }
}

static RC95LDR_STATUS HValidatePayload(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t expectedPages,
    const RC95LDR_TEXTUI *ui, const RC95LDR_HIBER_STAGE *stage, H_LAYOUT *layout)
{
    uint64_t off=HDataStart(),used=0,pages=0,previousEnd=0;
    uint64_t root=0, flag=g_Header.ResumeFlagPhysicalAddress & ~4095ULL;
    int rootSeen=0, flagSeen=0;
    if(g_Header.MachineType==RC95LDR_HIBER_MACHINE_AMD64)
        memcpy(&root,g_Header.CpuState+0x10,sizeof(root));
    else {
        uint32_t root32;
        memcpy(&root32,g_Header.CpuState+0x2d4,sizeof(root32));
        root=root32;
    }
    root &= ~4095ULL;
    if(layout) {
        RC95LDR_STATUS s=Rc95LdrHiberRelocationBytes(expectedPages,layout->Reserved,
                                                  &layout->Result->ArenaBytes);
        if(s!=Rc95LdrSuccess)return s;
    }
    while(used<payload) {
        H_CHUNK ch; uint32_t plain; RC95LDR_STATUS s;
        s=HChunk(p,f,&off,payload-used,&ch,&plain); if(s!=Rc95LdrSuccess)return s;
        if(ch.PhysicalAddress<previousEnd||!HRange(p,ch.PhysicalAddress,plain)||
           (stage&&!Rc95LdrHiberStageDisjoint(stage,ch.PhysicalAddress,plain)))
            return Rc95LdrOutOfBounds;
        if(layout) {
            uint32_t i,j;
            HConsiderGap(layout,previousEnd,ch.PhysicalAddress);
            for(i=0;i<plain;i+=H_PAGE) {
                int materialized=(ch.PhysicalAddress+i)==flag;
                if(!materialized)for(j=0;j<H_PAGE;++j)
                    if(g_Decoded[i+j]){materialized=1;break;}
                if(materialized) {
                    if(layout->Result->DataBytes>UINT64_MAX-H_PAGE)
                        return Rc95LdrIntegerOverflow;
                    layout->Result->DataBytes+=H_PAGE;
                }
            }
        }
        previousEnd=ch.PhysicalAddress+plain;
        if(root>=ch.PhysicalAddress && root<previousEnd) rootSeen=1;
        if(flag>=ch.PhysicalAddress && flag<previousEnd) {
            uint32_t savedFlag;
            memcpy(&savedFlag,g_Decoded+(size_t)(g_Header.ResumeFlagPhysicalAddress-
                ch.PhysicalAddress),sizeof(savedFlag));
            if(savedFlag!=0) return Rc95LdrCorruptData;
            flagSeen=1;
        }
        if (pages > expectedPages || plain / H_PAGE > expectedPages-pages)
            return Rc95LdrCorruptData;
        pages += plain / H_PAGE;
        used=off-HDataStart();
        if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,
            "Validating hibernation memory chunks",
            HProgress(used,payload,5u,40u));
    }
    if(used!=payload||pages!=expectedPages||!rootSeen||!flagSeen)
        return Rc95LdrCorruptData;
    if(layout) {
        HConsiderGap(layout,previousEnd,layout->Max);
        layout->Result->Pages=pages;
        if(!layout->Result->ArenaBase)return Rc95LdrOutOfMemory;
    }
    return Rc95LdrSuccess;
}

/* Read a paging structure from the image, not from live physical RAM.
 * Bounded depth and entry counts prevent recursive cycles. */
static RC95LDR_STATUS HPaeRead(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t address,
    uint64_t *entries,unsigned count)
{
    uint64_t off=HDataStart(),end=off+payload;
    while(off<end) {
        H_CHUNK ch; uint32_t plain;
        RC95LDR_STATUS s=HChunk(p,f,&off,end-off,&ch,&plain);
        if(s!=Rc95LdrSuccess)return s;
        if(!HRange(p,ch.PhysicalAddress,plain))return Rc95LdrOutOfBounds;
        if(address>=ch.PhysicalAddress &&
           address-ch.PhysicalAddress<plain &&
           count*8u<=plain-(address-ch.PhysicalAddress)) {
            memcpy(entries,g_Decoded+(size_t)(address-ch.PhysicalAddress),count*8u);
            return Rc95LdrSuccess;
        }
        if(ch.PhysicalAddress>address)break;
    }
    return Rc95LdrCorruptData;
}

/* Conservative v4 policy: until saved NXE and MAXPHYADDR are available,
 * reject NX-marked present entries and table addresses above 4 GiB.
 * Leaf mappings may describe MMIO and need not occur in the payload. */
static RC95LDR_STATUS HPaeValidate(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload)
{
    uint32_t cr3,cr4;
    uint64_t pdpt[4],pd[512],pt[512];
    unsigned i,j,k;
    RC95LDR_STATUS s;
    memcpy(&cr3,g_Header.CpuState+0x2d4,4);
    memcpy(&cr4,g_Header.CpuState+0x2d8,4);
    if(!(cr4 & 32u))return Rc95LdrSuccess;
    s=HPaeRead(p,f,payload,cr3 & ~31u,pdpt,4);
    if(s!=Rc95LdrSuccess)return s;
    for(i=0;i<4;i++) {
        uint64_t e=pdpt[i];
        if(!(e&1u))continue;
        if(e & ~0x00000000fffffe19ULL)return Rc95LdrCorruptData;
        s=HPaeRead(p,f,payload,e & 0xfffff000ULL,pd,512);
        if(s!=Rc95LdrSuccess)return s;
        for(j=0;j<512;j++) {
            e=pd[j];
            if(!(e&1u))continue;
            if(e & 0xffffffff00000000ULL)return Rc95LdrCorruptData;
            if(e & 128u) {
                if(e & 0x001fe000ULL)return Rc95LdrCorruptData;
                continue;
            }
            s=HPaeRead(p,f,payload,e & 0xfffff000ULL,pt,512);
            if(s!=Rc95LdrSuccess)return s;
            for(k=0;k<512;k++)
                if((pt[k]&1u) && (pt[k]&0xffffffff00000000ULL))
                    return Rc95LdrCorruptData;
        }
    }
    return Rc95LdrSuccess;
}


/* Translate a saved linear address under the conservative v4 PAE policy.
 * Access contains the effective R/W and U/S bits (NX is rejected). */
static RC95LDR_STATUS HPaeTranslate(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint32_t cr3,
    uint32_t va,uint64_t *physical,uint32_t *access)
{
    uint64_t e;
    RC95LDR_STATUS s;
    s=HPaeRead(p,f,payload,(cr3 & ~31u)+8u*(va>>30),&e,1);
    if(s!=Rc95LdrSuccess)return s;
    if(!(e&1u) || (e & ~0x00000000fffffe19ULL))return Rc95LdrCorruptData;
    s=HPaeRead(p,f,payload,(e & 0xfffff000ULL)+8u*((va>>21)&511u),&e,1);
    if(s!=Rc95LdrSuccess)return s;
    if(!(e&1u) || (e & 0xffffffff00000000ULL))return Rc95LdrCorruptData;
    *access=(uint32_t)e & 6u;
    if(e&128u) {
        if(e & 0x001fe000ULL)return Rc95LdrCorruptData;
        *physical=(e & 0xffe00000ULL)|(va & 0x1fffffu);
        return Rc95LdrSuccess;
    }
    s=HPaeRead(p,f,payload,(e & 0xfffff000ULL)+8u*((va>>12)&511u),&e,1);
    if(s!=Rc95LdrSuccess)return s;
    if(!(e&1u) || (e & 0xffffffff00000000ULL))return Rc95LdrCorruptData;
    *access &= (uint32_t)e & 6u;
    *physical=(e & 0xfffff000ULL)|(va & 4095u);
    return Rc95LdrSuccess;
}


/* Translate legacy 32-bit entries without assuming 8-byte alignment.
 * PSE-36 extensions are deliberately rejected by this v4 reader. */
static RC95LDR_STATUS HLegacyTranslate(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint32_t cr3,
    uint32_t cr4,uint32_t va,uint64_t *physical,uint32_t *access)
{
    uint64_t pair,address;
    uint32_t e;
    RC95LDR_STATUS s;
    address=(cr3 & ~4095u)+4u*(va>>22);
    s=HPaeRead(p,f,payload,address & ~7ULL,&pair,1);
    if(s!=Rc95LdrSuccess)return s;
    e=(uint32_t)(pair>>((address&4u)*8u));
    if(!(e&1u))return Rc95LdrCorruptData;
    *access=e&6u;
    if(e&128u) {
        if(!(cr4&16u)||(e&0x003fe000u))return Rc95LdrCorruptData;
        *physical=(e&0xffc00000u)|(va&0x3fffffu);
        return Rc95LdrSuccess;
    }
    address=(e&0xfffff000u)+4u*((va>>12)&1023u);
    s=HPaeRead(p,f,payload,address & ~7ULL,&pair,1);
    if(s!=Rc95LdrSuccess)return s;
    e=(uint32_t)(pair>>((address&4u)*8u));
    if(!(e&1u))return Rc95LdrCorruptData;
    *access &= e&6u;
    *physical=(e&0xfffff000u)|(va&4095u);
    return Rc95LdrSuccess;
}

/* AMD64 preflight requires active NXE. Accumulate XD across every
 * level; use the existing v4 physical-address ceiling of 40 bits. */
static RC95LDR_STATUS HLongTranslate(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t cr3,
    uint64_t cr4,uint64_t va,uint64_t *physical,uint32_t *access)
{
    unsigned level=(cr4&4096u)?5u:4u;
    uint64_t table=cr3&0x000000fffffff000ULL,e,mask;
    RC95LDR_STATUS s;
    if(!HCanonical(va,level==5u?57u:48u))return Rc95LdrCorruptData;
    *access=6u;
    for(;level;--level) {
        unsigned shift=12u+9u*(level-1u);
        s=HPaeRead(p,f,payload,table+8u*((va>>shift)&511u),&e,1);
        if(s!=Rc95LdrSuccess)return s;
        if(!(e&1u)||(e&0x000fff0000000000ULL))return Rc95LdrCorruptData;
        *access=(*access & (uint32_t)e & 6u)|(*access&8u)|
            ((e>>63)?8u:0u);
        if(level==1u || (e&128u)) {
            if(level>3u)return Rc95LdrCorruptData;
            mask=(1ULL<<shift)-1u;
            if(level>1u && (e&mask&~8191ULL))return Rc95LdrCorruptData;
            *physical=(e&0x000000fffffff000ULL&~mask)|(va&mask);
            return Rc95LdrSuccess;
        }
        table=e&0x000000fffffff000ULL;
    }
    return Rc95LdrCorruptData;
}

static RC95LDR_STATUS HValidateExecution(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint32_t machine,const uint8_t *state)
{
    uint64_t cr3=0,cr4=0,ip=0,sp=0,va[3],physical,word;
    uint32_t access,frame;
    unsigned i;
    RC95LDR_STATUS s;
    if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
        memcpy(&cr3,state+0x10,8);
        memcpy(&cr4,state+0x18,8);
        memcpy(&ip,state+0x1d8,8);
        memcpy(&sp,state+0x178,8);
        frame=40;
    } else {
        uint32_t a,b,c,d;
        memcpy(&a,state+0x2d4,4);
        memcpy(&b,state+0x2d8,4);
        memcpy(&c,state+0xb8,4);
        memcpy(&d,state+0xc4,4);
        cr3=a;cr4=b;ip=c;sp=d;frame=12;
    }
    if(!ip||sp<frame)return Rc95LdrCorruptData;
    va[0]=ip;va[1]=sp-frame;va[2]=sp-1u;
    for(i=0;i<3;i++) {
        if(machine==RC95LDR_HIBER_MACHINE_AMD64)
            s=HLongTranslate(p,f,payload,cr3,cr4,va[i],&physical,&access);
        else if(cr4&32u)
            s=HPaeTranslate(p,f,payload,(uint32_t)cr3,(uint32_t)va[i],&physical,&access);
        else
            s=HLegacyTranslate(p,f,payload,(uint32_t)cr3,(uint32_t)cr4,(uint32_t)va[i],&physical,&access);
        if(s!=Rc95LdrSuccess)return s;
        if((access&4u)||(i?!(access&2u):(access&8u)))return Rc95LdrCorruptData;
        s=HPaeRead(p,f,payload,physical&~4095ULL,&word,1);
        if(s!=Rc95LdrSuccess)return s;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS HValidateSmpExecution(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *file,uint64_t payload,uint32_t machine)
{
    RC95_HIBER_SMP_RECORD record;
    uint64_t offset=sizeof(g_Header)+sizeof(RC95_HIBER_SMP_TABLE);
    uint32_t i;
    uint64_t bspCr4=0,bspCr3=0;
    uint32_t flags;
    if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
        memcpy(&bspCr4,g_Header.CpuState+0x18,8);
        memcpy(&bspCr3,g_Header.CpuState+0x10,8);
        memcpy(&flags,g_Header.CpuState+0x124,4);
    } else {
        uint32_t value;
        memcpy(&value,g_Header.CpuState+0x2d8,4); bspCr4=value;
        memcpy(&value,g_Header.CpuState+0x2d4,4); bspCr3=value;
        memcpy(&flags,g_Header.CpuState+0xc0,4);
    }
    if(flags&0x200u)return Rc95LdrCorruptData;
    if((bspCr4&(1u<<18)) || (machine==RC95LDR_HIBER_MACHINE_I386&&(bspCr4&32u)))
        return Rc95LdrUnsupported;
    for(i=1;i<g_Header.ProcessorCount;++i,offset+=sizeof(record)) {
        uint64_t cr4=0,cr3=0;
        RC95LDR_STATUS s;
        if(!HRead(p,file,offset,&record,sizeof(record))||
           !Rc95HiberSmpRecordValid(&record,i,H_PROCESSOR_STATE_SIZE))
            return Rc95LdrCorruptData;
        if(!HNativeStateValid(p,machine,record.State,record.StateSize,
            record.Flags,record.FxOffset,record.FxSize))return Rc95LdrCorruptData;
        if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
            memcpy(&cr4,record.State+0x18,8);
            memcpy(&cr3,record.State+0x10,8);
            memcpy(&flags,record.State+0x124,4);
        } else {
            uint32_t value;
            memcpy(&value,record.State+0x2d8,4);cr4=value;
            memcpy(&value,record.State+0x2d4,4);cr3=value;
            memcpy(&flags,record.State+0xc0,4);
        }
        if(flags&0x200u)return Rc95LdrCorruptData;
        if(cr3!=bspCr3)return Rc95LdrUnsupported;
        if((cr4&(1u<<18)) || ((cr4^bspCr4)&((1u<<12)|32u)))
            return Rc95LdrUnsupported;
        s=HValidateExecution(p,file,payload,machine,record.State);
        if(s!=Rc95LdrSuccess)return s;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS HRestorePayload(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t expectedPages,
    const RC95LDR_TEXTUI *ui)
{
    uint64_t off=HDataStart(),used=0,pages=0;
    uint64_t previousEnd=0;
    if(g_InspectOnly||g_Header.Version!=H_VER)return Rc95LdrUnsupported;
    while(used<payload) {
        H_CHUNK ch; uint32_t plain; void *mapping=NULL; RC95LDR_STATUS s;
        s=HChunk(p,f,&off,payload-used,&ch,&plain); if(s!=Rc95LdrSuccess)return s;
        if(ch.PhysicalAddress<previousEnd || !HRange(p,ch.PhysicalAddress,plain))
            return Rc95LdrOutOfBounds;
        previousEnd=ch.PhysicalAddress+plain;
        if(pages>expectedPages || plain/H_PAGE>expectedPages-pages)
            return Rc95LdrCorruptData;
        pages+=plain/H_PAGE;
        s=p->MapPhysicalRange(p->Context,ch.PhysicalAddress,plain,&mapping);
        if(s!=Rc95LdrSuccess||!mapping) {
            if(mapping)p->UnmapPhysicalRange(p->Context,mapping,plain);
            return s==Rc95LdrSuccess?Rc95LdrOutOfBounds:s;
        }
        if(HStagingOverlap(mapping,plain)) {
            p->UnmapPhysicalRange(p->Context,mapping,plain);
            return Rc95LdrOutOfBounds;
        }
        memcpy(mapping,g_Decoded,plain);
        p->UnmapPhysicalRange(p->Context,mapping,plain);
        used=off-HDataStart();
        if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,
            "Restoring RC95-OS memory pages",
            HProgress(used,payload,50u,49u));
    }
    return used==payload&&pages==expectedPages?Rc95LdrSuccess:Rc95LdrCorruptData;
}
static RC95LDR_STATUS HProcessImage(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request,int inspect,
    RC95LDR_HIBER_STAGE *stage, H_LAYOUT *layout)
{
    RC95LDR_WINLOAD_FILE file; uint16_t path[H_PATH_MAX];
    uint64_t payload,pages,flagPage; uint32_t machine,flagOffset,one=1;
    void *flagMap=NULL; RC95LDR_STATUS s; const RC95LDR_TEXTUI *ui=NULL;
    memset(&file,0,sizeof(file));
    g_InspectOnly=inspect;
    if(!p||!request||p->StructureSize<offsetof(RC95LDR_WINLOAD_PLATFORM,InspectHiberRange)||
       p->Version!=RC95LDR_WINLOAD_ABI_VERSION||
       request->StructureSize<sizeof(*request)||
       request->Version!=RC95LDR_WINLOAD_ABI_VERSION||!p->OpenFile||
       !p->ReadFileAt||!p->CloseFile||
       (inspect?(p->StructureSize<sizeof(*p)||!p->InspectHiberRange):(!p->ValidateResumeRange||
       !p->MapPhysicalRange||!p->UnmapPhysicalRange||
       !p->ValidateResumeProcessorState)))
        return Rc95LdrInvalidParameter;
    /* Drain provider-owned allocations before any hibernation image access.
       The release contract accepts a NULL preparation request. A failed
       recovery must never proceed to physical-memory restoration. */
    if(!inspect && p->ReleaseNativePreparation) {
        unsigned Attempt;
        void *Context=p->NativePreparationContext ?
            p->NativePreparationContext : p->Context;
        for(Attempt=0;Attempt<3u;++Attempt) {
            s=p->ReleaseNativePreparation(Context,NULL);
            if(s==Rc95LdrSuccess) break;
        }
        if(s!=Rc95LdrSuccess) return s;
    }
    if(request->StructureSize >= offsetof(RC95LDR_WINLOAD_REQUEST,HiberFilePath) +
                                  sizeof(request->HiberFilePath) &&
       request->HiberFilePath) {
        size_t n=0;
        while(request->HiberFilePath[n] && n<H_PATH_MAX-1u) {
            path[n]=request->HiberFilePath[n]; ++n;
        }
        if(request->HiberFilePath[n]) return Rc95LdrOutOfBounds;
        if(!n || (path[0]!='\\' && path[0]!='/'))
            return Rc95LdrInvalidParameter;
        path[n]=0;
    } else {
        static const uint16_t defaultPath[]={'\\','h','i','b','e','r','f','i','l','.','s','y','s',0};
        size_t i;
        for(i=0;defaultPath[i];++i) path[i]=defaultPath[i];
        path[i]=0;
    }
#if defined(_M_AMD64)||defined(_M_X64)||defined(_AMD64_)||defined(__x86_64__)||defined(__amd64__)
    machine=RC95LDR_HIBER_MACHINE_AMD64;
#elif defined(_M_IX86)||defined(_X86_)||defined(__i386__)||defined(i386)
    machine=RC95LDR_HIBER_MACHINE_I386;
#else
    return Rc95LdrUnsupported;
#endif
    if(p->StructureSize>=offsetof(RC95LDR_WINLOAD_PLATFORM,TextUi)+sizeof(p->TextUi) &&
       p->TextUi && Rc95LdrTextUiValidate(p->TextUi)==Rc95LdrSuccess)
        ui=p->TextUi;
    if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,"Checking the RC95-OS hibernation image",0);
    s=Rc95LdrWinloadFileOpen(p,path,&file);if(s!=Rc95LdrSuccess)return s;
    if(file.FileSize<sizeof(g_Header)||!HRead(p,&file,0,&g_Header,sizeof(g_Header))){
        s=Rc95LdrCorruptData;goto Done;
    }
    if(g_Header.Signature!=H_SIG||(g_Header.Version!=H_VER &&
       g_Header.Version!=RC95_HIBER_SMP_VERSION)||
       g_Header.HeaderSize!=sizeof(g_Header)||g_Header.MachineType!=machine||
       g_Header.PageSize!=H_PAGE||!(g_Header.Flags&RC95LDR_HIBER_FLAG_IMAGE_COMPLETE)||
       (g_Header.Flags&~(H_KNOWN_FLAGS | RC95_HIBER_SMP_FLAG))||
       (g_Header.Version==H_VER && g_Header.Reserved)||
       HHeaderChecksum(&g_Header)!=g_Header.CheckSum){
        s=Rc95LdrCorruptData;goto Done;
    }
    payload=((uint64_t)g_Header.PayloadSizeHigh<<32)|g_Header.PayloadSizeLow;
    pages=((uint64_t)g_Header.PageCountHigh<<32)|g_Header.PageCountLow;
    /* Both kernel image versions can use a preallocated physical file.
       PayloadSize is the logical end; the chunk validator checks that the
       entire declared payload is consumed without reading the stale tail. */
    if(!payload||!pages||payload>file.FileSize-sizeof(g_Header)){
        s=Rc95LdrCorruptData;goto Done;
    }
    if(g_Header.Version==RC95_HIBER_SMP_VERSION){
        s=HValidateSmpPrefix(p,&file,payload);
        if(s!=Rc95LdrSuccess)goto Done;
        payload-=g_Header.Reserved;
    }
    if(!HStateValid(p,machine)||
       !HRange(p,g_Header.ResumeFlagPhysicalAddress&~((uint64_t)H_PAGE-1u),H_PAGE)){
        s=Rc95LdrCorruptData;goto Done;
    }
    if(!inspect) {
        uint64_t SavedCr4=0;
        if(machine==RC95LDR_HIBER_MACHINE_AMD64)
            memcpy(&SavedCr4,g_Header.CpuState+0x18,sizeof(SavedCr4));
        else {
            uint32_t Cr4;
            memcpy(&Cr4,g_Header.CpuState+0x2d8,sizeof(Cr4));
            SavedCr4=Cr4;
        }
        s=Rc95LdrResumeCapabilityPreflight(machine,SavedCr4,g_Header.Flags);
        if(s!=Rc95LdrSuccess)goto Done;
        s=Rc95LdrResumePagingPreflight(machine,SavedCr4);
        if(s!=Rc95LdrSuccess)goto Done;
    }
    s=HValidatePayload(p,&file,payload,pages,ui,stage,layout);if(s!=Rc95LdrSuccess)goto Done;
    if(machine==RC95LDR_HIBER_MACHINE_I386) {
        s=HPaeValidate(p,&file,payload);
        if(s!=Rc95LdrSuccess)goto Done;
    }
    s=HValidateExecution(p,&file,payload,machine,g_Header.CpuState);
    if(s!=Rc95LdrSuccess)goto Done;
    if(g_Header.Version==RC95_HIBER_SMP_VERSION){
        s=HValidateSmpExecution(p,&file,payload,machine);
        if(s!=Rc95LdrSuccess)goto Done;
        if(!inspect){s=Rc95LdrUnsupported;goto Done;}
    }
    if(stage) {
        uint64_t off=HDataStart(), used=0;
        stage->ResumeFlag=g_Header.ResumeFlagPhysicalAddress;
        while(used<payload) {
            H_CHUNK ch; uint32_t plain;
            s=HChunk(p,&file,&off,payload-used,&ch,&plain);
            if(s!=Rc95LdrSuccess)goto Done;
            if(!HRange(p,ch.PhysicalAddress,plain)){s=Rc95LdrOutOfBounds;goto Done;}
            s=Rc95LdrHiberStageAppend(stage,ch.PhysicalAddress,g_Decoded,plain);
            if(s!=Rc95LdrSuccess)goto Done;
            used=off-HDataStart();
        }
        stage->Machine=machine; stage->Flags=g_Header.Flags;
        stage->StateSize=g_Header.CpuStateSize; stage->FxOffset=g_Header.FxStateOffset;
        memcpy(stage->State,g_Header.CpuState,sizeof(stage->State));
        s=Rc95LdrHiberStageSeal(stage,pages,g_Header.ResumeFlagPhysicalAddress);
        goto Done;
    }
    if(inspect){s=Rc95LdrSuccess;goto Done;}
    if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,"Restoring the RC95-OS memory image",50);
    /* Stage the native context separately: alignment of the enclosing
       on-disk header does not imply alignment of its CpuState member. */
    memcpy(g_ResumeState,g_Header.CpuState,sizeof(g_ResumeState));
    s=HRestorePayload(p,&file,payload,pages,ui);if(s!=Rc95LdrSuccess)goto Done;
    flagPage=g_Header.ResumeFlagPhysicalAddress&~((uint64_t)H_PAGE-1u);
    flagOffset=(uint32_t)(g_Header.ResumeFlagPhysicalAddress&(H_PAGE-1u));
    s=p->MapPhysicalRange(p->Context,flagPage,H_PAGE,&flagMap);
    if(s!=Rc95LdrSuccess||!flagMap){if(s==Rc95LdrSuccess)s=Rc95LdrOutOfBounds;goto Done;}
    if(HStagingOverlap(flagMap,H_PAGE)) {
        s=Rc95LdrOutOfBounds;goto Done;
    }
    memcpy((uint8_t*)flagMap+flagOffset,&one,sizeof(one));
    p->UnmapPhysicalRange(p->Context,flagMap,H_PAGE);flagMap=NULL;
    Rc95LdrWinloadFileClose(p,&file);memset(&file,0,sizeof(file));
    if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,"Restoring the saved processor state",100);
    /* The architecture trampoline is part of WINLOAD itself. Do not route
       this final transition through a firmware/FreeLoader platform shim. */
    s=Rc95LdrRestoreProcessorState(p->Context,machine,g_ResumeState,
        g_Header.CpuStateSize,g_Header.Flags,g_Header.FxStateOffset,
        g_Header.ResumeFlagPhysicalAddress);
    /* A successful architecture trampoline is non-returning. */
    return s==Rc95LdrSuccess?Rc95LdrUnsupported:s;
Done:
    if(flagMap)p->UnmapPhysicalRange(p->Context,flagMap,H_PAGE);
    Rc95LdrWinloadFileClose(p,&file);return s;
}


RC95LDR_STATUS Rc95LdrResumeFromHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request)
{
    return HProcessImage(p,request,0,NULL,NULL);
}

RC95LDR_STATUS Rc95LdrInspectHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request)
{
    return HProcessImage(p,request,1,NULL,NULL);
}

/* The caller owns an independently reserved arena. This function only
 * reads firmware files and fills that arena; it never maps destination RAM. */
RC95LDR_STATUS Rc95LdrStageHibernationImage(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request,
    RC95LDR_HIBER_STAGE *stage)
{
    RC95LDR_STATUS s=Rc95LdrHiberStageBegin(stage);
    if(s!=Rc95LdrSuccess)return s;
    if(HStagingOverlap(stage->Mapping,stage->Capacity) ||
       HOverlap(stage->Mapping,stage->Capacity,stage,sizeof(*stage)) ||
       (stage->Relocate &&
        (HStagingOverlap(stage->DataMapping,stage->DataCapacity) ||
         HOverlap(stage->DataMapping,stage->DataCapacity,stage,sizeof(*stage)))))
        return Rc95LdrInvalidParameter;
    return HProcessImage(p,request,1,stage,NULL);
}

RC95LDR_STATUS Rc95LdrQueryHiberRequirements(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request,
    const RC95LDR_WINLOAD_MEMORY_RANGE *ranges,size_t count,size_t reserved,
    uint64_t min,uint64_t max,RC95LDR_HIBER_REQUIREMENTS *result)
{
    H_LAYOUT layout;
    RC95LDR_STATUS s;
    size_t i;
    if(!result)return Rc95LdrInvalidParameter;
    memset(result,0,sizeof(*result));
    if(!ranges||!count||count>RC95LDR_MEMORYMAP_MAX_RAW||min>=max||
       min<0x100000u||max>(UINT64_C(1)<<40))return Rc95LdrInvalidParameter;
    for(i=0;i<count;i++)if(!ranges[i].Length||
        ranges[i].Base>UINT64_MAX-ranges[i].Length)return Rc95LdrCorruptData;
    layout.Ranges=ranges;layout.Count=count;layout.Reserved=reserved;
    layout.Min=min;layout.Max=max;layout.Result=result;
    s=HProcessImage(p,request,1,NULL,&layout);
    if(s!=Rc95LdrSuccess)memset(result,0,sizeof(*result));
    return s;
}

void Rc95LdrReleaseHiberStage(const RC95LDR_WINLOAD_PLATFORM *p,
                            RC95LDR_HIBER_STAGE *stage)
{
    if(!p||!p->FreePages||!stage)return;
    if(stage->DataBase)p->FreePages(p->Context,stage->DataBase,stage->DataCapacity);
    if(stage->PhysicalBase)p->FreePages(p->Context,stage->PhysicalBase,stage->Capacity);
    memset(stage,0,sizeof(*stage));
}

RC95LDR_STATUS Rc95LdrAcquireHiberStage(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request,
    size_t reserved,uint64_t max,RC95LDR_HIBER_STAGE *stage)
{
    RC95LDR_WINLOAD_MEMORY_RANGE ranges[RC95LDR_MEMORYMAP_MAX_RAW];
    RC95LDR_HIBER_REQUIREMENTS req;
    RC95LDR_STATUS s;
    size_t count;
    uint64_t min=0x100000u,data=0;
    unsigned attempt;
    if(!p||!request||!stage||p->StructureSize<sizeof(*p)||
       !p->GetMemoryMap||!p->AllocateHiberArenaAt||!p->AllocatePages||
       !p->FreePages||!p->ValidateAllocationExtent)return Rc95LdrInvalidParameter;
    memset(stage,0,sizeof(*stage));
    s=p->GetMemoryMap(p->Context,ranges,RC95LDR_MEMORYMAP_MAX_RAW,&count);
    if(s!=Rc95LdrSuccess)return s;
    for(attempt=0;attempt<16u;++attempt) {
        s=Rc95LdrQueryHiberRequirements(p,request,ranges,count,reserved,min,max,&req);
        if(s!=Rc95LdrSuccess)return s;
        if(req.DataBytes>SIZE_MAX||req.DataBytes>max||req.ArenaBase>UINTPTR_MAX||
           req.ArenaBytes>UINTPTR_MAX-(uintptr_t)req.ArenaBase)
            return Rc95LdrOutOfBounds;
        s=p->AllocateHiberArenaAt(p->Context,req.ArenaBase,req.ArenaBytes);
        if(s==Rc95LdrSuccess)break;
        if(s!=Rc95LdrOutOfMemory&&s!=Rc95LdrOutOfBounds)return s;
        min=req.ArenaBase+H_PAGE;
        if(min>=max)return Rc95LdrOutOfMemory;
    }
    if(attempt==16u)return Rc95LdrOutOfMemory;
    stage->PhysicalBase=req.ArenaBase;stage->Capacity=req.ArenaBytes;
    stage->Mapping=(void*)(uintptr_t)req.ArenaBase;
    stage->Reserved=reserved;stage->RecordCapacity=(size_t)req.Pages;
    stage->Relocate=1;
    s=p->ValidateAllocationExtent(p->Context,req.ArenaBase,req.ArenaBase,
                                    req.ArenaBytes,req.ArenaBytes);
    if(s!=Rc95LdrSuccess)goto Fail;
    s=p->AllocatePages(p->Context,req.DataBytes,H_PAGE,&data);
    if(s!=Rc95LdrSuccess)goto Fail;
    stage->DataBase=data;stage->DataCapacity=(size_t)req.DataBytes;
    if(!data||data>=max||req.DataBytes>max-data||data>UINTPTR_MAX||
       req.DataBytes>UINTPTR_MAX-(uintptr_t)data){s=Rc95LdrOutOfBounds;goto Fail;}
    stage->DataMapping=(void*)(uintptr_t)data;
    s=p->ValidateAllocationExtent(p->Context,data,data,req.DataBytes,req.DataBytes);
    if(s!=Rc95LdrSuccess)goto Fail;
    s=Rc95LdrStageHibernationImage(p,request,stage);
    if(s==Rc95LdrSuccess)return s;
Fail:
    Rc95LdrReleaseHiberStage(p,stage);
    return s;
}

/* Probe only commitment, not validity: a damaged committed image must not
 * be silently mistaken for an empty preallocated file. */
RC95LDR_STATUS Rc95LdrProbeCommittedHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const uint16_t *path,int *committed)
{
    static const uint16_t defaultPath[]={'\\','h','i','b','e','r','f','i','l','.','s','y','s',0};
    RC95LDR_WINLOAD_FILE f;
    uint32_t prefix[11];
    RC95LDR_STATUS s;
    if(!p||!committed)return Rc95LdrInvalidParameter;
    *committed=0;
    memset(&f,0,sizeof(f));
    s=Rc95LdrWinloadFileOpen(p,path?path:defaultPath,&f);
    if(s==Rc95LdrNotFound)return Rc95LdrSuccess;
    if(s!=Rc95LdrSuccess)return s;
    if(f.FileSize>=sizeof(prefix)){
        s=Rc95LdrWinloadFileReadAt(p,&f,0,prefix,sizeof(prefix));
        if(s==Rc95LdrSuccess && prefix[0]==H_SIG)
            *committed=(prefix[9]&RC95LDR_HIBER_FLAG_IMAGE_COMPLETE)!=0;
    }else if(f.FileSize>=sizeof(uint32_t)){
        s=Rc95LdrWinloadFileReadAt(p,&f,0,prefix,sizeof(uint32_t));
        if(s==Rc95LdrSuccess && prefix[0]==H_SIG)s=Rc95LdrCorruptData;
    }
    Rc95LdrWinloadFileClose(p,&f);
    return s;
}
