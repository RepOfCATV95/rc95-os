/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Validate saved hibernation processor identities against firmware
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldrplatforminventory.h"

/*
 * Compare the complete active xAPIC set without assuming that firmware table
 * order equals the kernel's processor numbering. The first saved ID is the
 * boot processor; a caller must obtain LiveBspApicId from the running CPU,
 * not infer it from the first MADT entry.
 *
 * This is a prerequisite for a future SMP image contract, not permission to
 * restore an SMP image. The caller must separately validate the paging/CPU
 * state, APIC routing, RAM ranges, and availability of the AP restart path.
 */
RC95LDR_STATUS
Rc95LdrValidateHiberProcessorTopology(
    const RC95LDR_FIRMWARE_TOPOLOGY *Topology,
    const uint32_t *SavedApicIds,
    uint32_t SavedCount,
    uint32_t LiveBspApicId,
    uint64_t SavedLocalApicAddress)
{
    uint32_t I, J, Enabled = 0, Matches;
    if (!Topology || !SavedApicIds || !SavedCount ||
        SavedCount > RC95LDR_APIC_PROCESSOR_MAX ||
        Topology->ProcessorCount > RC95LDR_APIC_PROCESSOR_MAX)
        return Rc95LdrInvalidParameter;

    if ((!Topology->MadtPresent && !Topology->MpsPresent) ||
        !Topology->IoControllerCount ||
        Topology->IoControllerCount > RC95LDR_APIC_IO_CONTROLLER_MAX ||
        !SavedLocalApicAddress || (SavedLocalApicAddress & UINT64_C(0xfff)) ||
        SavedLocalApicAddress != Topology->LocalApicAddress ||
        SavedApicIds[0] != LiveBspApicId || LiveBspApicId >= 0xffu)
        return Rc95LdrUnsupported;

    for (I = 0; I < SavedCount; ++I)
    {
        if (SavedApicIds[I] >= 0xffu)
            return Rc95LdrCorruptData;
        for (J = 0; J < I; ++J)
            if (SavedApicIds[I] == SavedApicIds[J])
                return Rc95LdrCorruptData;
    }

    for (I = 0; I < Topology->ProcessorCount; ++I)
    {
        const RC95LDR_APIC_PROCESSOR *Processor = &Topology->Processors[I];

        /* MADT can list hotplug-capable but disabled CPUs; they are not
         * part of the currently active set. The existing HAL is xAPIC only. */
        if (!(Processor->Flags & 1u))
            continue;
        if (Processor->IsX2Apic || Processor->ApicId >= 0xffu)
            return Rc95LdrUnsupported;
        for (J = 0; J < I; ++J)
            if ((Topology->Processors[J].Flags & 1u) &&
                Topology->Processors[J].ApicId == Processor->ApicId)
                return Rc95LdrCorruptData;

        Matches = 0;
        for (J = 0; J < SavedCount; ++J)
            if (SavedApicIds[J] == Processor->ApicId)
                ++Matches;

        if (Matches != 1)
            return Rc95LdrUnsupported;
        ++Enabled;
    }

    return Enabled == SavedCount ? Rc95LdrSuccess : Rc95LdrUnsupported;
}

/* This only classifies historical RAM targets for image inspection. Loader
 * temporary pages may contain our live stack/code and must never be written
 * through this contract. Reject overlapping reserved/firmware ranges. */
RC95LDR_STATUS
Rc95LdrInspectHiberRamRange(const RC95LDR_FIRMWARE_MEMORY_RANGE *Ranges,
                           size_t Count, uint64_t Base, uint64_t Length)
{
    uint64_t End, Cursor;
    size_t I;
    if (!Ranges || !Count || Count > RC95LDR_MEMORYMAP_MAX_RAW ||
        !Length || (Base & 4095u) || (Length & 4095u) || Base > UINT64_MAX-Length)
        return Rc95LdrInvalidParameter;
    End = Base + Length;
    for (I = 0; I < Count; ++I) {
        const RC95LDR_FIRMWARE_MEMORY_RANGE *R = &Ranges[I];
        if (!R->Length || R->Base > UINT64_MAX-R->Length)
            return Rc95LdrCorruptData;
        if (R->Base < End && Base < R->Base+R->Length &&
            R->Kind != Rc95LdrFirmwareMemoryAvailable &&
            R->Kind != Rc95LdrFirmwareMemoryLoaderTemporary)
            return Rc95LdrOutOfBounds;
    }
    Cursor = Base;
    while (Cursor < End) {
        uint64_t Next = Cursor;
        for (I = 0; I < Count; ++I) {
            const RC95LDR_FIRMWARE_MEMORY_RANGE *R = &Ranges[I];
            if (R->Base <= Cursor && R->Base+R->Length > Next &&
                (R->Kind == Rc95LdrFirmwareMemoryAvailable ||
                 R->Kind == Rc95LdrFirmwareMemoryLoaderTemporary))
                Next = R->Base+R->Length;
        }
        if (Next == Cursor) return Rc95LdrOutOfBounds;
        Cursor = Next;
    }
    return Rc95LdrSuccess;
}
