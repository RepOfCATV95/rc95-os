#ifndef _RC95LDR_FAT32_H_
#define _RC95LDR_FAT32_H_
#include "rc95ldr.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_FAT32_MAX_OPEN_FILES 8u
#define RC95LDR_FAT32_MAX_SECTOR_SIZE 4096u
typedef struct _RC95LDR_FAT32_FILE {
    uint32_t FirstCluster;
    uint32_t FileSize;
    uint64_t DirectorySector;
    uint16_t DirectoryOffset;
    uint8_t InUse;
    uint8_t Writable;
} RC95LDR_FAT32_FILE;
/* The mounted object is self-referential through PartitionDevice and
 * Interface. Keep it at a stable address until unmounted; do not copy/move it. */
typedef struct _RC95LDR_FAT32_OWNERSHIP_WORKSPACE { uint8_t *Ownership; size_t OwnershipBytes; uint32_t *DirectoryQueue; size_t DirectoryQueueEntries; uint8_t *SectorBuffer; size_t SectorBufferBytes; } RC95LDR_FAT32_OWNERSHIP_WORKSPACE;
typedef struct _RC95LDR_FAT32 {
    /* Snapshot the descriptor; DeviceContext remains caller-owned. */
    RC95LDR_BLOCK_DEVICE DeviceStorage;
    const RC95LDR_BLOCK_DEVICE *Device;
    RC95LDR_BLOCK_DEVICE PartitionDevice;
    uint64_t PartitionStartLba;
    uint64_t PartitionBlockCount;
    uint32_t BytesPerSector;
    uint32_t SectorsPerCluster;
    uint32_t ReservedSectors;
    uint32_t FsInfoSector;
    uint32_t BackupBootSector;
    uint32_t FatStartSector;
    uint32_t FatSectors;
    uint32_t RootCluster;
    uint32_t DataStartSector;
    uint32_t ClusterCount;
    uint32_t FatCount;
    uint32_t ActiveFat;
    uint8_t FatMirroringEnabled;
    uint8_t Mounted;
    RC95LDR_FAT32_OWNERSHIP_WORKSPACE *OwnershipWorkspace;
    RC95LDR_FAT32_FILE Files[RC95LDR_FAT32_MAX_OPEN_FILES];
    RC95LDR_FILESYSTEM Interface;
} RC95LDR_FAT32;
RC95LDR_STATUS Rc95LdrFat32Mount(RC95LDR_FAT32*,const RC95LDR_BLOCK_DEVICE*,uint64_t);
RC95LDR_STATUS Rc95LdrFat32MountPartition(RC95LDR_FAT32*,const RC95LDR_BLOCK_DEVICE*,uint64_t,uint64_t);
void Rc95LdrFat32Unmount(RC95LDR_FAT32*);
const RC95LDR_FILESYSTEM *Rc95LdrFat32GetInterface(RC95LDR_FAT32*);
RC95LDR_STATUS Rc95LdrFat32BindVolume(RC95LDR_FAT32*,RC95LDR_VOLUME*);
/* FAT32 mutation supports short 8.3 names for newly-created files and rename
 * destinations. RenameReplace is limited to one directory; its multi-sector
 * commit is protected by the FAT dirty bit, not journaled/atomic rollback.
 * Existing long names can still be opened, written, and deleted by their LFN. */
/* Caller supplies ClusterCount ownership bytes, ClusterCount queue entries, and a sector buffer at least BytesPerSector bytes long. */
/* Query exact caller-allocation sizes for the mounted volume. */
RC95LDR_STATUS Rc95LdrFat32GetOwnershipWorkspaceRequirements(
    const RC95LDR_FAT32*,size_t*,size_t*,size_t*);
RC95LDR_STATUS Rc95LdrFat32ValidateOwnership(RC95LDR_FAT32*,RC95LDR_FAT32_OWNERSHIP_WORKSPACE*);
RC95LDR_STATUS Rc95LdrFat32SetOwnershipWorkspace(RC95LDR_FAT32*,RC95LDR_FAT32_OWNERSHIP_WORKSPACE*);
RC95LDR_STATUS Rc95LdrFat32ClearOwnershipWorkspace(RC95LDR_FAT32*,RC95LDR_FAT32_OWNERSHIP_WORKSPACE*);
typedef void *(*RC95LDR_FAT32_WORKSPACE_ALLOCATE)(void*,size_t);
typedef void (*RC95LDR_FAT32_WORKSPACE_FREE)(void*,void*);
typedef struct _RC95LDR_FAT32_WORKSPACE_OWNER {
    RC95LDR_FAT32 *Volume;
    RC95LDR_FAT32_WORKSPACE_ALLOCATE Allocate;
    RC95LDR_FAT32_WORKSPACE_FREE Free;
    void *AllocatorContext;
    RC95LDR_FAT32_OWNERSHIP_WORKSPACE Workspace;
} RC95LDR_FAT32_WORKSPACE_OWNER;
/* Owner must remain at a stable address. Release before destroying the
 * mounted volume; reinitialize a fresh owner after every remount. */
RC95LDR_STATUS Rc95LdrFat32InitializeWorkspaceOwner(
    RC95LDR_FAT32_WORKSPACE_OWNER*,RC95LDR_FAT32*,
    RC95LDR_FAT32_WORKSPACE_ALLOCATE,RC95LDR_FAT32_WORKSPACE_FREE,void*);
RC95LDR_STATUS Rc95LdrFat32ReleaseWorkspaceOwner(
    RC95LDR_FAT32_WORKSPACE_OWNER*);

RC95LDR_STATUS Rc95LdrFat32DeleteFile(RC95LDR_FAT32*,const char*);
RC95LDR_STATUS Rc95LdrFat32RenameReplace(RC95LDR_FAT32*,const char*,const char*);
#ifdef __cplusplus
}
#endif
#endif
