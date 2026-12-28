/*
 * PROJECT:    RC95-OS WIM filesystem
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Mounted archive and stream read interfaces
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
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
    WIM_FILE_INDEX FileIndex;
    ULONG ImageIndex;
    UCHAR MetadataDigest[20];
    PVOID VerifyBuffer;
    PSECURITY_DESCRIPTOR DefaultSecurity;
} WIMFS_MOUNT;
NTSTATUS WimFsMountArchive(WIMFS_MOUNT *, PHYSICAL_ADDRESS, SIZE_T, ULONG);
NTSTATUS WimFsMountFile(WIMFS_MOUNT *, PUNICODE_STRING, ULONG);
VOID WimFsUnmountArchive(WIMFS_MOUNT *);
#define WIMFS_MAIN_STREAM ((SIZE_T)-1)
NTSTATUS WimFsReadStream(WIMFS_MOUNT *, const WIM_DIRECTORY_NODE *, SIZE_T,
                         ULONGLONG, PVOID, ULONG, PULONG);
NTSTATUS WimFsVerifyArchive(WIMFS_MOUNT *);
PSECURITY_DESCRIPTOR WimFsSecurityDescriptor(WIMFS_MOUNT *, const WIM_DIRECTORY_NODE *);
NTSTATUS WimFsReadReparse(WIMFS_MOUNT *, const WIM_DIRECTORY_NODE *, PVOID, ULONG, PULONG);
#endif
