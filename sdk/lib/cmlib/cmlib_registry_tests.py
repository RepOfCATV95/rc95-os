#!/usr/bin/env python3
# PROJECT:    RC95-OS CMLIB tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise registry bin allocation, dirty tracking and write retry.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Compile the production functions with a small host-side hive/I/O fixture."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent

def extract(file, start):
    source = (ROOT / file).read_text()
    begin = source.index(start)
    brace = source.index("{", begin)
    level = 1
    pos = brace + 1
    while level:
        if source[pos] == "{":
            level += 1
        elif source[pos] == "}":
            level -= 1
        pos += 1
    return source[begin:pos]

fixture = r'''
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
typedef uint32_t ULONG, HCELL_INDEX, *PULONG;
typedef uint8_t UCHAR, *PUCHAR;
typedef enum { Fail, NoMemory, HiveSuccess } RESULT;
typedef int32_t LONG, NTSTATUS;
typedef uintptr_t ULONG_PTR;
typedef void *PVOID;
typedef int BOOLEAN, HSTORAGE_TYPE;
#define TRUE 1
#define FALSE 0
#define MAXULONG UINT32_MAX
#define HCELL_NIL UINT32_MAX
#define HBLOCK_SIZE 4096u
#define HTYPE_COUNT 2
#define Stable 0
#define Volatile 1
#define TAG_CM 0
#define HV_HBIN_SIGNATURE 0x6e696268u
#define HV_CLEAN_BLOCK 0u
#define HFILE_TYPE_PRIMARY 0u
#define HFILE_TYPE_LOG 1u
#define HV_LOG_HEADER_SIZE 512u
#define HSECTOR_SIZE 512u
#define HV_LOG_DIRTY_BLOCK 0xffu
#define HV_LOG_DIRTY_SIGNATURE 0x54524944u
#define CMLIB_HOST 1
#define CMAPI
#define _In_
#define ASSERT assert
#define DPRINT1(...) ((void)0)
#define CMLTRACE(...) ((void)HoldingLock)
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlCopyMemory memcpy
#define ROUND_UP(v,a) (((v)+(a)-1)&~((a)-1))
#define HvGetCellType(c) ((c)>>31)
#define HvGetCellBlock(c) (((c)&0x7fffffffu)/HBLOCK_SIZE)
typedef struct { ULONG Signature, FileOffset, Size; char reserved[20]; } HBIN, *PHBIN;
typedef struct { LONG Size; } HCELL, *PHCELL;
typedef struct { ULONG_PTR BlockAddress, BinAddress; } HMAP_ENTRY, *PHMAP_ENTRY;
typedef struct { ULONG SizeOfBitMap; PULONG Buffer; } RTL_BITMAP;
typedef struct { ULONG Sequence1,Sequence2,Type,CheckSum,Length,RootCell; char rest[4072]; } HBASE_BLOCK,*PHBASE_BLOCK;
typedef struct _HHIVE {
    HBASE_BLOCK *BaseBlock;
    struct { ULONG Length; PHMAP_ENTRY BlockList; } Storage[2];
    RTL_BITMAP DirtyVector;
    ULONG DirtyCount;
    BOOLEAN ReadOnly;
    PVOID (*Allocate)(size_t,BOOLEAN,ULONG);
    void (*Free)(PVOID,ULONG);
    BOOLEAN (*FileRead)(struct _HHIVE*,ULONG,PULONG,PVOID,ULONG);
    BOOLEAN (*FileWrite)(struct _HHIVE*,ULONG,PULONG,PVOID,ULONG);
    BOOLEAN (*FileFlush)(struct _HHIVE*,ULONG,PVOID,ULONG);
} HHIVE,*PHHIVE;
static unsigned alloc_calls, fail_alloc, outstanding, io_calls, fail_io;
static unsigned replay_step, header_writes;
static BOOLEAN broken_log, broken_flush;
static BOOLEAN read_log(PHHIVE h, ULONG type,PULONG off,PVOID p,ULONG n) {
    (void)h;assert(type==HFILE_TYPE_LOG);
    if (*off==512) {
        assert(n==1024);memset(p,0,n);*((PULONG)p)=HV_LOG_DIRTY_SIGNATURE;
        ((PUCHAR)p)[4+599]=HV_LOG_DIRTY_BLOCK;
        return TRUE;
    }
    assert(*off==1536 && n==HBLOCK_SIZE);
    if(broken_log)return FALSE;
    memset(p,0xab,n);return TRUE;
}
static BOOLEAN write_replay(PHHIVE h,ULONG type,PULONG off,PVOID p,ULONG n) {
    (void)h;assert(type==HFILE_TYPE_PRIMARY);
    if(*off==0) { assert(replay_step==2 && n==HV_LOG_HEADER_SIZE); ++header_writes; replay_step=3; }
    else { assert(*off==600*HBLOCK_SIZE && n==HBLOCK_SIZE && ((PUCHAR)p)[0]==0xab);assert(replay_step==0);replay_step=1; }
    return TRUE;
}
static BOOLEAN flush_replay(PHHIVE h,ULONG type,PVOID p,ULONG n) {
    (void)h;(void)p;(void)n;assert(type==HFILE_TYPE_PRIMARY);
    if(broken_flush)return FALSE;
    assert(replay_step==1 || replay_step==3); ++replay_step; return TRUE;
}
static PVOID alloc(size_t n, BOOLEAN paged, ULONG tag) {
    (void)paged;(void)tag;
    if (++alloc_calls==fail_alloc) return NULL;
    PVOID p=malloc(n); assert(p); ++outstanding; return p;
}
static void release(PVOID p, ULONG n) { (void)n; assert(p && outstanding); --outstanding; free(p); }
static void RtlInitializeBitMap(RTL_BITMAP *b,PULONG p,ULONG n) { b->Buffer=p;b->SizeOfBitMap=n; }
static BOOLEAN RtlCheckBit(RTL_BITMAP *b,ULONG i) { assert(i<b->SizeOfBitMap); return !!(b->Buffer[i/32]&(1u<<(i%32))); }
static void RtlSetBits(RTL_BITMAP *b,ULONG i,ULONG count) { assert(i+count<=b->SizeOfBitMap); while(count--) { b->Buffer[i/32]|=1u<<(i%32); ++i; } }
static ULONG RtlFindSetBits(RTL_BITMAP *b,ULONG count,ULONG start) { assert(count==1); for(;start<b->SizeOfBitMap;++start) if(RtlCheckBit(b,start)) return start; return UINT32_MAX; }
static PHCELL HvpGetCellHeader(PHHIVE h, HCELL_INDEX c) { return (PHCELL)(h->Storage[Stable].BlockList[HvGetCellBlock(c)].BlockAddress + (c%HBLOCK_SIZE)); }
static ULONG HvpHiveHeaderChecksum(PHBASE_BLOCK b) { return b->Sequence1^b->Sequence2^b->Type^b->Length; }
static void HvpValidateBaseHeader(PHHIVE h) { assert(h->BaseBlock); }
static BOOLEAN write_io(PHHIVE h, ULONG type,PULONG off,PVOID p,ULONG n) { (void)h;(void)type;(void)off;(void)p;(void)n;return ++io_calls!=fail_io; }
static BOOLEAN flush_io(PHHIVE h,ULONG type,PVOID p,ULONG n) { (void)h;(void)type;(void)p;(void)n;return ++io_calls!=fail_io; }
'''
scenario = r'''
int main(void) {
    HBASE_BLOCK base={0}; HHIVE h={0}; PHBIN bin;
    h.BaseBlock=&base; h.Allocate=alloc; h.Free=release;h.FileWrite=write_io;h.FileFlush=flush_io;
    for(unsigned f=1;f<=3;f++) {
        alloc_calls=0;fail_alloc=f;
        assert(!HvpAddBin(&h,8192,Stable));
        assert(!h.Storage[Stable].Length && !h.Storage[Stable].BlockList &&
               !h.DirtyVector.Buffer && !base.Length && !outstanding);
    }
    alloc_calls=0;fail_alloc=0;
    bin=HvpAddBin(&h,8192,Stable);assert(bin && h.Storage[Stable].Length==3);
    assert(h.DirtyCount==3 && base.Length==12288);
    h.DirtyVector.Buffer[0]=0;h.DirtyCount=0;
    PHCELL cell=(PHCELL)((char*)bin+sizeof(HBIN));
    cell->Size=-8192;
    assert(HvMarkCellDirty(&h,sizeof(HBIN),FALSE) && h.DirtyCount==3);
    assert(HvMarkCellDirty(&h,sizeof(HBIN),FALSE) && h.DirtyCount==3);
    assert(!HvMarkCellDirty(&h,HCELL_NIL,FALSE));
    cell->Size=INT32_MIN;assert(!HvMarkCellDirty(&h,sizeof(HBIN),FALSE));
    cell->Size=-8;memset(h.DirtyVector.Buffer,0,4);h.DirtyCount=0;
    assert(HvMarkCellDirty(&h,sizeof(HBIN),FALSE) && h.DirtyCount==1);
    cell=(PHCELL)((char*)bin+HBLOCK_SIZE);
    cell->Size=-8;
    assert(HvMarkCellDirty(&h,HBLOCK_SIZE,FALSE) && h.DirtyCount==2);
    base.RootCell=sizeof(HBIN);
    assert(HvpValidHiveExtent(&base));
    base.Length=0;assert(!HvpValidHiveExtent(&base));
    base.Length=0xffffffffu;assert(!HvpValidHiveExtent(&base));
    base.Length=12288;
    base.Sequence1=base.Sequence2=7;base.Type=HFILE_TYPE_PRIMARY;base.CheckSum=HvpHiveHeaderChecksum(&base);
    ULONG checksum=base.CheckSum;
    /* Header, three blocks, flush, final header, final flush. Every injected
       failure must leave memory ready for another registry save. */
    for(unsigned f=1;f<=7;f++) {
        io_calls=0;fail_io=f;
        assert(!HvpWriteHive(&h,FALSE,HFILE_TYPE_PRIMARY));
        assert(base.Sequence1==7 && base.Sequence2==7 && base.CheckSum==checksum && h.DirtyCount==2);
    }
    io_calls=0;fail_io=0;
    assert(HvpWriteHive(&h,FALSE,HFILE_TYPE_PRIMARY));
    assert(base.Sequence1==8 && base.Sequence2==8);
    release(h.DirtyVector.Buffer,0);release(h.Storage[Stable].BlockList,0);release(bin,0);
    assert(!outstanding);
    base.Length=600*HBLOCK_SIZE;
    h.FileRead=read_log;h.FileWrite=write_replay;h.FileFlush=flush_replay;
    broken_log=TRUE;replay_step=0;assert(HvpRecoverDataFromLog(&h,&base)==Fail);
    assert(header_writes==0 && outstanding==0);
    broken_log=FALSE;broken_flush=TRUE;replay_step=0;
    assert(HvpRecoverDataFromLog(&h,&base)==Fail && header_writes==0 && outstanding==0);
    broken_flush=FALSE;replay_step=0;
    assert(HvpRecoverDataFromLog(&h,&base)==HiveSuccess && replay_step==4 && header_writes==1 && outstanding==0);
    puts("CMLIB dirty ranges, bin allocation rollback, hive extents, write retry and large log recovery passed.");
}
'''
code = fixture + "\n".join([
    extract("hivebin.c", "PHBIN CMAPI\nHvpAddBin("),
    extract("hivecell.c", "BOOLEAN CMAPI\nHvMarkCellDirty("),
    extract("hiveinit.c", "static BOOLEAN\nHvpValidHiveExtent("),
    extract("hivewrt.c", "static\nBOOLEAN\nCMAPI\nHvpWriteHive("),
    extract("hiveinit.c", "RESULT\nCMAPI\nHvpRecoverDataFromLog("),
]) + scenario
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    source.write_text(code)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
