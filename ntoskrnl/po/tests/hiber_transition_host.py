#!/usr/bin/env python3
# PROJECT:    RC95-OS Kernel tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise device preparation and best-effort hibernation recovery.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
source = (root / "ntoskrnl/po/power.c").read_text()
implementation = source[source.index("typedef struct _POP_RESTORE_CONTEXT"):
                        source.index("/*\n * Entering a sleeping state")]
fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
typedef int NTSTATUS, POWER_ACTION, SYSTEM_POWER_STATE;
typedef void VOID, *PVOID;
typedef struct { int id, refs; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { int id; } DEVICE_NODE, *PDEVICE_NODE;
typedef struct {
    POWER_ACTION PowerAction;
    SYSTEM_POWER_STATE SystemPowerState;
    PDEVICE_OBJECT PowerDevice;
} POWER_STATE_TRAVERSE_CONTEXT;
typedef NTSTATUS (*ACTION)(PDEVICE_NODE, PVOID);
typedef struct { ACTION action; PVOID context; } DEVICETREE_TRAVERSE_CONTEXT;
#define _In_
#define _In_opt_
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_SUCCESS 0
#define PowerActionHibernate 4
#define PowerSystemWorking 1
#define PowerSystemHibernate 5
static DEVICE_OBJECT pdo={0,0}, fdo={1,0};
static DEVICE_NODE nodes[3]={{0},{1},{2}};
static PDEVICE_NODE IopRootDeviceNode=&nodes[0];
static int query_error, suspend_error, resume_error, firmware_error;
static int queries, suspends, resumes, firmware_calls;
static NTSTATUS IopGetSystemPowerDeviceObject(PDEVICE_OBJECT *d)
{ *d=&pdo; ++pdo.refs; return 0; }
static PDEVICE_OBJECT IoGetAttachedDeviceReference(PDEVICE_OBJECT d)
{ assert(d==&pdo); ++fdo.refs; return &fdo; }
static void ObDereferenceObject(PDEVICE_OBJECT d)
{ assert(d->refs>0); --d->refs; }
static void IopInitDeviceTreeTraverseContext(DEVICETREE_TRAVERSE_CONTEXT *c,
    PDEVICE_NODE root, ACTION action, PVOID context)
{ assert(root==IopRootDeviceNode); c->action=action; c->context=context; }
static NTSTATUS IopTraverseDeviceTree(DEVICETREE_TRAVERSE_CONTEXT *c)
{
    for(int i=0;i<3;++i) {
        NTSTATUS status=c->action(&nodes[i],c->context);
        if(!NT_SUCCESS(status)) return status;
    }
    return 0;
}
static NTSTATUS PopQuerySystemPowerStateTraverse(PDEVICE_NODE n,PVOID opaque)
{
    POWER_STATE_TRAVERSE_CONTEXT *c=opaque;
    assert(c->SystemPowerState==PowerSystemHibernate && c->PowerDevice==&fdo);
    ++queries;
    return n->id==1?query_error:0;
}
static NTSTATUS PopTraverseSystemPowerState(SYSTEM_POWER_STATE state,
    POWER_ACTION action,PDEVICE_OBJECT d)
{
    assert(state==PowerSystemHibernate && action==PowerActionHibernate && d==&fdo);
    ++suspends; return suspend_error;
}
static NTSTATUS PopSetSystemPowerStateTraverse(PDEVICE_NODE n,PVOID opaque)
{
    POWER_STATE_TRAVERSE_CONTEXT *c=opaque;
    assert(c->SystemPowerState==PowerSystemWorking && c->PowerDevice==&fdo);
    ++resumes;
    return n->id==1?resume_error:0;
}
static NTSTATUS PopSendSetSystemPowerState(PDEVICE_OBJECT d,SYSTEM_POWER_STATE s,
    POWER_ACTION action)
{
    assert(d==&fdo && s==PowerSystemWorking && action==PowerActionHibernate);
    ++firmware_calls; return firmware_error;
}
'''
tests = r'''
static void Reset(void)
{
    queries=suspends=resumes=firmware_calls=0;
    query_error=suspend_error=resume_error=firmware_error=0;
    assert(!pdo.refs && !fdo.refs);
}
int main(void)
{
    Reset();
    assert(PopPrepareHibernateDevices()==0);
    assert(queries==3 && suspends==1 && resumes==3 && !firmware_calls);
    Reset(); query_error=-1;
    assert(PopPrepareHibernateDevices()==-1);
    assert(queries==2 && !suspends && !resumes && !firmware_calls);
    Reset(); suspend_error=-2; resume_error=-3;
    assert(PopPrepareHibernateDevices()==-2);
    assert(suspends==1 && resumes==3 && !firmware_calls);
    Reset(); resume_error=-3;
    assert(PopPrepareHibernateDevices()==-3);
    assert(resumes==3 && !firmware_calls);
    Reset(); firmware_error=-4; resume_error=-3;
    assert(PopRestoreWorkingPowerState(PowerActionHibernate,&fdo)==-4);
    assert(firmware_calls==1 && resumes==3);
    Reset();
    puts("PO hibernation: preparation never enters firmware S4, vetoes and best-effort restore passed.");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "transition.c"
    exe = Path(tmp) / "transition"
    src.write_text(fixture + implementation + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
                    "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
