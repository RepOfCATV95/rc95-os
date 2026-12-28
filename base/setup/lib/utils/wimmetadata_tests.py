#!/usr/bin/env python3
# PROJECT:    CATV 95 Setup Library
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Test native WIM metadata bounds, stream names and journal identity.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Compile production metadata helpers with a small host-side NT ABI shim."""
import os
from pathlib import Path
import subprocess
import tempfile

folder = Path(__file__).parent
source = (folder / "wimoperator.c").read_text()
metadata = (folder / "wimmetadata.h").read_text()
def chunk(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]

shim = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef uint8_t UCHAR, *PUCHAR;
typedef int BOOLEAN, NTSTATUS;
typedef long long LONGLONG;
typedef size_t SIZE_T;
typedef wchar_t WCHAR, *PWSTR;
typedef void *PSECURITY_DESCRIPTOR;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct {
    UCHAR Revision, Sbz1;
    USHORT Control;
    ULONG Owner, Group, Sacl, Dacl;
} SECURITY_DESCRIPTOR_RELATIVE;
typedef struct { UCHAR AclRevision, Sbz1; USHORT AclSize, AceCount, Sbz2; } ACL;
typedef struct { UCHAR AceType, AceFlags; USHORT AceSize; } ACE_HEADER;
typedef struct {
    ULONG Kind;
    LARGE_INTEGER CreationTime;
    WCHAR Path[1024];
} WIM_JOURNAL_FRAME;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_NAME_TOO_LONG -1
#define STATUS_OBJECT_NAME_INVALID -2
#define STATUS_DATA_ERROR -3
#define NT_SUCCESS(x) ((x)>=0)
#define SECURITY_DESCRIPTOR_REVISION 1
#define SE_SELF_RELATIVE 0x8000
#define SID_REVISION 1
#define IO_REPARSE_TAG_SYMLINK 0xA000000Cu
#define IO_REPARSE_TAG_MOUNT_POINT 0xA0000003u
#define SID_MAX_SUB_AUTHORITIES 15
#define SETUP_WIM_PATH_CHARS 1024
#define ARRAYSIZE(a) (sizeof(a)/sizeof((a)[0]))
#define RtlZeroMemory(a,b) memset(a,0,b)
#define RtlCopyMemory memcpy
#define RtlMoveMemory memmove
static unsigned SecurityCalls;
static BOOLEAN RtlValidSecurityDescriptor(PSECURITY_DESCRIPTOR sd)
{ assert(sd); ++SecurityCalls; return TRUE; }
static NTSTATUS RtlStringCchCatW(WCHAR *p, size_t cap, const WCHAR *s)
{ if (wcslen(p)+wcslen(s)>=cap) return STATUS_NAME_TOO_LONG; wcscat(p,s); return 0; }
'''
tests = r'''
int main(void)
{
    WIM_JOURNAL_FRAME frame = {0};
    WCHAR name[1024];
    UCHAR bytes[64] = {0};
    SECURITY_DESCRIPTOR_RELATIVE sd = {1,0,SE_SELF_RELATIVE,20,0,0,32};
    ACL acl = {2,0,12,1,0};
    ACE_HEADER ace = {0,0,4};
    frame.Kind=3;
    frame.CreationTime.QuadPart=100;
    wcscpy(frame.Path,L"\\Device\\Harddisk0\\Partition1\\WINNT\\file");
    assert(WimCreationMatches(&frame,100));
    assert(!WimCreationMatches(&frame,200));
    assert(WimSaveNewTime(&frame,200,IO_REPARSE_TAG_SYMLINK)==0);
    assert(WimCreationMatches(&frame,100) && WimCreationMatches(&frame,200));
    assert(!WimCreationMatches(&frame,201));
    assert(WimRecordedReparseTag(&frame)==IO_REPARSE_TAG_SYMLINK);
    frame.Kind=11;
    assert(!WimRecordedReparseTag(&frame));
    assert(!WimCreationMatches(&frame,200));
    frame.Kind=9;
    assert(!WimCreationMatches(&frame,200));
    frame.Kind=4;
    assert(WimCreationMatches(&frame,200));
    wmemset(frame.Path,L'x',1022);frame.Path[1022]=0;
    assert(WimSaveNewTime(&frame,300,0)==STATUS_NAME_TOO_LONG);
    assert(!WimCreationMatches(&frame,300));

    memcpy(bytes,&sd,sizeof(sd));
    bytes[20]=1; bytes[21]=1;
    memcpy(bytes+32,&acl,sizeof(acl));
    memcpy(bytes+40,&ace,sizeof(ace));
    assert(WimValidImageSecurity(bytes,44) && SecurityCalls==1);
    assert(!WimValidImageSecurity(bytes,43) && SecurityCalls==1);
    bytes[21]=16;
    assert(!WimValidImageSecurity(bytes,64) && SecurityCalls==1);
    bytes[21]=1;
    bytes[42]=8;
    assert(!WimValidImageSecurity(bytes,64) && SecurityCalls==1);
    bytes[42]=4;
    sd.Owner=UINT32_MAX-3;
    memcpy(bytes,&sd,sizeof(sd));
    assert(!WimValidImageSecurity(bytes,64) && SecurityCalls==1);

    assert(WimImageStreamName("Zone.Identifier",name,1024)==0);
    assert(!wcscmp(name,L":Zone.Identifier:$DATA"));
    assert(WimImageStreamName(":extra:$DATA",name,1024)==0);
    assert(!wcscmp(name,L":extra:$DATA"));
    assert(WimImageStreamName("a:b",name,1024)<0);
    assert(WimImageStreamName("..",name,1024)<0);
    assert(WimImageStreamName("a\\b",name,1024)<0);
    assert(WimImageStreamName("a",name,3)<0);
    puts("WIM metadata: exact old/new creation identity, descriptor bounds and stream names passed.");
    return 0;
}
'''
code = shim + chunk(source, "typedef struct _WIM_NEW_TIME", "static NTSTATUS\nWimSaveBasic") + \
    chunk(source, "static NTSTATUS\nWimAppendName", "/* Delete only a file") + \
    chunk(source, "static BOOLEAN\nWimValidImageSecurity", "static NTSTATUS\nWimInitUndoMetadata") + \
    chunk(metadata, "static NTSTATUS\nWimImageStreamName", "static NTSTATUS\nWimWriteImageStream") + tests
with tempfile.TemporaryDirectory() as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(code)
    subprocess.run([os.environ.get("CC","cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
