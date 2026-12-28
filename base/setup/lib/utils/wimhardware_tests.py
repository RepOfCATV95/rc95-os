#!/usr/bin/env python3
# PROJECT:    CATV 95 Setup Library
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify direct WIM hardware selection and byte accounting.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

source = Path(__file__).with_name("wimoperator.c").read_text()
header = Path(__file__).with_name("wimoperator.h").read_text()
install = Path(__file__).resolve().parents[1].joinpath("install.c").read_text()
shim = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
typedef int BOOLEAN, NTSTATUS;
typedef uint64_t ULONGLONG;
typedef unsigned char UCHAR;
typedef size_t SIZE_T;
typedef wchar_t WCHAR;
typedef const WCHAR *PCWSTR;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_IMAGE_FORMAT -1
#define STATUS_FILE_CORRUPT_ERROR -2
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400
#define FILE_ATTRIBUTE_ENCRYPTED 0x4000
#define FILE_ATTRIBUTE_OFFLINE 0x1000
#define FILE_ATTRIBUTE_DEVICE 0x40
typedef struct NODE {
    const char *Name;
    struct NODE **Children;
    size_t ChildCount;
    int IsDirectory, HasMainStream;
    ULONGLONG MainStreamSize, HardLinkGroupId;
    unsigned NamedStreamCount, ReparseTag, Attributes;
} WIM_DIRECTORY_NODE;
typedef struct {
    const WIM_DIRECTORY_NODE *KernelTarget, *KernelSource, *HalTarget, *HalSource;
    ULONGLONG Total;
} WIM_PROGRESS;
'''
tests = r'''
int main(void)
{
    WIM_DIRECTORY_NODE kernel = {.Name="ntoskrnl.exe",.HasMainStream=1,.MainStreamSize=100};
    WIM_DIRECTORY_NODE smp = {.Name="ntkrnlmp.exe",.HasMainStream=1,.MainStreamSize=180};
    WIM_DIRECTORY_NODE hal = {.Name="hal.dll",.HasMainStream=1,.MainStreamSize=50};
    WIM_DIRECTORY_NODE mp = {.Name="HALMP.DLL",.HasMainStream=1,.MainStreamSize=80};
    WIM_DIRECTORY_NODE duplicate = {.Name="halmp.dll",.HasMainStream=1,.MainStreamSize=80};
    WIM_DIRECTORY_NODE vfat = {.Name="vfatfs.sys",.HasMainStream=1,.MainStreamSize=90};
    WIM_DIRECTORY_NODE *driverChildren[]={&vfat};
    WIM_DIRECTORY_NODE drivers={.Name="drivers",.IsDirectory=1,.Children=driverChildren,.ChildCount=1};
    WIM_DIRECTORY_NODE *children[]={&kernel,&smp,&hal,&mp,&drivers,&duplicate};
    WIM_DIRECTORY_NODE system32={.Name="system32",.Children=children,.ChildCount=5,.IsDirectory=1};
    WIM_DIRECTORY_NODE *sysChildren[]={&system32};
    WIM_DIRECTORY_NODE winnt={.Name="WINNT",.Children=sysChildren,.ChildCount=1,.IsDirectory=1};
    WIM_DIRECTORY_NODE *rootChildren[]={&winnt};
    WIM_DIRECTORY_NODE root={.Children=rootChildren,.ChildCount=1,.IsDirectory=1};
    WIM_HARDWARE_SELECTION selection={L"ntkrnlmp.exe",L"halmp.dll",0};
    WIM_PROGRESS progress={.Total=1000};
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)==0);
    assert(progress.KernelTarget==&kernel && progress.KernelSource==&smp);
    assert(progress.HalTarget==&hal && progress.HalSource==&mp);
    assert(WimAdjustHardwareBytes(&progress)==0 && progress.Total==1110);
    selection.RequireVfat=1;
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)==0);
    drivers.ChildCount=0;
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)<0);
    drivers.ChildCount=1;
    system32.ChildCount=6;
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)<0);
    system32.ChildCount=5;
    mp.ReparseTag=1;
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)<0);
    mp.ReparseTag=0; mp.HardLinkGroupId=42;
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)<0);
    mp.HardLinkGroupId=0;
    wcscpy(selection.Kernel,L"missing.exe");
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)<0);
    wcscpy(selection.Kernel,L"ntoskrnl.exe"); wcscpy(selection.Hal,L"hal.dll");
    assert(WimResolveHardwareSelection(&root,L"WINNT",&selection,&progress)==0);
    progress.Total=1000;
    assert(WimAdjustHardwareBytes(&progress)==0 && progress.Total==1000);
    progress.Total=1;
    assert(WimAdjustHardwareBytes(&progress)<0);
    assert(ValidHardwareLeaf(L"halmp.dll"));
    assert(!ValidHardwareLeaf(L"../hal.dll") && !ValidHardwareLeaf(L"hal.dll:stream"));
    puts("WIM hardware selection: UP/MP mapping, required files, case collisions, unsafe names and byte totals passed.");
    return 0;
}
'''
def extract(text, a, b):
    start=text.index(a)
    return text[start:text.index(b,start)]
code=shim+extract(header,"typedef struct _WIM_HARDWARE_SELECTION","NTSTATUS QueryWimInstallSelected")+    extract(source,"static BOOLEAN\nWimNameMatches","static NTSTATUS\nWimCheckSystemDirectory")+    extract(source,"static const WIM_DIRECTORY_NODE *\nWimUniqueChild","/* Load metadata from an already-open archive")+    extract(install,"static BOOLEAN\nValidHardwareLeaf","static NTSTATUS\nReadHardwareSelection")+tests
with tempfile.TemporaryDirectory() as temp:
    c=Path(temp)/"test.c";exe=Path(temp)/"test"
    c.write_text(code)
    subprocess.run([os.environ.get("CC","cc"),"-std=c99","-Wall","-Wextra","-Werror",str(c),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
