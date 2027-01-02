#!/usr/bin/env python3
#
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise user-mode startup and UEFI device-path regressions
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def run(name, path, start, end, preamble, cases):
    source = (ROOT / path).read_text()
    first = source.index(start)
    implementation = source[first:source.index(end, first)]
    with tempfile.TemporaryDirectory() as temp:
        file = Path(temp) / "test.c"
        exe = Path(temp) / "test"
        file.write_text(preamble + implementation + cases)
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-fshort-wchar",
            "-fsanitize=undefined", "-fno-sanitize-recover=all", str(file),
            "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print(name + ": passed")


run("UEFI multi-instance path validation", "boot/rc95ldr/uefi/uefientry.c",
    "static int ValidDevicePath", "static RC95LDR_STATUS", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef size_t UINTN;
typedef struct { UINT8 Type, SubType, Length[2]; } EFI_DEVICE_PATH_PROTOCOL;
""", r"""
int main(void)
{
    EFI_DEVICE_PATH_PROTOCOL nodes[] = {
        {1, 1, {4, 0}}, {0x7f, 1, {4, 0}},
        {1, 2, {4, 0}}, {0x7f, 0xff, {4, 0}}
    };
    assert(ValidDevicePath(nodes, sizeof(nodes)));
    assert(!ValidDevicePath(nodes, sizeof(nodes) - 1));
    assert(!ValidDevicePath(nodes, 8));
    assert(!ValidDevicePath(nodes + 1, sizeof(nodes) - 4));
    nodes[2].Type = 0x7f;
    nodes[2].SubType = 1;
    assert(!ValidDevicePath(nodes, sizeof(nodes)));
    nodes[2].Type = 1;
    nodes[2].Length[0] = 3;
    assert(!ValidDevicePath(nodes, sizeof(nodes)));
    return 0;
}
""")

run("LSASS readiness publication", "dll/win32/lsasrv/service.c",
    "NTSTATUS\nWINAPI\nServiceInit", "/* EOF */", r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef void VOID, *HANDLE;
typedef uint32_t DWORD;
typedef int32_t NTSTATUS;
#define WINAPI
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define NTSTATUS_FROM_WIN32(x) ((NTSTATUS)(0xc0070000u | (x)))
#define TRACE(...) ((void)0)
static int fail_event, fail_security, fail_thread, fail_signal, close_event, close_thread, close_security, signals;
static DWORD GetLastError(void) { return 5; }
static HANDLE CreateEventW(void *attr, int manual, int initial, const wchar_t *name)
{
    assert(!attr && manual && !initial);
    if (name[0] == L'S')
    {
        assert(!memcmp(name, L"SECURITY_SERVICES_STARTED", sizeof(L"SECURITY_SERVICES_STARTED")));
        return fail_security ? NULL : (HANDLE)3;
    }
    assert(!memcmp(name, L"Global\\LSA_RPC_SERVER_ACTIVE", sizeof(L"Global\\LSA_RPC_SERVER_ACTIVE")));
    return fail_event ? NULL : (HANDLE)1;
}
static DWORD DispatcherThread(void *arg) { (void)arg; return 0; }
static HANDLE CreateThread(void *a, size_t s, DWORD (*start)(void *),
                           void *arg, DWORD flags, DWORD *id)
{
    assert(!a && !s && start == DispatcherThread && arg == (HANDLE)3 && !flags && !id);
    return fail_thread ? NULL : (HANDLE)2;
}
static void CloseHandle(HANDLE h)
{
    if (h == (HANDLE)1) ++close_event;
    else if (h == (HANDLE)3) ++close_security;
    else { assert(h == (HANDLE)2); ++close_thread; }
}
static int SetEvent(HANDLE h) { assert(h == (HANDLE)1); ++signals; return !fail_signal; }
""", r"""
int main(void)
{
    fail_event = 1;
    assert(ServiceInit() < 0 && !signals);
    fail_event = 0; fail_security = 1;
    assert(ServiceInit() < 0 && !signals && close_event == 1 && !close_security);
    fail_security = 0; fail_thread = 1;
    assert(ServiceInit() < 0 && !signals && close_event == 2 && close_security == 1);
    fail_thread = 0; fail_signal = 1;
    assert(ServiceInit() < 0 && signals == 1 && close_thread == 1 && close_event == 3);
    fail_signal = 0;
    assert(ServiceInit() == STATUS_SUCCESS && signals == 2 &&
           close_thread == 2 && close_event == 3 && close_security == 1);
    return 0;
}
""")

run("SetupAPI ANSI property sizing", "dll/win32/setupapi/devinst.c",
    "BOOL WINAPI SetupDiGetDeviceRegistryPropertyA(", "/***********************************************************************", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
typedef int BOOL, INT;
typedef uint32_t DWORD, *PDWORD;
typedef unsigned char *PBYTE;
typedef void *HDEVINFO, *PSP_DEVINFO_DATA;
typedef wchar_t WCHAR;
typedef const wchar_t *LPCWSTR;
typedef char *LPSTR;
#define WINAPI
#define FALSE 0
#define TRUE 1
#define ERROR_SUCCESS 0
#define ERROR_INVALID_PARAMETER 87
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_INVALID_DATA 13
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_MULTI_SZ 7
#define CP_ACP 0
#define TRACE(...) ((void)0)
static DWORD last, regtype = REG_SZ;
static int allocation_fails, allocations;
static DWORD GetLastError(void) { return last; }
static void SetLastError(DWORD v) { last = v; }
static void *GetProcessHeap(void) { return NULL; }
static void *HeapAlloc(void *h, int flags, DWORD size) {
    (void)h; (void)flags;
    if (allocation_fails) return NULL;
    ++allocations; return malloc(size);
}
static void HeapFree(void *h, int flags, void *p) { (void)h; (void)flags; --allocations; free(p); }
static BOOL SetupDiGetDeviceRegistryPropertyW(HDEVINFO set, PSP_DEVINFO_DATA dev,
    DWORD property, PDWORD type, PBYTE buffer, DWORD size, PDWORD required)
{
    const wchar_t text[] = {0x3042, 0};
    assert(set && dev && !property);
    *type = regtype; *required = sizeof(text);
    if (size < *required) { last = ERROR_INSUFFICIENT_BUFFER; return FALSE; }
    memcpy(buffer, text, sizeof(text)); last = ERROR_SUCCESS; return TRUE;
}
static INT WideCharToMultiByte(DWORD cp, DWORD flags, LPCWSTR text, INT chars,
    LPSTR buf, INT bytes, void *def, void *used)
{
    assert(!cp && !flags && !def && !used && chars == 2 && text[0] == 0x3042);
    if (buf) { assert(bytes == 3); memcpy(buf, "ab", 3); }
    return 3; /* Mock a DBCS code page: 2 UTF-16 units, 3 ANSI bytes. */
}
""", r"""
int main(void)
{
    DWORD size = 99, type = 0; unsigned char buf[4] = {0xff,0xff,0xff,0xff};
    void *handle = (void *)1;
    assert(!SetupDiGetDeviceRegistryPropertyA(handle, handle, 0, &type, NULL, 0, &size));
    assert(last == ERROR_INSUFFICIENT_BUFFER && size == 3 && type == REG_SZ && !allocations);
    assert(!SetupDiGetDeviceRegistryPropertyA(handle, handle, 0, NULL, buf, 2, &size));
    assert(size == 3 && buf[0] == 0xff && !allocations);
    assert(SetupDiGetDeviceRegistryPropertyA(handle, handle, 0, NULL, buf, 3, &size));
    assert(!memcmp(buf, "ab", 3) && buf[3] == 0xff && !allocations);
    allocation_fails = 1;
    assert(!SetupDiGetDeviceRegistryPropertyA(handle, handle, 0, NULL, buf, 3, &size));
    assert(last == ERROR_NOT_ENOUGH_MEMORY && !allocations);
    assert(!SetupDiGetDeviceRegistryPropertyA(handle, handle, 0, NULL, NULL, 1, &size));
    assert(last == ERROR_INVALID_PARAMETER);
    return 0;
}
""")

run("PnP registry string bounds", "ntoskrnl/io/pnpmgr/pnpprop.c",
    "static\nNTSTATUS\nPiPropCaptureString(", "static\nNTSTATUS\nPiPropReadRegistryValue", r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
typedef uint32_t ULONG, *PULONG;
typedef int32_t NTSTATUS;
typedef uint16_t WCHAR, *PWCHAR;
typedef const WCHAR *PCWSTR;
typedef void *PVOID;
typedef int BOOLEAN;
#define _In_reads_bytes_(n)
#define _In_
#define _Outptr_result_bytebuffer_maybenull_(n)
#define _Out_
#define FALSE 0
#define TRUE 1
#define UNICODE_NULL 0
#define MAXULONG UINT32_MAX
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INSUFFICIENT_RESOURCES (-2)
#define STATUS_SUCCESS 0
#define PagedPool 0
#define TAG_PNP_PROPERTY 0
#define ExAllocatePoolWithTag(pool, size, tag) malloc(size)
""", r"""
int main(void)
{
    WCHAR raw[] = {'a', 0, 'b', 0};
    PVOID blob = NULL;
    ULONG size = 0;
    assert(PiPropCaptureString(raw, sizeof(raw), 1, &blob, &size) == 0);
    assert(size == 5 * sizeof(WCHAR) && ((PWCHAR)blob)[4] == 0);
    free(blob);
    assert(PiPropCaptureString(raw, 1, 0, &blob, &size) == STATUS_INVALID_PARAMETER);
    assert(!blob && !size);
    assert(PiPropCaptureString(raw, UINT32_MAX - 1, 0, &blob, &size) == STATUS_INVALID_PARAMETER);
    assert(!blob && !size);
    assert(PiPropCaptureString(raw, sizeof(WCHAR), 0, &blob, &size) == 0);
    assert(size == 2 * sizeof(WCHAR) && ((PWCHAR)blob)[1] == 0);
    free(blob);
    return 0;
}
""")

run("FASTFAT boot sector geometry", "drivers/filesystems/fastfat/fsctrl.c",
    "BOOLEAN\nFatIsBootSectorFat (", "\n\n//\n//  Local Support Routine", r"""
#include <assert.h>
#include <stdint.h>
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int BOOLEAN;
typedef struct {
    ULONG BytesPerSector, SectorsPerCluster, ReservedSectors, Fats, Sectors,
          LargeSectors, SectorsPerFat, LargeSectorsPerFat, FsVersion,
          Media, RootEntries, MirrorDisabled, RootDirFirstCluster;
} BIOS_PARAMETER_BLOCK;
typedef struct { unsigned char Jump[3]; BIOS_PARAMETER_BLOCK PackedBpb; } PACKED_BOOT_SECTOR, *PPACKED_BOOT_SECTOR;
#define IN
#define TRUE 1
#define FALSE 0
#define DebugTrace(...) ((void)0)
#define FatUnpackBios(dest, src) (*(dest) = *(src))
static struct { int FujitsuFMR; } FatData;
""", r"""
int main(void)
{
    PACKED_BOOT_SECTOR sector =
        {{0xeb, 0, 0}, {512, 8, 32, 2, 0, 100000, 0, 100, 0, 0xf8, 0, 0, 2}};
    PPACKED_BOOT_SECTOR boot = &sector;
    assert(FatIsBootSectorFat(boot));
    sector.PackedBpb.LargeSectorsPerFat = UINT32_MAX;
    assert(!FatIsBootSectorFat(boot));
    sector.PackedBpb.LargeSectorsPerFat = 100;
    sector.PackedBpb.RootDirFirstCluster = 1;
    assert(!FatIsBootSectorFat(boot));
    sector.PackedBpb.RootDirFirstCluster = UINT32_MAX;
    assert(!FatIsBootSectorFat(boot));
    sector.PackedBpb.RootDirFirstCluster = 2;
    sector.PackedBpb.LargeSectors = 233;
    assert(!FatIsBootSectorFat(boot));
    sector.PackedBpb.LargeSectors = 100000;
    sector.PackedBpb.BytesPerSector = 4096;
    assert(FatIsBootSectorFat(boot));
    return 0;
}
""")

run("Executive zone segment validation", "ntoskrnl/ex/zone.c",
    "NTSTATUS\nNTAPI\nExExtendZone(", "/*\n * @implemented", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t ULONG;
typedef uintptr_t ULONG_PTR;
typedef int NTSTATUS;
typedef void *PVOID;
typedef struct _ENTRY { struct _ENTRY *Next; } SINGLE_LIST_ENTRY, *PSINGLE_LIST_ENTRY;
typedef struct { SINGLE_LIST_ENTRY SegmentList; void *Reserved; } ZONE_SEGMENT_HEADER, *PZONE_SEGMENT_HEADER;
typedef struct { SINGLE_LIST_ENTRY FreeList, SegmentList; ULONG BlockSize, TotalSegmentSize; } ZONE_HEADER, *PZONE_HEADER;
#define NTAPI
#define MAXULONG UINT32_MAX
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_SUCCESS 0
#define DPRINT1(...) ((void)0)
static void PushEntryList(PSINGLE_LIST_ENTRY head, PSINGLE_LIST_ENTRY item)
{ item->Next=head->Next; head->Next=item; }
""", r"""
int main(void)
{
    struct { ZONE_SEGMENT_HEADER header; uint64_t blocks[6]; } segment = {0};
    ZONE_HEADER zone = {0};
    assert(ExExtendZone(&zone,&segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.BlockSize = 7;
    assert(ExExtendZone(&zone,&segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.BlockSize = 8;
    assert(ExExtendZone(&zone,&segment,8) == STATUS_INVALID_PARAMETER);
    assert(!zone.FreeList.Next && !zone.SegmentList.Next);
    zone.TotalSegmentSize = UINT32_MAX - 8;
    assert(ExExtendZone(&zone,&segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.TotalSegmentSize = 0;
    assert(ExExtendZone(NULL,&segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    assert(ExExtendZone(&zone,(void *)(UINTPTR_MAX - 7),16) == STATUS_INVALID_PARAMETER);
    segment.header.Reserved = (void *)1;
    assert(ExExtendZone(&zone,&segment,sizeof(segment)) == STATUS_SUCCESS);
    assert(!segment.header.Reserved);
    assert(zone.TotalSegmentSize == sizeof(segment) && zone.FreeList.Next);
    return 0;
}
""")

run("WMI SMBIOS entry point validation", "ntoskrnl/wmi/smbios.c",
    "typedef struct _SMBIOS21_ENTRY_POINT", "_At_(*OutTableData", r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef char CHAR;
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONG64, *PULONG64;
typedef int BOOLEAN;
typedef struct { UCHAR Used20CallingMethod, SmbiosMajorVersion, SmbiosMinorVersion, DmiRevision; ULONG Size; }
    MSSmBios_RawSMBiosTables, *PMSSmBios_RawSMBiosTables;
#define _In_
#define _Out_
#define TRUE 1
#define FALSE 0
#define RtlEqualMemory(a,b,n) (!memcmp(a,b,n))
""", r"""
static void checksum(UCHAR *p, size_t length, size_t off)
{
    UCHAR sum = 0;
    p[off] = 0;
    for (size_t i=0;i<length;++i) sum += p[i];
    p[off] = (UCHAR)(0-sum);
}
int main(void)
{
    union { SMBIOS30_ENTRY_POINT e; UCHAR raw[32]; } u = {0};
    ULONG64 address;
    ULONG size;
    MSSmBios_RawSMBiosTables header;
    memcpy(u.e.AnchorString,"_SM3_",5);
    u.e.Length=24; u.e.TableAddress=0x100000; u.e.TableMaxSize=4096;
    checksum(u.raw,24,5);
    assert(GetEntryPointData(u.raw,&address,&size,&header));
    assert(address==0x100000 && size==4096);
    u.e.Length=6; checksum(u.raw,6,5);
    assert(!GetEntryPointData(u.raw,&address,&size,&header));
    u.e.Length=24; u.e.TableMaxSize=0; checksum(u.raw,24,5);
    assert(!GetEntryPointData(u.raw,&address,&size,&header));
    return 0;
}
""")

run("Btrfs volume child I/O ownership", "drivers/filesystems/btrfs/volume.c",
    "static NTSTATUS vol_transfer", "static NTSTATUS vol_query_device_name", r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef int NTSTATUS;
typedef uint32_t ULONG;
typedef void *PVOID;
typedef struct { ULONG size; void *buffer; } MDL;
typedef struct { NTSTATUS Status; size_t Information; } IO_STATUS_BLOCK;
typedef struct { int signaled; } KEVENT;
typedef struct entry { struct entry *Flink; } LIST_ENTRY;
typedef struct {
    int MajorFunction, Flags;
    void *FileObject;
    union { struct { ULONG Length; } Read, Write; } Parameters;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct {
    void *DeviceExtension;
    ULONG Flags;
    int StackSize;
} DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct {
    IO_STACK_LOCATION stack;
    IO_STATUS_BLOCK IoStatus, *UserIosb;
    MDL *MdlAddress;
    struct { void *SystemBuffer; } AssociatedIrp;
    void *UserBuffer, *context;
    int RequestorMode;
    ULONG Flags;
} IRP, *PIRP;
typedef struct { LIST_ENTRY children; int child_lock; } pdo_device_extension;
typedef struct { pdo_device_extension *pdode; } volume_device_extension;
typedef struct { LIST_ENTRY list_entry; PDEVICE_OBJECT devobj; void *fileobj; } volume_child;
typedef struct { IO_STATUS_BLOCK iosb; KEVENT Event; } vol_read_context;
#define IN
#define STATUS_SUCCESS 0
#define STATUS_INVALID_USER_BUFFER (-1)
#define STATUS_INVALID_DEVICE_REQUEST (-2)
#define STATUS_ACCESS_DENIED (-3)
#define STATUS_INSUFFICIENT_RESOURCES (-4)
#define STATUS_UNSUCCESSFUL (-5)
#define STATUS_DEVICE_DATA_ERROR (-6)
#define NT_SUCCESS(s) ((s)>=0)
#define DO_BUFFERED_IO 1
#define DO_DIRECT_IO 2
#define IRP_NOCACHE 4
#define IRP_PAGING_IO 8
#define IRP_SYNCHRONOUS_PAGING_IO 16
#define IRP_WRITE_OPERATION 32
#define IRP_READ_OPERATION 64
#define IRP_BUFFERED_IO 128
#define IRP_INPUT_OPERATION 256
#define IRP_MJ_READ 1
#define IRP_MJ_WRITE 2
#define KernelMode 0
#define NormalPagePriority 0
#define NonPagedPool 0
#define ALLOC_TAG 0
#define NotificationEvent 0
#define Executive 0
#define IO_NO_INCREMENT 0
#define MmGetMdlByteCount(m) ((m)->size)
#define MmGetSystemAddressForMdlSafe(m,p) (fail_map ? NULL : (m)->buffer)
#define IsListEmpty(h) ((h)->Flink==(h))
#define CONTAINING_RECORD(p,t,m) ((t*)((char*)(p)-offsetof(t,m)))
#define IoGetCurrentIrpStackLocation(i) (&(i)->stack)
#define IoGetNextIrpStackLocation(i) (&(i)->stack)
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p,n) memset(p,0,n)
#define KeInitializeEvent(e,t,s) ((e)->signaled=(s))
#define KeWaitForSingleObject(e,a,b,c,d) assert((e)->signaled)
#define vol_read_completion 0
#define IoSetCompletionRoutine(i,f,c,a,b,d) ((i)->context=(c))
static int allocated_irps, allocated_buffers, fail_map, fail_alloc, calls, completed;
static size_t returned;
static void ExAcquireResourceSharedLite(int *lock, bool wait)
{ assert(wait && !*lock); ++*lock; }
static void ExReleaseResourceLite(int *lock)
{ assert(*lock == 1); --*lock; }
static PIRP IoAllocateIrp(int stack, bool quota)
{ (void)stack; (void)quota; ++allocated_irps; return calloc(1,sizeof(IRP)); }
static void IoFreeIrp(PIRP irp)
{
    assert(!irp->AssociatedIrp.SystemBuffer && !irp->UserBuffer && !irp->MdlAddress);
    --allocated_irps; free(irp);
}
static void *ExAllocatePoolWithTag(int p, size_t n, int tag)
{ (void)p; (void)tag; if (fail_alloc) return NULL; ++allocated_buffers; return malloc(n); }
static void ExFreePoolWithTag(void *p, int tag)
{ (void)tag; --allocated_buffers; free(p); }
static void IoCallDriver(PDEVICE_OBJECT d, PIRP i)
{
    void *buf;
    vol_read_context *ctx=i->context;
    ++calls;
    if (d->Flags & DO_BUFFERED_IO) {
        assert((i->Flags & IRP_BUFFERED_IO) && !i->MdlAddress);
        buf=i->AssociatedIrp.SystemBuffer;
    } else if (d->Flags & DO_DIRECT_IO) {
        assert(i->MdlAddress && !i->AssociatedIrp.SystemBuffer);
        buf=i->MdlAddress->buffer;
    } else buf=i->UserBuffer;
    assert(buf);
    if (i->stack.MajorFunction == IRP_MJ_WRITE)
        assert(!memcmp(buf,"abcd",4));
    else memset(buf,'x',returned < 4 ? returned : 4);
    ctx->iosb.Status=STATUS_SUCCESS;
    ctx->iosb.Information=returned;
    ctx->Event.signaled=1;
}
static void IoCompleteRequest(PIRP i, int n)
{ (void)i; (void)n; ++completed; }
""", r"""
int main(void)
{
    pdo_device_extension p={0};
    volume_device_extension v={&p};
    DEVICE_OBJECT lower={0,DO_BUFFERED_IO,1}, upper={&v,DO_DIRECT_IO,1};
    volume_child vc={{&p.children},&lower,NULL};
    char buffer[4]={'a','b','c','d'};
    MDL mdl={4,buffer};
    IRP irp={0};
    irp.MdlAddress=&mdl;
    irp.stack.Parameters.Read.Length=4;
    p.children.Flink=&vc.list_entry;
    returned=2;
    assert(vol_read(&upper,&irp)==STATUS_SUCCESS && irp.IoStatus.Information==2);
    assert(!memcmp(buffer,"xxcd",4));
    memcpy(buffer,"abcd",4);
    returned=4;
    assert(vol_write(&upper,&irp)==STATUS_SUCCESS && irp.IoStatus.Information==4);
    returned=5;
    assert(vol_read(&upper,&irp)==STATUS_DEVICE_DATA_ERROR && !irp.IoStatus.Information);
    fail_alloc=1;
    assert(vol_read(&upper,&irp)==STATUS_INSUFFICIENT_RESOURCES);
    fail_alloc=0; fail_map=1;
    assert(vol_read(&upper,&irp)==STATUS_INSUFFICIENT_RESOURCES);
    fail_map=0; returned=4;
    lower.Flags=DO_DIRECT_IO;
    assert(vol_read(&upper,&irp)==STATUS_SUCCESS);
    lower.Flags=0;
    assert(vol_read(&upper,&irp)==STATUS_SUCCESS);
    mdl.size=3;
    assert(vol_read(&upper,&irp)==STATUS_INVALID_USER_BUFFER);
    irp.stack.Parameters.Read.Length=0;
    assert(vol_read(&upper,&irp)==STATUS_SUCCESS);
    assert(calls==5 && completed==9 && !allocated_irps && !allocated_buffers && !p.child_lock);
    return 0;
}
""")

run("Setup disk layout bounds", "base/setup/lib/utils/partlist.c",
    "static BOOLEAN\nValidDiscoveryLayout", "static\nVOID\nAddDiskToList", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef int BOOLEAN;
typedef uint32_t ULONG;
typedef size_t SIZE_T;
""", r"""
int main(void)
{
    assert(ValidDiscoveryLayout(8, 128, 8, 24, 0));
    assert(ValidDiscoveryLayout(104, 128, 8, 24, 4));
    assert(!ValidDiscoveryLayout(7, 128, 8, 24, 0));
    assert(!ValidDiscoveryLayout(129, 128, 8, 24, 4));
    assert(!ValidDiscoveryLayout(103, 128, 8, 24, 4));
    assert(!ValidDiscoveryLayout(128, 128, 8, 0, 1));
    assert(!ValidDiscoveryLayout(128, 128, 8, 24, UINT32_MAX));
    return 0;
}
""")

run("RPC Winsock startup ownership", "dll/win32/rpcrt4/rpc_transport.c",
    "static BOOL rpcrt4_ensure_winsock", "/**** ncacn_np support", r"""
#include <assert.h>
typedef int BOOL, LONG, WSADATA;
#define TRUE 1
#define FALSE 0
#define MAKEWORD(a,b) ((a) | ((b) << 8))
static int fail, starts, cleanups, race;
static LONG InterlockedCompareExchange(LONG *value, LONG replacement, LONG compare)
{
    LONG previous = *value;
    if (previous == compare) {
        if (race && replacement == 1) {
            /* Another caller has already acquired one startup reference. */
            ++starts;
            previous = 1;
            race = 0;
        }
        *value = replacement;
    }
    return previous;
}
static int WSAStartup(int version, WSADATA *data)
{ (void)data; assert(version == 0x202); ++starts; return fail; }
static int WSACleanup(void)
{ ++cleanups; return 0; }
""", r"""
int main(void)
{
    fail = 1;
    assert(!rpcrt4_ensure_winsock() && starts == 1 && cleanups == 0);
    fail = 0; race = 1;
    assert(rpcrt4_ensure_winsock() && starts == 3 && cleanups == 1);
    assert(rpcrt4_ensure_winsock() && starts == 3 && cleanups == 1);
    return 0;
}
""")

run("HDAUDIO BDL layout bounds", "drivers/wdm/audio/hdaudbus/hdaudio.cpp",
    "static bool\nHdaComputeBufferLayout", "NTSTATUS\nNTAPI\nHDA_AllocateDmaBufferWithNotification", r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef size_t SIZE_T;
typedef uint32_t ULONG, UINT32;
#define PAGE_SIZE 4096
#define HDA_MAX_BDL_ENTRIES 256
""", r"""
int main(void)
{
    UINT32 allocated, offset, half;
    assert(HdaComputeBufferLayout(4096, 1, &allocated, &offset, &half));
    assert(allocated == 4096 && offset == 0 && half == 0);
    assert(HdaComputeBufferLayout(8192, 2, &allocated, &offset, &half));
    assert(allocated == 8192 && offset == 0 && half == 4096);
    assert(HdaComputeBufferLayout(6000, 2, &allocated, &offset, &half));
    assert(allocated == 7096 && offset == 1096 && half == 3000);
    assert(HdaComputeBufferLayout(256 * 4096, 1, &allocated, &offset, &half));
    assert(HdaComputeBufferLayout(256 * 4096, 2, &allocated, &offset, &half));
    assert(!HdaComputeBufferLayout(256 * 4096 + 1, 1, &allocated, &offset, &half));
    assert(HdaComputeBufferLayout(256 * 4096 - 2, 2, &allocated, &offset, &half));
    assert(!HdaComputeBufferLayout(0, 1, &allocated, &offset, &half));
    assert(!HdaComputeBufferLayout(1, 2, &allocated, &offset, &half));
    assert(!HdaComputeBufferLayout(8192, 3, &allocated, &offset, &half));
    assert(!HdaComputeBufferLayout(SIZE_MAX, 1, &allocated, &offset, &half));
    return 0;
}
""")

run("Framebuf mode response bounds", "win32ss/drivers/displays/framebuf/screen.c",
    "DWORD\nGetAvailableModes", "BOOL\nIntInitScreenInfo", r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t ULONG, DWORD;
typedef void *HANDLE;
typedef unsigned char *PUCHAR;
typedef struct { ULONG NumModes, ModeInformationLength; } VIDEO_NUM_MODES;
typedef struct {
    ULONG Length, NumberOfPlanes, AttributeFlags, BitsPerPlane,
          VisScreenWidth, VisScreenHeight;
    int32_t ScreenStride;
} VIDEO_MODE_INFORMATION, *PVIDEO_MODE_INFORMATION;
#define MAXULONG UINT32_MAX
#define MAXDWORD UINT32_MAX
#define MAXLONG INT32_MAX
#define VIDEO_MODE_GRAPHICS 1
#define ALLOC_TAG 0
#define IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES 1
#define IOCTL_VIDEO_QUERY_AVAIL_MODES 2
static VIDEO_NUM_MODES modes;
static VIDEO_MODE_INFORMATION mode;
static ULONG first_bytes, second_bytes;
static int allocs, frees;
static void *EngAllocMem(int flags, ULONG bytes, int tag)
{ (void)flags; (void)tag; ++allocs; return calloc(1, bytes); }
static void EngFreeMem(void *ptr)
{ ++frees; free(ptr); }
static int EngDeviceIoControl(HANDLE h, ULONG code, void *in, ULONG inlen,
                              void *out, ULONG outlen, ULONG *returned)
{
    (void)h; (void)in; (void)inlen;
    if (code == IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES) {
        assert(outlen == sizeof(modes));
        memcpy(out, &modes, sizeof(modes)); *returned = first_bytes;
    } else {
        assert(outlen >= sizeof(mode));
        memcpy(out, &mode, sizeof(mode)); *returned = second_bytes;
    }
    return 0;
}
""", r"""
int main(void)
{
    PVIDEO_MODE_INFORMATION info = NULL;
    DWORD stride = 0;
    modes.NumModes = 1; modes.ModeInformationLength = sizeof(mode);
    first_bytes = sizeof(modes) - 1;
    assert(!GetAvailableModes(NULL, &info, &stride) && allocs == 0);
    first_bytes = sizeof(modes);
    modes.ModeInformationLength = sizeof(mode) - 1;
    assert(!GetAvailableModes(NULL, &info, &stride) && allocs == 0);
    modes.ModeInformationLength = sizeof(mode); modes.NumModes = UINT32_MAX;
    assert(!GetAvailableModes(NULL, &info, &stride) && allocs == 0);
    modes.NumModes = 1; second_bytes = sizeof(mode) - 1;
    assert(!GetAvailableModes(NULL, &info, &stride) && allocs == frees && !info);
    second_bytes = sizeof(mode);
    mode.Length = sizeof(mode); mode.NumberOfPlanes = 1; mode.AttributeFlags = VIDEO_MODE_GRAPHICS;
    mode.BitsPerPlane = 32; mode.VisScreenWidth = 800; mode.VisScreenHeight = 600;
    mode.ScreenStride = 3200;
    assert(GetAvailableModes(NULL, &info, &stride)==1 && info->Length == sizeof(mode));
    EngFreeMem(info);
    mode.Length = sizeof(mode) - 1;
    assert(GetAvailableModes(NULL, &info, &stride)==1 && !info->Length);
    EngFreeMem(info);
    assert(allocs == frees);
    return 0;
}
""")

with tempfile.TemporaryDirectory() as temp:
    exe = Path(temp) / "sort"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
        str(ROOT / "base/applications/cmdutils/sort/sort.c"), "-o", str(exe)], check=True)
    def sort(args, data):
        return subprocess.run([str(exe)] + args, input=data, capture_output=True)
    assert sort([], b"z\na").stdout == b"a\nz\n"
    assert sort(["/R"], b"z\na").stdout == b"z\na\n"
    assert sort(["/+2"], b"aZ\nzA").stdout == b"zA\naZ\n"
    assert sort(["/+2xyz"], b"").returncode != 0
    assert sort(["/?"], b"").returncode == 0
    assert sort([], b"a" * 4095).stdout == b"a" * 4095 + b"\n"
    assert sort([], b"a" * 4096).returncode != 0
    assert sort([], b"x\n" * 65536).returncode == 0
    assert sort([], b"x\n" * 65537).returncode != 0
    print("SORT record and argument bounds: passed")

run("Tray clock preferred-date layout", "base/shell/explorer/trayclock.cpp",
    "static WORD ComputeClockLayout", "WORD CTrayClockWnd::GetMinimumSize", r"""
#include <assert.h>
#include <stdint.h>
typedef uint16_t WORD;
typedef uint32_t UINT, DWORD;
typedef int32_t LONG;
typedef int BOOL;
typedef struct { LONG cx, cy; } SIZE;
#define CLOCKWND_FORMAT_COUNT 3
#define CLOCKWND_FORMAT_TIME 0
#define CLOCKWND_FORMAT_DAY 1
#define CLOCKWND_FORMAT_DATE 2
#define TRAY_CLOCK_WND_SPACING_X 5
#define TRAY_CLOCK_WND_SPACING_Y 0
""", r"""
int main(void)
{
    SIZE lines[] = {{40, 10}, {30, 10}, {85, 18}};
    SIZE available = {200, 32}, measured;
    assert(ComputeClockLayout(1, 1, 4, lines, &available, &measured) == 2);
    assert(measured.cx == 95 && measured.cy == 32);
    assert(ComputeClockLayout(1, 0, 4, lines, &available, &measured) == 2);
    assert(measured.cx == 50 && measured.cy == 24);
    available.cy = 46;
    assert(ComputeClockLayout(1, 1, 4, lines, &available, &measured) == 3);
    assert(measured.cx == 95 && measured.cy == 46);
    available.cx = 80;
    assert(ComputeClockLayout(0, 1, 4, lines, &available, &measured) == 1);
    assert(ComputeClockLayout(0, 0, 4, lines, &available, &measured) == 2);
    lines[2].cx = 0;
    assert(ComputeClockLayout(1, 1, 4, lines, &available, &available) == 2);
    assert(available.cx == 50 && available.cy == 24);
    return 0;
}
""")

run("Timedate Internet server name validation", "dll/cpl/timedate/internettime.c",
    "static BOOL ValidServerName", "static BOOL ReadDialog", r"""
#include <assert.h>
#include <wchar.h>
typedef wchar_t WCHAR;
typedef const WCHAR *LPCWSTR;
typedef unsigned UINT;
typedef int BOOL;
#define FALSE 0
""", r"""
int main(void)
{
    WCHAR host[256];
    unsigned i;
    assert(ValidServerName(L"time.example.org"));
    assert(ValidServerName(L"pool.ntp.org."));
    assert(ValidServerName(L"192.0.2.1"));
    assert(ValidServerName(L"ntp-1"));
    assert(!ValidServerName(L""));
    assert(!ValidServerName(L"."));
    assert(!ValidServerName(L"foo..bar"));
    assert(!ValidServerName(L"-foo"));
    assert(!ValidServerName(L"foo-.bar"));
    assert(!ValidServerName(L"http://time.example.org"));
    assert(!ValidServerName(L"foo bar"));
    for (i = 0; i < 64; ++i) host[i] = L'a';
    host[64] = 0;
    assert(!ValidServerName(host));
    host[63] = 0;
    assert(ValidServerName(host));
    for (i = 0; i < 255; ++i) host[i] = i % 64 == 63 ? L'.' : L'a';
    host[255] = 0;
    assert(!ValidServerName(host));
    host[253] = L'.'; host[254] = 0;
    assert(ValidServerName(host));
    return 0;
}
""")

run("Timedate year-specific standard time rules", "dll/cpl/timedate/timezone.c",
    "static BOOL TdZoneInfoForYear", "BOOL TdZoneUtcTime", r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int BOOL;
typedef uint16_t WORD;
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef struct { WORD wYear, wMonth, wDay, wHour; } SYSTEMTIME;
typedef struct { LONG Bias, StandardBias, DaylightBias; SYSTEMTIME StandardDate, DaylightDate; } TIME_ZONE_INFORMATION;
typedef struct { struct { LONG Bias, StandardBias, DaylightBias; SYSTEMTIME StandardDate, DaylightDate; BOOL DynamicDaylightTimeDisabled; } Info; } TD_ZONE;
#define MAXLONG INT32_MAX
#define FALSE 0
#define TRUE 1
#define ZeroMemory(p,n) memset(p,0,n)
static LONG last_bias;
static void TdZoneRuleForYear(const TD_ZONE *zone, WORD year, TIME_ZONE_INFORMATION *info)
{
    (void)zone;
    if (year == 2026) info->Bias = -60;
}
static BOOL SystemTimeToTzSpecificLocalTime(const TIME_ZONE_INFORMATION *info, const SYSTEMTIME *utc, SYSTEMTIME *local)
{
    last_bias = info->Bias;
    *local = *utc;
    local->wYear = 2027;
    return TRUE;
}
""", r"""
int main(void)
{
    TD_ZONE zone = {0};
    TIME_ZONE_INFORMATION rule;
    SYSTEMTIME utc = {2026, 12, 31, 23}, local;
    zone.Info.Bias = -120;
    zone.Info.StandardBias = 30;
    zone.Info.DaylightBias = -60;
    zone.Info.DaylightDate.wMonth = 3;
    zone.Info.StandardDate.wMonth = 11;
    assert(TdZoneLocalTime(&zone, &utc, &local) && last_bias == -120);
    zone.Info.DynamicDaylightTimeDisabled = 1;
    assert(TdZoneInfoForYear(&zone, 2026, &rule) && rule.Bias == -30);
    assert(!rule.StandardDate.wMonth && !rule.DaylightDate.wMonth);
    assert(!rule.StandardBias && !rule.DaylightBias);
    assert(TdZoneLocalTime(&zone, &utc, &local) && last_bias == -90);
    zone.Info.Bias = INT32_MAX;
    assert(!TdZoneInfoForYear(&zone, 2027, &rule));
    zone.Info.Bias = INT32_MIN;
    zone.Info.StandardBias = -1;
    assert(!TdZoneInfoForYear(&zone, 2027, &rule));
    return 0;
}
""")

run("SC enumeration buffer ownership", "base/applications/sc/query.c",
    "static\nBOOL\nEnumServices(", "static\nBOOL\nParseQueryArguments", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
typedef int BOOL;
typedef uint32_t DWORD, *PDWORD;
typedef void *SC_HANDLE;
typedef const char *LPCTSTR;
typedef unsigned char *LPBYTE;
typedef struct { void *name; DWORD status; } ENUM_SERVICE_STATUS_PROCESS;
#define TRUE 1
#define FALSE 0
#define MAXDWORD UINT32_MAX
#define ERROR_SUCCESS 0
#define ERROR_MORE_DATA 234
#define ERROR_INVALID_DATA 13
#define ERROR_NOT_ENOUGH_MEMORY 8
#define SC_MANAGER_ENUMERATE_SERVICE 4
#define SC_ENUM_PROCESS_INFO 0
#define _T(s) s
#define _tprintf(...) ((void)0)
static DWORD error, calls, frees, closes, reports, mode;
static DWORD GetLastError(void) { return error; }
static void SetLastError(DWORD e) { error=e; }
static SC_HANDLE OpenSCManager(void *machine, void *db, DWORD access)
{ assert(!machine && !db && access==SC_MANAGER_ENUMERATE_SERVICE); return (void*)1; }
static void CloseServiceHandle(SC_HANDLE h) { assert(h==(void*)1); ++closes; }
static void ReportLastError(void) { ++reports; }
#define HeapAlloc(heap,flags,n) malloc(n)
#define HeapFree(heap,flags,p) (free(p),++frees)
static BOOL EnumServicesStatusEx(SC_HANDLE h, DWORD level, DWORD type, DWORD state,
    LPBYTE buffer, DWORD size, PDWORD required, PDWORD count, PDWORD resume, LPCTSTR group)
{
    assert(h==(void*)1 && level==0 && type==1 && state==1 && *resume==7 && !group);
    ++calls;
    *resume=9; *count=0; *required=sizeof(ENUM_SERVICE_STATUS_PROCESS);
    if (mode==2) { error=5; return FALSE; }
    if (mode==3) return TRUE;
    if (!size) { assert(!buffer); error=ERROR_MORE_DATA; return FALSE; }
    assert(buffer);
    *count=1;
    if (mode==1) { error=ERROR_MORE_DATA; return FALSE; }
    return TRUE;
}
""", r"""
int main(void)
{
    ENUM_SERVICE_STATUS_PROCESS *result;
    DWORD count;
    assert(EnumServices(&result,1,1,0,7,NULL,&count) && count==1 && result && calls==2);
    free(result);
    mode=1;
    assert(EnumServices(&result,1,1,sizeof(*result),7,NULL,&count) && count==1 && result);
    free(result);
    mode=2;
    assert(!EnumServices(&result,1,1,sizeof(*result),7,NULL,&count) && !result && !count && frees==1);
    mode=3;
    assert(EnumServices(&result,1,1,0,7,NULL,&count) && !result && !count);
    assert(closes==4 && reports==1);
    return 0;
}
""")

run("CM backing-file index and I/O result validation", "ntoskrnl/config/cmwraprs.c",
    "BOOLEAN\nNTAPI\nCmpFileRead(", "BOOLEAN\nNTAPI\nCmpFileSetSize(", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t ULONG, *PULONG;
typedef int NTSTATUS, BOOLEAN;
typedef size_t SIZE_T;
typedef void *PVOID, *HANDLE;
typedef struct { HANDLE FileHandles[4]; } CMHIVE,*PCMHIVE,*PHHIVE;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
typedef struct { size_t Information; } IO_STATUS_BLOCK;
#define NTAPI
#define IN
#define OUT
#define TRUE 1
#define FALSE 0
#define HFILE_TYPE_MAX 4
#define MAXULONG UINT32_MAX
#define STATUS_PENDING 0x103
#define NT_SUCCESS(x) ((x)>=0)
#define ASSERT(...) ((void)0)
#define DPRINT1(...) ((void)0)
static unsigned calls, CmpNoWrite;
static NTSTATUS io_status;
static size_t transferred;
static NTSTATUS ZwReadFile(HANDLE h,PVOID event,PVOID apc,PVOID context,IO_STATUS_BLOCK *ios,
                           PVOID buffer,ULONG len,LARGE_INTEGER *off,PVOID key)
{
    (void)event;(void)apc;(void)context;(void)buffer;(void)len;(void)key;
    assert(h==(void*)1 && off->QuadPart==512); ++calls;
    if (io_status!=STATUS_PENDING) ios->Information=transferred;
    return io_status;
}
#define ZwWriteFile ZwReadFile
""", r"""
int main(void)
{
    CMHIVE hive={{(void*)1}};
    ULONG offset=512, data=42;
    assert(!CmpFileRead(NULL,0,&offset,&data,4));
    assert(!CmpFileRead(&hive,4,&offset,&data,4));
    assert(!CmpFileRead(&hive,0,NULL,&data,4));
    assert(!CmpFileWrite(&hive,0,&offset,NULL,4));
    assert(!calls);
    transferred=4;
    assert(CmpFileRead(&hive,0,&offset,&data,4));
    assert(CmpFileWrite(&hive,0,&offset,&data,4));
    transferred=2;
    assert(!CmpFileRead(&hive,0,&offset,&data,4));
    io_status=STATUS_PENDING;
    assert(!CmpFileRead(&hive,0,&offset,&data,4));
    assert(!CmpFileWrite(&hive,0,&offset,&data,4));
    return 0;
}
""")

# Test the actual NDK naming macros with both DDK include guards. Native
# builds need the renamed pointer while WOW64 must expose both explicit widths.
peb = (ROOT / "sdk/include/ndk/peb_teb.h").read_text()
peb_macros = peb[peb.index("#define PASTE2"):peb.index("typedef struct STRUCT(_PEB)")]
with tempfile.TemporaryDirectory() as temp:
    file = Path(temp) / "peb.c"
    for guard in ("_NTDDK_INCLUDED_", "_NTIFS_"):
        for width, alias in (("", "PPEB_RENAMED"), ("EXPLICIT_32BIT", "PPEB32"),
                             ("EXPLICIT_64BIT", "PPEB64")):
            file.write_text(
                peb_macros + "\ntypedef struct STRUCT(_PEB) { int member; } "
                "STRUCT(PEB), *STRUCT(PPEB);\n#undef PPEB\n"
                + alias + " pointer;\n")
            subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                           ["-std=c11", "-Werror", "-fsyntax-only", "-D" + guard,
                            "-D_WIN64"] + (["-D" + width] if width else []) +
                           [str(file)], check=True)
print("WOW64 explicit PEB aliases under native DDK: passed")

run("Timedate bounded unterminated registry strings", "dll/cpl/timedate/timedate.c",
    "BOOL TdReadString(", "BOOL TdEnablePrivilege(", r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t DWORD;
typedef int BOOL, LONG;
typedef void *HKEY;
typedef wchar_t WCHAR, *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef unsigned char BYTE;
#define TRUE 1
#define FALSE 0
#define MAXDWORD UINT32_MAX
#define ERROR_SUCCESS 0
#define REG_SZ 1
static DWORD length, kind = REG_SZ;
static WCHAR text[] = L"ABC";
static LONG RegQueryValueExW(HKEY key, LPCWSTR name, void *reserved,
    DWORD *type, BYTE *buffer, DWORD *size)
{
    (void)key; (void)name; (void)reserved;
    *type = kind;
    if (length > *size) return 234;
    memcpy(buffer, text, length);
    *size = length;
    return ERROR_SUCCESS;
}
""", r"""
int main(void)
{
    WCHAR output[5] = {0, 0, 0, 0, 99};
    length = 3 * sizeof(WCHAR);
    assert(TdReadString(NULL, L"Test", output, 4));
    assert(output[2] == L'C' && output[3] == 0 && output[4] == 99);
    assert(!TdReadString(NULL, L"Test", output, 3));
    assert(output[0] == 0 && output[4] == 99);
    length = sizeof(text);
    assert(TdReadString(NULL, L"Test", output, 4));
    length = 1;
    assert(!TdReadString(NULL, L"Test", output, 4));
    kind = 2;
    length = sizeof(text);
    assert(!TdReadString(NULL, L"Test", output, 4));
    return 0;
}
""")

run("ADVAPI32 RegGetValueW expansion byte/character bounds",
    "dll/win32/advapi32/reg/reg.c", "LSTATUS WINAPI\nRegGetValueW(",
    "\n\n/******************************************************************************", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t DWORD, *LPDWORD;
typedef int32_t LONG, LSTATUS;
typedef wchar_t WCHAR;
typedef const WCHAR *LPCWSTR;
typedef void *HKEY, *PVOID;
#define WINAPI
#define TRACE(...) ((void)0)
#define REG_NONE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_BINARY 3
#define ERROR_SUCCESS 0
#define ERROR_INVALID_PARAMETER 87
#define ERROR_INVALID_DATA 13
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_MORE_DATA 234
#define MAXDWORD UINT32_MAX
#define RRF_RT_REG_EXPAND_SZ 4
#define RRF_RT_ANY 0xffff
#define RRF_NOEXPAND 0x10000000
#define RRF_ZEROONFAILURE 0x20000000
#define KEY_QUERY_VALUE 1
#define HEAP_ZERO_MEMORY 8
#define CopyMemory memcpy
#define ZeroMemory(p,n) memset(p,0,n)
static unsigned calls, change_type;
static void *GetProcessHeap(void) { return NULL; }
static void HeapFree(void *heap, unsigned flags, void *p)
{ (void)heap; (void)flags; free(p); }
static void *HeapAlloc(void *heap, unsigned flags, size_t n)
{ (void)heap; assert(flags == HEAP_ZERO_MEMORY); return calloc(1,n); }
static LONG RegOpenKeyExW(HKEY key,LPCWSTR sub,DWORD flags,DWORD access,HKEY *out)
{ (void)sub; (void)flags; (void)access; *out=key; return ERROR_SUCCESS; }
static void RegCloseKey(HKEY key) { (void)key; }
static void RegpApplyRestrictions(DWORD flags,DWORD type,DWORD size,LONG *ret)
{ (void)flags; (void)type; (void)size; (void)ret; }
static DWORD GetLastError(void) { return ERROR_INVALID_DATA; }
static LONG RegQueryValueExW(HKEY key,LPCWSTR name,void *reserved,DWORD *type,
                            void *data,DWORD *size)
{
    const WCHAR raw[] = {L'%', L'X', L'%'};
    DWORD bytes = sizeof(raw);
    (void)key; (void)name; (void)reserved;
    ++calls;
    if(change_type && calls > 1)
    {
        *type = REG_BINARY;
        if(data && *size >= 2) memcpy(data, "AB", 2);
        *size = 2;
        return ERROR_SUCCESS;
    }
    *type = REG_EXPAND_SZ;
    if(data && *size < bytes) { *size = bytes; return ERROR_MORE_DATA; }
    if(data) memcpy(data,raw,bytes);
    *size=bytes;
    return ERROR_SUCCESS;
}
static DWORD ExpandEnvironmentStringsW(const WCHAR *src, WCHAR *out, DWORD chars)
{
    const WCHAR expanded[] = L"result";
    assert(src[0] == L'%' && src[1] == L'X' && src[2] == L'%' && src[3] == 0);
    if(chars >= sizeof(expanded)/sizeof(WCHAR))
    {
        assert(out);
        memcpy(out, expanded, sizeof(expanded));
    }
    return sizeof(expanded)/sizeof(WCHAR);
}
""", r"""
int main(void)
{
    DWORD size = 0, type;
    WCHAR output[8] = {0,0,0,0,0,0,0,99};
    assert(RegGetValueW(NULL,NULL,L"Test",0,&type,NULL,&size)==ERROR_SUCCESS);
    assert(size==7*sizeof(WCHAR) && type==REG_SZ);
    size=3*sizeof(WCHAR);
    assert(RegGetValueW(NULL,NULL,L"Test",0,&type,output,&size)==ERROR_MORE_DATA);
    assert(size==7*sizeof(WCHAR) && output[7]==99);
    size=7*sizeof(WCHAR);
    assert(RegGetValueW(NULL,NULL,L"Test",0,&type,output,&size)==ERROR_SUCCESS);
    assert(output[6]==0 && output[7]==99);
    calls=0; change_type=1;
    unsigned char binary[4]={0,0,99,99};
    size=sizeof(binary);
    assert(RegGetValueW(NULL,NULL,L"Test",0,&type,binary,&size)==ERROR_SUCCESS);
    assert(type==REG_BINARY && size==2 && binary[0]=='A' && binary[1]=='B');
    assert(binary[2]==99 && binary[3]==99);
    return 0;
}
""")

run("NTFS 64-bit sector addressing", "drivers/filesystems/ntfs/blockdev.c",
    "NTSTATUS\nNtfsReadSectors(", "NTSTATUS\nNtfsDeviceIoControl(", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef unsigned char *PUCHAR;
typedef void *PDEVICE_OBJECT;
typedef int BOOLEAN, NTSTATUS;
#define IN
#define OUT
#define MAXULONG UINT32_MAX
#define MAXLONGLONG INT64_MAX
#define STATUS_INVALID_PARAMETER (-1)
static unsigned calls;
static LONGLONG offset;
static ULONG bytes;
static NTSTATUS NtfsReadDisk(PDEVICE_OBJECT dev,LONGLONG pos,ULONG size,
                            ULONG sector,PUCHAR data,BOOLEAN override)
{
    (void)dev; (void)sector; (void)data; (void)override;
    ++calls; offset=pos; bytes=size; return 0;
}
""", r"""
int main(void)
{
    assert(NtfsReadSectors(NULL,UINT64_C(0x100000001),2,512,NULL,0)==0);
    assert(offset==INT64_C(0x20000000200) && bytes==1024 && calls==1);
    assert(NtfsReadSectors(NULL,UINT64_MAX,1,512,NULL,0)==STATUS_INVALID_PARAMETER);
    assert(NtfsReadSectors(NULL,0,UINT32_MAX,4096,NULL,0)==STATUS_INVALID_PARAMETER);
    assert(NtfsReadSectors(NULL,0,1,0,NULL,0)==STATUS_INVALID_PARAMETER);
    assert(NtfsReadSectors(NULL,INT64_MAX/4096,2,4096,NULL,0)==STATUS_INVALID_PARAMETER);
    assert(calls==1);
    return 0;
}
""")

run("Ext2/3/4 superblock arithmetic", "drivers/filesystems/ext2/src/memory.c",
    "static BOOLEAN\nExt2ValidateSuperGeometry(", "NTSTATUS\nExt2InitializeVcb(", r"""
#include <assert.h>
#include <stdint.h>
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int BOOLEAN;
typedef struct {
    ULONG s_magic,s_log_block_size,s_blocks_per_group,s_inodes_per_group;
    ULONG s_first_data_block,s_rev_level,s_inode_size,s_inodes_count;
    ULONGLONG blocks;
} *PEXT2_SUPER_BLOCK, SB;
#define TRUE 1
#define FALSE 0
#define EXT2_SUPER_MAGIC 0xef53
#define EXT2_MIN_BLOCK_SIZE 1024u
#define EXT2_MAX_USER_BLKSIZE 65536u
#define EXT3_GOOD_OLD_REV 0
#define EXT2_GOOD_OLD_INODE_SIZE 128u
#define MAXULONG UINT32_MAX
#define MAXLONGLONG INT64_MAX
#define is_power_of_2(x) ((x)!=0 && (((x)&((x)-1))==0))
static ULONGLONG ext3_blocks_count(SB *sb) { return sb->blocks; }
""", r"""
int main(void)
{
    SB sb={0xef53,2,32768,8192,0,1,256,16384,65536};
    ULONG block=0,inode=0,groups=0;
    assert(Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    assert(block==4096 && inode==256 && groups==2);
    sb.s_log_block_size=32;
    assert(!Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    sb.s_log_block_size=2; sb.s_blocks_per_group=0;
    assert(!Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    sb.s_blocks_per_group=32768; sb.s_inode_size=1;
    assert(!Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    sb.s_inode_size=256; sb.blocks=UINT64_C(0x100008000);
    assert(Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    assert(groups==131073);
    sb.blocks=UINT64_MAX;
    assert(!Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    sb.blocks=65536; sb.s_log_block_size=0; sb.s_rev_level=0;
    sb.s_blocks_per_group=8192; sb.s_inodes_per_group=2048;
    sb.s_first_data_block=1; sb.s_inode_size=0;
    assert(Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    assert(block==1024 && inode==128 && groups==8);
    sb.s_first_data_block=0;
    assert(!Ext2ValidateSuperGeometry(&sb,&block,&inode,&groups));
    return 0;
}
""")

run("Btrfs superblock geometry and mirror location", "drivers/filesystems/btrfs/btrfs.c",
    "bool btrfs_superblock_geometry_valid(", "static NTSTATUS read_superblock(", r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
typedef struct { char bytes[17]; } KEY;
typedef struct { char bytes[48]; } CHUNK_ITEM;
typedef struct { char bytes[32]; } CHUNK_ITEM_STRIPE;
typedef struct {
    uint64_t magic,sb_phys_addr,num_devices,total_bytes,bytes_used;
    uint32_t sector_size,node_size,n;
    unsigned char sys_chunk_array[2048];
} superblock;
#define BTRFS_MAGIC UINT64_C(0x4d5f53665248425f)
""", r"""
int main(void)
{
    superblock sb={BTRFS_MAGIC,65536,1,UINT64_C(1)<<30,4096,4096,16384,97,{0}};
    assert(btrfs_superblock_geometry_valid(&sb,65536));
    assert(!btrfs_superblock_geometry_valid(&sb,UINT64_C(64)<<20));
    sb.n=2049;
    assert(!btrfs_superblock_geometry_valid(&sb,65536));
    sb.n=96;
    assert(!btrfs_superblock_geometry_valid(&sb,65536));
    sb.n=97; sb.node_size=12288;
    assert(!btrfs_superblock_geometry_valid(&sb,65536));
    sb.node_size=16384; sb.num_devices=0;
    assert(!btrfs_superblock_geometry_valid(&sb,65536));
    sb.num_devices=1; sb.bytes_used=sb.total_bytes+1;
    assert(!btrfs_superblock_geometry_valid(&sb,65536));
    return 0;
}
""")

run("Btrfs bootstrap chunk array bounds", "drivers/filesystems/btrfs/btrfs.c",
    "static NTSTATUS load_sys_chunks(", "_Ret_maybenull_", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef int NTSTATUS;
#pragma pack(push,1)
typedef struct { uint64_t obj_id; uint8_t obj_type; uint64_t offset; } KEY;
typedef struct { unsigned char prefix[44]; USHORT num_stripes,sub_stripes; } CHUNK_ITEM;
typedef struct { unsigned char bytes[32]; } CHUNK_ITEM_STRIPE;
#pragma pack(pop)
typedef struct { KEY key; void *data; USHORT size; unsigned list_entry; } sys_chunk;
typedef struct {
    struct { ULONG n; unsigned char sys_chunk_array[2048]; } superblock;
    unsigned sys_chunks;
} device_extension;
#define _In_
#define TYPE_CHUNK_ITEM 0xe4
#define STATUS_DISK_CORRUPT_ERROR (-1)
#define STATUS_INSUFFICIENT_RESOURCES (-2)
#define STATUS_INTERNAL_ERROR (-3)
#define STATUS_SUCCESS 0
#define PagedPool 0
#define ALLOC_TAG 0
#define TRACE(...) ((void)0)
#define ERR(...) ((void)0)
#define RtlCopyMemory memcpy
static void *ExAllocatePoolWithTag(int pool,size_t size,int tag)
{ (void)pool;(void)tag;return malloc(size); }
static void ExFreePool(void *ptr) { free(ptr); }
static void InsertTailList(unsigned *count,unsigned *entry)
{
    sys_chunk *chunk=(sys_chunk *)((char *)entry-offsetof(sys_chunk,list_entry));
    assert(chunk->size==sizeof(CHUNK_ITEM)+sizeof(CHUNK_ITEM_STRIPE));
    ++*count;free(chunk->data);free(chunk);
}
""", r"""
int main(void)
{
    device_extension v={0};
    KEY key={0,TYPE_CHUNK_ITEM,0};
    CHUNK_ITEM chunk={{0},1,1};
    unsigned char *data=v.superblock.sys_chunk_array;
    memcpy(data,&key,sizeof(key));
    memcpy(data+sizeof(key),&chunk,sizeof(chunk));
    v.superblock.n=sizeof(key)+sizeof(chunk)+sizeof(CHUNK_ITEM_STRIPE);
    assert(load_sys_chunks(&v)==STATUS_SUCCESS && v.sys_chunks==1);
    v.superblock.n--;
    assert(load_sys_chunks(&v)==STATUS_DISK_CORRUPT_ERROR && v.sys_chunks==1);
    v.superblock.n++;
    chunk.num_stripes=UINT16_MAX;
    memcpy(data+sizeof(key),&chunk,sizeof(chunk));
    assert(load_sys_chunks(&v)==STATUS_DISK_CORRUPT_ERROR && v.sys_chunks==1);
    chunk.num_stripes=0;
    memcpy(data+sizeof(key),&chunk,sizeof(chunk));
    assert(load_sys_chunks(&v)==STATUS_DISK_CORRUPT_ERROR && v.sys_chunks==1);
    v.superblock.n=sizeof(v.superblock.sys_chunk_array)+1;
    assert(load_sys_chunks(&v)==STATUS_DISK_CORRUPT_ERROR);
    v.superblock.n=sizeof(key);
    assert(load_sys_chunks(&v)==STATUS_DISK_CORRUPT_ERROR);
    return 0;
}
""")

ntfs_mount = (ROOT / "drivers/filesystems/ntfs/fsctl.c").read_text()
bootstrap = ntfs_mount.split("Status = NtfsReadSectors(DeviceObject,", 2)[-1]
assert bootstrap.index("FixupUpdateSequenceArray(DeviceExt, &DeviceExt->MasterFileTable->Ntfs)") < bootstrap.index("Status = FindAttribute(DeviceExt,")
print("NTFS bootstrap validates FILE fixups before attribute traversal: passed")

run("Executive dynamic time-zone transitions", "ntoskrnl/ex/time.c",
    "static BOOLEAN\nExpValidZoneDate", "static VOID\nExpPublishTimeZone", r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int BOOLEAN, NTSTATUS;
typedef int32_t LONG;
typedef uint32_t ULONG, *PULONG;
typedef int64_t LONGLONG;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef struct { short Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday; } TIME_FIELDS, *PTIME_FIELDS;
typedef struct { LONG Bias, StandardBias, DaylightBias; TIME_FIELDS StandardDate, DaylightDate; }
    RTL_TIME_ZONE_INFORMATION, *PRTL_TIME_ZONE_INFORMATION;
typedef RTL_TIME_ZONE_INFORMATION RTL_DYNAMIC_TIME_ZONE_INFORMATION, *PRTL_DYNAMIC_TIME_ZONE_INFORMATION;
#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER -1
#define NT_SUCCESS(x) ((x) >= 0)
#define TICKSPERMINUTE 600000000LL
#define TIME_ZONE_ID_UNKNOWN 0
#define TIME_ZONE_ID_STANDARD 1
#define TIME_ZONE_ID_DAYLIGHT 2
#define DAY (1440 * TICKSPERMINUTE)
static ULONG queriedYear;
static NTSTATUS RtlpQueryDynamicTimeZoneYear(PRTL_DYNAMIC_TIME_ZONE_INFORMATION d, ULONG year, PRTL_TIME_ZONE_INFORMATION r)
{ *r = *d; queriedYear = year; return 0; }
static void RtlTimeToTimeFields(PLARGE_INTEGER t, PTIME_FIELDS f)
{ memset(f, 0, sizeof(*f)); f->Year = 2027 + t->QuadPart / (365 * DAY); }
static BOOLEAN RtlTimeFieldsToTime(PTIME_FIELDS f, PLARGE_INTEGER t)
{ t->QuadPart = (f->Month * 30 + f->Day) * DAY + f->Hour * 60 * TICKSPERMINUTE; return TRUE; }
static BOOLEAN RtlCutoverTimeToSystemTime(PTIME_FIELDS f, PLARGE_INTEGER t, PLARGE_INTEGER now, BOOLEAN current)
{ (void)now; (void)current; return RtlTimeFieldsToTime(f, t); }
""", r"""
int main(void)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION d = {300, 0, -60, {0,11,1,2,0,0,0,0}, {0,3,2,2,0,0,0,0}};
    RTL_TIME_ZONE_INFORMATION rule;
    LARGE_INTEGER utc, bias, transition;
    ULONG id;
    RtlTimeFieldsToTime(&d.DaylightDate, &transition);
    utc.QuadPart = transition.QuadPart + 300 * TICKSPERMINUTE - 1;
    assert(!ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias));
    assert(id == TIME_ZONE_ID_STANDARD && bias.QuadPart == 300 * TICKSPERMINUTE);
    ++utc.QuadPart;
    assert(!ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias));
    assert(id == TIME_ZONE_ID_DAYLIGHT && bias.QuadPart == 240 * TICKSPERMINUTE);
    RtlTimeFieldsToTime(&d.StandardDate, &transition);
    utc.QuadPart = transition.QuadPart + 240 * TICKSPERMINUTE;
    assert(!ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias));
    assert(id == TIME_ZONE_ID_STANDARD && queriedYear == 2027);
    d.StandardDate.Month = 3; d.DaylightDate.Month = 10;
    utc.QuadPart = 20 * DAY;
    assert(!ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias));
    assert(id == TIME_ZONE_ID_DAYLIGHT);
    d.DaylightDate.Weekday = 7;
    assert(ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias) == STATUS_INVALID_PARAMETER);
    d.DaylightDate.Month = d.StandardDate.Month = 0;
    assert(!ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias));
    assert(id == TIME_ZONE_ID_UNKNOWN && bias.QuadPart == 300 * TICKSPERMINUTE);
    d.Bias = 2000;
    assert(ExpResolveTimeZone(&d, &utc, TRUE, &rule, &id, &bias) == STATUS_INVALID_PARAMETER);
    return 0;
}
""")

run("Fusion bounded compressed metadata blobs", "dll/win32/fusion/assembly.c",
    "static BYTE *GetData", "static VOID *assembly_data_offset", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint8_t BYTE;
typedef uint32_t DWORD, ULONG;
static int fusion_range(DWORD size, DWORD offset, DWORD length)
{ return offset <= size && length <= size - offset; }
""", r"""
int main(void)
{
    BYTE one[] = {3, 1, 2, 3}, two[] = {0x80, 1, 7};
    BYTE four[] = {0xc0, 0, 0, 1, 8}, invalid[] = {0xe0, 0, 0, 0};
    ULONG length = 123;
    assert(GetData(one, sizeof(one), &length) == one + 1 && length == 3);
    assert(!GetData(one, sizeof(one)-1, &length) && !length);
    assert(!GetData(two, 1, &length));
    assert(GetData(two, sizeof(two), &length) == two+2 && length == 1);
    assert(GetData(four, sizeof(four), &length) == four+4 && length == 1);
    assert(!GetData(four, 3, &length));
    assert(!GetData(invalid, sizeof(invalid), &length));
    assert(!GetData(NULL, 0, &length));
    return 0;
}
""")

run("USB composite descriptor bounds", "drivers/usb/usbccgp/descriptor.c",
    "static BOOLEAN\nUSBCCGP_ValidateDescriptor", "NTSTATUS\nNTAPI\nUSBCCGP_GetDescriptor", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UCHAR, BOOLEAN, *PUCHAR;
typedef uint32_t ULONG;
#define TRUE 1
#define FALSE 0
#define USB_DEVICE_DESCRIPTOR_TYPE 1
#define USB_CONFIGURATION_DESCRIPTOR_TYPE 2
#define USB_STRING_DESCRIPTOR_TYPE 3
#define USB_INTERFACE_DESCRIPTOR_TYPE 4
#define USB_ENDPOINT_DESCRIPTOR_TYPE 5
#pragma pack(push,1)
typedef struct { UCHAR bLength,bDescriptorType; } USB_COMMON_DESCRIPTOR;
typedef struct { UCHAR bLength,bDescriptorType; uint16_t wTotalLength; UCHAR rest[5]; }
    USB_CONFIGURATION_DESCRIPTOR, *PUSB_CONFIGURATION_DESCRIPTOR;
typedef struct { UCHAR bytes[18]; } USB_DEVICE_DESCRIPTOR;
typedef struct { UCHAR bytes[9]; } USB_INTERFACE_DESCRIPTOR;
typedef struct { UCHAR bytes[7]; } USB_ENDPOINT_DESCRIPTOR;
#pragma pack(pop)
""", r"""
int main(void)
{
    UCHAR full[] = {9,2,25,0,1,1,0,0x80,50, 9,4,0,0,1,0,0,0,0, 7,5,0x81,2,64,0,0};
    UCHAR str[] = {4,3,'A',0};
    assert(USBCCGP_ValidateDescriptor(full, 9, 9, 2));
    assert(USBCCGP_ValidateDescriptor(full, sizeof(full), sizeof(full), 2));
    assert(!USBCCGP_ValidateDescriptor(full, sizeof(full)-1, sizeof(full), 2));
    full[9]=0; assert(!USBCCGP_ValidateDescriptor(full, sizeof(full), sizeof(full), 2));
    full[9]=9; full[18]=6; assert(!USBCCGP_ValidateDescriptor(full, sizeof(full), sizeof(full), 2));
    assert(USBCCGP_ValidateDescriptor(str, 4, 4, 3));
    str[0]=5; assert(!USBCCGP_ValidateDescriptor(str, 4, 4, 3));
    str[0]=3; assert(!USBCCGP_ValidateDescriptor(str, 4, 4, 3));
    return 0;
}
""")

run("SMSS pending rename pairing and deletion", "base/system/smss/sminit.c",
    "static PWCHAR\nSmpBoundedRegistryString", "NTSTATUS\nNTAPI\nSmpConfigureExcludeKnownDlls", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint16_t WCHAR, *PWCHAR, *PWSTR;
typedef uint32_t ULONG;
typedef uintptr_t ULONG_PTR;
typedef void *PVOID;
typedef int NTSTATUS;
#define MAXUSHORT 65535
#define IN
#define NTAPI
#define REG_MULTI_SZ 7
#define STATUS_SUCCESS 0
#define FALSE 0
#define NT_SUCCESS(s) ((s)>=0)
#define UNREFERENCED_PARAMETER(s) (void)(s)
static int calls, deletes;
static NTSTATUS SmpSaveRegistryValue(PVOID list, PWCHAR source, PWCHAR dest, int flags)
{
    (void)list; (void)flags; assert(*source);
    ++calls; if (!*dest) ++deletes; return 0;
}
""", r"""
int main(void)
{
    WCHAR pairs[] = {'a',0,'b',0,'c',0,0,0};
    WCHAR invalid[] = {'a',0,'b',0,'c','d'};
    WCHAR odd[] = {'a',0,'b',0,'c',0,'d',0,'e',0};
    WCHAR deletion[] = {'x',0,0};
    assert(!SmpConfigureFileRenames(NULL,7,pairs,sizeof(pairs),NULL,NULL));
    assert(calls==2 && deletes==1);
    calls=deletes=0;
    assert(!SmpConfigureFileRenames(NULL,7,invalid,sizeof(invalid),NULL,NULL));
    assert(!SmpConfigureFileRenames(NULL,7,odd,sizeof(odd),NULL,NULL));
    assert(!SmpConfigureFileRenames(NULL,7,pairs,sizeof(pairs)-1,NULL,NULL));
    assert(!calls);
    assert(!SmpConfigureFileRenames(NULL,7,deletion,sizeof(deletion),NULL,NULL));
    assert(calls==1 && deletes==1);
    return 0;
}
""")

run("CMLIB cell allocation and extent checks", "sdk/lib/cmlib/hivecell.c",
    "BOOLEAN CMAPI\nHvIsCellAllocated", "PCELL_DATA CMAPI\nHvpGetCellData", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef int BOOLEAN;
typedef uint32_t ULONG, HCELL_INDEX;
typedef int32_t LONG;
typedef uintptr_t ULONG_PTR;
#define CMAPI
#define IN
#define TRUE 1
#define FALSE 0
#define Stable 0
#define HCELL_NIL 0xffffffffu
#define HCELL_TYPE_MASK 0x80000000u
#define HvGetCellType(c) ((c)>>31)
#define HvGetCellBlock(c) (((c)&~HCELL_TYPE_MASK)>>12)
typedef struct { LONG Size; } HCELL, *PHCELL;
typedef struct { ULONG FileOffset, Size; uint8_t padding[24]; } HBIN, *PHBIN;
typedef struct { ULONG Length; } HBASE_BLOCK;
typedef struct { ULONG_PTR BlockAddress, BinAddress; } MAP;
typedef struct { ULONG Length; MAP *BlockList; } STORAGE;
typedef struct { int Flat; HBASE_BLOCK *BaseBlock; STORAGE Storage[2]; } HIVE, *PHHIVE;
static HCELL cell;
static PHCELL HvpGetCellHeader(PHHIVE hive, HCELL_INDEX index)
{ (void)hive; (void)index; return &cell; }
""", r"""
int main(void)
{
    HBASE_BLOCK base = {4096};
    HBIN bin = {0,4096,{0}};
    MAP map = {1,(ULONG_PTR)&bin};
    HIVE hive = {1,&base,{{1,&map},{0,NULL}}};
    cell.Size = -32;
    assert(HvIsCellAllocated(&hive,32));
    assert(!HvIsCellAllocated(&hive,HCELL_NIL));
    assert(!HvIsCellAllocated(&hive,0x80000020u));
    assert(!HvIsCellAllocated(&hive,4096));
    assert(!HvIsCellAllocated(&hive,35));
    assert(!HvIsCellAllocated(&hive,4088));
    hive.Flat = 0;
    assert(HvIsCellAllocated(&hive,32));
    assert(!HvIsCellAllocated(&hive,16));
    assert(!HvIsCellAllocated(&hive,4088));
    cell.Size = 32; assert(!HvIsCellAllocated(&hive,32));
    cell.Size = INT32_MIN; assert(!HvIsCellAllocated(&hive,32));
    cell.Size = -31; assert(!HvIsCellAllocated(&hive,32));
    cell.Size = -32; map.BlockAddress = 0; assert(!HvIsCellAllocated(&hive,32));
    return 0;
}
""")
