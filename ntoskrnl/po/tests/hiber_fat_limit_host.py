#!/usr/bin/env python3
# PROJECT:    RC95-OS Kernel tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify mounted-filesystem hibernation ceilings and write bounds.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[3] / "ntoskrnl/po/hiber.c").read_text()
start = source.index("static\nBOOLEAN\nPopHiberFatWriteFits")
end = source.index("static\nNTSTATUS\nPopHiberWriteAt", start)
query = source.index("static\nNTSTATUS\nPopHiberQueryFatLimit")
query_end = source.index("NTSTATUS\nNTAPI\nPopHiberOpenFile", query)
fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t ULONGLONG, *PULONG64;
typedef uint32_t ULONG;
typedef uint16_t USHORT, WCHAR;
typedef uint8_t UCHAR;
typedef int NTSTATUS, BOOLEAN;
typedef void *HANDLE;
typedef struct { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING;
typedef struct { ULONG Attributes, MaxName, FileSystemNameLength; WCHAR FileSystemName[1]; }
    FILE_FS_ATTRIBUTE_INFORMATION, *PFILE_FS_ATTRIBUTE_INFORMATION;
typedef struct { uint64_t Total, Available; ULONG SectorsPerAllocationUnit, BytesPerSector; }
    FILE_FS_SIZE_INFORMATION;
typedef struct { size_t Information; } IO_STATUS_BLOCK;
#define _In_
#define _Out_
#define TRUE 1
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_SUCCESS 0
#define STATUS_FILE_CORRUPT_ERROR -1
#define STATUS_NOT_SUPPORTED -2
#define FileFsAttributeInformation 1
#define FileFsSizeInformation 2
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define RTL_CONSTANT_STRING(s) {sizeof(s)-sizeof(WCHAR),sizeof(s),(WCHAR *)(s)}
#define RtlZeroMemory(p,n) memset(p,0,n)
static const WCHAR *fs;
static ULONG cluster_sectors=8;
static size_t fs_len;
static int invalid_name;
static BOOLEAN RtlEqualUnicodeString(const UNICODE_STRING *a,const UNICODE_STRING *b,BOOLEAN ignore)
{
    unsigned i;
    (void)ignore;
    if(a->Length!=b->Length)return 0;
    for(i=0;i<a->Length/sizeof(WCHAR);++i)
        if(a->Buffer[i]!=b->Buffer[i])return 0;
    return 1;
}
static NTSTATUS ZwQueryVolumeInformationFile(HANDLE handle,IO_STATUS_BLOCK *iosb,
                                             void *out,size_t len,int cls)
{
    (void)handle;
    if(cls==FileFsAttributeInformation) {
        FILE_FS_ATTRIBUTE_INFORMATION *i=out;
        assert(len>=FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION,FileSystemName)+fs_len);
        i->FileSystemNameLength=(ULONG)fs_len;
        memcpy(i->FileSystemName,fs,fs_len);
        iosb->Information=FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION,FileSystemName)+fs_len;
        if(invalid_name) i->FileSystemNameLength=0xffffffffU;
    } else {
        FILE_FS_SIZE_INFORMATION *i=out;
        i->BytesPerSector=512;i->SectorsPerAllocationUnit=cluster_sectors;
        iosb->Information=sizeof(*i);
    }
    return STATUS_SUCCESS;
}
'''
tests = r'''
#define TEST_FS(s,expected) do { fs=(const WCHAR *)(s); fs_len=sizeof(s)-sizeof(WCHAR); assert(PopHiberQueryFatLimit(NULL,&limit)==STATUS_SUCCESS && limit==(expected)); } while(0)
int main(void) {
    ULONGLONG limit=0;
    TEST_FS(L"FAT",0x7ffff000ULL);
    TEST_FS(L"FAT16",0x7ffff000ULL);
    TEST_FS(L"FAT32",0xfffff000ULL);
    TEST_FS(L"NTFS",0);
    TEST_FS(L"Btrfs",0);
    TEST_FS(L"FATX",0);
    TEST_FS(L"FAT32",0xfffff000ULL);
    assert(PopHiberSelectFileSize(0x200000000ULL,0,limit)==limit);
    assert(PopHiberSelectFileSize(1,0x100000000ULL,limit)==limit);
    assert(PopHiberSelectFileSize(1,2,limit)==2);
    assert(PopHiberSelectFileSize(1,0x200000000ULL,0)==0x200000000ULL);
    assert(PopHiberFatWriteFits(limit,limit-512,512));
    assert(!PopHiberFatWriteFits(limit,limit-512,513));
    assert(!PopHiberFatWriteFits(limit,UINT64_MAX,1));
    assert(PopHiberFatWriteFits(0,0x200000000ULL,1));
    invalid_name=1;
    assert(PopHiberQueryFatLimit(NULL,&limit)==STATUS_FILE_CORRUPT_ERROR);
    invalid_name=0;cluster_sectors=0;
    assert(PopHiberQueryFatLimit(NULL,&limit)==STATUS_FILE_CORRUPT_ERROR);
    puts("PO FAT16/FAT32 hiberfile caps, truncation, non-FAT and write bounds passed.");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / "fat_hiber.c"
    exe = Path(tmp) / "fat_hiber"
    c.write_text(fixture + source[start:end] + source[query:query_end] + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-fshort-wchar", "-Wall", "-Wextra",
                    "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
