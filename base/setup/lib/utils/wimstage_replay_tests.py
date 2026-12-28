#!/usr/bin/env python3
"""Host-side control-flow tests of the production staging replay routine.

Extract the routine verbatim and compile it against an instrumented native
I/O shim. This checks ordering and path selection, not filesystem durability.
Run: python3 wimstage_replay_tests.py
"""
import os
from pathlib import Path
import subprocess
import tempfile

source = Path(__file__).with_name("wimoperator.c").read_text(encoding="utf-8")
start = source.index("typedef struct _WIM_STAGE_REPLAY")
end = source.index("static NTSTATUS\nWimReplayJournal(HANDLE Journal, BOOLEAN Commit)\n{", start)
replay = source[start:end]

shim = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
typedef int NTSTATUS;
typedef unsigned long ULONG;
typedef long long LONGLONG;
typedef wchar_t WCHAR;
typedef const WCHAR *PCWSTR;
typedef void *HANDLE;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_STANDARD_INFORMATION;
typedef struct { int DeleteFile; } FILE_DISPOSITION_INFORMATION;
typedef struct { int unused; } IO_STATUS_BLOCK;
typedef struct { int id; } BOOT_DEVICE_IDENTITY;
typedef struct {
    ULONG Kind, Checksum;
    BOOT_DEVICE_IDENTITY DeviceIdentity;
    WCHAR Path[1024];
} WIM_JOURNAL_FRAME;
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_NO_MEMORY (-1)
#define STATUS_DATA_ERROR (-2)
#define STATUS_OBJECT_NAME_NOT_FOUND (-3)
#define STATUS_WRONG_VOLUME (-4)
#define STATUS_IO_DEVICE_ERROR (-5)
#define FileStandardInformation 1
#define FileDispositionInformation 2
#define TRUE 1
#define MAX_PATH 260
#define SETUP_WIM_PATH_CHARS 1024
#define SETUP_WIM_STAGING_DIR L"rc95wim.dir"
#define ARRAYSIZE(a) (sizeof(a)/sizeof((a)[0]))
#define min(a,b) ((a)<(b)?(a):(b))
static const WCHAR Live[] = L"\\Device\\Harddisk7\\Partition3";
static const WCHAR Old[] = L"\\Device\\Harddisk1\\Partition1";
static const ULONG Sequence[] = {2,12,4,1,11,3};
static WIM_JOURNAL_FRAME Frames[9];
static unsigned N, Records, Terminal, ParentOpen, PinnedStage, FailPin, FailFlush, FailDelete;
static unsigned Began, Verified, Flushed, Finished, Removed, FileActions, DirActions;
static void *WimAlloc(void *ctx, size_t n) { (void)ctx; return malloc(n); }
static void WimFree(void *ctx, void *p) { (void)ctx; free(p); }
static NTSTATUS WimReadFrame(HANDLE h, LONGLONG offset, WIM_JOURNAL_FRAME *f)
{
    (void)h;
    assert(offset >= 0 && offset % sizeof(*f) == 0);
    assert((unsigned)(offset / sizeof(*f)) < N);
    *f = Frames[offset / sizeof(*f)];
    return 0;
}
static NTSTATUS ResolveBootDevice(const BOOT_DEVICE_IDENTITY *id, WCHAR *path, size_t n)
{
    assert(id->id == 77 && n > wcslen(Live));
    wcscpy(path, Live); return 0;
}
static NTSTATUS CombinePaths(WCHAR *out, size_t n, int count, PCWSTR a, PCWSTR b)
{
    assert(count == 2 && wcslen(a)+wcslen(b)+2 <= n);
    swprintf(out,n,L"%ls\\%ls",a,b); return 0;
}
static NTSTATUS WimStageName(PCWSTR name, WCHAR *out)
{
    swprintf(out,1024,L"%ls.rc95-wim-stage",name); return 0;
}
static NTSTATUS RtlStringCchCopyW(WCHAR *out, size_t n, PCWSTR path)
{
    assert(wcslen(path) < n); wcscpy(out,path); return 0;
}
static NTSTATUS NtQueryInformationFile(HANDLE h, IO_STATUS_BLOCK *io, void *out,
                                       size_t size, int kind)
{
    (void)h; (void)io; assert(size == sizeof(FILE_STANDARD_INFORMATION));
    assert(kind == FileStandardInformation);
    ((FILE_STANDARD_INFORMATION*)out)->EndOfFile.QuadPart = N * sizeof(WIM_JOURNAL_FRAME);
    return 0;
}
static NTSTATUS WimJournalAppend(HANDLE h, ULONG kind, PCWSTR path, HANDLE obj)
{
    (void)h; (void)obj; assert(!wcscmp(path,L"rollback"));
    if (kind == 7) { assert(!Terminal && !Began); Began=1; }
    else { assert(kind==8 && Began && Verified && (!Records || Flushed)); Finished=1; }
    return 0;
}
static int WimStagePathMissing(NTSTATUS s) { return s==STATUS_OBJECT_NAME_NOT_FOUND; }
static NTSTATUS WimPinStageDirectory(PCWSTR path, const WIM_JOURNAL_FRAME *r, HANDLE *h)
{
    assert(!wcsncmp(path,Live,wcslen(Live)) && !ParentOpen);
    *h=NULL;
    if (FailPin) return STATUS_WRONG_VOLUME;
    if (r->Kind==4 && PinnedStage) return STATUS_OBJECT_NAME_NOT_FOUND;
    assert(r->Kind==(PinnedStage?12:4));
    ParentOpen=1; *h=(HANDLE)2; return 0;
}
static NTSTATUS NtClose(HANDLE h)
{
    assert(h==(HANDLE)2 && ParentOpen); ParentOpen=0; return 0;
}
static NTSTATUS action(const WIM_JOURNAL_FRAME *r)
{
    assert(Began && !Verified && !wcsncmp(r->Path,Live,wcslen(Live)));
    if (r->Kind==1 || r->Kind==11 || r->Kind==3)
    {
        assert(ParentOpen && wcsstr(r->Path,L"install.wim"));
        assert(!!wcsstr(r->Path,L"rc95wim.dir.rc95-wim-stage")==!!PinnedStage);
        ++FileActions;
    }
    else { assert(!ParentOpen && !wcsstr(r->Path,L"install.wim")); ++DirActions; }
    return FailDelete ? STATUS_IO_DEVICE_ERROR : 0;
}
static NTSTATUS WimDeleteRecorded(const WIM_JOURNAL_FRAME *r) { return action(r); }
static NTSTATUS WimCleanupOwned(const WIM_JOURNAL_FRAME *r) { return action(r); }
static NTSTATUS WimReconcileIntent(HANDLE h,const WIM_JOURNAL_FRAME *r)
{
    (void)h; assert(r->Checksum == (r->Kind==1?104:101)); return action(r);
}
static NTSTATUS WimVerifyStageCleanup(PCWSTR path)
{
    assert(!wcscmp(path,Live) && !ParentOpen); Verified=1; return 0;
}
static NTSTATUS WimFlushStageVolume(PCWSTR path, const WIM_JOURNAL_FRAME *r)
{
    assert(Verified && !wcscmp(path,Live) && r->DeviceIdentity.id==77);
    if (FailFlush) return STATUS_IO_DEVICE_ERROR;
    Flushed=1; return 0;
}
static NTSTATUS NtSetInformationFile(HANDLE h, IO_STATUS_BLOCK *io, void *data,
                                     size_t n, int kind)
{
    (void)h; (void)io; assert(n==sizeof(FILE_DISPOSITION_INFORMATION));
    assert(kind==FileDispositionInformation && ((FILE_DISPOSITION_INFORMATION*)data)->DeleteFile);
    assert(Verified && (!Records || Flushed) && (Terminal==8 || Finished));
    Removed=1; return 0;
}
'''
tests = r'''
static void init(unsigned count, unsigned terminal)
{
    unsigned i;
    memset(Frames,0,sizeof(Frames));
    N=1; Records=count; Terminal=terminal;
    ParentOpen=PinnedStage=FailPin=FailFlush=FailDelete=0;
    Began=(terminal!=0); Verified=Flushed=Finished=Removed=FileActions=DirActions=0;
    Frames[0].DeviceIdentity.id=77; wcscpy(Frames[0].Path,Old);
    for(i=0;i<count;++i)
    {
        Frames[N].Kind=Sequence[i]; Frames[N].Checksum=101+i;
        swprintf(Frames[N].Path,1024,L"%ls\\rc95wim.dir%ls",Old,i<3?L"":L"\\install.wim");
        ++N;
    }
    if(terminal) { Frames[N].Kind=7; ++N; }
    if(terminal==8) { Frames[N].Kind=8; ++N; }
}
int main(void)
{
    unsigned n, st;
    for(n=0;n<=6;++n)
    {
        for(st=0;st<3;++st)
        {
            init(n,st?6+st:0);
            assert(WimReplayStagingJournal((HANDLE)1)==0 && Removed);
            assert(FileActions==(n<4?0:n==6?2:1));
            assert(DirActions==(n==0?0:n>=3?2:1));
        }
    }
    init(6,0); PinnedStage=1;
    assert(WimReplayStagingJournal((HANDLE)1)==0 && Removed);
    init(6,0); FailPin=1;
    assert(WimReplayStagingJournal((HANDLE)1)==STATUS_WRONG_VOLUME);
    assert(!Removed && !FileActions && !DirActions);
    init(6,0); FailDelete=1;
    assert(WimReplayStagingJournal((HANDLE)1)==STATUS_IO_DEVICE_ERROR);
    assert(!ParentOpen && !Removed && !Verified);
    init(6,0); FailFlush=1;
    assert(WimReplayStagingJournal((HANDLE)1)==STATUS_IO_DEVICE_ERROR);
    assert(!Removed && !Finished && Verified);
    puts("Staging replay: 21 recovery states, renumbered volume, unpublished parent, and injected failures passed.");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "replay.c"
    binary = Path(tmp) / "replay"
    path.write_text(shim + replay + tests, encoding="utf-8")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
                    "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
