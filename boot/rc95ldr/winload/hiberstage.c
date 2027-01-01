/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Isolated hibernation memory staging and copy mappings
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "include/rc95ldrhiberstage.h"
#include <string.h>
#include <reactos/hibersmpformat.h>

#define PAGE 4096u
typedef char CopyRecordSize[(sizeof(RC95LDR_HIBER_COPY)==24)?1:-1];
typedef char CopyEnvSize[(sizeof(RC95LDR_HIBER_COPY_ENV)==56)?1:-1];
typedef char MetadataSize[(3u*sizeof(RC95LDR_HIBER_COPY)+sizeof(uint32_t)+1u==
    RC95_HIBER_RESTORE_METADATA_PER_PAGE)?1:-1];

int Rc95LdrHiberStageDisjoint(const RC95LDR_HIBER_STAGE *s,
                             uint64_t base, uint64_t length)
{
    if (!s || !length || base > UINT64_MAX - length ||
        !s->Capacity || s->PhysicalBase > UINT64_MAX - s->Capacity)
        return 0;
    return base + length <= s->PhysicalBase ||
           s->PhysicalBase + s->Capacity <= base;
}

static RC95LDR_HIBER_COPY *Records(const RC95LDR_HIBER_STAGE *s)
{
    return (RC95LDR_HIBER_COPY *)((uint8_t *)s->Mapping + s->Reserved);
}

const RC95LDR_HIBER_COPY *Rc95LdrHiberStageRecords(const RC95LDR_HIBER_STAGE *s)
{
    return s && s->Sealed ? Records(s) : NULL;
}

static int AddSize(size_t *size,size_t n,size_t width)
{
    if(width && n>(SIZE_MAX-*size)/width)return 0;
    *size+=n*width;
    return 1;
}

RC95LDR_STATUS Rc95LdrHiberRelocationBytes(uint64_t pages,size_t reserved,size_t *bytes)
{
    size_t n;
    if(!bytes)return Rc95LdrInvalidParameter;
    *bytes=0;
    if(!pages||pages>UINT32_MAX||pages>SIZE_MAX||
       reserved<7u*PAGE||(reserved&(PAGE-1u)))return Rc95LdrInvalidParameter;
    n=reserved;
    if(!AddSize(&n,(size_t)pages,RC95_HIBER_RESTORE_METADATA_PER_PAGE) ||
       n>SIZE_MAX-(PAGE-1u))return Rc95LdrIntegerOverflow;
    *bytes=(n+PAGE-1u)&~(size_t)(PAGE-1u);
    return Rc95LdrSuccess;
}

const RC95LDR_HIBER_COPY *Rc95LdrHiberStagePlan(const RC95LDR_HIBER_STAGE *s,
                                              size_t *count)
{
    if(!count)return NULL;
    *count=0;
    if(!s||!s->Sealed)return NULL;
    *count=s->Relocate?s->PlanCount:s->Count;
    return s->Relocate?
        (const RC95LDR_HIBER_COPY *)((const uint8_t *)s->Mapping+s->PlanOffset):
        Records(s);
}

static int PointerOverlap(const void *a,size_t al,const void *b,size_t bl)
{
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return x<=y?y-x<al:x-y<bl;
}

RC95LDR_STATUS Rc95LdrHiberStageBegin(RC95LDR_HIBER_STAGE *s)
{
    size_t bytes;
    if (!s) return Rc95LdrInvalidParameter;
    s->Sealed = 0;
    s->Count = s->Used = s->DataUsed = s->PlanCount = 0;
    if (!s->Mapping || !s->PhysicalBase || !s->Reserved ||
        ((uintptr_t)s->Mapping & 7u) ||
        ((s->PhysicalBase | s->Capacity | s->Reserved) & (PAGE-1u)) ||
        s->PhysicalBase > UINT64_MAX - s->Capacity ||
        s->Capacity > UINTPTR_MAX - (uintptr_t)s->Mapping ||
        s->Reserved > s->Capacity || !s->RecordCapacity ||
        s->RecordCapacity > (s->Capacity-s->Reserved)/sizeof(RC95LDR_HIBER_COPY))
        return Rc95LdrInvalidParameter;
    if(s->Relocate) {
        RC95LDR_STATUS st=Rc95LdrHiberRelocationBytes(s->RecordCapacity,s->Reserved,&bytes);
        if(st!=Rc95LdrSuccess)return st;
        if(bytes>s->Capacity)return Rc95LdrBufferTooSmall;
        if(!s->DataMapping||!s->DataBase||!s->DataCapacity||
           (s->DataBase|s->DataCapacity)&(PAGE-1u)||
           s->DataBase>UINT64_MAX-s->DataCapacity||
           s->DataCapacity>UINTPTR_MAX-(uintptr_t)s->DataMapping||
           !Rc95LdrHiberStageDisjoint(s,s->DataBase,s->DataCapacity)||
           PointerOverlap(s->Mapping,s->Capacity,s->DataMapping,s->DataCapacity))
            return Rc95LdrInvalidParameter;
        s->PlanOffset=s->Reserved+s->RecordCapacity*sizeof(RC95LDR_HIBER_COPY);
        s->OwnersOffset=s->PlanOffset+2u*s->RecordCapacity*sizeof(RC95LDR_HIBER_COPY);
        s->MarksOffset=s->OwnersOffset+s->RecordCapacity*sizeof(uint32_t);
        s->Used=bytes;
        return Rc95LdrSuccess;
    }
    bytes = s->Reserved + s->RecordCapacity * sizeof(RC95LDR_HIBER_COPY);
    if (bytes > SIZE_MAX - (PAGE-1u)) return Rc95LdrIntegerOverflow;
    s->Used = (bytes + PAGE-1u) & ~(size_t)(PAGE-1u);
    if (s->Used >= s->Capacity) return Rc95LdrBufferTooSmall;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrHiberStageAppend(RC95LDR_HIBER_STAGE *s,
    uint64_t base, const void *data, size_t length)
{
    RC95LDR_HIBER_COPY *r;
    if (!s || s->Sealed || !s->Used || !data || !length ||
        ((base | length) & (PAGE-1u)) ||
        !Rc95LdrHiberStageDisjoint(s,base,length))
        return Rc95LdrInvalidParameter;
    if(s->Relocate) {
        const uint8_t *src=data;
        size_t pos, j;
        if(length/PAGE>s->RecordCapacity-s->Count)return Rc95LdrBufferTooSmall;
        r=Records(s);
        if(s->Count&&base<r[s->Count-1].Destination+PAGE)return Rc95LdrOutOfBounds;
        for(pos=0;pos<length;pos+=PAGE) {
            int zero=1;
            uint64_t dest=base+pos;
            /* Keep the resume flag page materialized so sealing never
             * changes the physical-source indexing used by the planner. */
            if(s->ResumeFlag>=dest&&s->ResumeFlag-dest<PAGE)zero=0;
            else for(j=0;j<PAGE;++j)if(src[pos+j]){zero=0;break;}
            if(!zero) {
                if(s->DataUsed>s->DataCapacity||PAGE>s->DataCapacity-s->DataUsed)
                    return Rc95LdrBufferTooSmall;
                memcpy((uint8_t*)s->DataMapping+s->DataUsed,src+pos,PAGE);
                r[s->Count].Source=s->DataBase+s->DataUsed;
                s->DataUsed+=PAGE;
            } else r[s->Count].Source=0;
            r[s->Count].Destination=dest;
            r[s->Count].Length=PAGE;
            ++s->Count;
        }
        return Rc95LdrSuccess;
    }
    if (s->Count >= s->RecordCapacity || s->Used > s->Capacity ||
        length > s->Capacity-s->Used)
        return Rc95LdrBufferTooSmall;
    r = Records(s);
    if (s->Count && base < r[s->Count-1].Destination+r[s->Count-1].Length)
        return Rc95LdrOutOfBounds;
    memcpy((uint8_t *)s->Mapping+s->Used,data,length);
    r[s->Count].Destination=base;
    r[s->Count].Source=s->PhysicalBase+s->Used;
    r[s->Count].Length=length;
    ++s->Count;
    s->Used+=length;
    return Rc95LdrSuccess;
}

/* Each destination and nonzero source is unique. The dependency graph
 * therefore consists only of paths and cycles. A path drains from its
 * free destination backwards; a cycle uses one page in the island. */
static size_t FindDestination(const RC95LDR_HIBER_COPY *r,size_t n,uint64_t pa)
{
    size_t lo=0,hi=n;
    while(lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        if(r[mid].Destination<pa)lo=mid+1;else hi=mid;
    }
    return lo<n&&r[lo].Destination==pa?lo:SIZE_MAX;
}

static RC95LDR_STATUS BuildRelocationPlan(RC95LDR_HIBER_STAGE *s)
{
    RC95LDR_HIBER_COPY *r=Records(s),*plan=(RC95LDR_HIBER_COPY *)
        ((uint8_t*)s->Mapping+s->PlanOffset);
    uint32_t *owners=(uint32_t*)((uint8_t*)s->Mapping+s->OwnersOffset);
    uint8_t *done=(uint8_t*)s->Mapping+s->MarksOffset;
    size_t i,j,used=0,sources=0;
    uint64_t bounce=s->PhysicalBase+4u*PAGE;
    memset(done,0,s->Count);
    memset(owners,0xff,s->Count*sizeof(*owners));
    for(i=0;i<s->Count;i++)if(r[i].Source) {
        size_t slot;
        if(r[i].Source<s->DataBase||r[i].Source-s->DataBase>=s->DataUsed||
           (r[i].Source&(PAGE-1u)))return Rc95LdrCorruptData;
        slot=(size_t)(r[i].Source-s->DataBase)/PAGE;
        if(slot>=s->Count||owners[slot]!=UINT32_MAX)return Rc95LdrCorruptData;
        owners[slot]=(uint32_t)i;
        ++sources;
    }
    if(sources!=s->DataUsed/PAGE)return Rc95LdrCorruptData;
    for(i=0;i<s->Count;i++) {
        uint64_t d=r[i].Destination;
        if(r[i].Source==d) {
            /* Stage data is already at its final physical address. */
            if(r[i].Source)done[i]=1;
            /* A zero-fill at physical page zero is not an identity copy. */
            if(done[i])continue;
        }
        if(d>=s->DataBase&&d-s->DataBase<s->DataUsed) {
            size_t owner=owners[(size_t)(d-s->DataBase)/PAGE];
            if(!done[owner])continue;
        }
        j=i;
        while(j!=SIZE_MAX&&!done[j]) {
            plan[used++]=r[j];done[j]=1;
            j=r[j].Source?FindDestination(r,s->Count,r[j].Source):SIZE_MAX;
        }
    }
    for(i=0;i<s->Count;i++)if(!done[i]) {
        /* The only remaining components are cycles. Save the first
         * page, rotate predecessors, then restore that page from bounce. */
        if(!r[i].Source)return Rc95LdrCorruptData;
        plan[used].Destination=bounce;
        plan[used].Source=r[i].Source;
        plan[used++].Length=PAGE;
        j=FindDestination(r,s->Count,r[i].Source);
        while(j!=i) {
            if(j==SIZE_MAX||done[j]||!r[j].Source)return Rc95LdrCorruptData;
            plan[used++]=r[j];done[j]=1;
            j=FindDestination(r,s->Count,r[j].Source);
        }
        plan[used]=r[i];plan[used++].Source=bounce;done[i]=1;
    }
    if(used>2u*s->Count)return Rc95LdrCorruptData;
    s->PlanCount=used;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS SealRelocation(RC95LDR_HIBER_STAGE *s,uint64_t pages,uint64_t flag)
{
    RC95LDR_HIBER_COPY *r=Records(s);
    size_t i,flagOffset=0;
    uint32_t one=1;
    int found=0;
    RC95LDR_STATUS st;
    if(pages!=s->Count||s->ResumeFlag!=flag||s->DataUsed>s->DataCapacity)
        return Rc95LdrCorruptData;
    for(i=0;i<s->Count;i++) {
        if(r[i].Length!=PAGE||(r[i].Destination&(PAGE-1u))||
           !Rc95LdrHiberStageDisjoint(s,r[i].Destination,PAGE)||
           (i&&r[i].Destination<r[i-1].Destination+PAGE))
            return Rc95LdrCorruptData;
        if(r[i].Source) {
            if(r[i].Source<s->DataBase||r[i].Source-s->DataBase>=s->DataUsed||
               (r[i].Source&(PAGE-1u)))return Rc95LdrCorruptData;
        }
        if(flag>=r[i].Destination&&flag-r[i].Destination<=PAGE-4u) {
            if(!r[i].Source)return Rc95LdrCorruptData;
            flagOffset=(size_t)(r[i].Source-s->DataBase+flag-r[i].Destination);
            found=1;
        }
    }
    if(!found||s->DataUsed%PAGE)return Rc95LdrCorruptData;
    st=BuildRelocationPlan(s);
    if(st!=Rc95LdrSuccess)return st;
    memcpy((uint8_t*)s->DataMapping+flagOffset,&one,sizeof(one));
    s->Sealed=1;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrHiberStageSeal(RC95LDR_HIBER_STAGE *s,
                                   uint64_t pages, uint64_t flag)
{
    RC95LDR_HIBER_COPY *r;
    uint64_t total=0;
    size_t i, flagOffset=0, dataOffset;
    uint32_t one=1;
    int seen=0;
    if (!s || s->Sealed || !s->Count || (flag & 3u) ||
        s->Count>s->RecordCapacity)
        return Rc95LdrInvalidParameter;
    if(s->Relocate)return SealRelocation(s,pages,flag);
    r=Records(s);
    dataOffset=(s->Reserved+s->RecordCapacity*sizeof(*r)+PAGE-1u)&~(size_t)(PAGE-1u);
    if(r[0].Source!=s->PhysicalBase+dataOffset)return Rc95LdrCorruptData;
    for (i=0;i<s->Count;++i) {
        if (!Rc95LdrHiberStageDisjoint(s,r[i].Destination,r[i].Length) ||
            !r[i].Length || ((r[i].Destination|r[i].Source|r[i].Length)&(PAGE-1u)) ||
            r[i].Source<s->PhysicalBase ||
            r[i].Source-s->PhysicalBase>s->Used ||
            r[i].Length>s->Used-(r[i].Source-s->PhysicalBase) ||
            (i && (r[i].Destination<r[i-1].Destination+r[i-1].Length ||
                   r[i].Source!=r[i-1].Source+r[i-1].Length)) ||
            total>UINT64_MAX-r[i].Length/PAGE)
            return Rc95LdrCorruptData;
        total+=r[i].Length/PAGE;
        if (flag>=r[i].Destination && flag-r[i].Destination<=r[i].Length-4u) {
            flagOffset=(size_t)(r[i].Source-s->PhysicalBase+flag-r[i].Destination);
            seen=1;
        }
    }
    if (!seen || total!=pages || r[s->Count-1].Source-s->PhysicalBase+
        r[s->Count-1].Length!=s->Used)
        return Rc95LdrCorruptData;
    /* Set the resume flag in the staged bytes, never in live RAM. */
    memcpy((uint8_t *)s->Mapping+flagOffset,&one,sizeof(one));
    s->ResumeFlag=flag;
    s->Sealed=1;
    return Rc95LdrSuccess;
}

typedef struct _COPY_TABLES {
    const RC95LDR_HIBER_STAGE *Stage;
    size_t Start, End, Next;
    unsigned Mode;
} COPY_TABLES;

static uint64_t NewTable(COPY_TABLES *t)
{
    uint64_t pa;
    if(t->Next>t->End || PAGE>t->End-t->Next)return 0;
    pa=t->Stage->PhysicalBase+t->Next;
    memset((uint8_t *)t->Stage->Mapping+t->Next,0,PAGE);
    t->Next+=PAGE;
    return pa;
}

static RC95LDR_STATUS MapPage(COPY_TABLES *t,uint64_t root,uint64_t pa)
{
    uint64_t table=root;
    unsigned level;
    if(t->Mode==RC95LDR_HIBER_COPY_I386) {
        uint32_t *pd,*pt;
        unsigned i,j;
        if(pa>=UINT64_C(0x100000000))return Rc95LdrOutOfBounds;
        pd=(uint32_t *)((uint8_t *)t->Stage->Mapping+(size_t)(root-t->Stage->PhysicalBase));
        i=(unsigned)(pa>>22);j=(unsigned)((pa>>12)&1023u);
        if(!pd[i]) {
            table=NewTable(t);
            if(!table)return Rc95LdrBufferTooSmall;
            pd[i]=(uint32_t)table|3u;
        }
        table=pd[i]&~UINT64_C(4095);
        pt=(uint32_t *)((uint8_t *)t->Stage->Mapping+(size_t)(table-t->Stage->PhysicalBase));
        pt[j]=(uint32_t)pa|3u;
        return Rc95LdrSuccess;
    }
    /* Image format currently bounds RAM at 1 TiB. */
    if(pa>=(UINT64_C(1)<<40))return Rc95LdrOutOfBounds;
    for(level=t->Mode;level;--level) {
        uint64_t *entries=(uint64_t *)((uint8_t *)t->Stage->Mapping+
            (size_t)(table-t->Stage->PhysicalBase));
        unsigned i=(unsigned)((pa>>(12u+9u*(level-1u)))&511u);
        if(level==1) {entries[i]=pa|3u;break;}
        if(!entries[i]) {
            table=NewTable(t);
            if(!table)return Rc95LdrBufferTooSmall;
            entries[i]=table|3u;
        }
        table=entries[i]&~UINT64_C(4095);
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrHiberBuildCopyRoot(const RC95LDR_HIBER_STAGE *s,
    unsigned mode,size_t offset,size_t bytes,uint64_t *root)
{
    COPY_TABLES t;
    uint64_t r, pa, end;
    size_t i;
    const RC95LDR_HIBER_COPY *records=Rc95LdrHiberStageRecords(s);
    RC95LDR_STATUS st;
    if(!root)return Rc95LdrInvalidParameter;
    *root=0;
    if(!records || (mode!=2u && mode!=4u && mode!=5u) ||
       ((offset|bytes)&(PAGE-1u)) || !bytes ||
       offset>s->Reserved || bytes>s->Reserved-offset ||
       (mode==2u && s->PhysicalBase+s->Capacity>UINT64_C(0x100000000)))
        return Rc95LdrInvalidParameter;
    t.Stage=s;t.Start=offset;t.Next=offset;t.End=offset+bytes;t.Mode=mode;
    r=NewTable(&t);
    if(!r)return Rc95LdrBufferTooSmall;
    end=s->PhysicalBase+s->Capacity;
    for(pa=s->PhysicalBase;pa<end;pa+=PAGE) {
        st=MapPage(&t,r,pa);if(st!=Rc95LdrSuccess)return st;
    }
    if(s->Relocate) {
        end=s->DataBase+s->DataUsed;
        for(pa=s->DataBase;pa<end;pa+=PAGE) {
            st=MapPage(&t,r,pa);if(st!=Rc95LdrSuccess)return st;
        }
    }
    for(i=0;i<s->Count;++i) {
        if(!Rc95LdrHiberStageDisjoint(s,records[i].Destination,records[i].Length))
            return Rc95LdrCorruptData;
        end=records[i].Destination+records[i].Length;
        for(pa=records[i].Destination;pa<end;pa+=PAGE) {
            st=MapPage(&t,r,pa);if(st!=Rc95LdrSuccess)return st;
        }
    }
    *root=r;
    return Rc95LdrSuccess;
}

#define ADDRESS_MASK UINT64_C(0x000ffffffffff000)

/* Read a saved page table from staged data, not from firmware-live RAM. */
static const void *SavedPage(const RC95LDR_HIBER_STAGE *s,uint64_t pa)
{
    const RC95LDR_HIBER_COPY *r=Records(s);
    size_t lo=0,hi=s->Count;
    while(lo<hi) {
        size_t m=lo+(hi-lo)/2;
        if(r[m].Destination<=pa)lo=m+1;
        else hi=m;
    }
    if(!lo)return NULL;
    --lo;
    if(pa-r[lo].Destination>r[lo].Length-PAGE)return NULL;
    if(s->Relocate) {
        /* An all-zero saved paging structure is a valid empty table. */
        static const uint8_t zero[PAGE]={0};
        if(!r[lo].Source)return zero;
        return (const uint8_t*)s->DataMapping+(size_t)
            (r[lo].Source-s->DataBase+pa-r[lo].Destination);
    }
    return (const uint8_t *)s->Mapping+
        (size_t)(r[lo].Source-s->PhysicalBase+pa-r[lo].Destination);
}

static RC95LDR_STATUS CloneTable(COPY_TABLES *t,uint64_t original,uint64_t *clone)
{
    const void *saved;
    uint64_t base=t->Stage->PhysicalBase;
    if(original>=base+t->Start && original<base+t->Next) {
        *clone=original;
        return Rc95LdrSuccess;
    }
    saved=SavedPage(t->Stage,original);
    if(!saved)return Rc95LdrCorruptData;
    *clone=NewTable(t);
    if(!*clone)return Rc95LdrBufferTooSmall;
    memcpy((uint8_t *)t->Stage->Mapping+(size_t)(*clone-base),saved,PAGE);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS BridgePage(COPY_TABLES *t,uint64_t root,uint64_t pa)
{
    uint64_t table=root,old;
    unsigned level;
    RC95LDR_STATUS st;
    if(t->Mode==2) {
        uint32_t *pd,*pt;
        unsigned i=(unsigned)(pa>>22),j=(unsigned)((pa>>12)&1023u);
        if(pa>=UINT64_C(0x100000000))return Rc95LdrOutOfBounds;
        pd=(uint32_t *)((uint8_t *)t->Stage->Mapping+(size_t)(root-t->Stage->PhysicalBase));
        old=pd[i];
        if(old&1u) {
            if((old&128u)||!(old&2u))return Rc95LdrOutOfBounds;
            st=CloneTable(t,old&~4095ULL,&table);
            if(st!=Rc95LdrSuccess)return st;
        } else {
            if(old)return Rc95LdrOutOfBounds;
            table=NewTable(t);if(!table)return Rc95LdrBufferTooSmall;
        }
        pd[i]=(uint32_t)table|(uint32_t)(old&4095u)|3u;
        pt=(uint32_t *)((uint8_t *)t->Stage->Mapping+(size_t)(table-t->Stage->PhysicalBase));
        if(pt[j])return Rc95LdrOutOfBounds;
        pt[j]=(uint32_t)pa|3u;
        return Rc95LdrSuccess;
    }
    if(pa>=(UINT64_C(1)<<40))return Rc95LdrOutOfBounds;
    for(level=t->Mode;level;--level) {
        uint64_t *entries=(uint64_t *)((uint8_t *)t->Stage->Mapping+
            (size_t)(table-t->Stage->PhysicalBase));
        unsigned i=(unsigned)((pa>>(12u+9u*(level-1u)))&511u);
        old=entries[i];
        if(level==1) {
            if(old)return Rc95LdrOutOfBounds;
            entries[i]=pa|3u;break;
        }
        if(old&1u) {
            /* Do not silently replace a large page, read-only or NX path. */
            if((old&128u)||!(old&2u)||(old&(UINT64_C(1)<<63)))
                return Rc95LdrOutOfBounds;
            st=CloneTable(t,old&ADDRESS_MASK,&table);
            if(st!=Rc95LdrSuccess)return st;
        } else {
            if(old)return Rc95LdrOutOfBounds;
            table=NewTable(t);if(!table)return Rc95LdrBufferTooSmall;
        }
        entries[i]=table|(old&~ADDRESS_MASK)|3u;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrHiberBuildResumeBridge(const RC95LDR_HIBER_STAGE *s,
    unsigned mode,size_t offset,size_t bytes,uint64_t *root)
{
    COPY_TABLES t;
    uint64_t saved=0,cr4=0,r,pa;
    RC95LDR_STATUS st;
    if(!root)return Rc95LdrInvalidParameter;
    *root=0;
    if(!Rc95LdrHiberStageRecords(s) || !bytes ||
       ((offset|bytes)&(PAGE-1u)) || offset>s->Reserved ||
       bytes>s->Reserved-offset)return Rc95LdrInvalidParameter;
    if(mode==2 && s->Machine==0x14cu && s->StateSize==0x320u) {
        uint32_t value;
        memcpy(&value,s->State+0x2d4,4);saved=value;
        memcpy(&value,s->State+0x2d8,4);cr4=value;
        if((cr4&32u)||s->PhysicalBase+s->Capacity>UINT64_C(0x100000000))
            return Rc95LdrUnsupported;
    } else if((mode==4||mode==5)&&s->Machine==0x8664u&&s->StateSize==0x5b0u) {
        memcpy(&saved,s->State+0x10,8);memcpy(&cr4,s->State+0x18,8);
        if(!!(cr4&4096u)!=(mode==5)|| (cr4&(UINT64_C(1)<<17)))
            return Rc95LdrUnsupported;
    } else return Rc95LdrUnsupported;
    saved&=ADDRESS_MASK;
    if(!saved)return Rc95LdrCorruptData;
    t.Stage=s;t.Start=offset;t.Next=offset;t.End=offset+bytes;t.Mode=mode;
    st=CloneTable(&t,saved,&r);
    if(st!=Rc95LdrSuccess)return st;
    for(pa=s->PhysicalBase;pa<s->PhysicalBase+s->Reserved;pa+=PAGE) {
        st=BridgePage(&t,r,pa);if(st!=Rc95LdrSuccess)return st;
    }
    *root=r;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrHiberPrepareCopyEnvironment(const RC95LDR_HIBER_STAGE *s,
    unsigned mode,const void *copy,size_t copyBytes,const void *resume,
    size_t resumeBytes,uint64_t *entry,uint64_t *environment)
{
    RC95LDR_HIBER_COPY_ENV env;
    uint8_t *arena,*state;
    uint64_t bridge,root,base;
    size_t tableBytes,half,prefix,planCount;
    RC95LDR_STATUS st;
    if(!entry||!environment)return Rc95LdrInvalidParameter;
    *entry=*environment=0;
    if(!Rc95LdrHiberStageRecords(s)||!copy||!resume||
       !copyBytes||copyBytes>PAGE||!resumeBytes||resumeBytes>PAGE||
       s->Reserved<6u*PAGE||s->StateSize>sizeof(s->State)||
       s->Count>UINT32_MAX)return Rc95LdrInvalidParameter;
    /* Page 0: environment and aligned state; 1: copy; 2: continuation;
       3: stack; the remaining pages hold the two private roots. */
    prefix=(s->Relocate?5u:4u)*PAGE;
    if(s->Reserved<prefix+2u*PAGE)return Rc95LdrBufferTooSmall;
    tableBytes=s->Reserved-prefix;
    half=(tableBytes/2u)&~(size_t)(PAGE-1u);
    st=Rc95LdrHiberBuildCopyRoot(s,mode,prefix,half,&root);
    if(st!=Rc95LdrSuccess)return st;
    st=Rc95LdrHiberBuildResumeBridge(s,mode,prefix+half,tableBytes-half,&bridge);
    if(st!=Rc95LdrSuccess)return st;
    arena=(uint8_t *)s->Mapping;base=s->PhysicalBase;
    memset(arena,0,4u*PAGE);
    memcpy(arena+PAGE,copy,copyBytes);
    memcpy(arena+2u*PAGE,resume,resumeBytes);
    state=arena+64;
    memcpy(state,s->State,sizeof(s->State));
    /* Only the transition copy of the context gets the bridge CR3. The
       original saved kernel state in the restored RAM remains unchanged. */
    if(mode==2) {
        uint32_t value=(uint32_t)bridge;
        memcpy(state+0x2d4,&value,4);
    } else memcpy(state+0x10,&bridge,8);
    if(!Rc95LdrHiberStagePlan(s,&planCount))return Rc95LdrCorruptData;
    env.Root=root;env.Records=base+(s->Relocate?s->PlanOffset:s->Reserved);
    env.Count=planCount;
    env.Continuation=base+2u*PAGE;env.State=base+64;
    env.Flags=((s->Flags&0x20u)?1u:0u)|((s->Flags&0x10u)?2u:0u);
    env.Stack=base+4u*PAGE-16u+(mode==2?0u:8u);
    memcpy(arena,&env,sizeof(env));
    *entry=base+PAGE;*environment=base;
    return Rc95LdrSuccess;
}
