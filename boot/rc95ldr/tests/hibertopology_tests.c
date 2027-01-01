/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Test hibernation processor topology validation
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldrplatforminventory.h"
#include <stdio.h>
#include <string.h>

#define CHECK(X) do { if (!(X)) { puts("Failed: " #X); return 1; } } while (0)
#define LAPIC_BASE UINT64_C(0xfee00000)

int main(void)
{
    RC95LDR_FIRMWARE_TOPOLOGY Topology;
    uint32_t Ids[] = {8, 2, 15, 24};
    uint32_t Duplicate[] = {8, 2, 2, 24};
    uint32_t Broadcast[] = {8, 2, 15, 255};
    memset(&Topology, 0, sizeof(Topology));

    Topology.MadtPresent = 1;
    Topology.IoControllerCount = 1;
    Topology.LocalApicAddress = LAPIC_BASE;
    Topology.ProcessorCount = 5;
    Topology.Processors[0].ApicId = 2;
    Topology.Processors[1].ApicId = 15;
    Topology.Processors[2].ApicId = 8;
    Topology.Processors[3].ApicId = 24;
    Topology.Processors[4].ApicId = 99;
    Topology.Processors[0].Flags = Topology.Processors[1].Flags =
        Topology.Processors[2].Flags = Topology.Processors[3].Flags = 1;
    Topology.Processors[4].Flags = 2; /* possible hotplug, not enabled */

    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) == Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 3, 8, LAPIC_BASE) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 2, LAPIC_BASE) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE + 4096) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Duplicate, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Broadcast, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 0, 8, LAPIC_BASE) != Rc95LdrSuccess);
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, UINT32_MAX, 8, LAPIC_BASE) != Rc95LdrSuccess);

    Topology.Processors[4].Flags = 1; /* newly enabled CPU */
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    Topology.Processors[4].Flags = 2;
    Topology.Processors[3].Flags = 0; /* missing CPU */
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    Topology.Processors[3].Flags = 1;
    Topology.Processors[3].ApicId = 2; /* invalid firmware duplicate */
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    Topology.Processors[3].ApicId = 24;
    Topology.Processors[3].IsX2Apic = 1;
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    Topology.Processors[3].IsX2Apic = 0;
    Topology.MadtPresent = 0;
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    Topology.MpsPresent = 1;
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) == Rc95LdrSuccess);
    Topology.IoControllerCount = 0;
    CHECK(Rc95LdrValidateHiberProcessorTopology(&Topology, Ids, 4, 8, LAPIC_BASE) != Rc95LdrSuccess);
    {
        RC95LDR_FIRMWARE_MEMORY_RANGE ranges[]={
            {0x1000,0x2000,Rc95LdrFirmwareMemoryAvailable,0},
            {0x3000,0x2000,Rc95LdrFirmwareMemoryLoaderTemporary,0},
            {0x5000,0x1000,Rc95LdrFirmwareMemoryRuntime,0},
        };
        CHECK(Rc95LdrInspectHiberRamRange(ranges,3,0x1000,0x4000)==Rc95LdrSuccess);
        CHECK(Rc95LdrInspectHiberRamRange(ranges,3,0x4000,0x2000)==Rc95LdrOutOfBounds);
        CHECK(Rc95LdrInspectHiberRamRange(ranges,3,0x6000,0x1000)==Rc95LdrOutOfBounds);
        ranges[2].Base=0x2000;
        CHECK(Rc95LdrInspectHiberRamRange(ranges,3,0x1000,0x4000)==Rc95LdrOutOfBounds);
        ranges[2].Base=0x5000; ranges[1].Base=0x4000;
        CHECK(Rc95LdrInspectHiberRamRange(ranges,3,0x1000,0x4000)==Rc95LdrOutOfBounds);
    }
    puts("Hibernation firmware processor topology tests passed");
    return 0;
}
