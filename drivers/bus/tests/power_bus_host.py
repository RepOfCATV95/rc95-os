#!/usr/bin/env python3
# PROJECT:    RC95-OS driver tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Host regression coverage for BAR probe and USB wake IRP ownership.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
pci = (root / "drivers/bus/pci/pdo.c").read_text()
usb = (root / "drivers/usb/usbport/power.c").read_text()
bar = pci[pci.index("static BOOLEAN\nPdoReadPciBar"):pci.index("static BOOLEAN\nPdoGetRangeLength")]
wake = usb[usb.index("static VOID\nUSBPORT_FinishPdoWaitWake"):usb.index("VOID\nNTAPI\nUSBPORT_HcWakeDpc")]
cancel = usb[usb.index("VOID\nNTAPI\nUSBPORT_CancelPendingWakeIrp"):usb.index("NTSTATUS\nNTAPI\nUSBPORT_PdoPower")]
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#define IN
#define NTAPI
#define VOID void
#define DPRINT1(...) ((void)0)
#define ASSERT assert
#define TRUE 1
#define FALSE 0
#define MAXULONG UINT32_MAX
#define PCIConfiguration 1
#define STATUS_SUCCESS 0
#define STATUS_CANCELLED (-1)
#define IO_NO_INCREMENT 0
typedef int BOOLEAN, NTSTATUS, KIRQL;
typedef uint32_t ULONG, *PULONG;
typedef struct { unsigned BusNumber; struct { union { ULONG AsULONG; } u; } SlotNumber; } PCI_DEVICE;
typedef struct { PCI_DEVICE *PciDevice; } PDO_DEVICE_EXTENSION, *PPDO_DEVICE_EXTENSION;
static ULONG bar_value, probe_mask;
static unsigned read_fail, write_fail, reads, writes;
static ULONG HalGetBusDataByOffset(int type, unsigned bus, ULONG slot, PULONG value, ULONG offset, size_t size)
{
    assert(type == PCIConfiguration && bus == 1 && slot == 2 && offset == 16 && size == 4);
    if (++reads == read_fail) return 2;
    *value = bar_value == MAXULONG ? probe_mask : bar_value;
    return 4;
}
static ULONG HalSetBusDataByOffset(int type, unsigned bus, ULONG slot, PULONG value, ULONG offset, size_t size)
{
    assert(type == PCIConfiguration && bus == 1 && slot == 2 && offset == 16 && size == 4);
    if (++writes == write_fail) {
        bar_value = (bar_value & 0xffff0000u) | (*value & 0xffffu);
        return 2;
    }
    bar_value = *value;
    return 4;
}
typedef struct { void *DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct _IRP IRP, *PIRP;
typedef void (*CANCEL)(PDEVICE_OBJECT, PIRP);
struct _IRP { struct { NTSTATUS Status; unsigned Information; } IoStatus; CANCEL cancel; KIRQL CancelIrql; int completed; };
typedef struct { PIRP WakeIrp; } RH, *PUSBPORT_RHDEVICE_EXTENSION;
typedef struct { PDEVICE_OBJECT RootHubPdo; } FDO, *PUSBPORT_DEVICE_EXTENSION;
static int locked;
static void IoAcquireCancelSpinLock(KIRQL *old) { assert(!locked); locked = 1; *old = 0; }
static void IoReleaseCancelSpinLock(KIRQL old) { assert(locked && !old); locked = 0; }
static CANCEL IoSetCancelRoutine(PIRP irp, CANCEL next) { CANCEL old = irp->cancel; assert(locked); irp->cancel = next; return old; }
static void IoCompleteRequest(PIRP irp, int increment) { assert(!locked && !increment && !irp->cancel && !irp->completed); ++irp->completed; }
'''
tests = r'''
int main(void)
{
    PCI_DEVICE pci = {1, {{2}}};
    PDO_DEVICE_EXTENSION dev = {&pci};
    ULONG original = 0, mask = 0;
    const ULONG initial = 0x12340000;
    probe_mask = 0xfffff000;
    for (unsigned scenario = 0; scenario < 5; ++scenario) {
        bar_value = initial;
        reads = writes = read_fail = write_fail = 0;
        if (scenario == 1) read_fail = 1;
        if (scenario == 2) write_fail = 1;
        if (scenario == 3) read_fail = 2;
        if (scenario == 4) write_fail = 2;
        assert(PdoReadPciBar(&dev, 16, &original, &mask) == (scenario == 0));
        if (scenario == 0) assert(original == initial && mask == probe_mask);
        if (scenario == 1) assert(writes == 0);
        else assert(writes == 2);
        if (scenario != 4) assert(bar_value == initial);
    }
    RH rh = {0};
    DEVICE_OBJECT pdo = {&rh};
    FDO fdo_ext = {&pdo};
    DEVICE_OBJECT fdo = {&fdo_ext};
    IRP first = {{0, 42}, USBPORT_CancelPendingWakeIrp, 0, 0};
    rh.WakeIrp = &first;
    USBPORT_CompletePdoWaitWake(&fdo);
    USBPORT_CancelPdoWaitWake(&fdo);
    assert(first.completed == 1 && first.IoStatus.Status == STATUS_SUCCESS && !first.IoStatus.Information && !rh.WakeIrp);
    IRP second = {{0, 42}, USBPORT_CancelPendingWakeIrp, 0, 0};
    rh.WakeIrp = &second;
    USBPORT_CancelPdoWaitWake(&fdo);
    USBPORT_CompletePdoWaitWake(&fdo);
    assert(second.completed == 1 && second.IoStatus.Status == STATUS_CANCELLED && !rh.WakeIrp);
    IRP third = {{0, 42}, USBPORT_CancelPendingWakeIrp, 0, 0};
    rh.WakeIrp = &third;
    KIRQL old;
    IoAcquireCancelSpinLock(&old);
    CANCEL routine = IoSetCancelRoutine(&third, NULL);
    routine(&pdo, &third);
    USBPORT_CompletePdoWaitWake(&fdo);
    assert(third.completed == 1 && third.IoStatus.Status == STATUS_CANCELLED && !rh.WakeIrp);
    fdo_ext.RootHubPdo = NULL;
    USBPORT_CompletePdoWaitWake(&fdo);
    puts("PCI BAR and USB wait-wake regression tests passed");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "driver_test.c"
    exe = Path(directory) / "driver_test"
    src.write_text(fixture + bar + wake + cancel + tests)
    subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
