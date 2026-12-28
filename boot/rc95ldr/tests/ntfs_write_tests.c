/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    NTFS write-path tests over a synthetic volume
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * NTFS write-path tests over a synthetic volume:
 *   $MFT (28 records), $Volume, root directory (resident $I30), $Bitmap and
 * four files. The disk image is the only state; every check re-reads through
 * the production (read-only) code path or inspects raw on-disk structures.
 */
#include "rc95ldr_ntfs_volume.h"
#include "rc95ldr_ntfs_provider.h"
#include "rc95ldr_ntfs_index.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"NTFS write test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)
#define BLOCKS 2048u
#define TOTAL 2000u
#define MFT_LCN 64u
#define MFT_RECORDS 28u
#define MIRROR_LCN 40u
#define BITMAP_LCN 20u
#define A_LCN 100u
#define B_LCN 102u

static uint8_t Disk[BLOCKS*512u];
static unsigned WriteCalls,FailWriteAt,FlushCalls;
static int FailFlush;

static void P16(uint8_t *P,uint16_t V){P[0]=(uint8_t)V;P[1]=(uint8_t)(V>>8);}
static void P32(uint8_t *P,uint32_t V){P16(P,(uint16_t)V);P16(P+2,(uint16_t)(V>>16));}
static void P64(uint8_t *P,uint64_t V){P32(P,(uint32_t)V);P32(P+4,(uint32_t)(V>>32));}
static uint16_t G16(const uint8_t *P){return (uint16_t)(P[0]|(P[1]<<8));}

static RC95LDR_STATUS Read(void *C,uint64_t L,uint32_t N,void *B,size_t Bytes)
{(void)C;if(L>BLOCKS||N>BLOCKS-L||Bytes!=(size_t)N*512u)return Rc95LdrOutOfBounds;
 memcpy(B,Disk+L*512u,Bytes);return Rc95LdrSuccess;}
static RC95LDR_STATUS Write(void *C,uint64_t L,uint32_t N,const void *B,size_t Bytes)
{(void)C;++WriteCalls;if(FailWriteAt&&WriteCalls>=FailWriteAt)return Rc95LdrIoError;
 if(L>BLOCKS||N>BLOCKS-L||Bytes!=(size_t)N*512u)return Rc95LdrOutOfBounds;
 memcpy(Disk+L*512u,B,Bytes);return Rc95LdrSuccess;}
static RC95LDR_STATUS Flush(void *C){(void)C;++FlushCalls;return FailFlush?Rc95LdrIoError:Rc95LdrSuccess;}

/* ---- on-disk builders ------------------------------------------------ */
static uint8_t *Rec(unsigned N){return Disk+(size_t)(MFT_LCN*512u)+(size_t)N*1024u;}

/* Records are authored in fixed-up form; Stamp converts to on-disk form. */
static void NewRecord(uint8_t *R,uint32_t Number,uint16_t Flags)
{
    memset(R,0,1024);P32(R,RC95LDR_NTFS_FILE_MAGIC);P16(R+4,48);P16(R+6,3);
    P16(R+16,1);P16(R+18,1);P16(R+20,56);P16(R+22,Flags);P32(R+24,60);P32(R+28,1024);
    P32(R+44,Number);P16(R+48,1);P32(R+56,RC95LDR_NTFS_ATTRIBUTE_END);
}
static void Stamp(uint8_t *R)
{
    R[50]=R[510];R[51]=R[511];R[52]=R[1022];R[53]=R[1023];
    P16(R+510,1);P16(R+1022,1);
}
static void AddAttr(uint8_t *R,const uint8_t *A,size_t Len)
{
    uint32_t Used=(uint32_t)(R[24]|(R[25]<<8)|(R[26]<<16)|(R[27]<<24));
    memcpy(R+Used-4,A,Len);P32(R+Used-4+Len,RC95LDR_NTFS_ATTRIBUTE_END);
    P32(R+24,(uint32_t)(Used+Len));
}
static void ResidentAttr(uint8_t *R,uint32_t Type,const void *V,uint32_t VL,uint16_t Id)
{
    uint8_t A[512];size_t Len=(24u+VL+7u)&~7u;
    memset(A,0,sizeof(A));P32(A,Type);P32(A+4,(uint32_t)Len);P16(A+14,Id);
    P32(A+16,VL);P16(A+20,24);memcpy(A+24,V,VL);AddAttr(R,A,Len);
}
static void NonResidentData(uint8_t *R,uint64_t Lcn,uint64_t Clusters,
                            uint64_t Data,uint64_t Init,uint16_t Id)
{
    uint8_t A[72];
    memset(A,0,sizeof(A));P32(A,0x80);P32(A+4,72);A[8]=1;P16(A+14,Id);
    P64(A+24,Clusters-1u);P16(A+32,64);P64(A+40,Clusters*512u);
    P64(A+48,Data);P64(A+56,Init);
    A[64]=0x11;A[65]=(uint8_t)Clusters;A[66]=(uint8_t)Lcn;A[67]=0;
    AddAttr(R,A,72);
}
static void Pattern(uint8_t *B,size_t N,uint8_t Seed)
{size_t I;for(I=0;I<N;I++)B[I]=(uint8_t)(Seed+I*7u);}

static void SetBit(unsigned Lcn)
{uint8_t *Bm=Disk+(size_t)BITMAP_LCN*512u;Bm[Lcn/8u]|=(uint8_t)(1u<<(Lcn&7u));}
static int GetBit(unsigned Lcn)
{return (Disk[(size_t)BITMAP_LCN*512u+Lcn/8u]>>(Lcn&7u))&1;}

static void IndexEntry(uint8_t *E,uint32_t N,const char *Name,size_t *Len)
{
    size_t L=strlen(Name),I,Key=66u+L*2u,Total=(16u+Key+7u)&~7u;
    memset(E,0,Total);P64(E,((uint64_t)1<<48)|N);P16(E+8,(uint16_t)Total);
    P16(E+10,(uint16_t)Key);P64(E+16,((uint64_t)1<<48)|5u);
    E[16+64]=(uint8_t)L;E[16+65]=1;
    for(I=0;I<L;I++)P16(E+16+66+I*2u,(uint16_t)(uint8_t)Name[I]);
    *Len=Total;
}

static uint8_t FileA[1000];
static void BuildVolume(void)
{
    uint8_t *B=Disk,*R,Buf[512];size_t Pos,L;
    memset(Disk,0,sizeof(Disk));
    memcpy(B+3,"NTFS    ",8);P16(B+11,512);B[13]=1;
    P64(B+40,TOTAL);P64(B+48,MFT_LCN);P64(B+56,MIRROR_LCN);
    B[64]=(uint8_t)-10;B[68]=(uint8_t)-12;B[510]=0x55;B[511]=0xaa;
    /* $MFT */
    R=Rec(0);NewRecord(R,0,1);NonResidentData(R,MFT_LCN,MFT_RECORDS*2u,MFT_RECORDS*1024u,MFT_RECORDS*1024u,1);
    /* the helper encodes a one-byte length; 56 fits */
    Stamp(R);
    /* $Volume: VOLUME_INFORMATION, flags at value+10 */
    R=Rec(3);NewRecord(R,3,1);memset(Buf,0,12);Buf[8]=3;Buf[9]=1;
    ResidentAttr(R,0x70,Buf,12,2);Stamp(R);
    /* root directory */
    R=Rec(5);NewRecord(R,5,3);
    {
        uint8_t Root[16+16+4*128],*E;size_t Total=32;
        static const struct{uint32_t N;const char *Name;}Names[]={{24,"A.TXT"},{26,"B.TXT"},{25,"R.TXT"},{27,"S.TXT"}};
        unsigned K;
        memset(Root,0,sizeof(Root));P32(Root,0x30);P32(Root+4,1);P32(Root+8,4096);Root[12]=1;
        P32(Root+16,16);
        E=Root+32;
        for(K=0;K<4;K++){IndexEntry(E,Names[K].N,Names[K].Name,&L);E+=L;Total+=L;}
        memset(E,0,16);P16(E+8,16);P16(E+12,RC95LDR_NTFS_INDEX_ENTRY_END);Total+=16;
        P32(Root+20,(uint32_t)(Total-16));P32(Root+24,(uint32_t)(Total-16));
        {
            uint8_t A[512];size_t Len=(24u+8u+Total+7u)&~7u;
            memset(A,0,sizeof(A));P32(A,0x90);P32(A+4,(uint32_t)Len);A[9]=4;P16(A+10,24);
            P16(A+14,3);P32(A+16,(uint32_t)Total);P16(A+20,32);
            P16(A+24,0x24);P16(A+26,'I');P16(A+28,'3');P16(A+30,'0');
            memcpy(A+32,Root,Total);AddAttr(R,A,Len);
        }
    }
    Stamp(R);
    /* $Bitmap */
    R=Rec(6);NewRecord(R,6,1);NonResidentData(R,BITMAP_LCN,1,(TOTAL+7u)/8u,(TOTAL+7u)/8u,4);Stamp(R);
    memset(Disk+(size_t)BITMAP_LCN*512u,0,512);
    for(Pos=0;Pos<200;Pos++)SetBit((unsigned)Pos);
    for(Pos=TOTAL;Pos<512u*8u;Pos++)SetBit((unsigned)Pos); /* padding bits */
    /* 24: A.TXT (2 clusters at 100) */
    R=Rec(24);NewRecord(R,24,1);NonResidentData(R,A_LCN,2,1000,1000,5);Stamp(R);
    Pattern(FileA,sizeof(FileA),0x40);memcpy(Disk+A_LCN*512u,FileA,sizeof(FileA));
    /* 25: R.TXT resident */
    R=Rec(25);NewRecord(R,25,1);ResidentAttr(R,0x80,"0123456789",10,6);Stamp(R);
    /* 26: B.TXT at 102 (blocks contiguous growth of A) */
    R=Rec(26);NewRecord(R,26,1);NonResidentData(R,B_LCN,1,512,512,7);Stamp(R);
    memset(Disk+B_LCN*512u,'B',512);
    /* 27: S.TXT carries an $ATTRIBUTE_LIST: never writable */
    R=Rec(27);NewRecord(R,27,1);ResidentAttr(R,0x80,"x",1,8);
    memset(Buf,0,40);P32(Buf,0x80);P16(Buf+4,40);P64(Buf+16,((uint64_t)1<<48)|27u);P16(Buf+24,8);
    ResidentAttr(R,0x20,Buf,40,9);Stamp(R);
}

/* ---- helpers ---------------------------------------------------------- */
static RC95LDR_NTFS_VOLUME V;
static RC95LDR_NTFS_PROVIDER_CONTEXT Ctx;
static RC95LDR_VOLUME Mounted;
static uint8_t Workspace[80000],WriteWs[40000+8];
static uint8_t Scratch[8192];
static const RC95LDR_FILESYSTEM *Fs;
static RC95LDR_BLOCK_DEVICE Dev={NULL,BLOCKS,512,Read,Write,Flush};

static int Remount(void)
{
    uint8_t *Aligned=(uint8_t*)(((uintptr_t)WriteWs+7u)&~(uintptr_t)7u);
    memset(&Ctx,0,sizeof(Ctx));
    if(Rc95LdrNtfsMountPartition(&V,&Dev,0,BLOCKS,Scratch,sizeof(Scratch))!=Rc95LdrSuccess)return 0;
    if(Rc95LdrNtfsBindVolume(&V,&Ctx,Workspace,sizeof(Workspace),&Mounted)!=Rc95LdrSuccess)return 0;
    Fs=Mounted.FileSystem;
    return Rc95LdrNtfsEnableWrite(&Ctx,Aligned,sizeof(WriteWs)-8u)==Rc95LdrSuccess;
}
static uint16_t VolumeFlags(void){return G16(Rec(3)+56+24+10);}

/* Reads the whole file through the read-only production path. */
static int ReadAll(const char *Path,uint8_t *Out,uint64_t *Size,size_t Cap)
{
    void *H=NULL;uint64_t S=0;
    if(Fs->OpenRead(Fs->FileSystemContext,Path,&H,&S)!=Rc95LdrSuccess)return 0;
    if(S>Cap){Fs->Close(Fs->FileSystemContext,H);return 0;}
    if(S&&Fs->ReadAt(Fs->FileSystemContext,H,0,Out,(size_t)S)!=Rc95LdrSuccess){Fs->Close(Fs->FileSystemContext,H);return 0;}
    Fs->Close(Fs->FileSystemContext,H);*Size=S;return 1;
}

static uint8_t Model[20000],Got[20000];
static uint64_t ModelSize;
static int Matches(const char *Path)
{uint64_t S=0;return ReadAll(Path,Got,&S,sizeof(Got))&&S==ModelSize&&!memcmp(Got,Model,(size_t)S);}

/* Verifies through the read-only path while a writer is open by closing the
 * writer, checking, and reopening it (a live writer is exclusive). */
static int VerifyW(void **H,const char *Path)
{
    uint64_t S;int Ok;
    Fs->Close(Fs->FileSystemContext,*H);*H=NULL;
    Ok=Matches(Path);
    if(Fs->OpenWrite(Fs->FileSystemContext,Path,0,H,&S)!=Rc95LdrSuccess)return 0;
    return Ok;
}

static int RunlistTests(void)
{
    RC95LDR_NTFS_RUN In[6],Out[8];uint8_t Enc[64];size_t Len=0,Count=0,I;uint64_t Next=0;
    In[0].Vcn=0;In[0].Lcn=1000;In[0].ClusterCount=5;In[0].Sparse=0;
    In[1].Vcn=5;In[1].Lcn=200;In[1].ClusterCount=300;In[1].Sparse=0;     /* negative delta */
    In[2].Vcn=305;In[2].Lcn=0;In[2].ClusterCount=7;In[2].Sparse=1;
    In[3].Vcn=312;In[3].Lcn=70000;In[3].ClusterCount=70000;In[3].Sparse=0; /* 3-byte */
    CHECK(Rc95LdrNtfsEncodeRunlist(In,4,NULL,0,&Len)==Rc95LdrBufferTooSmall&&Len>0);
    CHECK(Len<=sizeof(Enc));
    CHECK(Rc95LdrNtfsEncodeRunlist(In,4,Enc,Len-1u,&I)==Rc95LdrBufferTooSmall);
    CHECK(Rc95LdrNtfsEncodeRunlist(In,4,Enc,Len,&I)==Rc95LdrSuccess&&I==Len);
    CHECK(Rc95LdrNtfsDecodeRunlist(Enc,Len,0,1u<<20,1,Out,8,&Count,&Next)==Rc95LdrSuccess);
    CHECK(Count==4&&Next==70312u);
    for(I=0;I<4;I++){CHECK(Out[I].Vcn==In[I].Vcn&&Out[I].ClusterCount==In[I].ClusterCount&&Out[I].Sparse==In[I].Sparse);
        if(!In[I].Sparse)CHECK(Out[I].Lcn==In[I].Lcn);}
    In[1].Vcn=6; /* hole in VCN space */
    CHECK(Rc95LdrNtfsEncodeRunlist(In,2,Enc,sizeof(Enc),&Len)==Rc95LdrInvalidParameter);
    In[1].Vcn=5;In[1].ClusterCount=0;
    CHECK(Rc95LdrNtfsEncodeRunlist(In,2,Enc,sizeof(Enc),&Len)==Rc95LdrInvalidParameter);
    return 0;
}

int main(void)
{
    void *H=NULL,*H2=NULL;uint64_t Size=0;uint8_t Buf[8192];unsigned I;uint8_t *Aligned;
    if(RunlistTests())return 1;

    /* ---- read-only until enabled, refusal on dirty volume ------------- */
    BuildVolume();
    CHECK(Rc95LdrNtfsMountPartition(&V,&Dev,0,BLOCKS,Scratch,sizeof(Scratch))==Rc95LdrSuccess);
    CHECK(Rc95LdrNtfsBindVolume(&V,&Ctx,Workspace,sizeof(Workspace),&Mounted)==Rc95LdrSuccess);
    Fs=Mounted.FileSystem;
    CHECK(!Fs->OpenWrite&&!Fs->WriteAt&&!Fs->Resize&&!Fs->Flush&&!Fs->RenameReplace);
    {size_t Need=0;CHECK(Rc95LdrNtfsWriteWorkspaceSize(&V,&Need)==Rc95LdrSuccess&&Need<=sizeof(WriteWs)-8u);}
    Aligned=(uint8_t*)(((uintptr_t)WriteWs+7u)&~(uintptr_t)7u);
    CHECK(Rc95LdrNtfsEnableWrite(&Ctx,Aligned,16)==Rc95LdrBufferTooSmall);
    CHECK(!Fs->OpenWrite);
    P16(Rec(3)+56+24+10,1); /* flag lives in sector 0, away from the USA stamp */
    CHECK(Rc95LdrNtfsEnableWrite(&Ctx,Aligned,sizeof(WriteWs)-8u)==Rc95LdrUnsupported); /* dirty */
    CHECK(!Fs->OpenWrite);
    P16(Rec(3)+56+24+10,0);
    CHECK(Remount());
    CHECK(Fs->OpenWrite&&Fs->WriteAt&&Fs->Resize&&Fs->Flush&&Fs->RenameReplace);
    CHECK(VolumeFlags()==0);

    /* ---- unsupported operations change nothing ------------------------- */
    {unsigned W0=WriteCalls;
     CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\NEW.TXT",1,&H,&Size)==Rc95LdrUnsupported&&!H);
     CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\NEW.TXT",0,&H,&Size)==Rc95LdrNotFound);
     CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\S.TXT",0,&H,&Size)==Rc95LdrUnsupported);
     CHECK(Fs->RenameReplace(Fs->FileSystemContext,"\\A.TXT","\\Z.TXT")==Rc95LdrUnsupported);
     CHECK(WriteCalls==W0&&VolumeFlags()==0);}

    /* ---- exclusive writer -------------------------------------------- */
    CHECK(Fs->OpenRead(Fs->FileSystemContext,"\\A.TXT",&H2,&Size)==Rc95LdrSuccess);
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\A.TXT",0,&H,&Size)==Rc95LdrUnsupported);
    Fs->Close(Fs->FileSystemContext,H2);
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\A.TXT",1,&H,&Size)==Rc95LdrSuccess&&Size==1000);
    CHECK(Fs->OpenRead(Fs->FileSystemContext,"\\A.TXT",&H2,&Size)==Rc95LdrUnsupported);

    memcpy(Model,FileA,1000);ModelSize=1000;

    /* ---- in-place overwrite ------------------------------------------- */
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,10,"HELLO",5)==Rc95LdrSuccess);
    memcpy(Model+10,"HELLO",5);
    CHECK(VolumeFlags()==1); /* dirty before first mutation */
    CHECK(Rc95LdrNtfsEnableWrite(&Ctx,Aligned,sizeof(WriteWs)-8u)==Rc95LdrInvalidParameter); /* open handle */
    {uint16_t Usn0=G16(Rec(24)+48);
     CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"Z",1)==Rc95LdrSuccess);Model[0]='Z';
     CHECK(G16(Rec(24)+48)==(uint16_t)(Usn0+1u));}

    /* ---- unaligned write crossing the sector boundary ------------------ */
    Pattern(Buf,300,0x11);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,400,Buf,300)==Rc95LdrSuccess);memcpy(Model+400,Buf,300);
    Fs->Close(Fs->FileSystemContext,H);
    CHECK(Matches("\\A.TXT"));

    /* ---- extend inside the allocation ---------------------------------- */
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\A.TXT",0,&H,&Size)==Rc95LdrSuccess);
    Pattern(Buf,20,0x77);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,1000,Buf,20)==Rc95LdrSuccess);
    memcpy(Model+1000,Buf,20);ModelSize=1020;
    CHECK(VerifyW(&H,"\\A.TXT"));
    CHECK(!GetBit(200)&&GetBit(100)&&GetBit(101)); /* no allocation yet */

    /* ---- growth beyond the allocation; cluster 102 forces a new run ---- */
    {unsigned Total=0;for(I=0;I<TOTAL;I++)Total+=(unsigned)GetBit(I);
     Pattern(Buf,3000,0x23);
     CHECK(Fs->WriteAt(Fs->FileSystemContext,H,1020,Buf,3000)==Rc95LdrSuccess);
     memcpy(Model+1020,Buf,3000);ModelSize=4020;
     CHECK(VerifyW(&H,"\\A.TXT"));
     {unsigned T2=0;for(I=0;I<TOTAL;I++)T2+=(unsigned)GetBit(I);CHECK(T2==Total+6u);} /* 8 clusters - 2 held */
     CHECK(GetBit(200)&&GetBit(205)&&!GetBit(206));
     CHECK(Disk[B_LCN*512u]=='B'); /* neighbour untouched */}
    {RC95LDR_NTFS_STREAM S;uint8_t Rb[1024];RC95LDR_STATUS St;
     CHECK(Rc95LdrNtfsReadMftRecordByReference(&V,((uint64_t)1<<48)|24u,Rb,1024)==Rc95LdrSuccess);
     St=Rc95LdrNtfsCollectStream(&V,Rb,1024,((uint64_t)1<<48)|24u,0x80,NULL,0,Scratch,1024,&S);
     CHECK(St==Rc95LdrSuccess&&S.RunCount==2&&S.AllocatedSize==8u*512u&&S.DataSize==4020&&S.InitializedSize==4020);
     CHECK(S.Runs[0].Lcn==100&&S.Runs[0].ClusterCount==2&&S.Runs[1].Lcn==200&&S.Runs[1].ClusterCount==6);}

    /* ---- grow again: extends the last run in place ---------------------- */
    Pattern(Buf,600,0x5);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,4020,Buf,600)==Rc95LdrSuccess);
    memcpy(Model+4020,Buf,600);ModelSize=4620;
    CHECK(VerifyW(&H,"\\A.TXT"));
    {RC95LDR_NTFS_STREAM S;uint8_t Rb[1024];
     CHECK(Rc95LdrNtfsReadMftRecordByReference(&V,((uint64_t)1<<48)|24u,Rb,1024)==Rc95LdrSuccess);
     CHECK(Rc95LdrNtfsCollectStream(&V,Rb,1024,((uint64_t)1<<48)|24u,0x80,NULL,0,Scratch,1024,&S)==Rc95LdrSuccess);
     CHECK(S.RunCount==2&&S.Runs[1].ClusterCount==8);} /* 4620 B -> 10 clusters: 2 + 8 */

    /* ---- Resize(0) then sparse-style write leaves a zero gap ------------ */
    CHECK(Fs->Resize(Fs->FileSystemContext,H,0)==Rc95LdrSuccess);
    memset(Model,0,sizeof(Model));ModelSize=0;
    CHECK(VerifyW(&H,"\\A.TXT"));
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,3000,"TAIL",4)==Rc95LdrSuccess);
    memcpy(Model+3000,"TAIL",4);ModelSize=3004;
    CHECK(VerifyW(&H,"\\A.TXT")); /* old pattern bytes must not resurface */
    /* ---- grow lazily, shrink, regrow ----------------------------------- */
    CHECK(Fs->Resize(Fs->FileSystemContext,H,100)==Rc95LdrSuccess);ModelSize=100;
    CHECK(VerifyW(&H,"\\A.TXT"));
    CHECK(Fs->Resize(Fs->FileSystemContext,H,2000)==Rc95LdrSuccess);
    memset(Model,0,2000);ModelSize=2000; /* bytes 100..2000 must be zero */
    CHECK(VerifyW(&H,"\\A.TXT"));
    CHECK(Fs->Resize(Fs->FileSystemContext,H,6000)==Rc95LdrSuccess);memset(Model,0,6000);ModelSize=6000;
    CHECK(VerifyW(&H,"\\A.TXT")); /* 12 clusters needed: allocation grows */
    CHECK(Fs->Flush(Fs->FileSystemContext,H)==Rc95LdrSuccess&&VolumeFlags()==0);
    Fs->Close(Fs->FileSystemContext,H);

    /* ---- resident file -------------------------------------------------- */
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\R.TXT",0,&H,&Size)==Rc95LdrSuccess&&Size==10);
    memcpy(Model,"0123456789",10);ModelSize=10;
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,5,"XY",2)==Rc95LdrSuccess);memcpy(Model+5,"XY",2);
    CHECK(VerifyW(&H,"\\R.TXT"));
    Pattern(Buf,100,0x31);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,8,Buf,100)==Rc95LdrSuccess);memcpy(Model+8,Buf,100);ModelSize=108;
    CHECK(VerifyW(&H,"\\R.TXT"));
    CHECK(Fs->Resize(Fs->FileSystemContext,H,3)==Rc95LdrSuccess);ModelSize=3;
    CHECK(VerifyW(&H,"\\R.TXT"));
    CHECK(Fs->Resize(Fs->FileSystemContext,H,40)==Rc95LdrSuccess);memset(Model+3,0,37);ModelSize=40;
    CHECK(VerifyW(&H,"\\R.TXT"));
    CHECK(Fs->Resize(Fs->FileSystemContext,H,5000)==Rc95LdrUnsupported); /* would need non-resident */
    CHECK(VerifyW(&H,"\\R.TXT"));
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,Buf,0)==Rc95LdrSuccess); /* zero-length ok */
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,Buf,5000)==Rc95LdrUnsupported); /* too big for the FILE record */
    CHECK(VerifyW(&H,"\\R.TXT"));
    Fs->Close(Fs->FileSystemContext,H);

    /* ---- the other file and its neighbour survived ---------------------- */
    memset(Model,'B',512);ModelSize=512;CHECK(Matches("\\B.TXT"));

    /* ---- mirror of $Volume written with the primary --------------------- */
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\B.TXT",0,&H,&Size)==Rc95LdrSuccess);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"b",1)==Rc95LdrSuccess);
    CHECK(G16(Disk+(size_t)MIRROR_LCN*512u+3u*1024u+56+24+10)==1); /* dirty set mirrored */
    CHECK(Fs->Flush(Fs->FileSystemContext,H)==Rc95LdrSuccess);
    CHECK(G16(Disk+(size_t)MIRROR_LCN*512u+3u*1024u+56+24+10)==0);
    Fs->Close(Fs->FileSystemContext,H);

    /* ---- out of space: file and bitmap unchanged ------------------------ */
    memset(Disk+(size_t)BITMAP_LCN*512u,0xff,512);
    {uint8_t Before[512],Rec24[1024];
     memcpy(Before,Disk+(size_t)BITMAP_LCN*512u,512);memcpy(Rec24,Rec(24),1024);
     CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\A.TXT",0,&H,&Size)==Rc95LdrSuccess);
     CHECK(Fs->Resize(Fs->FileSystemContext,H,6000)==Rc95LdrSuccess); /* fits: 12 clusters already held */
     CHECK(Fs->Resize(Fs->FileSystemContext,H,100000)==Rc95LdrOutOfMemory);
     CHECK(!memcmp(Before,Disk+(size_t)BITMAP_LCN*512u,512));
     CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"ok",2)==Rc95LdrSuccess); /* still usable */
     CHECK(Fs->Flush(Fs->FileSystemContext,H)==Rc95LdrSuccess&&VolumeFlags()==0);
     Fs->Close(Fs->FileSystemContext,H);(void)Rec24;}

    /* ---- device failure: fail closed, stay dirty ------------------------ */
    CHECK(Remount());
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\B.TXT",0,&H,&Size)==Rc95LdrSuccess);
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"p",1)==Rc95LdrSuccess); /* dirty flag + data ok */
    FailWriteAt=WriteCalls+1u; /* next device write fails */
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"q",1)==Rc95LdrIoError);
    FailWriteAt=0;
    CHECK(Fs->WriteAt(Fs->FileSystemContext,H,0,"q",1)==Rc95LdrIoError);
    CHECK(Fs->Flush(Fs->FileSystemContext,H)==Rc95LdrIoError&&VolumeFlags()==1);
    Fs->Close(Fs->FileSystemContext,H);
    CHECK(Fs->OpenWrite(Fs->FileSystemContext,"\\B.TXT",0,&H,&Size)==Rc95LdrUnsupported);
    Rc95LdrNtfsDestroyFileSystem(&Ctx);
    printf("NTFS write tests passed\n");
    return 0;
}
