/*
 * libwim-backed WIMBoot store. The WIM_READER is assembled by hand over an
 * in-memory image of raw (uncompressed) resources, so the test exercises the
 * store's source selection, lookup, hashing and slot lifetime without needing
 * a captured WIM or an image catalogue.
 */
#include "../fs/include/rc95ldr_wimboot_store.h"
#include <libwim/sha1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"WIMBoot store test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)

static unsigned Allocs, Frees;
static void *TestAllocate(void *C,size_t N){(void)C;++Allocs;return malloc(N);}
static void TestFree(void *C,void *P){(void)C;if(P){++Frees;free(P);}}

#define IMAGE_SIZE 4096u
static uint8_t Image[IMAGE_SIZE];
static WIM_LOOKUP_ENTRY Entries[4];
static WIM_READER Reader;
static RC95LDR_WIM_CONTEXT Wim;

/* Entry layout: [0] 1000-byte file, [1] empty file, [2] metadata resource
 * carrying the hash of resource 0, [3] a file in another part. */
static void Fill(WIM_LOOKUP_ENTRY *E,uint64_t Offset,uint64_t Size,uint8_t Flags)
{
    memset(E,0,sizeof(*E));
    E->Resource.Offset=Offset;E->Resource.OriginalSize=Size;
    E->Resource.CompressedSize=Size;E->Resource.Flags=Flags;
    E->PartNumber=1;E->ReferenceCount=1;
    WimSha1(Image+Offset,(size_t)Size,E->Sha1);
}

static void Setup(void)
{
    size_t I;
    memset(Image,0,sizeof(Image));
    for(I=0;I<1000;I++)Image[512+I]=(uint8_t)(I*7u+1u);
    for(I=0;I<300;I++)Image[2048+I]=(uint8_t)(I^0x33u);
    Fill(&Entries[0],512,1000,0);
    Fill(&Entries[1],0,0,0);
    Fill(&Entries[2],2048,300,WIM_RESOURCE_FLAG_METADATA);
    Fill(&Entries[3],3000,100,0);Entries[3].PartNumber=2;
    memset(&Reader,0,sizeof(Reader));
    Reader.Image=Image;Reader.ImageSize=sizeof(Image);
    Reader.Header.PartNumber=1;Reader.Header.TotalParts=1;
    Reader.LookupEntries=Entries;Reader.LookupEntryCount=4;
    Reader.Options.StructureSize=sizeof(Reader.Options);
    Reader.Options.MaximumResourceSize=1u<<20;
    memset(&Wim,0,sizeof(Wim));Wim.Reader=&Reader;Wim.Mounted=0;
}

static void Pointer(RC95LDR_WIMBOOT_POINTER *P,uint64_t Id,const WIM_LOOKUP_ENTRY *E)
{
    P->DataSourceId=Id;memcpy(P->Hash,E->Sha1,RC95LDR_WIMBOOT_HASH_SIZE);
}

int main(void)
{
    RC95LDR_WIM_ALLOCATOR A;
    RC95LDR_WIMBOOT_STORE S;
    const RC95LDR_WIMBOOT_BACKING *B;
    RC95LDR_WIMBOOT_POINTER P;
    RC95LDR_WIM_CONTEXT Other[RC95LDR_WIMBOOT_MAX_SOURCES+1];
    void *H[RC95LDR_WIMBOOT_STORE_SLOTS+1];
    uint8_t Out[16];uint64_t Size=0;size_t I;

    A.Context=NULL;A.Allocate=TestAllocate;A.Free=TestFree;
    Setup();

    /* Argument validation. */
    CHECK(Rc95LdrWimbootStoreInitialize(NULL,&A,0)==Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWimbootStoreInitialize(&S,NULL,0)==Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWimbootStoreInitialize(&S,&A,0)==Rc95LdrSuccess);
    B=Rc95LdrWimbootStoreGetBacking(&S);
    CHECK(B&&B->Open&&B->ReadAt&&B->Close);
    {RC95LDR_WIM_CONTEXT NoReader;memset(&NoReader,0,sizeof(NoReader));
     CHECK(Rc95LdrWimbootStoreAddSource(&S,1,&NoReader)==Rc95LdrInvalidParameter);}

    /* No sources registered: nothing resolves. */
    Pointer(&P,7,&Entries[0]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrNotFound);

    /* Exact-id source. */
    CHECK(Rc95LdrWimbootStoreAddSource(&S,7,&Wim)==Rc95LdrSuccess);
    CHECK(Rc95LdrWimbootStoreAddSource(&S,7,&Wim)==Rc95LdrAlreadyExists);
    CHECK(Rc95LdrWimbootStoreAddSource(&S,8,&Wim)==Rc95LdrAlreadyExists);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrSuccess&&H[0]&&Size==1000);
    CHECK(B->ReadAt(B->Context,H[0],998,Out,2)==Rc95LdrSuccess);
    CHECK(Out[0]==(uint8_t)(998u*7u+1u)&&Out[1]==(uint8_t)(999u*7u+1u));
    CHECK(B->ReadAt(B->Context,H[0],999,Out,2)==Rc95LdrOutOfBounds);
    CHECK(B->ReadAt(B->Context,H[0],1000,Out,0)==Rc95LdrSuccess);
    CHECK(B->ReadAt(B->Context,NULL,0,Out,1)==Rc95LdrInvalidParameter);
    B->Close(B->Context,H[0]);
    CHECK(B->ReadAt(B->Context,H[0],0,Out,1)==Rc95LdrInvalidParameter); /* stale */

    /* An id with no registration does not fall through to another WIM. */
    Pointer(&P,9,&Entries[0]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrNotFound);

    /* Unknown hash, and metadata resources are never served as files. */
    Pointer(&P,7,&Entries[0]);P.Hash[3]^=1;
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrNotFound);
    Pointer(&P,7,&Entries[2]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrNotFound);

    /* Split-WIM parts are refused rather than misread. */
    Pointer(&P,7,&Entries[3]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrUnsupported);

    /* Zero-length file. */
    Pointer(&P,7,&Entries[1]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrSuccess&&Size==0);
    CHECK(B->ReadAt(B->Context,H[0],0,Out,1)==Rc95LdrOutOfBounds);
    B->Close(B->Context,H[0]);

    /* Data that does not hash to the pointer's value is never returned. */
    Pointer(&P,7,&Entries[0]);
    Image[600]^=0xff;
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrCorruptData&&!H[0]);
    Image[600]^=0xff;
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrSuccess);
    B->Close(B->Context,H[0]);

    /* Slot exhaustion and recovery. */
    for(I=0;I<RC95LDR_WIMBOOT_STORE_SLOTS;I++)
        CHECK(B->Open(B->Context,&P,&H[I],&Size)==Rc95LdrSuccess);
    CHECK(B->Open(B->Context,&P,&H[I],&Size)==Rc95LdrOutOfMemory);
    B->Close(B->Context,H[3]);
    CHECK(B->Open(B->Context,&P,&H[3],&Size)==Rc95LdrSuccess);

    /* Catch-all source: matches ids with no exact registration. */
    for(I=0;I<RC95LDR_WIMBOOT_STORE_SLOTS;I++)B->Close(B->Context,H[I]);
    memset(Other,0,sizeof(Other));
    for(I=0;I<RC95LDR_WIMBOOT_MAX_SOURCES+1;I++)Other[I].Reader=&Reader;
    CHECK(Rc95LdrWimbootStoreAddSource(&S,RC95LDR_WIMBOOT_ANY_SOURCE,&Other[0])==Rc95LdrSuccess);
    Pointer(&P,9,&Entries[0]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrSuccess&&Size==1000);
    B->Close(B->Context,H[0]);

    /* Source table capacity. */
    CHECK(Rc95LdrWimbootStoreAddSource(&S,20,&Other[1])==Rc95LdrSuccess);
    CHECK(Rc95LdrWimbootStoreAddSource(&S,21,&Other[2])==Rc95LdrSuccess);
    CHECK(Rc95LdrWimbootStoreAddSource(&S,22,&Other[3])==Rc95LdrOutOfMemory);

    /* Per-file size cap. */
    Rc95LdrWimbootStoreDestroy(&S);
    CHECK(Rc95LdrWimbootStoreInitialize(&S,&A,999)==Rc95LdrSuccess);
    B=Rc95LdrWimbootStoreGetBacking(&S);
    CHECK(Rc95LdrWimbootStoreAddSource(&S,7,&Wim)==Rc95LdrSuccess);
    Pointer(&P,7,&Entries[0]);
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrOutOfBounds);

    /* Destroy releases open handles; nothing leaks. */
    S.MaximumFileSize=RC95LDR_WIM_DEFAULT_MAX_FILE_SIZE;
    CHECK(B->Open(B->Context,&P,&H[0],&Size)==Rc95LdrSuccess);
    Rc95LdrWimbootStoreDestroy(&S);
    CHECK(Allocs==Frees);
    CHECK(Rc95LdrWimbootStoreGetBacking(&S)==NULL);

    puts("RC95LDR WIMBoot store tests passed");
    return 0;
}
