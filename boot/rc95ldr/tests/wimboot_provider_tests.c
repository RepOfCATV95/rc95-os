/*
 * WIMBoot pointer-file resolution through the NTFS filesystem provider.
 * Builds a minimal synthetic NTFS volume (boot sector, $MFT, root directory
 * with a resident $I30 index, one file record) and mutates the file record
 * into the shapes WIMBoot produces and the failure shapes it must reject.
 */
#include "rc95ldr_ntfs_volume.h"
#include "rc95ldr_ntfs_provider.h"
#include "rc95ldr_ntfs_index.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"WIMBoot provider test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)
#define DISK_BLOCKS 256u
#define FILE_RECORD_OFFSET (16u*512u)
#define OPEN(Name) \
    (Fs->OpenRead(Fs->FileSystemContext,(Name),&Handle,&Size))

static uint8_t Disk[DISK_BLOCKS*512u];
static uint8_t Workspace[65536u];
static void P16(uint8_t *P,uint16_t V){P[0]=(uint8_t)V;P[1]=(uint8_t)(V>>8);}
static void P32(uint8_t *P,uint32_t V){P16(P,(uint16_t)V);P16(P+2,(uint16_t)(V>>16));}
static void P64(uint8_t *P,uint64_t V){P32(P,(uint32_t)V);P32(P+4,(uint32_t)(V>>32));}

static RC95LDR_STATUS Read(void *C,uint64_t L,uint32_t N,void *B,size_t Bytes)
{
    (void)C;
    if(L>DISK_BLOCKS||N>DISK_BLOCKS-L||Bytes!=(size_t)N*512u)return Rc95LdrOutOfBounds;
    memcpy(B,Disk+L*512u,Bytes);return Rc95LdrSuccess;
}

static void MakeFileRecord(uint8_t *R,uint32_t Number)
{
    memset(R,0,1024);P32(R,RC95LDR_NTFS_FILE_MAGIC);P16(R+4,48);P16(R+6,3);
    P16(R+48,0xaaaa);P16(R+50,0x1111);P16(R+52,0x2222);
    P16(R+20,56);P32(R+24,60);P32(R+28,1024);P32(R+44,Number);
    P16(R+16,1);P16(R+22,1);P32(R+56,RC95LDR_NTFS_ATTRIBUTE_END);
    P16(R+510,0xaaaa);P16(R+1022,0xaaaa);
}

/* Mock backing: a 1024-byte resource whose byte N is (N & 0xff) ^ 0x5a. */
static struct {
    unsigned Opens, Closes, Reads; uint64_t Size; RC95LDR_STATUS OpenStatus;
    uint64_t LastId; uint8_t LastHash[RC95LDR_WIMBOOT_HASH_SIZE]; int Live;
} Mock;
static RC95LDR_STATUS MockOpen(void *C,const RC95LDR_WIMBOOT_POINTER *P,
                               void **H,uint64_t *Size)
{
    (void)C;++Mock.Opens;Mock.LastId=P->DataSourceId;
    memcpy(Mock.LastHash,P->Hash,sizeof(Mock.LastHash));
    if(Mock.OpenStatus!=Rc95LdrSuccess)return Mock.OpenStatus;
    *H=&Mock;*Size=Mock.Size;Mock.Live=1;return Rc95LdrSuccess;
}
static RC95LDR_STATUS MockReadAt(void *C,void *H,uint64_t Off,void *B,size_t N)
{
    size_t I;(void)C;(void)H;++Mock.Reads;
    if(Off>1024u||N>1024u-Off)return Rc95LdrOutOfBounds;
    for(I=0;I<N;I++)((uint8_t*)B)[I]=(uint8_t)(((Off+I)&0xffu)^0x5au);
    return Rc95LdrSuccess;
}
static void MockClose(void *C,void *H){(void)C;(void)H;++Mock.Closes;Mock.Live=0;}

static void BuildVolume(void)
{
    uint8_t *B=Disk,*Mft=Disk+4u*512u,*Dir=Disk+14u*512u;
    uint8_t Root[144];
    memset(Disk,0,sizeof(Disk));
    memcpy(B+3,"NTFS    ",8);P16(B+11,512);B[13]=1;
    P64(B+40,200);P64(B+48,4);P64(B+56,8);B[64]=(uint8_t)-10;B[68]=(uint8_t)-12;
    B[510]=0x55;B[511]=0xaa;
    /* $MFT: ten 1024-byte records in one run, VCN 0-19 at LCN 4. */
    MakeFileRecord(Mft,0);
    P32(Mft+56,0x80);P32(Mft+60,72);Mft[64]=1;P16(Mft+88,64);
    P64(Mft+72,0);P64(Mft+80,19);
    P64(Mft+96,20480);P64(Mft+104,20480);P64(Mft+112,20480);
    Mft[56+64]=0x11;Mft[56+65]=20;Mft[56+66]=4;Mft[56+67]=0;
    P32(Mft+128,RC95LDR_NTFS_ATTRIBUTE_END);P32(Mft+24,132);
    /* Root directory (record 5): resident $I30 root naming "W" -> record 6. */
    memset(Root,0,sizeof(Root));
    P32(Root,0x30);P32(Root+4,1);P32(Root+8,4096);Root[12]=1;
    P32(Root+16,16);P32(Root+20,128);P32(Root+24,128);
    P64(Root+32,((uint64_t)1<<48)|6u);P16(Root+40,96);P16(Root+42,68);
    P64(Root+48,((uint64_t)1<<48)|5u);
    Root[112]=1;Root[113]=1;P16(Root+114,'W');
    P16(Root+136,16);P16(Root+140,RC95LDR_NTFS_INDEX_ENTRY_END);
    MakeFileRecord(Dir,5);P16(Dir+22,3);
    P32(Dir+56,0x90);P32(Dir+60,176);Dir[56+9]=4;P16(Dir+56+10,24);
    P32(Dir+56+16,144);P16(Dir+56+20,32);
    P16(Dir+56+24,0x24);P16(Dir+56+26,'I');P16(Dir+56+28,'3');P16(Dir+56+30,'0');
    memcpy(Dir+56+32,Root,sizeof(Root));
    P32(Dir+56+176,RC95LDR_NTFS_ATTRIBUTE_END);P32(Dir+24,56+176+4);
}

/* Record 6 as a plain 512-byte nonresident file at LCN 100. */
static uint8_t *PlainFile(void)
{
    uint8_t *R=Disk+FILE_RECORD_OFFSET,*A=R+56;
    MakeFileRecord(R,6);
    P32(A,0x80);P32(A+4,72);A[8]=1;P64(A+16,0);P64(A+24,0);P16(A+32,64);
    P64(A+40,512);P64(A+48,512);P64(A+56,512);
    A[64]=0x11;A[65]=1;A[66]=100;A[67]=0;
    P32(A+72,RC95LDR_NTFS_ATTRIBUTE_END);P32(R+24,56+72+4);
    memset(Disk+100u*512u,'A',512);
    return A;
}

/* Turns the plain file into a WIMBoot pointer: sparse empty $DATA of the
 * logical size, plus a resident WOF $REPARSE_POINT. Returns the reparse value. */
static uint8_t *PointerFile(void)
{
    uint8_t *R=Disk+FILE_RECORD_OFFSET,*A=PlainFile(),*Rp=A+72,*V;
    unsigned K;
    P16(A+12,0x8000);P64(A+24,UINT64_MAX);
    P64(A+40,0);P64(A+48,1024);P64(A+56,0);
    A[64]=0;A[65]=0;A[66]=0;A[67]=0;
    P32(Rp,0xc0);P32(Rp+4,80);P16(Rp+10,24);P32(Rp+16,52);P16(Rp+20,24);
    V=Rp+24;
    P32(V,0x80000017u);P16(V+4,44);
    P32(V+8,1);P32(V+12,1);P32(V+16,1);P32(V+20,0);
    P64(V+24,0x1122334455667788ull);
    for(K=0;K<RC95LDR_WIMBOOT_HASH_SIZE;K++)V[32+K]=(uint8_t)(0xa0u+K);
    P32(Rp+80,RC95LDR_NTFS_ATTRIBUTE_END);P32(R+24,56+72+80+4);
    return V;
}

int main(void)
{
    RC95LDR_BLOCK_DEVICE D={NULL,DISK_BLOCKS,512,Read,NULL,NULL};
    RC95LDR_NTFS_VOLUME V;
    RC95LDR_NTFS_PROVIDER_CONTEXT Ctx;
    RC95LDR_VOLUME Mounted;
    RC95LDR_WIMBOOT_BACKING Backing;
    const RC95LDR_FILESYSTEM *Fs;
    uint8_t Scratch[8192],Buf[4],*Rv;
    void *Handle=NULL;uint64_t Size=0;

    Backing.Context=&Mock;Backing.Open=MockOpen;
    Backing.ReadAt=MockReadAt;Backing.Close=MockClose;

    BuildVolume();PlainFile();
    CHECK(Rc95LdrNtfsMountPartition(&V,&D,0,DISK_BLOCKS,Scratch,sizeof(Scratch))==Rc95LdrSuccess);
    CHECK(Rc95LdrNtfsBindVolume(&V,&Ctx,Workspace,sizeof(Workspace),&Mounted)==Rc95LdrSuccess);
    Fs=Mounted.FileSystem;

    /* Baseline: an ordinary file still opens and reads. */
    CHECK(OPEN("\\W")==Rc95LdrSuccess&&Size==512);
    CHECK(Fs->ReadAt(Fs->FileSystemContext,Handle,10,Buf,4)==Rc95LdrSuccess&&Buf[0]=='A');
    Fs->Close(Fs->FileSystemContext,Handle);

    /* Setter argument and state checks. */
    {RC95LDR_WIMBOOT_BACKING Bad=Backing;Bad.Close=NULL;
     CHECK(Rc95LdrNtfsSetWimBoot(&Ctx,&Bad)==Rc95LdrInvalidParameter);
     CHECK(Rc95LdrNtfsSetWimBoot(NULL,&Backing)==Rc95LdrInvalidParameter);}

    /* 1: a pointer without a backing is refused, never served as empty. */
    memset(&Mock,0,sizeof(Mock));Mock.Size=1024;
    PointerFile();
    CHECK(OPEN("\\W")==Rc95LdrUnsupported&&!Handle&&Mock.Opens==0);

    /* 2: with a backing, the pointer resolves; id and hash arrive intact. */
    CHECK(Rc95LdrNtfsSetWimBoot(&Ctx,&Backing)==Rc95LdrSuccess);
    CHECK(OPEN("\\W")==Rc95LdrSuccess&&Handle&&Size==1024&&Mock.Opens==1);
    CHECK(Mock.LastId==0x1122334455667788ull);
    CHECK(Mock.LastHash[0]==0xa0&&Mock.LastHash[19]==0xb3);
    CHECK(Rc95LdrNtfsSetWimBoot(&Ctx,NULL)==Rc95LdrInvalidParameter); /* live handle */
    CHECK(Fs->ReadAt(Fs->FileSystemContext,Handle,510,Buf,4)==Rc95LdrSuccess);
    CHECK(Buf[0]==(uint8_t)((510&0xff)^0x5a)&&Buf[2]==(uint8_t)((512&0xff)^0x5a));
    CHECK(Mock.Reads==1);
    CHECK(Fs->ReadAt(Fs->FileSystemContext,Handle,1022,Buf,4)==Rc95LdrOutOfBounds);
    CHECK(Mock.Reads==1); /* bounds are enforced before the backing is called */
    CHECK(Fs->ReadAt(Fs->FileSystemContext,Handle,1024,Buf,0)==Rc95LdrSuccess);
    Fs->Close(Fs->FileSystemContext,Handle);
    CHECK(Mock.Closes==1&&!Mock.Live);

    /* 3: logical-size mismatch fails closed and releases the handle. */
    Mock.Size=1000;
    CHECK(OPEN("\\W")==Rc95LdrCorruptData&&Mock.Opens==2&&Mock.Closes==2&&!Mock.Live);
    Mock.Size=1024;

    /* 4: dangling pointer is corruption; other backing errors pass through. */
    Mock.OpenStatus=Rc95LdrNotFound;
    CHECK(OPEN("\\W")==Rc95LdrCorruptData);
    Mock.OpenStatus=Rc95LdrOutOfMemory;
    CHECK(OPEN("\\W")==Rc95LdrOutOfMemory);
    Mock.OpenStatus=Rc95LdrSuccess;

    /* 5: Compact OS (WOF file provider) is not WIMBoot. */
    Rv=PointerFile();P32(Rv+12,2);
    CHECK(OPEN("\\W")==Rc95LdrUnsupported);

    /* 6: inconsistent reparse payload length. */
    Rv=PointerFile();P16(Rv+4,40);
    CHECK(OPEN("\\W")==Rc95LdrCorruptData);

    /* 7: a non-WOF reparse tag leaves ordinary opening untouched. */
    {unsigned Before=Mock.Opens;
     Rv=PointerFile();P32(Rv,0xa000000cu);
     /* Make the stub a real 512-byte file again. */
     P16(Disk+FILE_RECORD_OFFSET+56+12,0);
     P64(Disk+FILE_RECORD_OFFSET+56+24,0);
     P64(Disk+FILE_RECORD_OFFSET+56+40,512);P64(Disk+FILE_RECORD_OFFSET+56+48,512);
     P64(Disk+FILE_RECORD_OFFSET+56+56,512);
     Disk[FILE_RECORD_OFFSET+56+64]=0x11;Disk[FILE_RECORD_OFFSET+56+65]=1;
     Disk[FILE_RECORD_OFFSET+56+66]=100;
     CHECK(OPEN("\\W")==Rc95LdrSuccess&&Size==512&&Mock.Opens==Before);
     Fs->Close(Fs->FileSystemContext,Handle);}

    /* 8: Destroy closes handles still open on the backing. */
    PointerFile();
    {unsigned Before=Mock.Closes;
     CHECK(OPEN("\\W")==Rc95LdrSuccess);
     Rc95LdrNtfsDestroyFileSystem(&Ctx);
     CHECK(Mock.Closes==Before+1&&!Mock.Live);}

    /* 9: rebinding clears the backing: pointers are refused again. */
    CHECK(Rc95LdrNtfsBindVolume(&V,&Ctx,Workspace,sizeof(Workspace),&Mounted)==Rc95LdrSuccess);
    Fs=Mounted.FileSystem;
    CHECK(OPEN("\\W")==Rc95LdrUnsupported);
    Rc95LdrNtfsDestroyFileSystem(&Ctx);

    puts("RC95LDR WIMBoot NTFS provider tests passed");
    return 0;
}
