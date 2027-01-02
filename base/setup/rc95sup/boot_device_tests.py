#!/usr/bin/env python3
# PROJECT:    RC95-OS Setup tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Raw boot-device paths, filesystem recognition and locked writes.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
boot = (root / "lib/bootsup.c").read_text()
fsrec = (root / "lib/utils/fsrec.c").read_text()
fsutil = (root / "lib/fsutil.c").read_text()
code = (
    boot[boot.index("static VOID\nTrimTrailingPathSeparators_UStr("):
         boot.index("static BOOLEAN\nIsThereAValidBootSector(")]
    + fsrec[fsrec.index("static inline\nNTSTATUS\nGetFileSystemNameWorker("):
            fsrec.index("NTSTATUS\nGetFileSystemName_UStr(")]
    + fsutil[fsutil.index("static NTSTATUS\nWriteBootImageWithUndo("):
             fsutil.index("NTSTATUS\nInstallFatBootCode(")]
)
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
typedef wchar_t WCHAR,*PWSTR;typedef const WCHAR *PCWSTR;
typedef uint16_t USHORT;typedef uint32_t ULONG, ACCESS_MASK;
typedef size_t SIZE_T;typedef unsigned char UCHAR,BOOLEAN;
typedef int NTSTATUS;typedef void *HANDLE,*PVOID;typedef HANDLE *PHANDLE;
typedef void VOID;
typedef struct {USHORT Length,MaximumLength;PWSTR Buffer;} UNICODE_STRING,*PUNICODE_STRING;
typedef struct {SIZE_T Information;} IO_STATUS_BLOCK,*PIO_STATUS_BLOCK;
typedef struct {long long QuadPart;} LARGE_INTEGER;
typedef struct {ULONG FileSystemAttributes,MaximumComponentNameLength,FileSystemNameLength;WCHAR FileSystemName[1];} FILE_FS_ATTRIBUTE_INFORMATION,*PFILE_FS_ATTRIBUTE_INFORMATION;
typedef struct {void *BootCode;ULONG Length;} BOOTCODE,*PBOOTCODE;
#define IN
#define OUT
#define OBJ_NAME_PATH_SEPARATOR L'\\'
#define MAX_PATH 260
#define FIELD_OFFSET(T,F) offsetof(T,F)
#define UNICODE_NULL 0
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_UNRECOGNIZED_VOLUME (-2)
#define STATUS_BUFFER_TOO_SMALL (-3)
#define STATUS_DISK_FULL (-4)
#define STATUS_SUCCESS 0
#define FileFsAttributeInformation 5
#define FSCTL_LOCK_VOLUME 1
#define FSCTL_UNLOCK_VOLUME 2
#define TRUE 1
#define FALSE 0
#define DPRINT1(...) ((void)0)
static WCHAR opened[100];
static unsigned opens,locks,unlocks,writes,flushes,mode;
static void RtlInitUnicodeString(PUNICODE_STRING n,PCWSTR p) {
    n->Buffer=(PWSTR)p;n->Length=p?wcslen(p)*sizeof(WCHAR):0;n->MaximumLength=n->Length+sizeof(WCHAR);
}
static NTSTATUS pOpenDeviceEx_UStr(PUNICODE_STRING n,PHANDLE h,ACCESS_MASK a,ULONG s) {
    (void)a;(void)s;++opens;wmemcpy(opened,n->Buffer,n->Length/sizeof(WCHAR));opened[n->Length/sizeof(WCHAR)]=0;*h=(HANDLE)1;return 0;
}
static NTSTATUS NtQueryVolumeInformationFile(HANDLE h,PIO_STATUS_BLOCK io,void *p, SIZE_T size,int cls) {
    (void)h;(void)size;(void)cls;
    PFILE_FS_ATTRIBUTE_INFORMATION f=p;
    f->FileSystemNameLength=4*sizeof(WCHAR);
    wmemcpy(f->FileSystemName,L"NTFS",4);
    io->Information=FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION,FileSystemName)+f->FileSystemNameLength;
    if(mode==1)io->Information--;
    if(mode==2)f->FileSystemNameLength=3;
    if(mode==3)f->FileSystemNameLength=0;
    if(mode==4)return -8;
    return 0;
}
static NTSTATUS RtlStringCbCopyNW(PWSTR dst,SIZE_T cap,PCWSTR src,SIZE_T bytes) {
    assert(bytes+sizeof(WCHAR)<=cap);memcpy(dst,src,bytes);dst[bytes/sizeof(WCHAR)]=0;return 0;
}
static NTSTATUS NtFsControlFile(HANDLE h,void *e,void *a,void *c,PIO_STATUS_BLOCK io,int code,void *in,int il,void *out,int ol) {
    (void)h;(void)e;(void)a;(void)c;(void)io;(void)in;(void)il;(void)out;(void)ol;
    if(code==FSCTL_LOCK_VOLUME){++locks;return mode==5?-9:0;}
    assert(code==FSCTL_UNLOCK_VOLUME);++unlocks;return 0;
}
static NTSTATUS NtWriteFile(HANDLE h,void *e,void *a,void *c,PIO_STATUS_BLOCK io,void *b,ULONG len,LARGE_INTEGER *off,void *key) {
    (void)h;(void)e;(void)a;(void)c;(void)b;(void)key;assert(!off->QuadPart);++writes;
    io->Information=mode==6&&writes==1?len-1:len;return 0;
}
static NTSTATUS NtFlushBuffersFile(HANDLE h,PIO_STATUS_BLOCK io) {(void)h;(void)io;++flushes;return 0;}
'''
test = r'''
int main(void) {
    HANDLE h=NULL;
    WCHAR path[]=L"\\Device\\Harddisk0\\Partition1\\\\";
    assert(OpenRawBootDevice(path,&h,0,0)==0 && opens==1);
    assert(wcscmp(opened,L"\\Device\\Harddisk0\\Partition1")==0);
    assert(wcscmp(path,L"\\Device\\Harddisk0\\Partition1\\\\")==0);
    assert(OpenRawBootDevice(L"\\",&h,0,0)==STATUS_INVALID_PARAMETER && opens==1);
    IO_STATUS_BLOCK io={0};WCHAR name[6];
    assert(GetFileSystemNameWorker(h,&io,name,sizeof(name))==0 && !wcscmp(name,L"NTFS"));
    assert(GetFileSystemNameWorker(h,&io,name,4*sizeof(WCHAR))==STATUS_BUFFER_TOO_SMALL && !*name);
    for(mode=1;mode<=3;mode++)assert(GetFileSystemNameWorker(h,&io,name,sizeof(name))==STATUS_UNRECOGNIZED_VOLUME && !*name);
    mode=4;assert(GetFileSystemNameWorker(h,&io,name,sizeof(name))==-8 && !*name);
    char data[512]={0};BOOTCODE image={data,sizeof(data)},original={data,sizeof(data)};
    mode=5;assert(WriteBootImageWithUndo(h,h,&image,&original,TRUE)==-9 && locks==1 && !writes && !unlocks);
    mode=6;assert(WriteBootImageWithUndo(h,h,&image,&original,TRUE)==STATUS_DISK_FULL && locks==2 && writes==2 && unlocks==1 && flushes==1);
    mode=0;assert(WriteBootImageWithUndo(h,h,&image,&original,TRUE)==0 && locks==3 && writes==3 && unlocks==2 && flushes==2);
    assert(WriteBootImageWithUndo(h,h,&image,&original,FALSE)==0 && locks==3 && writes==4 && unlocks==2);
    assert(WriteBootImageWithUndo((HANDLE)2,h,&image,&original,TRUE)==0 && locks==3 && writes==5 && unlocks==2);
    puts("Setup raw boot device, filesystem response validation, and locked write rollback passed.");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    src.write_text(fixture + code + test)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
