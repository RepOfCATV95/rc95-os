/*
 * RC95-OS native hibernation reader. This code restores hiberfil.sys directly
 * from winload; it never resolves or launches winresume.exe/winresume.efi.
 */
#include "rc95ldrwinload.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define H_SIG 0x72626968u
#define H_VER 4u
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
    return p->ReadFileAt(p->Context,f,off,b,n)==Rc95LdrSuccess;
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

static int HStateValid(const RC95LDR_WINLOAD_PLATFORM *p,uint32_t machine)
{
    uint32_t f=g_Header.Flags;
    if(g_Header.CpuStateVersion!=H_CPU_VER ||
       g_Header.CpuStateSize!=H_PROCESSOR_STATE_SIZE ||
       !H_PROCESSOR_STATE_SIZE || g_Header.ProcessorCount!=1 ||
       !(f&RC95LDR_HIBER_FLAG_HAS_CPU_STATE) ||
       !(f&RC95LDR_HIBER_FLAG_UNIPROCESSOR) ||
       (g_Header.ResumeFlagPhysicalAddress&3u) ||
       ((g_Header.ResumeFlagPhysicalAddress&(H_PAGE-1u))>H_PAGE-4u))
        return 0;
    if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
        uint64_t cr3, cr4, rip, rsp, cr0;
        unsigned Bits;
        if(g_Header.CpuStateSize!=0x5b0u ||
           (f&(RC95LDR_HIBER_FLAG_HAS_FPU_STATE|RC95LDR_HIBER_FLAG_HAS_FX_STATE)) !=
           (RC95LDR_HIBER_FLAG_HAS_FPU_STATE|RC95LDR_HIBER_FLAG_HAS_FX_STATE))
            return 0;
        memcpy(&cr0,g_Header.CpuState,sizeof(cr0));
        memcpy(&cr3,g_Header.CpuState+0x10,sizeof(cr3));
        memcpy(&cr4,g_Header.CpuState+0x18,sizeof(cr4));
        memcpy(&rsp,g_Header.CpuState+0x178,sizeof(rsp));
        memcpy(&rip,g_Header.CpuState+0x1d8,sizeof(rip));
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
        if(g_Header.CpuStateSize!=0x320u) return 0;
        memcpy(&cr0,g_Header.CpuState+0x2cc,sizeof(cr0));
        memcpy(&cr3,g_Header.CpuState+0x2d4,sizeof(cr3));
        memcpy(&cr4,g_Header.CpuState+0x2d8,sizeof(cr4));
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
           g_Header.FxStateSize!=512u ||
           g_Header.FxStateOffset!=g_Header.CpuStateSize ||
           g_Header.FxStateOffset>H_CPU_MAX ||
           g_Header.FxStateSize>H_CPU_MAX-g_Header.FxStateOffset)
            return 0;
    } else if(g_Header.FxStateOffset || g_Header.FxStateSize) return 0;
    return p->ValidateResumeProcessorState(p->Context,machine,g_Header.CpuState,
        g_Header.CpuStateSize,f,g_Header.FxStateOffset,g_Header.FxStateSize)
        ==Rc95LdrSuccess;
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
static RC95LDR_STATUS HValidatePayload(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t expectedPages,
    const RC95LDR_TEXTUI *ui)
{
    uint64_t off=sizeof(g_Header),used=0,pages=0,previousEnd=0;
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
    while(used<payload) {
        H_CHUNK ch; uint32_t plain; RC95LDR_STATUS s;
        s=HChunk(p,f,&off,payload-used,&ch,&plain); if(s!=Rc95LdrSuccess)return s;
        if(ch.PhysicalAddress<previousEnd||!HRange(p,ch.PhysicalAddress,plain))
            return Rc95LdrOutOfBounds;
        previousEnd=ch.PhysicalAddress+plain;
        if(root>=ch.PhysicalAddress && root<previousEnd) rootSeen=1;
        if(flag>=ch.PhysicalAddress && flag<previousEnd) flagSeen=1;
        if (pages > UINT64_MAX - plain / H_PAGE) return Rc95LdrIntegerOverflow;
        pages += plain / H_PAGE;
        used=off-sizeof(g_Header);
        if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,
            "Validating hibernation memory chunks",
            HProgress(used,payload,5u,40u));
    }
    return used==payload&&pages==expectedPages&&rootSeen&&flagSeen?
        Rc95LdrSuccess:Rc95LdrCorruptData;
}

/* Read a paging structure from the image, not from live physical RAM.
 * Bounded depth and entry counts prevent recursive cycles. */
static RC95LDR_STATUS HPaeRead(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint64_t address,
    uint64_t *entries,unsigned count)
{
    uint64_t off=sizeof(g_Header),end=off+payload;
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
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,uint32_t machine)
{
    uint64_t cr3=0,cr4=0,ip=0,sp=0,va[3],physical,word;
    uint32_t access,frame;
    unsigned i;
    RC95LDR_STATUS s;
    if(machine==RC95LDR_HIBER_MACHINE_AMD64) {
        memcpy(&cr3,g_Header.CpuState+0x10,8);
        memcpy(&cr4,g_Header.CpuState+0x18,8);
        memcpy(&ip,g_Header.CpuState+0x1d8,8);
        memcpy(&sp,g_Header.CpuState+0x178,8);
        frame=40;
    } else {
        uint32_t a,b,c,d;
        memcpy(&a,g_Header.CpuState+0x2d4,4);
        memcpy(&b,g_Header.CpuState+0x2d8,4);
        memcpy(&c,g_Header.CpuState+0xb8,4);
        memcpy(&d,g_Header.CpuState+0xc4,4);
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

static RC95LDR_STATUS HRestorePayload(const RC95LDR_WINLOAD_PLATFORM *p,
    const RC95LDR_WINLOAD_FILE *f,uint64_t payload,const RC95LDR_TEXTUI *ui)
{
    uint64_t off=sizeof(g_Header),used=0;
    uint64_t previousEnd=0;
    while(used<payload) {
        H_CHUNK ch; uint32_t plain; void *mapping=NULL; RC95LDR_STATUS s;
        s=HChunk(p,f,&off,payload-used,&ch,&plain); if(s!=Rc95LdrSuccess)return s;
        if(ch.PhysicalAddress<previousEnd || !HRange(p,ch.PhysicalAddress,plain))
            return Rc95LdrOutOfBounds;
        previousEnd=ch.PhysicalAddress+plain;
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
        used=off-sizeof(g_Header);
        if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,
            "Restoring RC95-OS memory pages",
            HProgress(used,payload,50u,49u));
    }
    return used==payload?Rc95LdrSuccess:Rc95LdrCorruptData;
}
RC95LDR_STATUS Rc95LdrResumeFromHibernation(
    const RC95LDR_WINLOAD_PLATFORM *p,const RC95LDR_WINLOAD_REQUEST *request)
{
    RC95LDR_WINLOAD_FILE file; uint16_t path[H_PATH_MAX];
    uint64_t payload,pages,flagPage; uint32_t machine,flagOffset,one=1;
    void *flagMap=NULL; RC95LDR_STATUS s; const RC95LDR_TEXTUI *ui=NULL;
    memset(&file,0,sizeof(file));
    if(!p||!request||p->StructureSize<sizeof(*p)||
       p->Version!=RC95LDR_WINLOAD_ABI_VERSION||
       request->StructureSize<sizeof(*request)||
       request->Version!=RC95LDR_WINLOAD_ABI_VERSION||!p->OpenFile||
       !p->ReadFileAt||!p->CloseFile||!p->ValidateResumeRange||
       !p->MapPhysicalRange||!p->UnmapPhysicalRange||
       !p->ValidateResumeProcessorState)
        return Rc95LdrInvalidParameter;
    /* Drain provider-owned allocations before any hibernation image access.
       The release contract accepts a NULL preparation request. A failed
       recovery must never proceed to physical-memory restoration. */
    if(p->ReleaseNativePreparation) {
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
    s=p->OpenFile(p->Context,path,&file);if(s!=Rc95LdrSuccess)return s;
    if(file.FileSize<sizeof(g_Header)||!HRead(p,&file,0,&g_Header,sizeof(g_Header))){
        s=Rc95LdrCorruptData;goto Done;
    }
    if(g_Header.Signature!=H_SIG||g_Header.Version!=H_VER||
       g_Header.HeaderSize!=sizeof(g_Header)||g_Header.MachineType!=machine||
       g_Header.PageSize!=H_PAGE||!(g_Header.Flags&RC95LDR_HIBER_FLAG_IMAGE_COMPLETE)||
       HHeaderChecksum(&g_Header)!=g_Header.CheckSum){
        s=Rc95LdrCorruptData;goto Done;
    }
    payload=((uint64_t)g_Header.PayloadSizeHigh<<32)|g_Header.PayloadSizeLow;
    pages=((uint64_t)g_Header.PageCountHigh<<32)|g_Header.PageCountLow;
    if(!payload||!pages||payload!=file.FileSize-sizeof(g_Header)||
       !HStateValid(p,machine)||
       !HRange(p,g_Header.ResumeFlagPhysicalAddress&~((uint64_t)H_PAGE-1u),H_PAGE)){
        s=Rc95LdrCorruptData;goto Done;
    }
    {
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
    s=HValidatePayload(p,&file,payload,pages,ui);if(s!=Rc95LdrSuccess)goto Done;
    if(machine==RC95LDR_HIBER_MACHINE_I386) {
        s=HPaeValidate(p,&file,payload);
        if(s!=Rc95LdrSuccess)goto Done;
    }
    s=HValidateExecution(p,&file,payload,machine);
    if(s!=Rc95LdrSuccess)goto Done;
    if(ui)(void)Rc95LdrTextUiUpdateProgress(ui,"Restoring the RC95-OS memory image",50);
    /* Stage the native context separately: alignment of the enclosing
       on-disk header does not imply alignment of its CpuState member. */
    memcpy(g_ResumeState,g_Header.CpuState,sizeof(g_ResumeState));
    s=HRestorePayload(p,&file,payload,ui);if(s!=Rc95LdrSuccess)goto Done;
    flagPage=g_Header.ResumeFlagPhysicalAddress&~((uint64_t)H_PAGE-1u);
    flagOffset=(uint32_t)(g_Header.ResumeFlagPhysicalAddress&(H_PAGE-1u));
    s=p->MapPhysicalRange(p->Context,flagPage,H_PAGE,&flagMap);
    if(s!=Rc95LdrSuccess||!flagMap){if(s==Rc95LdrSuccess)s=Rc95LdrOutOfBounds;goto Done;}
    if(HStagingOverlap(flagMap,H_PAGE)) {
        s=Rc95LdrOutOfBounds;goto Done;
    }
    memcpy((uint8_t*)flagMap+flagOffset,&one,sizeof(one));
    p->UnmapPhysicalRange(p->Context,flagMap,H_PAGE);flagMap=NULL;
    p->CloseFile(p->Context,&file);memset(&file,0,sizeof(file));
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
    p->CloseFile(p->Context,&file);return s;
}
