#ifndef _RC95_WIMFS_H_
#define _RC95_WIMFS_H_
#include <ntifs.h>
#include <libwim/wim_image.h>
typedef struct _WIMFS_MOUNT {
    PVOID Mapping;
    SIZE_T Length;
    BOOLEAN FileBacked;
    WIM_READER *Reader;
    PVOID Scratch;
    SIZE_T ScratchSize;
    SIZE_T ScratchUsed;
    BOOLEAN ScratchActive;
    WIM_DIRECTORY_NODE *Root;
} WIMFS_MOUNT;
NTSTATUS WimFsMountArchive(WIMFS_MOUNT *, PHYSICAL_ADDRESS, SIZE_T, ULONG);
NTSTATUS WimFsMountFile(WIMFS_MOUNT *, PUNICODE_STRING, ULONG);
VOID WimFsUnmountArchive(WIMFS_MOUNT *);
NTSTATUS WimFsReadNode(WIMFS_MOUNT *, const WIM_DIRECTORY_NODE *,
                       ULONGLONG, PVOID, ULONG, PULONG);
#endif
