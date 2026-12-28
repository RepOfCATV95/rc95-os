#!/usr/bin/env python3
# PROJECT:    CATV 95 Setup Library
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Test native WIM staging publication and explicit journal offsets
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Exercise the production routines against a native-I/O shim."""
import os
from pathlib import Path
import subprocess
import tempfile

source = Path(__file__).with_name("wimoperator.c").read_text(encoding="utf-8")
offset = source[source.index("static NTSTATUS\nWimJournalAppendOffset("):
                source.index("static NTSTATUS\nWimJournalAppendEx(")]
publish = source[source.index("static BOOLEAN\nWimEaUnsupported("):
                 source.index("/* No kernel API is passed")]
shim = r'''
#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
typedef int NTSTATUS, BOOLEAN, *PBOOLEAN;
typedef unsigned long ULONG;
typedef unsigned char UCHAR;
typedef long long LONGLONG;
typedef size_t SIZE_T;
typedef void *HANDLE, **PHANDLE;
typedef wchar_t WCHAR;
typedef const WCHAR *PCWSTR;
typedef WCHAR *PWSTR;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_STANDARD_INFORMATION;
typedef struct { unsigned char B[128]; } WIM_JOURNAL_FRAME;
typedef struct { size_t Information; } IO_STATUS_BLOCK;
typedef struct { PCWSTR Name; } UNICODE_STRING, OBJECT_ATTRIBUTES;
typedef struct { ULONG FileSystemAttributes, MaximumComponentNameLength, FileSystemNameLength; WCHAR FileSystemName[1]; } FILE_FS_ATTRIBUTE_INFORMATION;
typedef struct {
    unsigned char EaNameLength;
    char Name[10];
    unsigned char Value[20];
} WIM_STAGE_EA;
typedef struct {
    BOOLEAN ReplaceIfExists; HANDLE RootDirectory; ULONG FileNameLength;
    WCHAR FileName[1];
} FILE_RENAME_INFORMATION, *PFILE_RENAME_INFORMATION;
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_SUCCESS 0
#define STATUS_EAS_NOT_SUPPORTED -1
#define STATUS_INVALID_DEVICE_REQUEST -2
#define STATUS_NOT_SUPPORTED -3
#define STATUS_NOT_IMPLEMENTED -4
#define STATUS_INVALID_INFO_CLASS -5
#define STATUS_ACCESS_DENIED -6
#define STATUS_OBJECT_NAME_COLLISION -7
#define STATUS_NO_MORE_EAS -8
#define STATUS_NO_EAS_ON_FILE -9
#define STATUS_OBJECT_NAME_INVALID -10
#define STATUS_NO_MEMORY -11
#define STATUS_DATA_ERROR -12
#define STATUS_IO_DEVICE_ERROR -13
#define SETUP_WIM_PATH_CHARS 1024
#define FileStandardInformation 1
#define FileRenameInformation 2
#define FileFsAttributeInformation 3
#define _wcsnicmp wcsncmp
#define FILE_LIST_DIRECTORY 1
#define FILE_READ_DATA 2
#define FILE_WRITE_DATA 4
#define DELETE 8
#define FILE_READ_ATTRIBUTES 16
#define FILE_READ_EA 32
#define FILE_WRITE_EA 64
#define SYNCHRONIZE 128
#define FILE_ATTRIBUTE_DIRECTORY 1
#define FILE_ATTRIBUTE_NORMAL 2
#define FILE_SHARE_READ 1
#define FILE_CREATE 2
#define FILE_OPEN_REPARSE_POINT 1
#define FILE_SYNCHRONOUS_IO_NONALERT 2
#define FILE_WRITE_THROUGH 4
#define FILE_DIRECTORY_FILE 8
#define FILE_NON_DIRECTORY_FILE 16
#define OBJ_CASE_INSENSITIVE 0
#define FIELD_OFFSET(t,m) offsetof(t,m)
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlCopyMemory(d,s,n) memcpy(d,s,n)
#define DPRINT1(...) ((void)0)
static const WCHAR Full[] = L"\\Device\\Harddisk0\\Partition1\\rc95wim.dir";
static const WCHAR Leaf[] = L"rc95wim.dir";
static LONGLONG Eof;
static const WCHAR *FsName;
static NTSTATUS FsResult, AbsentResult;
static NTSTATUS QueryResult, EaResult, RemoveEaResult, MarkResult, RenameResult, BuildResult;
static unsigned MarkedCreates, PlainCreates, Marks, Removals, Renames, Closed, Discards;
static HANDLE Journal = (HANDLE)1, Object = (HANDLE)2;
static NTSTATUS NtQueryVolumeInformationFile(HANDLE h, IO_STATUS_BLOCK *io, void *out, size_t n, int kind)
{
    FILE_FS_ATTRIBUTE_INFORMATION *info=out;
    size_t bytes=wcslen(FsName)*sizeof(WCHAR);
    assert(h==Journal && kind==FileFsAttributeInformation && n>=sizeof(*info)+bytes);
    info->FileSystemNameLength=bytes;
    memcpy(info->FileSystemName,FsName,bytes);
    io->Information=FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION,FileSystemName)+bytes;
    return FsResult;
}
static NTSTATUS WimRequireAbsent(PCWSTR name)
{
    assert(wcsstr(name,L".rc95-wim-stage"));
    return AbsentResult;
}
static NTSTATUS NtQueryInformationFile(HANDLE h, IO_STATUS_BLOCK *io, void *out, size_t n, int kind)
{
    (void)io; assert(h==Journal && n==sizeof(FILE_STANDARD_INFORMATION) && kind==FileStandardInformation);
    ((FILE_STANDARD_INFORMATION*)out)->EndOfFile.QuadPart=Eof;
    return QueryResult;
}
static NTSTATUS WimReadFrame(HANDLE h, LONGLONG at, WIM_JOURNAL_FRAME *frame)
{
    assert(h==Journal && at==Eof-(LONGLONG)sizeof(*frame)); memset(frame,0,sizeof(*frame)); return 0;
}
static NTSTATUS WimBuildStageEa(HANDLE h,const WIM_JOURNAL_FRAME *intent,WIM_STAGE_EA *ea)
{
    (void)intent; assert(h==Journal); memset(ea,0,sizeof(*ea)); return BuildResult;
}
static void RtlInitUnicodeString(UNICODE_STRING *u, PCWSTR p) { u->Name=p; }
static void InitializeObjectAttributes(OBJECT_ATTRIBUTES *a, UNICODE_STRING *u, int flags, void *r, void *sd)
{ (void)flags; (void)r; (void)sd; a->Name=u->Name; }
static NTSTATUS NtCreateFile(PHANDLE f, unsigned access, OBJECT_ATTRIBUTES *a, IO_STATUS_BLOCK *io,
                             void *alloc, unsigned attr, unsigned share, unsigned disp,
                             unsigned opts, WIM_STAGE_EA *ea, size_t n)
{
    (void)io; (void)alloc; (void)attr;
    assert(wcsstr(a->Name,L".rc95-wim-stage") && ea && n==sizeof(*ea));
    assert(access & FILE_WRITE_EA); assert(share==FILE_SHARE_READ && disp==FILE_CREATE);
    assert((opts & FILE_OPEN_REPARSE_POINT) && (opts & FILE_WRITE_THROUGH));
    ++MarkedCreates;
    if (NT_SUCCESS(EaResult)) *f=Object;
    return EaResult;
}
static NTSTATUS WimCreateOutput(PCWSTR p, BOOLEAN dir, PHANDLE f, PBOOLEAN created, BOOLEAN replace)
{
    (void)dir; assert((!wcscmp(p,Full) || wcsstr(p,L".rc95-wim-stage")) && !replace && !*f);
    ++PlainCreates; *created=TRUE; *f=Object; return 0;
}
static NTSTATUS WimStageName(PCWSTR path,PWSTR out)
{
    assert(!wcscmp(path,Full)); swprintf(out,1024,L"%ls.rc95-wim-stage",path); return 0;
}
static void *WimAlloc(void *ctx,size_t n) { (void)ctx; return malloc(n); }
static void WimFree(void *ctx,void *p) { (void)ctx; free(p); }
static NTSTATUS WimJournalAppend(HANDLE h,ULONG kind,PCWSTR path,HANDLE obj)
{
    assert(h==Journal && kind==12 && obj==Object && !wcscmp(path,Full));
    assert(!Renames); ++Marks; return MarkResult;
}
static void WimDiscardOutput(HANDLE h) { assert(h==Object); ++Discards; }
static NTSTATUS NtSetEaFile(HANDLE h, IO_STATUS_BLOCK *io, WIM_STAGE_EA *ea, size_t n)
{
    (void)io; assert(h==Object && Marks && !PlainCreates && !Renames);
    assert(ea->EaNameLength==9 && n==FIELD_OFFSET(WIM_STAGE_EA,Value));
    ++Removals; return RemoveEaResult;
}
static NTSTATUS NtSetInformationFile(HANDLE h,IO_STATUS_BLOCK *io,FILE_RENAME_INFORMATION *r,ULONG n,int kind)
{
    (void)io; assert(h==Object && Marks && kind==FileRenameInformation);
    assert(!r->RootDirectory && !r->ReplaceIfExists);
    assert(r->FileNameLength==wcslen(Leaf)*sizeof(WCHAR));
    assert(n==FIELD_OFFSET(FILE_RENAME_INFORMATION,FileName)+r->FileNameLength);
    assert(!wmemcmp(r->FileName,Leaf,wcslen(Leaf)));
    ++Renames; return RenameResult;
}
static NTSTATUS NtClose(HANDLE h) { assert(h==Object); ++Closed; return 0; }
'''
tests = r'''
static void Reset(void)
{
    Eof=sizeof(WIM_JOURNAL_FRAME);
    FsName=L"NTFS"; FsResult=AbsentResult=0;
    QueryResult=EaResult=RemoveEaResult=MarkResult=RenameResult=BuildResult=0;
    MarkedCreates=PlainCreates=Marks=Removals=Renames=Closed=Discards=0;
}
int main(void)
{
    const NTSTATUS Unsupported[]={STATUS_EAS_NOT_SUPPORTED,STATUS_INVALID_DEVICE_REQUEST,
        STATUS_NOT_SUPPORTED,STATUS_NOT_IMPLEMENTED,STATUS_INVALID_INFO_CLASS};
    HANDLE f;
    LARGE_INTEGER at;
    unsigned i;
    for(i=0;i<sizeof(Unsupported)/sizeof(*Unsupported);++i)
    {
        Reset(); EaResult=Unsupported[i];
        assert(!WimCreateOwned(Journal,Full,TRUE,12,&f) && f==Object);
        assert(MarkedCreates==1 && PlainCreates==1 && Marks==1 && !Removals && Renames==1);
        Reset(); RemoveEaResult=Unsupported[i];
        assert(!WimCreateOwned(Journal,Full,TRUE,12,&f) && f==Object);
        assert(MarkedCreates==1 && !PlainCreates && Marks==1 && Removals==1 && Renames==1);
    }
    Reset(); FsName=L"FAT32";
    assert(!WimCreateOwned(Journal,Full,TRUE,12,&f) && f==Object);
    assert(!MarkedCreates && PlainCreates==1 && Marks==1 && !Renames && !Removals);
    Reset(); FsName=L"FAT";
    assert(!WimCreateOwned(Journal,Full,TRUE,12,&f) && f==Object);
    assert(!MarkedCreates && PlainCreates==1 && Marks==1 && !Renames);
    Reset(); FsName=L"FAT32"; AbsentResult=STATUS_OBJECT_NAME_COLLISION;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_OBJECT_NAME_COLLISION && !f && !PlainCreates);
    Reset(); FsName=L"FAT"; MarkResult=STATUS_IO_DEVICE_ERROR;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_IO_DEVICE_ERROR && !f && Discards==1 && Closed==1 && !Renames);
    Reset(); FsResult=STATUS_NOT_SUPPORTED;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_NOT_SUPPORTED && !f && !MarkedCreates && !PlainCreates);
    Reset(); EaResult=STATUS_ACCESS_DENIED;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_ACCESS_DENIED && !f && !PlainCreates && !Marks);
    Reset(); EaResult=STATUS_OBJECT_NAME_COLLISION;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_OBJECT_NAME_COLLISION && !f && !PlainCreates);
    Reset(); BuildResult=STATUS_NOT_SUPPORTED;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_NOT_SUPPORTED && !f && !MarkedCreates);
    Reset(); MarkResult=STATUS_IO_DEVICE_ERROR;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_IO_DEVICE_ERROR && !f && Discards==1 && Closed==1 && !Renames);
    Reset(); RenameResult=STATUS_OBJECT_NAME_COLLISION;
    assert(WimCreateOwned(Journal,Full,TRUE,12,&f)==STATUS_OBJECT_NAME_COLLISION && !f && Closed==1 && !Discards);
    Reset(); Eof=0; assert(!WimJournalAppendOffset(Journal,0,&at) && at.QuadPart==0);
    assert(WimJournalAppendOffset(Journal,1,&at)==STATUS_DATA_ERROR);
    Eof=sizeof(WIM_JOURNAL_FRAME)*3; assert(!WimJournalAppendOffset(Journal,1,&at) && at.QuadPart==Eof);
    assert(WimJournalAppendOffset(Journal,0,&at)==STATUS_DATA_ERROR);
    ++Eof; assert(WimJournalAppendOffset(Journal,1,&at)==STATUS_DATA_ERROR);
    Eof=-1; assert(WimJournalAppendOffset(Journal,1,&at)==STATUS_DATA_ERROR);
    Eof=LLONG_MAX-(LLONG_MAX%sizeof(WIM_JOURNAL_FRAME));
    assert(WimJournalAppendOffset(Journal,1,&at)==STATUS_DATA_ERROR);
    QueryResult=STATUS_NOT_SUPPORTED;
    assert(WimJournalAppendOffset(Journal,1,&at)==STATUS_NOT_SUPPORTED);
    puts("WIM deployment: EA compatibility, fail-closed publication, and explicit journal offsets passed.");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "deployment.c"
    binary = Path(tmp) / "deployment"
    path.write_text(shim + offset + publish + tests, encoding="utf-8")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
                    "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

# Compile the actual VFAT query implementation, not a Python reimplementation.
vfat_source = (Path(__file__).resolve().parents[4] /
               "drivers/filesystems/vfatfs/finfo.c").read_text(encoding="utf-8")
start = vfat_source.index("static\nNTSTATUS\nVfatGetInternalInformation(")
end = vfat_source.index("\n\n/*", start)
file_id = vfat_source[start:end]
vfat_shim = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t ULONG, *PULONG;
typedef int NTSTATUS;
typedef int64_t LONGLONG;
typedef struct { struct { LONGLONG QuadPart; } IndexNumber; } FILE_INTERNAL_INFORMATION, *PFILE_INTERNAL_INFORMATION;
typedef struct { ULONG Cluster; } DIRENTRY;
typedef struct _FCB { struct _FCB *parentFcb; DIRENTRY entry; ULONG dirIndex; } VFATFCB, *PVFATFCB;
typedef void *PDEVICE_EXTENSION;
#define ASSERT assert
#define STATUS_BUFFER_OVERFLOW (-1)
#define STATUS_SUCCESS 0
static ULONG vfatDirEntryGetFirstCluster(PDEVICE_EXTENSION ext, DIRENTRY *ent)
{ (void)ext; return ent->Cluster; }
'''
vfat_tests = r'''
static LONGLONG Id(VFATFCB *fcb)
{
    FILE_INTERNAL_INFORMATION info;
    ULONG n=sizeof(info);
    assert(VfatGetInternalInformation(fcb,NULL,&info,&n)==0 && n==0);
    return info.IndexNumber.QuadPart;
}
int main(void)
{
    VFATFCB root={0,{1},0}, sub={&root,{20},4};
    VFATFCB first={&root,{0},1}, second={&root,{0},2}, child={&sub,{0},1};
    LONGLONG firstId=Id(&first);
    assert(firstId && firstId!=Id(&second) && firstId!=Id(&child) && firstId!=Id(&root));
    first.entry.Cluster=4096; assert(Id(&first)==firstId);
    first.entry.Cluster=0; assert(Id(&first)==firstId);
    first.dirIndex=3; assert(Id(&first)!=firstId);
    puts("VFAT: empty-file identity, allocation/truncation stability, and directory slots passed.");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "vfat_id.c"
    binary = Path(tmp) / "vfat_id"
    path.write_text(vfat_shim + file_id + vfat_tests, encoding="utf-8")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
                    "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
