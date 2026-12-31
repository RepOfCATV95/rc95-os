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
#include <string.h>
#define IN
#define NTAPI
#define VOID void
#define DPRINT1(...) ((void)0)
#define ASSERT assert
#define TRUE 1
#define FALSE 0
#define MAXULONG UINT32_MAX
#define PCIConfiguration 1
#define PCI_ADDRESS_IO_SPACE 1
#define PCI_ADDRESS_MEMORY_TYPE_MASK 6
#define PCI_TYPE_32BIT 0
#define PCI_TYPE_20BIT 2
#define PCI_TYPE_64BIT 4
#define PCI_ENABLE_IO_SPACE 1
#define PCI_ENABLE_MEMORY_SPACE 2
#define FIELD_OFFSET(type, field) offsetof(type, field)
#define STATUS_SUCCESS 0
#define STATUS_CANCELLED (-1)
#define IO_NO_INCREMENT 0
typedef int BOOLEAN, NTSTATUS, KIRQL;
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef struct { ULONG Id; USHORT Command; } PCI_COMMON_CONFIG;
typedef struct { unsigned BusNumber; struct { union { ULONG AsULONG; } u; } SlotNumber; } PCI_DEVICE;
typedef struct { PCI_DEVICE *PciDevice; } PDO_DEVICE_EXTENSION, *PPDO_DEVICE_EXTENSION;
static ULONG bar_value, probe_mask;
static USHORT command;
static unsigned read_fail, write_fail, reads, writes;
static ULONG HalGetBusDataByOffset(int type, unsigned bus, ULONG slot, void *value, ULONG offset, size_t size)
{
    assert(type == PCIConfiguration && bus == 1 && slot == 2);
    ++reads;
    if (offset == FIELD_OFFSET(PCI_COMMON_CONFIG, Command)) {
        assert(size == sizeof(command));
        if (reads == read_fail) return 0;
        memcpy(value, &command, size);
        return (ULONG)size;
    }
    assert(offset == 16 && size == sizeof(bar_value));
    if (reads == read_fail) return 2;
    ULONG data = bar_value == MAXULONG ? probe_mask : bar_value;
    if (bar_value == MAXULONG)
        assert(!(command & (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE)));
    memcpy(value, &data, size);
    return (ULONG)size;
}
static ULONG HalSetBusDataByOffset(int type, unsigned bus, ULONG slot, void *value, ULONG offset, size_t size)
{
    assert(type == PCIConfiguration && bus == 1 && slot == 2);
    ++writes;
    if (offset == FIELD_OFFSET(PCI_COMMON_CONFIG, Command)) {
        assert(size == sizeof(command));
        if (writes == write_fail) {
            memcpy(&command, value, 1);
            return 1;
        }
        memcpy(&command, value, size);
        return (ULONG)size;
    }
    assert(offset == 16 && size == sizeof(bar_value));
    assert(!(command & (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE)));
    if (writes == write_fail) {
        memcpy(&bar_value, value, 2);
        return 2;
    }
    memcpy(&bar_value, value, size);
    return (ULONG)size;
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
    ULONG original[2] = {0}, mask[2] = {0};
    const ULONG initial = 0x12340000;
    const USHORT initial_command = 7;
    probe_mask = 0xfffff000;
    /* Each configuration operation may fail or partially modify hardware. */
    for (unsigned scenario = 0; scenario < 8; ++scenario) {
        bar_value = initial;
        command = initial_command;
        reads = writes = read_fail = write_fail = 0;
        if (scenario == 1) read_fail = 1;  /* Original BAR */
        if (scenario == 2) read_fail = 2;  /* Original command */
        if (scenario == 3) write_fail = 1; /* Disable decoding */
        if (scenario == 4) write_fail = 2; /* Probe write */
        if (scenario == 5) read_fail = 3;  /* Probe read */
        if (scenario == 6) write_fail = 3; /* Restore BAR */
        if (scenario == 7) write_fail = 4; /* Restore command */
        assert(PdoReadPciBar(&dev, 16, 1, original, mask) == (scenario == 0));
        if (scenario == 0) assert(original[0] == initial && mask[0] == probe_mask);
        if (scenario == 1 || scenario == 2) assert(writes == 0);
        if (scenario == 3) assert(writes == 2);
        if (scenario == 6) {
            assert(writes == 3);
            assert(!(command & (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE)));
        } else {
            assert(bar_value == initial);
            assert(command == initial_command);
        }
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
