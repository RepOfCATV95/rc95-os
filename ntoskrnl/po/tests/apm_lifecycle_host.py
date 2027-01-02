#!/usr/bin/env python3
# PROJECT:    RC95-OS power manager tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise APM battery restart, PDO retirement and queued sleep.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]

def section(path, start, end=None):
    source = (root / path).read_text()
    source = source[source.index(start):]
    return source[:source.index(end)] if end else source

fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define _In_
#define _Out_
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_REMOVED (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_DEVICE_NOT_CONNECTED (-3)
#define STATUS_NO_SUCH_DEVICE (-4)
#define STATUS_DEVICE_BUSY (-5)
#define STATUS_NOT_SUPPORTED (-6)
#define STATUS_UNSUCCESSFUL (-7)
#define STATUS_PENDING 1
#define NT_SUCCESS(s) ((s) >= 0)
#define BATTERY_TAG_INVALID 0
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlEqualMemory(a,b,n) (memcmp(a,b,n)==0)
typedef int NTSTATUS, BOOLEAN, LONG, KIRQL;
typedef uint32_t ULONG, *PULONG;
typedef void *PVOID;
typedef struct { BOOLEAN Valid, BatteryPresent; ULONG BatteryTag; } NTAPM_POWER_STATUS, *PNTAPM_POWER_STATUS;
typedef void (*CALLBACK)(PVOID);
typedef struct {
    struct { PVOID Context; void (*InterfaceDereference)(PVOID); } Header;
    void (*GetStatus)(PVOID, PNTAPM_POWER_STATUS);
    NTSTATUS (*SetCallback)(PVOID, CALLBACK, PVOID);
} NTAPM_INTERFACE;
typedef struct { NTAPM_INTERFACE Apm; PVOID ClassData; volatile LONG Started, Removing; } APMBATT_DEVICE, *PAPMBATT_DEVICE;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG n, LONG old) {
    LONG v = *p; if (v == old) *p = n; return v;
}
static LONG InterlockedExchange(volatile LONG *p, LONG n) {
    LONG v = *p; *p = n; return v;
}
static NTAPM_POWER_STATUS sample = {TRUE, TRUE, 7};
static unsigned refs, classes, notifications, registrations, unregistrations;
static BOOLEAN fail_callback;
static CALLBACK registered_callback;
static PVOID registered_context;
static void get_status(PVOID context, PNTAPM_POWER_STATUS out) { assert(context); *out = sample; }
static void dereference(PVOID context) { assert(context && refs); --refs; }
static NTSTATUS set_callback(PVOID context, CALLBACK cb, PVOID arg) {
    assert(context);
    if (cb) {
        if (fail_callback) return STATUS_DEVICE_BUSY;
        assert(!registered_callback);
        ++registrations;
    } else {
        assert(registered_callback);
        ++unregistrations;
    }
    registered_callback = cb;
    registered_context = arg;
    return STATUS_SUCCESS;
}
static NTSTATUS ApmBattQueryInterface(PAPMBATT_DEVICE d) {
    ++refs; d->Apm.Header.Context = d; d->Apm.Header.InterfaceDereference = dereference;
    d->Apm.GetStatus = get_status; d->Apm.SetCallback = set_callback;
    return STATUS_SUCCESS;
}
static NTSTATUS ApmBattRegisterClass(PAPMBATT_DEVICE d) {
    ++classes; d->ClassData = d; return STATUS_SUCCESS;
}
static void BatteryClassUnload(PVOID data) { assert(data && classes); --classes; }
static void BatteryClassStatusNotify(PVOID data) { assert(data); ++notifications; }

typedef struct { int CallbackMutex, StatusLock, Removed; NTAPM_POWER_STATUS Status; CALLBACK Callback; PVOID CallbackContext; } NTAPM_PDO, *PNTAPM_PDO;
typedef struct { PVOID DeviceExtension; int Deleted; } DEVICE_OBJECT, *PDEVICE_OBJECT;
#define Executive 0
#define KernelMode 0
static void KeWaitForSingleObject(int *lock, int reason, int mode, int alert, PVOID timeout) {
    (void)reason; (void)mode; (void)alert; (void)timeout; assert(!*lock); *lock = 1;
}
static void KeReleaseMutex(int *lock, int wait) { (void)wait; assert(*lock); *lock=0; }
static void KeAcquireSpinLock(int *lock, KIRQL *irql) { assert(!*lock); *lock=1; *irql=0; }
static void KeReleaseSpinLock(int *lock, KIRQL irql) { (void)irql; assert(*lock); *lock=0; }
static void IoDeleteDevice(PDEVICE_OBJECT device) { device->Deleted = 1; }
static unsigned publications;
static void publish_callback(PVOID context) {
    PNTAPM_PDO p = context; assert(p->CallbackMutex && !p->StatusLock); ++publications;
}
typedef int SYSTEM_POWER_STATE;
typedef struct { SYSTEM_POWER_STATE SystemState; ULONG Generation, RequiredCapability; } POP_LEGACY_SLEEP_REQUEST, *PPOP_LEGACY_SLEEP_REQUEST;
static PDEVICE_OBJECT PopLegacyRequestProvider;
static ULONG PopLegacyProviderGeneration, PopLegacySleepCapabilities;
static int PopLegacyRequestLock, PopShutdownEvent;
static BOOLEAN PopLegacyRequestActive, PopLegacyRequestComplete;
static NTSTATUS PopLegacyRequestStatus;
static int actions, releases;
static BOOLEAN PopIsLegacyApmAllowed(void) { return TRUE; }
static int KeReadStateEvent(int *e) { return *e; }
static NTSTATUS PopPerformLegacySleepRequest(SYSTEM_POWER_STATE state) { assert(state == 2); ++actions; return STATUS_SUCCESS; }
#define ExFreePoolWithTag(p,tag) free(p)
static void PopReleaseLegacyPowerAction(void) { ++releases; }
'''

source = fixture + section("drivers/apm/apmbatt/apmbatt.h", "static __inline NTSTATUS", "/* apmbatt.c */")
source += section("drivers/apm/apmbatt/apmbatt.c", "static\nNTSTATUS\nNTAPI\nApmBattQueryTag", "static\nNTSTATUS\nNTAPI\nApmBattQueryInformation")
source += section("drivers/apm/apmbatt/apmbattexec.c", "static\nVOID\nNTAPI\nApmBattStatusChanged", "static\nNTSTATUS")
source += section("drivers/apm/apmbatt/apmbattexec.c", "NTSTATUS\nApmBattStart(")
source += section("drivers/bus/ntapm/ntapm.c", "static\nVOID\nApmPublishStatus", "/*\n * Probe every")
source += section("drivers/bus/ntapm/ntapmpnp.c", "static\nVOID\nApmDeleteChild(", "static\nVOID\nApmDeleteBatteryChildren")
source += section("ntoskrnl/po/poshtdwn.c", "static\nVOID\nNTAPI\nPopLegacySleepWorker", "NTSTATUS\nNTAPI\nPoQueueLegacySleep")
source += r'''
static void work(ULONG generation, ULONG required) {
    PPOP_LEGACY_SLEEP_REQUEST r = malloc(sizeof(*r));
    assert(r); r->Generation = generation; r->RequiredCapability = required; r->SystemState=2;
    PopLegacyRequestActive=TRUE; PopLegacyRequestComplete=FALSE;
    PopLegacySleepWorker(r);
}
int main(void) {
    APMBATT_DEVICE d = {0};
    ULONG tag = 42;
    NTAPM_POWER_STATUS status;
    NTAPM_PDO p = {0};
    DEVICE_OBJECT device = {&p, 0};
    assert(ApmBattQueryTag(&d, &tag)==STATUS_DEVICE_NOT_READY && tag==0);
    fail_callback=TRUE;
    assert(ApmBattStart(&d)==STATUS_DEVICE_BUSY && !refs && !classes);
    fail_callback=FALSE;
    assert(ApmBattStart(&d)==STATUS_SUCCESS && refs==1 && classes==1 && registrations==1);
    assert(ApmBattStart(&d)==STATUS_SUCCESS && registrations==1);
    assert(ApmBattQueryTag(&d,&tag)==STATUS_SUCCESS && tag==7);
    assert(ApmBattGetStatus(&d,tag,&status)==STATUS_SUCCESS);
    sample.Valid=FALSE;
    assert(ApmBattGetStatus(&d,999,&status)==STATUS_DEVICE_NOT_CONNECTED);
    sample.Valid=TRUE;
    assert(ApmBattGetStatus(&d,999,&status)==STATUS_NO_SUCH_DEVICE);
    ApmBattStop(&d);
    ApmBattStop(&d);
    assert(!registered_callback && unregistrations==1 && notifications==2 && refs==1 && classes==1);
    assert(ApmBattQueryTag(&d,&tag)==STATUS_DEVICE_NOT_READY && tag==0);
    fail_callback=TRUE;
    assert(ApmBattStart(&d)==STATUS_DEVICE_BUSY && refs==1 && classes==1 && !d.Started);
    fail_callback=FALSE;
    assert(ApmBattStart(&d)==STATUS_SUCCESS && registrations==2);
    registered_callback(registered_context);
    assert(notifications==4);
    d.Removing=TRUE;
    assert(ApmBattQueryTag(&d,&tag)==STATUS_DEVICE_REMOVED);
    ApmBattStop(&d);
    assert(ApmBattStart(&d)==STATUS_DEVICE_REMOVED && unregistrations==2);
    BatteryClassUnload(d.ClassData); dereference(d.Apm.Header.Context);

    p.Callback=publish_callback; p.CallbackContext=&p;
    ApmPublishStatus(&p,&sample);
    ApmPublishStatus(&p,&sample);
    assert(publications==1 && p.Status.Valid);
    ApmDeleteChild(&device);
    assert(publications==2 && !p.Status.Valid && device.Deleted && !p.Callback);
    ApmPublishStatus(&p,&sample);
    assert(publications==2 && !p.Status.Valid);

    PopLegacyRequestProvider=&device; PopLegacyProviderGeneration=5; PopLegacySleepCapabilities=1;
    work(5,1);
    assert(actions==1 && releases==1 && PopLegacyRequestComplete && PopLegacyRequestStatus==STATUS_SUCCESS);
    PopLegacySleepCapabilities=0;
    work(5,1);
    assert(actions==1 && releases==2 && PopLegacyRequestStatus==STATUS_NOT_SUPPORTED);
    work(4,1);
    assert(actions==1 && releases==3 && PopLegacyRequestStatus==STATUS_DEVICE_NOT_CONNECTED);
    PopLegacyRequestProvider=NULL;
    work(5,1);
    assert(actions==1 && releases==4 && !PopLegacyRequestActive && !PopLegacyRequestComplete);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    code = Path(tmp) / "apm.c"
    exe = Path(tmp) / "apm"
    code.write_text(source)
    subprocess.run([os.environ.get("CC", "gcc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(code), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("APM lifecycle regressions passed")
