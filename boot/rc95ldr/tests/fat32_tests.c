#include "rc95ldr_fat32.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define SECTORS 67000u
#define FAT_START 32u
#define FAT_SIZE 520u
#define DATA_START (FAT_START+2u*FAT_SIZE)
static uint8_t *Image;
static int FailWrite;
static unsigned WriteCount,FailWriteAt,FlushCount;
static int FailFlush;
static void p16(uint8_t*p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void p32(uint8_t*p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static RC95LDR_STATUS Read(void*c,uint64_t lba,uint32_t n,void*b,size_t cap)
{size_t bytes=(size_t)n*512;(void)c;if(lba>SECTORS||n>SECTORS-lba||bytes>cap)return Rc95LdrOutOfBounds;memcpy(b,Image+(size_t)lba*512,bytes);return Rc95LdrSuccess;}
static RC95LDR_STATUS ReadHuge(void*c,uint64_t lba,uint32_t n,void*b,size_t cap)
{(void)c;if(lba!=0||n!=1||cap<512)return Rc95LdrOutOfBounds;memcpy(b,Image,512);return Rc95LdrSuccess;}
static RC95LDR_STATUS Write(void*c,uint64_t lba,uint32_t n,const void*b,size_t bytes)
{(void)c;WriteCount++;if(FailWrite||(FailWriteAt&&WriteCount==FailWriteAt))return Rc95LdrIoError;if(lba>SECTORS||n>SECTORS-lba||bytes!=(size_t)n*512)return Rc95LdrOutOfBounds;memcpy(Image+(size_t)lba*512,b,bytes);return Rc95LdrSuccess;}
static RC95LDR_STATUS Flush(void*c)
{(void)c;FlushCount++;return FailFlush?Rc95LdrIoError:Rc95LdrSuccess;}
static uint32_t get32(const uint8_t*p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void fat(uint32_t cluster,uint32_t next)
{
    p32(Image+(size_t)FAT_START*512+cluster*4,next);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+cluster*4,next);
}
static uint8_t checksum(const uint8_t n[11]){uint8_t s=0;unsigned i;for(i=0;i<11;i++)s=(uint8_t)(((s&1)?0x80:0)+(s>>1)+n[i]);return s;}
static void entry(uint8_t*e,const char name[11],uint8_t attr,uint32_t cl,uint32_t size)
{memset(e,0,32);memcpy(e,name,11);e[11]=attr;p16(e+20,(uint16_t)(cl>>16));p16(e+26,(uint16_t)cl);p32(e+28,size);}
static int reject_bpb16(RC95LDR_BLOCK_DEVICE *dev,RC95LDR_FAT32 *volume,
                        unsigned offset,uint16_t value)
{
    uint16_t saved=(uint16_t)(Image[offset]|((uint16_t)Image[offset+1]<<8));
    RC95LDR_STATUS status;
    p16(Image+offset,value);
    status=Rc95LdrFat32Mount(volume,dev,0);
    p16(Image+offset,saved);
    return status==Rc95LdrCorruptData&&!volume->Mounted;
}
static int reject_bpb32(RC95LDR_BLOCK_DEVICE *dev,RC95LDR_FAT32 *volume,
                        unsigned offset,uint32_t value)
{
    uint32_t saved=(uint32_t)Image[offset]|((uint32_t)Image[offset+1]<<8)|
                   ((uint32_t)Image[offset+2]<<16)|((uint32_t)Image[offset+3]<<24);
    RC95LDR_STATUS status;
    p32(Image+offset,value);
    status=Rc95LdrFat32Mount(volume,dev,0);
    p32(Image+offset,saved);
    return status==Rc95LdrCorruptData&&!volume->Mounted;
}
static int reject_bpb8(RC95LDR_BLOCK_DEVICE *dev,RC95LDR_FAT32 *volume,
                       unsigned offset,uint8_t value)
{
    uint8_t saved=Image[offset];
    RC95LDR_STATUS status;
    Image[offset]=value;
    status=Rc95LdrFat32Mount(volume,dev,0);
    Image[offset]=saved;
    return status==Rc95LdrCorruptData&&!volume->Mounted;
}

typedef struct _TEST_ALLOCATOR { unsigned Calls, Frees, FailAt; } TEST_ALLOCATOR;
static void *TestAllocate(void *Context,size_t Bytes)
{ TEST_ALLOCATOR *A=Context; A->Calls++; if(A->FailAt&&A->Calls==A->FailAt)return NULL; return calloc(1,Bytes); }
static void TestFree(void *Context,void *Allocation)
{ TEST_ALLOCATOR *A=Context; if(Allocation){A->Frees++;free(Allocation);} }

int main(void)
{
    RC95LDR_BLOCK_DEVICE dev;RC95LDR_FAT32 fat32;RC95LDR_VOLUME volume;
    const RC95LDR_FILESYSTEM *fs;void *h=NULL;uint64_t size=0;char data[4];
    uint8_t *b,*root,*efi,*ms,*boot,*bcd,*lfn;uint8_t shortMs[11]={'M','I','C','R','O','S','~','1',' ',' ',' '};
    static const uint16_t name[26]={'M','i','c','r','o','s','o','f','t','S','y','s','t','e','m',0,0xffff,0xffff,0xffff,0xffff,0xffff,0xffff,0xffff,0xffff,0xffff};
    unsigned i; TEST_ALLOCATOR Allocator={0,0,2}; RC95LDR_FAT32_OWNERSHIP_WORKSPACE W; RC95LDR_FAT32_WORKSPACE_OWNER Owner; uint8_t *Owners=NULL; uint32_t *Dirs=NULL;
    Image=calloc(SECTORS,512);if(!Image)return 2;
    b=Image;p16(b+11,512);b[13]=1;p16(b+14,32);b[16]=2;p16(b+17,0);p16(b+19,0);p16(b+22,0);p32(b+32,SECTORS);p32(b+36,FAT_SIZE);p32(b+44,2);p16(b+48,1);p16(b+50,6);p16(b+510,0xaa55);
    /* Valid primary and backup FSInfo sectors with deliberately exact hints. */
    p32(Image+512,0x41615252u);p32(Image+512+484,0x61417272u);
    p32(Image+512+488,1234u);p32(Image+512+492,9u);p32(Image+512+508,0xaa550000u);
    p32(Image+7u*512u,0x41615252u);p32(Image+7u*512u+484,0x61417272u);
    p32(Image+7u*512u+488,1234u);p32(Image+7u*512u+492,9u);p32(Image+7u*512u+508,0xaa550000u);
    fat(0,0x0ffffff8);fat(1,0x0fffffff);fat(2,0x0fffffff);fat(3,0x0fffffff);fat(4,0x0fffffff);fat(5,0x0fffffff);fat(6,7);fat(7,0x0fffffff);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512,0x0ffffff8);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+4,0x0fffffff);
    root=Image+(size_t)(DATA_START+0)*512;efi=Image+(size_t)(DATA_START+1)*512;
    ms=Image+(size_t)(DATA_START+2)*512;boot=Image+(size_t)(DATA_START+3)*512;
    bcd=Image+(size_t)(DATA_START+4)*512;
    entry(root,"EFI        ",0x10,3,0);
    lfn=efi;memset(lfn,0xff,64);lfn[0]=0x42;lfn[11]=0x0f;lfn[12]=0;lfn[13]=checksum(shortMs);p16(lfn+26,0);
    {const unsigned off[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};for(i=0;i<13;i++)p16(lfn+off[i],name[13+i]);}
    lfn+=32;lfn[0]=0x01;lfn[11]=0x0f;lfn[12]=0;lfn[13]=checksum(shortMs);p16(lfn+26,0);
    {const unsigned off[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};for(i=0;i<13;i++)p16(lfn+off[i],name[i]);}
    entry(efi+64,(const char*)shortMs,0x10,4,0);
    entry(ms,"BOOT       ",0x10,5,0);
    entry(boot,"BCD        ",0x20,6,513);
    memcpy(bcd,"HIVE",4);
    entry(root+32,"HIBERFILSYS",0x20,9,513);
    fat(9,10);fat(10,0x0fffffff);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+9*4,10);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+10*4,0x0fffffff);
    memset(&dev,0,sizeof(dev));dev.BlockSize=512;dev.BlockCount=SECTORS;dev.Read=Read;dev.Write=Write;dev.Flush=Flush;
    /* Invalid BPB geometry must not mount or write to the backing disk. */
    b[13]=3;
    if(Rc95LdrFat32Mount(&fat32,&dev,0)==Rc95LdrSuccess||WriteCount!=0)return 1;
    b[13]=1;
    if(Rc95LdrFat32Mount(&fat32,&dev,0)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(Rc95LdrFat32BindVolume(&fat32,&volume)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs=volume.FileSystem;
    if(fs->OpenWrite(fs->FileSystemContext,"\\NO-WORKSPACE.TXT",1,&h,&size)!=Rc95LdrUnsupported||WriteCount!=0){fprintf(stderr,"FAT32 mutation gate failed %d\\n",__LINE__);return 1;}
    { size_t OwnershipBytes,QueueBytes,ScratchBytes; if(Rc95LdrFat32GetOwnershipWorkspaceRequirements(&fat32,&OwnershipBytes,&QueueBytes,&ScratchBytes)!=Rc95LdrSuccess||OwnershipBytes!=fat32.ClusterCount||QueueBytes!=(size_t)fat32.ClusterCount*sizeof(uint32_t)||ScratchBytes!=fat32.BytesPerSector){fprintf(stderr,"workspace sizing failed %d\\n",__LINE__);return 1;} if(Rc95LdrFat32InitializeWorkspaceOwner(&Owner,&fat32,TestAllocate,TestFree,&Allocator)!=Rc95LdrOutOfMemory||Allocator.Frees!=1||Owner.Free){fprintf(stderr,"workspace allocation rollback failed %d\\n",__LINE__);return 1;} Allocator.Calls=Allocator.Frees=0;Allocator.FailAt=0; if(Rc95LdrFat32InitializeWorkspaceOwner(&Owner,&fat32,TestAllocate,TestFree,&Allocator)!=Rc95LdrSuccess){fprintf(stderr,"workspace owner init failed %d\\n",__LINE__);return 1;} W=Owner.Workspace; fat(10,11);fat(11,0x0fffffff); if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"overallocated file chain accepted %d\\n",__LINE__);return 1;} fat(10,0x0fffffff);fat(11,0); Owners=W.Ownership; Dirs=W.DirectoryQueue; entry(root+64,"DUP.BIN    ",0x20,6,513); root[96]=0; { RC95LDR_STATUS AuditStatus=Rc95LdrFat32ValidateOwnership(&fat32,&W); if(AuditStatus!=Rc95LdrCorruptData){fprintf(stderr,"ownership crosslink failed %d status=%u owners[4]=%u owners[5]=%u fat6=%08x fat7=%08x\\n",__LINE__,(unsigned)AuditStatus,(unsigned)W.Ownership[4],(unsigned)W.Ownership[5],(unsigned)get32(Image+(size_t)FAT_START*512+24),(unsigned)get32(Image+(size_t)FAT_START*512+28));return 1;} } root[64]=0; fat(11,0x0fffffff); if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"ownership orphan failed %d\n",__LINE__);return 1;} fat(11,0); if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrSuccess)return 1; fat(11,0x0fffffff); entry(root+64,"EMPTY   BIN",0x20,11,0); root[96]=0; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"zero-length allocation accepted %d\\n",__LINE__);return 1;} root[64]=0; fat(11,0); entry(root+64,"BADHIGH BIN",0x20,0x10000006u,513); root[96]=0; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"reserved cluster bits accepted %d\\n",__LINE__);return 1;} root[64]=0; entry(root+64,"BADATTR TXT",0x48,11,0); root[96]=0; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"directory volume-label attribute accepted %d\\n",__LINE__);return 1;} root[64]=0; entry(root+64,"BADRES TXT",0x40,0,0); root[96]=0; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrCorruptData){fprintf(stderr,"reserved attributes accepted %d\\n",__LINE__);return 1;} root[64]=0; W.OwnershipBytes--; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrOutOfMemory)return 1; W.OwnershipBytes=fat32.ClusterCount; W.SectorBuffer=Owners; W.SectorBufferBytes=fat32.ClusterCount; if(Rc95LdrFat32ValidateOwnership(&fat32,&W)!=Rc95LdrInvalidParameter){fprintf(stderr,"ownership overlap failed %d\\n",__LINE__);return 1;} W=Owner.Workspace; }
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\..\\\\hiberfil.sys")!=Rc95LdrInvalidParameter||
       fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys\\\\")!=Rc95LdrInvalidParameter||
       fs->DeleteFile(fs->FileSystemContext,"\\\\hiber*.sys")!=Rc95LdrInvalidParameter||
       WriteCount!=0){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    root[32+11]=0x21; /* read-only + archive */
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrUnsupported||
       WriteCount!=0){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    root[32+11]=0x20;
    if(fs->OpenRead(fs->FileSystemContext,"\\EFI\\MicrosoftSystem\\Boot\\BCD",&h,&size)!=Rc95LdrSuccess||size!=513){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    /* A forged handle and a handle from another volume must be rejected
       before dereferencing caller-controlled memory. */
    if(fs->ReadAt(fs->FileSystemContext,(void*)(uintptr_t)1,0,data,1)!=
       Rc95LdrInvalidParameter){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs->Close(fs->FileSystemContext,(void*)(uintptr_t)1);
    {
        RC95LDR_FAT32 Other;
        if(Rc95LdrFat32Mount(&Other,&dev,0)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->ReadAt(fs->FileSystemContext,&Other.Files[0],0,data,1)!=
           Rc95LdrInvalidParameter){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        Rc95LdrFat32Unmount(&Other);
    }
    if(fs->ReadAt(fs->FileSystemContext,h,0,data,4)!=Rc95LdrSuccess||memcmp(data,"HIVE",4)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    /* The descriptor is snapshotted at mount; callback table edits by the
       caller do not invalidate an already-mounted filesystem. */
    {
        RC95LDR_BLOCK_READ SavedRead=dev.Read;
        dev.Read=NULL;
        if(fs->ReadAt(fs->FileSystemContext,h,0,data,4)!=Rc95LdrSuccess||
           memcmp(data,"HIVE",4)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        dev.Read=SavedRead;
    }
    /* Divergent mirrored FAT entries are corruption, not an alternate
       allocation map. */
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+6*4,0x0fffffff);
    if(fs->ReadAt(fs->FileSystemContext,h,512,data,1)!=Rc95LdrCorruptData){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fat(6,7);
    /* A reserved FAT32 marker must not be followed as a data cluster. */
    fat(6,0x0ffffff0);
    if(fs->ReadAt(fs->FileSystemContext,h,512,data,1)!=Rc95LdrCorruptData){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fat(6,7);
    Image[(size_t)(DATA_START+5)*512]=0x5a;
    if(fs->ReadAt(fs->FileSystemContext,h,512,data,1)!=Rc95LdrSuccess||data[0]!=0x5a){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(fs->ReadAt(fs->FileSystemContext,h,513,data,1)!=Rc95LdrOutOfBounds){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs->Close(fs->FileSystemContext,h);
    /* Delete a fragmented-chain candidate from the root, mirror both FATs,
       and remove the directory entry only after validating the whole chain. */
    if(!fs->DeleteFile||fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(Image[(size_t)(DATA_START+0)*512+32]!=0xe5||
       (get32(Image+(size_t)FAT_START*512+9*4)&0x0fffffffu)!=0||
       (get32(Image+(size_t)FAT_START*512+10*4)&0x0fffffffu)!=0||
       (get32(Image+(size_t)(FAT_START+FAT_SIZE)*512+9*4)&0x0fffffffu)!=0||
       (get32(Image+(size_t)(FAT_START+FAT_SIZE)*512+10*4)&0x0fffffffu)!=0||
       get32(Image+512+488)!=0xffffffffu||get32(Image+512+492)!=0xffffffffu||
       get32(Image+7u*512u+488)!=0xffffffffu||
       get32(Image+7u*512u+492)!=0xffffffffu){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(fs->OpenRead(fs->FileSystemContext,"\\\\hiberfil.sys",&h,&size)!=Rc95LdrNotFound){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    /* An injected first-write failure must be propagated, not reported as
       successful deletion. */
    entry(root+64,"HIBERFILSYS",0x20,9,513);fat(9,10);fat(10,0x0fffffff);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+9*4,10);
    p32(Image+(size_t)(FAT_START+FAT_SIZE)*512+10*4,0x0fffffff);
    FailWrite=1;
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrIoError){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    FailWrite=0;
    if(root[64]!= 'H'){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    /* A failure after directory removal but before FAT reclamation leaves
       the volume dirty and does not free a cluster still in the chain. The
       bystander entry must own a separate chain so the pre-delete ownership
       audit still sees a consistent volume. */
    entry(root+96,"HIBERFILSYS",0x20,11,513);
    fat(11,12);fat(12,0x0fffffff);
    WriteCount=0;FailWriteAt=4;
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrIoError||
       root[64]!=0xe5||root[96]!= 'H'||
       (get32(Image+(size_t)FAT_START*512+9*4)&0x0fffffffu)!=10u)
    {fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    FailWriteAt=0;
    /* Model offline repair of the cluster chain leaked by the interrupted
       delete so the next remount audits a consistent volume. */
    fat(9,0);fat(10,0);
    /* Read-only media and a volume already marked dirty are never mutated. */
    dev.Write=NULL;
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrUnsupported||
       root[96]!='H'){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    dev.Write=Write;
    if(fs->DeleteFile(fs->FileSystemContext,"\\\\hiberfil.sys")!=Rc95LdrUnsupported||
       root[96]!='H'){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    Rc95LdrFat32Unmount(&fat32);
    /* Mount must reject contradictory legacy geometry and reserved flags. */
    if(!reject_bpb16(&dev,&fat32,19,1)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* FAT16 total sectors */
    if(!reject_bpb16(&dev,&fat32,22,1)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* FAT16 FAT size */
    if(!reject_bpb16(&dev,&fat32,40,0x0100)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* reserved ExtFlags */
    if(!reject_bpb16(&dev,&fat32,40,0x0082)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* active FAT out of range */
    if(!reject_bpb16(&dev,&fat32,42,1)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* unsupported FAT version */
    if(!reject_bpb8(&dev,&fat32,13,3)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* non-power-of-two cluster */
    if(!reject_bpb8(&dev,&fat32,13,0)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* zero cluster size */
    if(!reject_bpb32(&dev,&fat32,32,SECTORS+1)){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;} /* beyond partition */

    /* Directory entries may continue in a non-contiguous cluster. */
    memset(ms,0xe5,512); /* no end-of-directory marker before the next cluster */
    entry(Image+(size_t)(DATA_START+6)*512,"BOOT       ",0x10,5,0); /* cluster 8 */
    fat(4,8);fat(8,0x0fffffff);
    if(Rc95LdrFat32Mount(&fat32,&dev,0)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(Rc95LdrFat32SetOwnershipWorkspace(&fat32,&W)!=Rc95LdrSuccess){fprintf(stderr,"ownership remount failed %d\\n",__LINE__);return 1;}
    if(Rc95LdrFat32BindVolume(&fat32,&volume)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs=volume.FileSystem;h=NULL;size=0;
    if(fs->OpenRead(fs->FileSystemContext,"\\EFI\\MicrosoftSystem\\Boot\\BCD",&h,&size)!=Rc95LdrSuccess||size!=513){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs->Close(fs->FileSystemContext,h);Rc95LdrFat32Unmount(&fat32);

    /* A free-cluster link in a directory chain is corruption, not EOF. */
    fat(4,0);
    if(Rc95LdrFat32Mount(&fat32,&dev,0)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(Rc95LdrFat32BindVolume(&fat32,&volume)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    fs=volume.FileSystem;h=NULL;size=0;
    if(fs->OpenRead(fs->FileSystemContext,"\\EFI\\MicrosoftSystem\\Missing",&h,&size)!=Rc95LdrCorruptData){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    Rc95LdrFat32Unmount(&fat32);
    /* A BPB whose cluster numbers enter the reserved FAT32 marker range is
       not a valid FAT32 volume, even when the partition is very large. */
    {
        RC95LDR_BLOCK_DEVICE huge={NULL,UINT64_C(0x10400014),512,ReadHuge,NULL};
        p32(b+32,0x10400014u);p32(b+36,0x00200001u);
        p32(b+44,0x0ffffff0u);
        if(Rc95LdrFat32MountPartition(&fat32,&huge,0,huge.BlockCount)!=
           Rc95LdrCorruptData){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        p32(b+32,SECTORS);p32(b+36,FAT_SIZE);p32(b+44,2);
    }
    /* Exercise the writable filesystem contract: create, random write,
       zero-filled growth, flush, resize, replace-rename, and delete. */
    {
        void *Writer=NULL,*Reader=NULL,*Extra=NULL;uint64_t FileSize=0;uint8_t Check[16];
        /* Previous injected-failure cases intentionally left the volume dirty.
           Restore both clean bits to model a clean remount before this test. */
        p32(Image+(size_t)FAT_START*512u+4u,
            get32(Image+(size_t)FAT_START*512u+4u)|0x0c000000u);
        p32(Image+(size_t)(FAT_START+FAT_SIZE)*512u+4u,
            get32(Image+(size_t)(FAT_START+FAT_SIZE)*512u+4u)|0x0c000000u);
        /* Restore the deliberately-corrupted subdirectory chain before
           testing allocation, so the fixture has no live directory pointing
           at a cluster advertised as free. */
        fat(4,8);fat(8,0x0fffffff);
        if(Rc95LdrFat32Mount(&fat32,&dev,0)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
    if(Rc95LdrFat32SetOwnershipWorkspace(&fat32,&W)!=Rc95LdrSuccess){fprintf(stderr,"ownership remount failed %d\\n",__LINE__);return 1;}
        if(Rc95LdrFat32BindVolume(&fat32,&volume)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs=volume.FileSystem;
        if(!fs->OpenWrite||!fs->WriteAt||!fs->Resize||!fs->Flush||
           !fs->RenameReplace||!fs->DeleteFile){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->OpenWrite(fs->FileSystemContext,"\\TEST.TXT",1,&Writer,&FileSize)!=
           Rc95LdrSuccess||FileSize!=0){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->WriteAt(fs->FileSystemContext,Writer,0,"DATA",4)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Resize(fs->FileSystemContext,Writer,513)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Resize(fs->FileSystemContext,Writer,4)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->WriteAt(fs->FileSystemContext,Writer,6,"Z",1)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Resize(fs->FileSystemContext,Writer,8)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Flush(fs->FileSystemContext,Writer)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(!FlushCount){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        FailFlush=1;
        if(fs->Flush(fs->FileSystemContext,Writer)!=Rc95LdrIoError){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        FailFlush=0;
        if(fs->OpenRead(fs->FileSystemContext,"\\TEST.TXT",&Reader,&FileSize)!=
           Rc95LdrUnsupported){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Writer);Writer=NULL;
        if(fs->OpenRead(fs->FileSystemContext,"\\TEST.TXT",&Reader,&FileSize)!=
           Rc95LdrSuccess||FileSize!=8){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        memset(Check,0xff,sizeof(Check));
        if(fs->ReadAt(fs->FileSystemContext,Reader,0,Check,8)!=Rc95LdrSuccess||
           memcmp(Check,"DATA\0\0Z\0",8)!=0){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Reader);Reader=NULL;
        if(fs->OpenWrite(fs->FileSystemContext,"\\TEST.TXT",0,&Writer,&FileSize)!=
           Rc95LdrSuccess||FileSize!=8){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->WriteAt(fs->FileSystemContext,Writer,1,"O",1)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Flush(fs->FileSystemContext,Writer)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Writer);Writer=NULL;
        if(fs->OpenWrite(fs->FileSystemContext,"\\DEST.TXT",1,&Reader,&FileSize)!=
           Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->WriteAt(fs->FileSystemContext,Reader,0,"OLD",3)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->Flush(fs->FileSystemContext,Reader)!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Reader);Reader=NULL;
        /* Creating into the end marker must preserve a new end marker in
           the following directory slot. */
        if(fs->OpenWrite(fs->FileSystemContext,"\\ENDMARK.TXT",1,&Extra,&FileSize)!=
           Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Extra);Extra=NULL;
        if(root[128]!= 'E'||root[160]!=0u){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->DeleteFile(fs->FileSystemContext,"\\ENDMARK.TXT")!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->RenameReplace(fs->FileSystemContext,"\\TEST.TXT","\\DEST.TXT")!=
           Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->OpenRead(fs->FileSystemContext,"\\TEST.TXT",&Reader,&FileSize)!=
           Rc95LdrNotFound){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->OpenRead(fs->FileSystemContext,"\\DEST.TXT",&Reader,&FileSize)!=
           Rc95LdrSuccess||FileSize!=8){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        memset(Check,0xff,sizeof(Check));
        if(fs->ReadAt(fs->FileSystemContext,Reader,0,Check,8)!=Rc95LdrSuccess||
           memcmp(Check,"DOTA\0\0Z\0",8)!=0){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        fs->Close(fs->FileSystemContext,Reader);Reader=NULL;
        if(fs->DeleteFile(fs->FileSystemContext,"\\DEST.TXT")!=Rc95LdrSuccess){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        if(fs->OpenRead(fs->FileSystemContext,"\\DEST.TXT",&Reader,&FileSize)!=
           Rc95LdrNotFound){fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;}
        /* A full handle table must fail before creating the requested file. */
        {
            void *Handles[RC95LDR_FAT32_MAX_OPEN_FILES];
            char Path[32];
            unsigned K;
            memset(Handles,0,sizeof(Handles));
            for(K=0;K<RC95LDR_FAT32_MAX_OPEN_FILES;K++){
                (void)snprintf(Path,sizeof(Path),"\\F%u.TXT",K);
                if(fs->OpenWrite(fs->FileSystemContext,Path,1,&Handles[K],&FileSize)!=
                   Rc95LdrSuccess||!Handles[K]){
                    fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;
                }
            }
            if(fs->OpenWrite(fs->FileSystemContext,"\\NINTH.TXT",1,&Extra,&FileSize)!=
               Rc95LdrOutOfMemory||Extra){
                fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;
            }
            if(fs->OpenRead(fs->FileSystemContext,"\\NINTH.TXT",&Reader,&FileSize)!=
               Rc95LdrNotFound){
                fprintf(stderr,"fat32 test failed at line %d\n",__LINE__);return 1;
            }
            for(K=0;K<RC95LDR_FAT32_MAX_OPEN_FILES;K++)
                fs->Close(fs->FileSystemContext,Handles[K]);
        }
        Rc95LdrFat32Unmount(&fat32);
    }
    if(Rc95LdrFat32ReleaseWorkspaceOwner(&Owner)!=Rc95LdrSuccess){fprintf(stderr,"workspace owner release failed %d\\n",__LINE__);return 1;}
    free(Image);
    puts("RC95LDR FAT32 directory-chain, long-name, BPB, and write tests passed");return 0;
}
