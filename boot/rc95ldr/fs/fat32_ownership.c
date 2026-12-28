#include "rc95ldr_fat32.h"
#include <string.h>
#define OWN_EOC 0x0ffffff8u
#define OWN_BAD 0x0ffffff7u
#define OWN_FILE 1u
#define OWN_DIR 2u
static int
OwnRangesOverlap(const void *A,size_t ASize,const void *B,size_t BSize)
{
    uintptr_t X=(uintptr_t)A,Y=(uintptr_t)B;
    if(ASize>UINTPTR_MAX-X||BSize>UINTPTR_MAX-Y)return 1;
    return X<Y+BSize&&Y<X+ASize;
}
static RC95LDR_STATUS
OwnValidateWorkspaceRanges(RC95LDR_FAT32 *F,
                           RC95LDR_FAT32_OWNERSHIP_WORKSPACE *W)
{
    size_t QueueBytes;
    if(!Rc95LdrMultiplySize(F->ClusterCount,sizeof(uint32_t),&QueueBytes))
        return Rc95LdrIntegerOverflow;
    if(OwnRangesOverlap(W->Ownership,F->ClusterCount,
                        W->DirectoryQueue,QueueBytes)||
       OwnRangesOverlap(W->Ownership,F->ClusterCount,
                        W->SectorBuffer,F->BytesPerSector)||
       OwnRangesOverlap(W->DirectoryQueue,QueueBytes,
                        W->SectorBuffer,F->BytesPerSector)||
       OwnRangesOverlap(W,sizeof(*W),W->Ownership,F->ClusterCount)||
       OwnRangesOverlap(W,sizeof(*W),W->DirectoryQueue,QueueBytes)||
       OwnRangesOverlap(W,sizeof(*W),W->SectorBuffer,F->BytesPerSector)||
       OwnRangesOverlap(F,sizeof(*F),W->Ownership,F->ClusterCount)||
       OwnRangesOverlap(F,sizeof(*F),W->DirectoryQueue,QueueBytes)||
       OwnRangesOverlap(F,sizeof(*F),W->SectorBuffer,F->BytesPerSector))
        return Rc95LdrInvalidParameter;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS
OwnReadSector(RC95LDR_FAT32 *F,uint64_t R,uint8_t *B)
{
    if(R>=F->PartitionBlockCount||F->PartitionStartLba>UINT64_MAX-R)
        return Rc95LdrOutOfBounds;
    return Rc95LdrReadBlocks(F->Device,F->PartitionStartLba+R,1,B,F->BytesPerSector);
}
static RC95LDR_STATUS
OwnReadFat(RC95LDR_FAT32 *F,uint32_t C,uint32_t *V,uint8_t *B)
{
    uint32_t O=C*4u,I,First,Last;
    RC95LDR_STATUS S;
    if(C<2u||C>=F->ClusterCount+2u)return Rc95LdrCorruptData;
    First=F->FatMirroringEnabled?0u:F->ActiveFat;
    Last=F->FatMirroringEnabled?F->FatCount:First+1u;
    S=OwnReadSector(F,(uint64_t)F->ReservedSectors+(uint64_t)First*F->FatSectors+O/F->BytesPerSector,B);
    if(S!=Rc95LdrSuccess)return S;
    *V=Rc95LdrReadU32(B+O%F->BytesPerSector)&0x0fffffffu;
    for(I=First+1u;I<Last;I++){
        uint32_t X;
        S=OwnReadSector(F,(uint64_t)F->ReservedSectors+(uint64_t)I*F->FatSectors+O/F->BytesPerSector,B);
        if(S!=Rc95LdrSuccess)return S;
        X=Rc95LdrReadU32(B+O%F->BytesPerSector)&0x0fffffffu;
        if(X!=*V)return Rc95LdrCorruptData;
    }
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS
OwnNext(RC95LDR_FAT32 *F,uint32_t C,uint32_t *N,uint8_t *B)
{
    RC95LDR_STATUS S=OwnReadFat(F,C,N,B);
    if(S!=Rc95LdrSuccess)return S;
    if(*N<OWN_EOC&&(*N<2u||*N==OWN_BAD||
       (*N>=0x0ffffff0u&&*N<=0x0ffffff6u)||*N>=F->ClusterCount+2u))
        return Rc95LdrCorruptData;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS
OwnFileChain(RC95LDR_FAT32 *F,RC95LDR_FAT32_OWNERSHIP_WORKSPACE *W,
             uint32_t C,uint32_t Size)
{
    uint64_t CB=(uint64_t)F->BytesPerSector*F->SectorsPerCluster;
    uint32_t Count=0;
    if(!C)return Size?Rc95LdrCorruptData:Rc95LdrSuccess;
    /* FAT specifies cluster zero for an empty regular file. A nonzero
       chain on a zero-length file is an orphaned/preallocated allocation and
       must not be accepted by the mutation safety audit. */
    if(!Size)return Rc95LdrCorruptData;
    if(C<2u||C>=F->ClusterCount+2u)return Rc95LdrCorruptData;
    for(;;){
        uint32_t N;RC95LDR_STATUS S;
        if(++Count>F->ClusterCount||W->Ownership[C-2u])return Rc95LdrCorruptData;
        W->Ownership[C-2u]=OWN_FILE;
        S=OwnNext(F,C,&N,W->SectorBuffer);if(S!=Rc95LdrSuccess)return S;
        if(N>=OWN_EOC)break;
        C=N;
    }
    /* A regular file owns exactly ceil(Size / ClusterBytes) clusters.
       Accepting a longer chain hides surplus allocated clusters behind EOF
       and makes the ownership audit less strict than the directory metadata. */
    return (uint64_t)Count==(Size+CB-1u)/CB?Rc95LdrSuccess:Rc95LdrCorruptData;
}
RC95LDR_STATUS
Rc95LdrFat32GetOwnershipWorkspaceRequirements(
    const RC95LDR_FAT32 *F,size_t *OwnershipBytes,
    size_t *DirectoryQueueBytes,size_t *SectorBufferBytes)
{
    size_t QueueBytes;
    if(!F||!F->Mounted||!OwnershipBytes||!DirectoryQueueBytes||
       !SectorBufferBytes)
        return Rc95LdrInvalidParameter;
    if(!Rc95LdrMultiplySize(F->ClusterCount,sizeof(uint32_t),&QueueBytes))
        return Rc95LdrIntegerOverflow;
    *OwnershipBytes=F->ClusterCount;
    *DirectoryQueueBytes=QueueBytes;
    *SectorBufferBytes=F->BytesPerSector;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrFat32ValidateOwnership(RC95LDR_FAT32 *F,RC95LDR_FAT32_OWNERSHIP_WORKSPACE *W)
{
    uint8_t *B;
    uint32_t Qh=0,Qt=0,C;
    RC95LDR_STATUS S;
    if(!F||!F->Mounted||!W||!W->Ownership||!W->DirectoryQueue||!W->SectorBuffer)
        return Rc95LdrInvalidParameter;
    if(W->OwnershipBytes<F->ClusterCount||W->DirectoryQueueEntries<F->ClusterCount||W->SectorBufferBytes<F->BytesPerSector)
        return Rc95LdrOutOfMemory;
    S=OwnValidateWorkspaceRanges(F,W);
    if(S!=Rc95LdrSuccess)return S;
    B=W->SectorBuffer;
    memset(W->Ownership,0,F->ClusterCount);
    if(F->RootCluster<2u||F->RootCluster>=F->ClusterCount+2u)
        return Rc95LdrCorruptData;
    W->Ownership[F->RootCluster-2u]=OWN_DIR;
    W->DirectoryQueue[Qt++]=F->RootCluster;
    while(Qh<Qt){
        uint32_t Cur=W->DirectoryQueue[Qh++],Guard=0;
        int End=0;
        for(;;){
            uint32_t Si;
            for(Si=0;Si<F->SectorsPerCluster&&!End;Si++){
                uint32_t O;
                uint64_t R=(uint64_t)F->DataStartSector+
                    (uint64_t)(Cur-2u)*F->SectorsPerCluster+Si;
                S=OwnReadSector(F,R,B);if(S!=Rc95LdrSuccess)return S;
                for(O=0;O+32u<=F->BytesPerSector;O+=32u){
                    const uint8_t *E=B+O;uint8_t A=E[11];uint32_t First,Size;
                    if(E[0]==0u){End=1;break;}
                    if(E[0]==0xe5u)continue;
                    /* FAT reserves attribute bits 6-7; a volume label cannot
                       simultaneously describe a directory. Treat either as
                       malformed rather than silently omitting its cluster. */
                    if((A&0xc0u)||(A&0x18u)==0x18u)
                        return Rc95LdrCorruptData;
                    if(A==0x0fu||(A&0x08u)||E[0]=='.')continue;
                    if(Rc95LdrReadU16(E+20)&0xf000u)
                        return Rc95LdrCorruptData;
                    First=((uint32_t)Rc95LdrReadU16(E+20)<<16)|Rc95LdrReadU16(E+26);
                    Size=Rc95LdrReadU32(E+28);
                    if(A&0x10u){
                        if(First<2u||First>=F->ClusterCount+2u||
                           Qt>=F->ClusterCount||W->Ownership[First-2u])
                            return Rc95LdrCorruptData;
                        W->Ownership[First-2u]=OWN_DIR;
                        W->DirectoryQueue[Qt++]=First;
                    }else{
                        S=OwnFileChain(F,W,First,Size);
                        if(S!=Rc95LdrSuccess)return S;
                        /* OwnFileChain uses SectorBuffer for FAT reads. Restore
                           the directory sector before advancing to its next
                           entry; otherwise later entries in this sector are
                           parsed as FAT bytes and cross-links can be missed. */
                        S=OwnReadSector(F,R,B);
                        if(S!=Rc95LdrSuccess)return S;
                    }
                }
            }
            {
                uint32_t N;
                if(++Guard>F->ClusterCount)return Rc95LdrCorruptData;
                S=OwnNext(F,Cur,&N,B);if(S!=Rc95LdrSuccess)return S;
                if(N>=OWN_EOC)break;
                if(W->Ownership[N-2u])return Rc95LdrCorruptData;
                W->Ownership[N-2u]=OWN_DIR;
                Cur=N;
            }
        }
    }
    /* Every non-free data cluster must be reachable from the root tree;
       reachable clusters must not be marked free. */
    for(C=2u;C<F->ClusterCount+2u;C++){
        uint32_t V;S=OwnReadFat(F,C,&V,B);if(S!=Rc95LdrSuccess)return S;
        if((V==0u)!=(W->Ownership[C-2u]==0u))return Rc95LdrCorruptData;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrFat32SetOwnershipWorkspace(RC95LDR_FAT32 *F,
                                  RC95LDR_FAT32_OWNERSHIP_WORKSPACE *W)
{
    RC95LDR_STATUS S;
    if(!F||!F->Mounted||!W)return Rc95LdrInvalidParameter;
    F->OwnershipWorkspace=W;
    S=Rc95LdrFat32ValidateOwnership(F,W);
    if(S!=Rc95LdrSuccess)F->OwnershipWorkspace=NULL;
    return S;
}

RC95LDR_STATUS
Rc95LdrFat32ClearOwnershipWorkspace(RC95LDR_FAT32 *F,
                                    RC95LDR_FAT32_OWNERSHIP_WORKSPACE *W)
{
    if(!F||!W||!F->Mounted||F->OwnershipWorkspace!=W)
        return Rc95LdrInvalidParameter;
    F->OwnershipWorkspace=NULL;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrFat32InitializeWorkspaceOwner(
    RC95LDR_FAT32_WORKSPACE_OWNER *Owner,RC95LDR_FAT32 *F,
    RC95LDR_FAT32_WORKSPACE_ALLOCATE Allocate,
    RC95LDR_FAT32_WORKSPACE_FREE Free,void *AllocatorContext)
{
    size_t OwnershipBytes,QueueBytes,SectorBytes;
    RC95LDR_STATUS S;
    if(!Owner||!F||!Allocate||!Free||!F->Mounted)
        return Rc95LdrInvalidParameter;
    memset(Owner,0,sizeof(*Owner));
    S=Rc95LdrFat32GetOwnershipWorkspaceRequirements(
        F,&OwnershipBytes,&QueueBytes,&SectorBytes);
    if(S!=Rc95LdrSuccess)return S;
    Owner->Allocate=Allocate;Owner->Free=Free;
    Owner->AllocatorContext=AllocatorContext;Owner->Volume=F;
    Owner->Workspace.Ownership=(uint8_t*)Allocate(AllocatorContext,OwnershipBytes);
    if(!Owner->Workspace.Ownership){S=Rc95LdrOutOfMemory;goto Failure;}
    Owner->Workspace.OwnershipBytes=OwnershipBytes;
    Owner->Workspace.DirectoryQueue=(uint32_t*)Allocate(AllocatorContext,QueueBytes);
    if(!Owner->Workspace.DirectoryQueue){S=Rc95LdrOutOfMemory;goto Failure;}
    Owner->Workspace.DirectoryQueueEntries=QueueBytes/sizeof(uint32_t);
    Owner->Workspace.SectorBuffer=(uint8_t*)Allocate(AllocatorContext,SectorBytes);
    if(!Owner->Workspace.SectorBuffer){S=Rc95LdrOutOfMemory;goto Failure;}
    Owner->Workspace.SectorBufferBytes=SectorBytes;
    S=Rc95LdrFat32SetOwnershipWorkspace(F,&Owner->Workspace);
    if(S!=Rc95LdrSuccess)goto Failure;
    return Rc95LdrSuccess;
Failure:
    if(Owner->Workspace.SectorBuffer)Free(AllocatorContext,Owner->Workspace.SectorBuffer);
    if(Owner->Workspace.DirectoryQueue)Free(AllocatorContext,Owner->Workspace.DirectoryQueue);
    if(Owner->Workspace.Ownership)Free(AllocatorContext,Owner->Workspace.Ownership);
    memset(Owner,0,sizeof(*Owner));
    return S;
}

RC95LDR_STATUS
Rc95LdrFat32ReleaseWorkspaceOwner(RC95LDR_FAT32_WORKSPACE_OWNER *Owner)
{
    RC95LDR_STATUS S;
    if(!Owner||!Owner->Free)return Rc95LdrInvalidParameter;
    if(Owner->Volume&&Owner->Volume->Mounted){
        S=Rc95LdrFat32ClearOwnershipWorkspace(Owner->Volume,&Owner->Workspace);
        if(S!=Rc95LdrSuccess)return S;
    }
    Owner->Free(Owner->AllocatorContext,Owner->Workspace.SectorBuffer);
    Owner->Free(Owner->AllocatorContext,Owner->Workspace.DirectoryQueue);
    Owner->Free(Owner->AllocatorContext,Owner->Workspace.Ownership);
    memset(Owner,0,sizeof(*Owner));
    return Rc95LdrSuccess;
}
