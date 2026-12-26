/*
 * PROJECT:    RC95-OS VENEER
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    VENEER module (veneer.exe / veneer.efi): Btrfs discovery
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/veneer_module.h"
#include <string.h>

typedef struct _VENEER_DEVICE_CONTEXT {
    const RC95LDR_APP_SERVICES *Services;
    uint32_t Index;
} VENEER_DEVICE_CONTEXT;

static RC95LDR_STATUS
VeneerReadBlocks(void *Context, uint64_t Lba, uint32_t Count, void *Buffer,
                 size_t BufferLength)
{
    const VENEER_DEVICE_CONTEXT *C = (const VENEER_DEVICE_CONTEXT *)Context;
    if (!C || !C->Services)
        return Rc95LdrInvalidParameter;
    return Rc95LdrAppReadBlocks(C->Services, C->Index, Lba, Count, Buffer,
                                BufferLength);
}

static void VeneerPrintNumber(const RC95LDR_APP_SERVICES *S, uint64_t Value)
{
    char Text[24];
    size_t I = sizeof(Text) - 1u;
    Text[I] = 0;
    do {
        Text[--I] = (char)('0' + (Value % 10u));
        Value /= 10u;
    } while (Value && I);
    (void)S->WriteConsole(S->Context, &Text[I]);
}

static void VeneerPrint(const RC95LDR_APP_SERVICES *S, const char *Text)
{
    (void)S->WriteConsole(S->Context, Text);
}

RC95LDR_STATUS
Rc95LdrVeneerModuleRun(const RC95LDR_APP_SERVICES *Services,
                       uint32_t *DevicesFound)
{
    /* Static: a PE module should not put a superblock-sized buffer and a
       parsed superblock on a small boot stack. Single-threaded by design. */
    static uint8_t Scratch[RC95LDR_BTRFS_SUPERBLOCK_SIZE];
    static RC95LDR_BTRFS_SUPERBLOCK Info;
    uint32_t Count = 0, Index, Found = 0;
    RC95LDR_STATUS Status;

    if (DevicesFound)
        *DevicesFound = 0;
    if (!Services || !DevicesFound)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrValidateAppServices(Services, Services->StructureSize,
        Services->Firmware, Services->Architecture);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Services->GetBlockDeviceCount(Services->Context, &Count);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Count > RC95LDR_VENEER_MODULE_MAX_DEVICES)
        Count = RC95LDR_VENEER_MODULE_MAX_DEVICES;

    for (Index = 0; Index < Count; ++Index) {
        RC95LDR_APP_BLOCK_DEVICE_INFO Device;
        RC95LDR_BLOCK_DEVICE Block;
        VENEER_DEVICE_CONTEXT Context;
        RC95LDR_VENEER_CONTEXT Veneer;
        uint64_t Offset = 0;

        if (Rc95LdrAppGetBlockDeviceInfo(Services, Index, &Device) !=
            Rc95LdrSuccess)
            continue;
        memset(&Block, 0, sizeof(Block));
        Context.Services = Services;
        Context.Index = Index;
        Block.DeviceContext = &Context;
        Block.BlockCount = Device.BlockCount;
        Block.BlockSize = Device.BlockSize;
        Block.Read = VeneerReadBlocks; /* no Write, no Flush: read-only */
        Veneer.Device = &Block;
        Veneer.PartitionStartLba = 0;
        Veneer.PartitionBlockCount = Device.BlockCount;
        if (Rc95LdrVeneerDiscoverBtrfs(&Veneer, Scratch, sizeof(Scratch),
                &Info, &Offset) == Rc95LdrSuccess) {
            ++Found;
            VeneerPrint(Services, "VENEER: device ");
            VeneerPrintNumber(Services, Index);
            VeneerPrint(Services, ": Btrfs, ");
            VeneerPrintNumber(Services, Info.TotalBytes);
            VeneerPrint(Services, " bytes\n");
        }
    }
    *DevicesFound = Found;
    return Found ? Rc95LdrSuccess : Rc95LdrNotFound;
}

RC95LDR_STATUS RC95LDR_MODULE_ABI
Rc95VeneerModuleEntry(const RC95LDR_MODULE_HANDOFF *Handoff)
{
    const RC95LDR_MODULE_HANDOFF_V2 *V2;
    uint32_t Found = 0;
    RC95LDR_STATUS Status;

    if (!Handoff)
        return Rc95LdrInvalidParameter;
    if (Handoff->Version != RC95LDR_MODULE_HANDOFF_V2_VERSION ||
        Handoff->StructureSize < sizeof(*V2))
        return Rc95LdrInvalidParameter;
    V2 = (const RC95LDR_MODULE_HANDOFF_V2 *)Handoff;
    /* Firmware comes from the handoff itself; the validator pins it to the
       parent's declaration and checks kind, architecture and bounds. */
    Status = Rc95LdrValidateModuleHandoffV2(V2, Handoff->StructureSize,
        Rc95LdrModuleVeneer, Handoff->Firmware, Handoff->Architecture);
    if (Status != Rc95LdrSuccess)
        return Status;
    return Rc95LdrVeneerModuleRun(
        (const RC95LDR_APP_SERVICES *)(uintptr_t)V2->ApplicationServices,
        &Found);
}
