#!/usr/bin/env python3
#
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise user-mode startup and UEFI device-path regressions
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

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
static int fail_event, fail_thread, fail_signal, close_event, close_thread, signals;
static DWORD GetLastError(void) { return 5; }
static HANDLE CreateEventW(void *attr, int manual, int initial, const wchar_t *name)
{
    assert(!attr && manual && !initial &&
           !memcmp(name, L"Global\\LSA_RPC_SERVER_ACTIVE", sizeof(L"Global\\LSA_RPC_SERVER_ACTIVE")));
    return fail_event ? NULL : (HANDLE)1;
}
static DWORD DispatcherThread(void *arg) { (void)arg; return 0; }
static HANDLE CreateThread(void *a, size_t s, DWORD (*start)(void *),
                           void *arg, DWORD flags, DWORD *id)
{
    assert(!a && !s && start == DispatcherThread && !arg && !flags && !id);
    return fail_thread ? NULL : (HANDLE)2;
}
static void CloseHandle(HANDLE h) { if (h == (HANDLE)1) ++close_event; else { assert(h == (HANDLE)2); ++close_thread; } }
static int SetEvent(HANDLE h) { assert(h == (HANDLE)1); ++signals; return !fail_signal; }
""", r"""
int main(void)
{
    fail_event = 1;
    assert(ServiceInit() < 0 && !signals);
    fail_event = 0; fail_thread = 1;
    assert(ServiceInit() < 0 && !signals && close_event == 1);
    fail_thread = 0; fail_signal = 1;
    assert(ServiceInit() < 0 && signals == 1 && close_thread == 1 && close_event == 2);
    fail_signal = 0;
    assert(ServiceInit() == STATUS_SUCCESS && signals == 2 &&
           close_thread == 2 && close_event == 2);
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
    uint64_t segment[8] = {0};
    ZONE_HEADER zone = {0};
    assert(ExExtendZone(&zone,segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.BlockSize = 7;
    assert(ExExtendZone(&zone,segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.BlockSize = 8;
    assert(ExExtendZone(&zone,segment,8) == STATUS_INVALID_PARAMETER);
    assert(!zone.FreeList.Next && !zone.SegmentList.Next);
    zone.TotalSegmentSize = UINT32_MAX - 8;
    assert(ExExtendZone(&zone,segment,sizeof(segment)) == STATUS_INVALID_PARAMETER);
    zone.TotalSegmentSize = 0;
    assert(ExExtendZone(&zone,segment,sizeof(segment)) == STATUS_SUCCESS);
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
