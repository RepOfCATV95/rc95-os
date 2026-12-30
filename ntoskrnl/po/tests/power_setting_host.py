#!/usr/bin/env python3
# PROJECT:    RC95-OS Kernel tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Host regression tests for native PO registration and callbacks.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
source = (root / "ntoskrnl/po/power.c").read_text()
types = source[source.index("typedef enum _POP_POWER_POLICY_REGISTRATION_TYPE"):
               source.index("static KSPIN_LOCK PopPowerPolicyLock;")]
values = source[source.index("typedef struct _POP_SETTING_VALUE"):
                source.index("/* Pending wait/wake requests", source.index("typedef struct _POP_SETTING_VALUE"))]
wake_types = source[source.index("typedef struct _POP_WAIT_WAKE_REQUEST"):
                    source.index("#if defined(_M_IX86)", source.index("typedef struct _POP_WAIT_WAKE_REQUEST"))]
wake_code = source[source.index("/* The mark belongs to the IRP itself"):
                   source.index("/*\n * @unimplemented\n */\nNTSTATUS\nNTAPI\nPoCancelDeviceNotify")]
policy = source[source.index("static POP_SETTING_VALUE *\nPopFindSettingValue"):
                source.index("/*\n * @implemented\n */\nPVOID\nNTAPI\nPoRegisterSystemState")]
device_state_code = source[source.index("POWER_STATE\nNTAPI\nPoSetPowerState"):
                           source.index("/*\n * @unimplemented\n */\nVOID\nNTAPI\nPoSetSystemState")]
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef int BOOLEAN, KIRQL, KSPIN_LOCK, EX_RUNDOWN_REF;
typedef uint32_t ULONG, *PULONG, EXECUTION_STATE;
typedef int32_t LONG, *PLONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef void VOID, *PVOID, *PKTHREAD;
typedef int32_t NTSTATUS;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef const GUID *LPCGUID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { ULONG PowerFlags; } DEVICE_EXTENSION;
typedef struct { ULONG ExtensionFlags; int refs; DEVICE_EXTENSION *DeviceObjectExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef enum {PowerSystemUnspecified,PowerSystemWorking,PowerSystemSleeping1,PowerSystemSleeping2,PowerSystemSleeping3,PowerSystemHibernate,PowerSystemShutdown,PowerSystemMaximum} SYSTEM_POWER_STATE;
typedef enum {PowerDeviceUnspecified,PowerDeviceD0,PowerDeviceD1,PowerDeviceD2,PowerDeviceD3,PowerDeviceMaximum} DEVICE_POWER_STATE;
typedef enum {SystemPowerState,DevicePowerState} POWER_STATE_TYPE;
typedef union {SYSTEM_POWER_STATE SystemState; DEVICE_POWER_STATE DeviceState;} POWER_STATE;
typedef void (*PRC95_PO_DEVICE_POWER_CALLBACK)(PDEVICE_OBJECT,POWER_STATE_TYPE,POWER_STATE,void*);
typedef struct { ULONG type; int refs; int signaled; } KEVENT, *PKEVENT;
typedef struct { BOOLEAN AcOnLine, BatteryPresent; ULONG MaxCapacity, RemainingCapacity; } SYSTEM_BATTERY_STATE, *PSYSTEM_BATTERY_STATE;
typedef NTSTATUS (*PPOWER_SETTING_CALLBACK)(LPCGUID, PVOID, ULONG, PVOID);
typedef int WORK_QUEUE_ITEM, KTIMER, KDPC, *PKDPC;
typedef struct { ULONG Flags; } IRP, *PIRP;
typedef void (*PREQUEST_POWER_COMPLETE)(void);
#define NTAPI
#define _In_
#define _In_opt_
#define _Out_
#define _Inout_
#define _Outptr_opt_
#define TRUE 1
#define FALSE 0
#define DISPATCH_LEVEL 2
#define ASSERT_IRQL_LESS_OR_EQUAL(x) ((void)(x))
#define BooleanFlagOn(f,b) (((f)&(b))!=0)
#define InterlockedOr(p,b) ((void)(*(p)|=(b)))
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_INSUFFICIENT_RESOURCES (-3)
#define STATUS_DELETE_PENDING (-4)
#define STATUS_DEVICE_BUSY (-5)
#define STATUS_NOT_SUPPORTED (-6)
#define NT_SUCCESS(s) ((s)>=0)
#define BATTERY_UNKNOWN_CAPACITY UINT32_MAX
#define MAXULONG UINT32_MAX
#define NonPagedPool 0
#define DOE_DELETE_PENDING 1
#define DelayedWorkQueue 1
#define IO_NO_INCREMENT 0
#define KeClearEvent(e) ((e)->signaled=0)
#define KeSetEvent(e,i,w) ((e)->signaled=1)
#define PAGED_CODE() assert(!held)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define RTL_NUMBER_OF(x) (sizeof(x)/sizeof((x)[0]))
#define CONTAINING_RECORD(ptr,type,field) ((type *)((char *)(ptr)-offsetof(type,field)))
#define min(a,b) ((a)<(b)?(a):(b))
#define RtlZeroMemory(p,n) memset(p,0,n)
#define IoGetDevObjExtension(p) (p)
static LIST_ENTRY PopPowerPolicyList;
static KSPIN_LOCK PopPowerPolicyLock, PopDopeGlobalLock;
static BOOLEAN PopPhase0Initialized, PopPnpNotificationsInitialized;
static struct { int SystemBatteriesPresent; } PopCapabilities;
static int held, queued, allocations, fail_alloc;
static int thread;
static size_t RtlCompareMemory(const void *a,const void *b,size_t n) {return memcmp(a,b,n)?0:n;}
static void KeAcquireSpinLock(KSPIN_LOCK *lock,KIRQL *old) {(void)lock;assert(!held);held=1;*old=0;}
static void KeReleaseSpinLock(KSPIN_LOCK *lock,KIRQL old) {(void)lock;(void)old;assert(held==1);held=0;}
static void KeAcquireSpinLockAtDpcLevel(KSPIN_LOCK *lock){(void)lock;assert(held==1);++held;}
static void KeReleaseSpinLockFromDpcLevel(KSPIN_LOCK *lock){(void)lock;assert(held==2);--held;}
static void InsertTailList(LIST_ENTRY *h,LIST_ENTRY *e){e->Flink=h;e->Blink=h->Blink;h->Blink->Flink=e;h->Blink=e;}
static void RemoveEntryList(LIST_ENTRY *e){e->Blink->Flink=e->Flink;e->Flink->Blink=e->Blink; e->Flink=e->Blink=NULL;}
static void ExQueueWorkItem(WORK_QUEUE_ITEM *w,int q){(void)w;(void)q;assert(held&&!queued);queued=1;}
static void ExInitializeRundownProtection(EX_RUNDOWN_REF *r){*r=0;}
static int ExAcquireRundownProtection(EX_RUNDOWN_REF *r){assert(held);++*r;return TRUE;}
static void ExReleaseRundownProtection(EX_RUNDOWN_REF *r){assert(!held&&*r==1);--*r;}
static void ExWaitForRundownProtectionRelease(EX_RUNDOWN_REF *r){assert(!held&&*r==0);}
static void *ExAllocatePoolWithTag(int pool,size_t n,int tag){(void)pool;(void)tag;if(fail_alloc)return NULL; ++allocations;return calloc(1,n);}
static void ExFreePoolWithTag(void *p,int tag){(void)tag;assert(!held&&allocations>0);--allocations;free(p);}
static void ObReferenceObject(void *p){DEVICE_OBJECT *d=p;++d->refs;}
static void ObDereferenceObject(void *p){DEVICE_OBJECT *d=p;assert(!held&&d->refs>0);--d->refs;}
static PKTHREAD KeGetCurrentThread(void){return &thread;}
static unsigned samples;
static NTSTATUS sample_status;
static NTSTATUS PopRefreshBatteryPresence(void) {return STATUS_SUCCESS;}
static NTSTATUS PopQueryBatteryState(PSYSTEM_BATTERY_STATE state)
{ ++samples; *state=(SYSTEM_BATTERY_STATE){FALSE,TRUE,100,40};return sample_status; }
'''
tests = r'''
static unsigned callbacks, last, device_callbacks, last_device;
static void DeviceCallback(PDEVICE_OBJECT d, POWER_STATE_TYPE type, POWER_STATE state, PVOID context)
{assert(!held&&d==context&&type==DevicePowerState);++device_callbacks;last_device=state.DeviceState;}
static PVOID self;
static DEVICE_OBJECT *delete_in_callback;
static NTSTATUS Callback(LPCGUID guid,PVOID value,ULONG length,PVOID context)
{
    assert(!held && length==sizeof(ULONG));
    assert(!memcmp(guid,context,sizeof(GUID)));
    ++callbacks;last=*(ULONG*)value;
    if(self) assert(PoUnregisterPowerSettingCallback(self)==STATUS_DEVICE_BUSY);
    if(delete_in_callback)
    {
        DEVICE_OBJECT *device=delete_in_callback;
        delete_in_callback=NULL;
        device->ExtensionFlags|=DOE_DELETE_PENDING;
        PopRemovePowerSettingRegistrations(device);
    }
    return STATUS_SUCCESS;
}
static void drain(void){if(queued){queued=0;PopPowerSettingWorker(NULL);}assert(!queued&&!PopPolicyWorkQueued);}
int main(void)
{
    PVOID handle=(PVOID)1, other=NULL;
    (void)PopBatteryPollTimer;
    (void)PopBatteryPollDpc;
    assert(PopSettingValues[1].Guid.Data2==0xb45a && PopSettingValues[1].Guid.Data4[4]==0xb4);
    DEVICE_OBJECT device={0}, self_device={0};
    GUID unknown={0};
    SYSTEM_BATTERY_STATE state={TRUE,TRUE,100,65};
    PopPowerPolicyList.Flink=PopPowerPolicyList.Blink=&PopPowerPolicyList;
    assert(PoRegisterPowerSettingCallback(&device,&unknown,Callback,&unknown,&handle)==STATUS_DEVICE_NOT_READY&&!handle);
    PopPhase0Initialized=TRUE;
    assert(PoRegisterPowerSettingCallback(&device,NULL,Callback,NULL,&handle)==STATUS_INVALID_PARAMETER&&!handle);
    fail_alloc=1;
    assert(PoRegisterPowerSettingCallback(&device,&unknown,Callback,&unknown,&handle)==STATUS_INSUFFICIENT_RESOURCES&&!handle);
    fail_alloc=0;
    assert(PoRegisterPowerSettingCallback(&device,&PopSettingValues[0].Guid,Callback,&PopSettingValues[0].Guid,&handle)==STATUS_SUCCESS);
    assert(handle&&device.refs==1&&callbacks==0);
    drain();assert(callbacks==0);
    PopPublishBatteryState(&state);drain();assert(callbacks==1&&last==0);
    PopPublishBatteryState(&state);drain();assert(callbacks==1);
    self=handle;state.AcOnLine=FALSE;PopPublishBatteryState(&state);drain();self=NULL;
    assert(callbacks==2&&last==1);
    assert(PoUnregisterPowerSettingCallback(handle)==STATUS_SUCCESS&&device.refs==0);
    assert(PoUnregisterPowerSettingCallback(handle)==STATUS_INVALID_PARAMETER);
    assert(PoRegisterPowerSettingCallback(&device,&unknown,Callback,&unknown,NULL)==STATUS_SUCCESS);
    device.ExtensionFlags=DOE_DELETE_PENDING;PopRemovePowerSettingRegistrations(&device);
    assert(device.refs==0);
    assert(PoRegisterPowerSettingCallback(&device,&unknown,Callback,&unknown,&handle)==STATUS_DELETE_PENDING&&!handle);
    assert(PoRegisterPowerSettingCallback(&self_device,&PopSettingValues[1].Guid,Callback,&PopSettingValues[1].Guid,&handle)==STATUS_SUCCESS);
    delete_in_callback=&self_device;drain();
    assert(callbacks==3&&last==65&&self_device.refs==0);
    assert(PoUnregisterPowerSettingCallback(handle)==STATUS_INVALID_PARAMETER);
    assert(PoRegisterPowerSettingCallback(NULL,&PopSettingValues[1].Guid,Callback,&PopSettingValues[1].Guid,&other)==STATUS_SUCCESS);
    drain();assert(callbacks==4&&last==65);
    state.BatteryPresent=FALSE;PopPublishBatteryState(&state);drain();assert(callbacks==4);
    state.BatteryPresent=TRUE;PopPublishBatteryState(&state);drain();assert(callbacks==5&&last==65);
    assert(PoUnregisterPowerSettingCallback(other)==STATUS_SUCCESS);
    PopPnpNotificationsInitialized=TRUE;PopCapabilities.SystemBatteriesPresent=TRUE;
    assert(PoRegisterPowerSettingCallback(NULL,&PopSettingValues[1].Guid,Callback,&PopSettingValues[1].Guid,&other)==STATUS_SUCCESS);
    drain();assert(callbacks==6&&last==40);
    assert(PoUnregisterPowerSettingCallback(other)==STATUS_SUCCESS);
    /* Polling only performs device I/O while a battery consumer exists. */
    PopBatteryPoll(NULL,NULL,NULL,NULL);drain();assert(samples==1);
    assert(PoRegisterPowerSettingCallback(NULL,&PopSettingValues[0].Guid,Callback,&PopSettingValues[0].Guid,&other)==STATUS_SUCCESS);
    drain();assert(samples==2);
    PopBatteryPoll(NULL,NULL,NULL,NULL);drain();assert(samples==3);
    PopPolicyPauseCount=1;
    PopBatteryPoll(NULL,NULL,NULL,NULL);drain();assert(samples==3);
    PopRequestBatteryRefresh();drain();assert(samples==3 && PopPolicySampleRequested);
    PopPolicyPauseCount=0;
    PopRequestBatteryRefresh();drain();assert(samples==4);
    sample_status=STATUS_DEVICE_NOT_READY;
    PopBatteryPoll(NULL,NULL,NULL,NULL);drain();assert(!PopSettingValues[0].Valid&&!PopSettingValues[1].Valid);
    sample_status=STATUS_SUCCESS;
    PopBatteryPoll(NULL,NULL,NULL,NULL);drain();assert(PopSettingValues[0].Valid);
    assert(PoUnregisterPowerSettingCallback(other)==STATUS_SUCCESS);
    /* Real firmware/display producer accepts only allowed values. */
    assert(PoRegisterPowerSettingCallback(NULL,&PopSettingValues[2].Guid,Callback,&PopSettingValues[2].Guid,&other)==STATUS_SUCCESS);
    drain();unsigned before=callbacks;
    assert(Rc95PoReportPowerSetting(&PopSettingValues[2].Guid,2)==STATUS_INVALID_PARAMETER);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[2].Guid,1)==STATUS_SUCCESS);
    drain();assert(callbacks==before+1&&last==1);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[2].Guid,MAXULONG)==STATUS_SUCCESS);
    drain();assert(callbacks==before+1);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[2].Guid,1)==STATUS_SUCCESS);
    drain();assert(callbacks==before+2);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[0].Guid,0)==STATUS_INVALID_PARAMETER);
    assert(PoUnregisterPowerSettingCallback(other)==STATUS_SUCCESS);
    /* Session-safe event subscriptions do not execute a client callback. */
    KEVENT setting_event={0}; ULONG value; ULONGLONG generation;
    assert(Rc95PoRegisterPowerSettingEvent(&unknown,&setting_event,&other)==STATUS_NOT_SUPPORTED&&!other);
    assert(Rc95PoRegisterPowerSettingEvent(&PopSettingValues[3].Guid,&setting_event,&other)==STATUS_SUCCESS);
    assert(setting_event.refs==1&&!setting_event.signaled);
    drain();assert(!setting_event.signaled);
    assert(Rc95PoQueryPowerSetting(&PopSettingValues[3].Guid,&value,&generation)==STATUS_DEVICE_NOT_READY);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[3].Guid,1)==STATUS_SUCCESS);
    drain();assert(setting_event.signaled);
    assert(Rc95PoQueryPowerSetting(&PopSettingValues[3].Guid,&value,&generation)==STATUS_SUCCESS&&value==1&&generation);
    setting_event.signaled=0;
    assert(Rc95PoUnregisterPowerSettingEvent(other)==STATUS_SUCCESS&&!setting_event.refs);
    assert(Rc95PoReportPowerSetting(&PopSettingValues[3].Guid,0)==STATUS_SUCCESS);
    drain();assert(!setting_event.signaled);
    assert(!allocations&&PopPowerPolicyList.Flink==&PopPowerPolicyList);
    /* Typed device subscriptions are fed by PoSetPowerState and are drained
       by device removal or the typed cancel API. */
    DEVICE_EXTENSION ext={0}; DEVICE_OBJECT target={0}; target.DeviceObjectExtension=&ext;
    POWER_STATE power; power.DeviceState=PowerDeviceD0;
    PoSetPowerState(&target,DevicePowerState,power);
    assert(Rc95PoRegisterDevicePowerNotify(&target,DevicePowerState,DeviceCallback,&target,&other)==STATUS_SUCCESS);
    drain();assert(device_callbacks==1&&last_device==PowerDeviceD0&&target.refs==1);
    power.DeviceState=PowerDeviceD3;
    PoSetPowerState(&target,DevicePowerState,power);drain();
    assert(device_callbacks==2&&last_device==PowerDeviceD3);
    PoSetPowerState(&target,DevicePowerState,power);drain();assert(device_callbacks==2);
    assert(PoUnregisterPowerSettingCallback(other)==STATUS_INVALID_PARAMETER);
    assert(Rc95PoCancelDevicePowerNotify(other)==STATUS_SUCCESS&&!target.refs);
    assert(Rc95PoRegisterDevicePowerNotify(&target,DevicePowerState,DeviceCallback,&target,&other)==STATUS_SUCCESS);
    PopRemovePowerSettingRegistrations(&target);drain();
    assert(device_callbacks==2&&!target.refs);
    /* Wake marks belong to the live IRP, with no address-based inheritance. */
    IRP first={0}, second={0}; DEVICE_OBJECT source_device={0}, unrelated={0};
    POP_WAIT_WAKE_REQUEST first_req={0}, second_req={0};
    PopWaitWakeRequests.Flink=PopWaitWakeRequests.Blink=&PopWaitWakeRequests;
    first_req.Irp=&first;first_req.DeviceObject=&source_device;
    second_req.Irp=&second;second_req.DeviceObject=&unrelated;
    InsertTailList(&PopWaitWakeRequests,&first_req.ListEntry);
    InsertTailList(&PopWaitWakeRequests,&second_req.ListEntry);
    PoSetSystemWakeDevice(&source_device);
    assert(PoGetSystemWake(&first)&&!PoGetSystemWake(&second)&&source_device.refs==1);
    assert(Rc95PoReferenceWakeDevice()==&source_device&&source_device.refs==2);
    ObDereferenceObject(&source_device);
    RemoveEntryList(&first_req.ListEntry);
    first.Flags=0; /* IoReuseIrp zeroes flags */
    assert(!PoGetSystemWake(&first));
    PoSetSystemWakeDevice(&unrelated);
    assert(PoGetSystemWake(&second)&&!source_device.refs&&unrelated.refs==1);
    source_device.ExtensionFlags=DOE_DELETE_PENDING;
    PoSetSystemWakeDevice(&source_device);
    assert(!source_device.refs&&PopLastWakeDevice==&unrelated);
    PoSetSystemWakeDevice(NULL);
    assert(!unrelated.refs&&!Rc95PoReferenceWakeDevice());
    RemoveEntryList(&second_req.ListEntry);
    puts("PO settings and wake: registration, polling, invalidation, producer validation, event subscriptions, device power callbacks, callback teardown, wake device references and IRP reuse passed.");
}
'''
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "test.c"
    exe = Path(directory) / "test"
    src.write_text(fixture + types + values + wake_types + wake_code + policy + device_state_code + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-Wno-multichar", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
