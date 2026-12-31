#!/usr/bin/env python3
# PROJECT:    RC95-OS Setup tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise Setup file copy and deletion with mocked native I/O.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
from pathlib import Path
import os
import subprocess
import tempfile

source = Path(__file__).with_name("filesup.c").read_text()
code = source[source.index("NTSTATUS\nSetupDeleteFile("):source.index("/*\n * Synchronized with its kernel32 counterpart")]
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned ULONG;
typedef unsigned char *PUCHAR;
typedef const wchar_t *PCWSTR;
typedef void *HANDLE;
typedef struct { long long QuadPart; } LARGE_INTEGER;
typedef struct { ULONG Information; } IO_STATUS_BLOCK;
typedef struct { PCWSTR name; } UNICODE_STRING, OBJECT_ATTRIBUTES;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_STANDARD_INFORMATION;
typedef struct { ULONG FileAttributes; } FILE_BASIC_INFORMATION;
typedef struct { BOOLEAN DeleteFile; } FILE_DISPOSITION_INFORMATION;
#define IN
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_CANNOT_DELETE (-1)
#define STATUS_ACCESS_DENIED (-2)
#define STATUS_FILE_CORRUPT_ERROR (-3)
#define STATUS_NO_MEMORY (-4)
#define STATUS_DEVICE_DATA_ERROR (-5)
#define FILE_READ_ATTRIBUTES 1
#define FILE_WRITE_ATTRIBUTES 2
#define DELETE 4
#define SYNCHRONIZE 8
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define FILE_NON_DIRECTORY_FILE 1
#define FILE_OPEN_FOR_BACKUP_INTENT 2
#define FILE_SEQUENTIAL_ONLY 4
#define FILE_SYNCHRONOUS_IO_NONALERT 8
#define FILE_OPEN_REPARSE_POINT 16
#define FILE_GENERIC_READ 16
#define FILE_GENERIC_WRITE 32
#define FILE_ATTRIBUTE_READONLY 1
#define FILE_ATTRIBUTE_NORMAL 128
#define FILE_ATTRIBUTE_REPARSE_POINT 1024
#define FILE_CREATE 1
#define FILE_OVERWRITE_IF 2
#define FileBasicInformation 1
#define FileStandardInformation 2
#define FileDispositionInformation 3
#define OBJ_CASE_INSENSITIVE 0
#define DPRINT1(...) ((void)0)
#define min(a,b) ((a)<(b)?(a):(b))
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlGetProcessHeap() NULL
#define RtlAllocateHeap(h,f,n) malloc(n)
#define RtlFreeHeap(h,f,p) free(p)
#define RtlInitUnicodeString(p,n) ((p)->name=(n))
#define InitializeObjectAttributes(p,n,a,r,s) ((p)->name=(n)->name)
static unsigned char data[150003], dest[150003];
static ULONG size, dest_size, attrs, source_attrs, opens, flushes, deletes;
static int live[3], fail_flush, zero_read, zero_write, fail_create, fail_attr, readonly_retry;
static int indexof(HANDLE h) { int i=(int)(intptr_t)h; assert(i>0 && i<3 && live[i]); return i; }
static NTSTATUS NtOpenFile(HANDLE *h,ULONG a,OBJECT_ATTRIBUTES *o,IO_STATUS_BLOCK *io,ULONG share,ULONG flags)
{
    (void)a;(void)io;(void)share;(void)flags;
    int i=wcscmp(o->name,L"source")==0?1:2;
    assert(!live[i]);live[i]=1;*h=(HANDLE)(intptr_t)i;opens++;return 0;
}
static NTSTATUS NtCreateFile(HANDLE *h,ULONG a,OBJECT_ATTRIBUTES *o,IO_STATUS_BLOCK *io,void *alloc,ULONG attr,ULONG share,ULONG disp,ULONG flags,void *ea,ULONG n)
{
    (void)a;(void)o;(void)io;(void)alloc;(void)attr;(void)share;(void)disp;(void)flags;(void)ea;(void)n;
    if(fail_create || (attrs&FILE_ATTRIBUTE_READONLY))return STATUS_ACCESS_DENIED;
    assert(!live[2]);live[2]=1;*h=(HANDLE)2;dest_size=0;return 0;
}
static NTSTATUS NtClose(HANDLE h) {live[indexof(h)]=0;return 0;}
static NTSTATUS NtQueryInformationFile(HANDLE h,IO_STATUS_BLOCK *io,void *p,ULONG n,int cls)
{
    (void)io;(void)n;int i=indexof(h);
    if(cls==FileStandardInformation)((FILE_STANDARD_INFORMATION*)p)->EndOfFile.QuadPart=size;
    else ((FILE_BASIC_INFORMATION*)p)->FileAttributes=i==1?source_attrs:attrs;
    return 0;
}
static NTSTATUS NtSetInformationFile(HANDLE h,IO_STATUS_BLOCK *io,void *p,ULONG n,int cls)
{
    (void)io;(void)n;assert(indexof(h)==2);
    if(cls==FileDispositionInformation) {
        if(attrs&FILE_ATTRIBUTE_READONLY || readonly_retry)return STATUS_CANNOT_DELETE;
        deletes++;return 0;
    }
    if(fail_attr)return STATUS_ACCESS_DENIED;
    attrs=((FILE_BASIC_INFORMATION*)p)->FileAttributes;return 0;
}
static NTSTATUS NtReadFile(HANDLE h,void *e,void *a,void *c,IO_STATUS_BLOCK *io,void *b,ULONG n,LARGE_INTEGER *off,void *k)
{
    (void)e;(void)a;(void)c;(void)k;assert(indexof(h)==1);assert(n<=65536 && off->QuadPart+n<=size);
    n=zero_read?0:min(n,17003);memcpy(b,data+off->QuadPart,n);io->Information=n;return 0;
}
static NTSTATUS NtWriteFile(HANDLE h,void *e,void *a,void *c,IO_STATUS_BLOCK *io,void *b,ULONG n,LARGE_INTEGER *off,void *k)
{
    (void)e;(void)a;(void)c;(void)k;assert(indexof(h)==2);assert(off->QuadPart==dest_size);
    n=zero_write?0:min(n,4093);memcpy(dest+dest_size,b,n);dest_size+=n;io->Information=n;return 0;
}
static NTSTATUS NtFlushBuffersFile(HANDLE h,IO_STATUS_BLOCK *io)
{(void)io;assert(indexof(h)==2);flushes++;return fail_flush?STATUS_DEVICE_DATA_ERROR:0;}
'''
test = r'''
int main(void)
{
    for (ULONG i=0;i<sizeof(data);i++)data[i]=(unsigned char)(i*17);
    source_attrs=FILE_ATTRIBUTE_NORMAL;
    size=sizeof(data);assert(SetupCopyFile(L"source",L"dest",0)==0);
    assert(dest_size==size && !memcmp(data,dest,size) && flushes==1 && opens==1);
    size=0;assert(SetupCopyFile(L"source",L"dest",0)==0 && !dest_size);
    size=13;zero_read=1;assert(SetupCopyFile(L"source",L"dest",0)==STATUS_DEVICE_DATA_ERROR);zero_read=0;
    zero_write=1;assert(SetupCopyFile(L"source",L"dest",0)==STATUS_DEVICE_DATA_ERROR);zero_write=0;
    fail_flush=1;assert(SetupCopyFile(L"source",L"dest",0)==STATUS_DEVICE_DATA_ERROR);fail_flush=0;
    attrs=FILE_ATTRIBUTE_READONLY|2;assert(SetupDeleteFile(L"dest",TRUE)==0 && attrs==2 && deletes==1);
    attrs=FILE_ATTRIBUTE_READONLY;assert(SetupDeleteFile(L"dest",FALSE)==STATUS_CANNOT_DELETE);
    fail_attr=1;assert(SetupDeleteFile(L"dest",TRUE)==STATUS_ACCESS_DENIED && deletes==1);fail_attr=0;
    attrs=2;readonly_retry=1;assert(SetupDeleteFile(L"dest",TRUE)==STATUS_CANNOT_DELETE && attrs==2);
    readonly_retry=0;attrs=FILE_ATTRIBUTE_READONLY;assert(SetupCopyFile(L"source",L"dest",0)==0);
    attrs=FILE_ATTRIBUTE_READONLY|2;fail_create=1;
    assert(SetupCopyFile(L"source",L"dest",0)==STATUS_ACCESS_DENIED && attrs==(FILE_ATTRIBUTE_READONLY|2));
    assert(!live[1] && !live[2]);
    puts("Setup files: bounded short I/O, empty files, flush failures, read-only retries and handle lifetime passed.");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    out = Path(tmp) / "test"
    src.write_text(fixture + code + test)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True)
