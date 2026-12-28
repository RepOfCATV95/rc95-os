#include "include/rc95ldrbiosstage.h"
#include "include/rc95ldrbiosstage1.h"
#include "include/rc95ldrbiosdisk.h"
#include <string.h>

/*
 * Protected-mode stage coordinator. The linked-in provider is responsible
 * for concrete filesystem, allocator, memory-map, native-preparation and
 * handoff callbacks. BuildPlatform must bind caller-owned storage and
 * callback contexts only; it must not allocate WINLOAD physical pages. The
 * Stage-1 path reserves loaded B95I extents after E820 discovery.
 * No FreeLoader symbol or compatibility adapter is used.
 */


#define RC95LDR_BIOS_STAGE1_MANIFEST_PHYSICAL 0x7000u
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#include "include/rc95ldrbiosamd64stage1.h"
#define RC95LDR_BIOS_STAGE1_STACK_SIZE RC95LDR_BIOS_AMD64_S1_STACK_SIZE
#else
#define RC95LDR_BIOS_STAGE1_STACK_SIZE 0x80000u
#endif
#define RC95LDR_BIOS_STAGE1_PAGE_SIZE 0x1000u

static RC95LDR_STATUS
Rc95LdrBiosStageMainInternal(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup,
    const RC95LDR_BIOS_PLATFORM_PROVIDER *Provider,
    int Stage1HandoffActive, const char **Phase);

static RC95LDR_STATUS
Rc95LdrBiosRunDispatchedEntry(RC95LDR_BIOS_STARTUP *Startup)
{
    RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT DispatchContext;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    RC95LDR_BOOT_CONTEXT BootContext;
    RC95LDR_STATUS Status;

    if (!Startup)
        return Rc95LdrInvalidParameter;

    Rc95LdrInitializeContext(&BootContext, NULL);
    Status = Rc95LdrBiosCreatePlatformDispatch(
        &DispatchContext, Startup, &Dispatch);
    if (Status != Rc95LdrSuccess)
        return Status;

#if defined(RC95LDR_BIOS_NATIVE_I386)
    Status = Rc95LdrDispatchPlatform(
        &BootContext, &Dispatch, Rc95LdrArchitectureI386);
#elif defined(RC95LDR_BIOS_NATIVE_AMD64)
    Status = Rc95LdrDispatchPlatform(
        &BootContext, &Dispatch, Rc95LdrArchitectureAmd64);
#else
    Status = Rc95LdrUnsupported;
#endif
    Startup->BootContext = BootContext;
    return Status;
}

static uint32_t
Rc95LdrBiosStage1Crc32(const uint8_t *Bytes, size_t Length,
                      uint64_t StackBottom, uint64_t StackTop)
{
    uint32_t Crc = 0xffffffffu;
    size_t I;
    unsigned Bit;
    for (I = 0; I < Length; ++I)
    {
        /* The image stack is zero-filled on disk, but CALL and C prologues
           have already modified it. Hash its canonical initial contents. */
        uint64_t Address = (uint64_t)(uintptr_t)(Bytes + I);
        Crc ^= (Address >= StackBottom && Address < StackTop) ? 0u : Bytes[I];
        for (Bit = 0; Bit < 8; ++Bit)
            Crc = (Crc >> 1) ^ ((Crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~Crc;
}

static int
Rc95LdrBiosStage1RangeContains(uint64_t Base, uint64_t Length,
                               uint64_t Address, uint64_t Need)
{
    uint64_t End, AddressEnd;
    if (!Length || !Need || Base > UINT64_MAX - Length ||
        Address > UINT64_MAX - Need)
        return 0;
    End = Base + Length;
    AddressEnd = Address + Need;
    return Address >= Base && AddressEnd <= End;
}

static int
Rc95LdrBiosStage1RangesOverlap(uint64_t A, uint64_t ALength,
                               uint64_t B, uint64_t BLength)
{
    if (!ALength || !BLength || A > UINT64_MAX - ALength ||
        B > UINT64_MAX - BLength)
        return 1;
    return A < B + BLength && B < A + ALength;
}

/*
 * The real-mode loader places the sector-padded B95I manifest at 0000:7000
 * and loads each segment at its declared physical address. This protected-
 * mode check is deliberately performed before dereferencing Startup or
 * Provider, and verifies every payload CRC and all pointer-bearing ranges.
 */
static RC95LDR_STATUS
Rc95LdrBiosStage1ValidateLoadedImage(
    const RC95LDR_BIOS_STAGE1_HANDOFF *Handoff)
{
    const RC95LDR_BIOS_IMAGE_MANIFEST *Manifest =
        (const RC95LDR_BIOS_IMAGE_MANIFEST *)(uintptr_t)
            RC95LDR_BIOS_STAGE1_MANIFEST_PHYSICAL;
    uint64_t ManifestBlocks, ManifestEnd, SectorSize;
    uint64_t EntryAddress = (uint64_t)(uintptr_t)&Rc95LdrBiosStage1Main;
    uint64_t StageMainAddress = (uint64_t)(uintptr_t)&Rc95LdrBiosStageMainInternal;
    int ImageEntryCovered = 0, StageMainCovered = 0;
    int StartupCovered = 0, ProviderCovered = 0, StackCovered = 0;
    size_t I, J;

    if (Handoff->SectorShift != 9u && Handoff->SectorShift != 11u)
        return Rc95LdrCorruptData;
    SectorSize = UINT64_C(1) << Handoff->SectorShift;
    if (Manifest->Signature != RC95LDR_BIOS_IMAGE_SIGNATURE ||
        Manifest->Version != RC95LDR_BIOS_IMAGE_VERSION ||
        Manifest->HeaderSize != sizeof(*Manifest) ||
        Manifest->Flags || !Manifest->SegmentCount ||
        Manifest->SegmentCount > RC95LDR_BIOS_IMAGE_MAX_SEGMENTS)
        return Rc95LdrCorruptData;
    if (Manifest->ImageEntry != EntryAddress)
        return Rc95LdrCorruptData;

    ManifestBlocks = (sizeof(*Manifest) + SectorSize - 1u) / SectorSize;
    if (Handoff->ManifestLba < (Handoff->SectorShift == 9u ? 3u : 1u) ||
        Handoff->ManifestLba > UINT64_MAX - ManifestBlocks)
        return Rc95LdrOutOfBounds;
    ManifestEnd = Handoff->ManifestLba + ManifestBlocks;

    if (Handoff->ProtectedStackTop < RC95LDR_BIOS_STAGE1_STACK_SIZE ||
        Rc95LdrBiosStage1RangesOverlap(Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE, EntryAddress, 1u) ||
        Rc95LdrBiosStage1RangesOverlap(Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE, StageMainAddress, 1u) ||
        Rc95LdrBiosStage1RangesOverlap(Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE, Handoff->StartupDescriptor, sizeof(RC95LDR_BIOS_STARTUP)) ||
        Rc95LdrBiosStage1RangesOverlap(Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE, Handoff->PlatformProvider, sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER)))
        return Rc95LdrCorruptData;

    for (I = 0; I < Manifest->SegmentCount; ++I)
    {
        const RC95LDR_BIOS_IMAGE_SEGMENT *Segment = &Manifest->Segments[I];
        uint64_t Blocks, SegmentEnd, PhysicalEnd;
        const uint8_t *Payload;

        if (Segment->Flags || !Segment->ByteLength ||
            Segment->ByteLength % RC95LDR_BIOS_STAGE1_PAGE_SIZE ||
            (Segment->LoadAddress & (RC95LDR_BIOS_STAGE1_PAGE_SIZE - 1u)) ||
            Segment->LoadAddress < 0x100000u ||
            Segment->LoadAddress > (uint64_t)UINTPTR_MAX ||
            Segment->ByteLength > (uint64_t)UINTPTR_MAX - Segment->LoadAddress ||
            Segment->ByteLength > (uint64_t)SIZE_MAX ||
            Segment->ByteLength % SectorSize ||
            Segment->Lba > UINT64_MAX - Segment->ByteLength / SectorSize)
            return Rc95LdrCorruptData;

        Blocks = Segment->ByteLength / SectorSize;
        SegmentEnd = Segment->Lba + Blocks;
        if (Segment->Lba < ManifestEnd)
            return Rc95LdrCorruptData;
        PhysicalEnd = Segment->LoadAddress + Segment->ByteLength;

        if (Manifest->ImageEntry >= Segment->LoadAddress &&
            Manifest->ImageEntry < PhysicalEnd)
            ImageEntryCovered = 1;
        if (Rc95LdrBiosStage1RangeContains(Segment->LoadAddress,
                Segment->ByteLength, Handoff->StartupDescriptor,
                sizeof(RC95LDR_BIOS_STARTUP)))
            StartupCovered = 1;
        if (Rc95LdrBiosStage1RangeContains(Segment->LoadAddress,
                Segment->ByteLength, Handoff->PlatformProvider,
                sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER)))
            ProviderCovered = 1;
        if (Handoff->ProtectedStackTop >= RC95LDR_BIOS_STAGE1_STACK_SIZE &&
            Rc95LdrBiosStage1RangeContains(Segment->LoadAddress,
                Segment->ByteLength,
                Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
                RC95LDR_BIOS_STAGE1_STACK_SIZE))
            StackCovered = 1;
        if (Rc95LdrBiosStage1RangeContains(Segment->LoadAddress,
                Segment->ByteLength, EntryAddress, 1u))
            ImageEntryCovered = 1;
        if (Rc95LdrBiosStage1RangeContains(Segment->LoadAddress,
                Segment->ByteLength, StageMainAddress, 1u))
            StageMainCovered = 1;

        for (J = 0; J < I; ++J)
        {
            const RC95LDR_BIOS_IMAGE_SEGMENT *Previous =
                &Manifest->Segments[J];
            uint64_t PreviousBlocks = Previous->ByteLength / SectorSize;
            uint64_t PreviousEnd =
                Previous->LoadAddress + Previous->ByteLength;
            if ((Segment->LoadAddress < PreviousEnd &&
                 Previous->LoadAddress < PhysicalEnd) ||
                (Segment->Lba < Previous->Lba + PreviousBlocks &&
                 Previous->Lba < SegmentEnd))
                return Rc95LdrCorruptData;
        }

        Payload = (const uint8_t *)(uintptr_t)Segment->LoadAddress;
        if (Rc95LdrBiosStage1Crc32(Payload, (size_t)Segment->ByteLength,
                Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
                Handoff->ProtectedStackTop) !=
            Segment->Crc32)
            return Rc95LdrCorruptData;
    }

    if (!ImageEntryCovered || !StageMainCovered || !StartupCovered ||
        !ProviderCovered || !StackCovered)
        return Rc95LdrCorruptData;

    /* Startup, provider and stack are independent live objects. In
       particular, zeroing Startup must never erase the provider callbacks. */
    if (Handoff->ProtectedStackTop < RC95LDR_BIOS_STAGE1_STACK_SIZE ||
        Rc95LdrBiosStage1RangesOverlap(
            Handoff->StartupDescriptor, sizeof(RC95LDR_BIOS_STARTUP),
            Handoff->PlatformProvider, sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER)) ||
        Rc95LdrBiosStage1RangesOverlap(
            Handoff->StartupDescriptor, sizeof(RC95LDR_BIOS_STARTUP),
            Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE) ||
        Rc95LdrBiosStage1RangesOverlap(
            Handoff->PlatformProvider, sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER),
            Handoff->ProtectedStackTop - RC95LDR_BIOS_STAGE1_STACK_SIZE,
            RC95LDR_BIOS_STAGE1_STACK_SIZE))
        return Rc95LdrCorruptData;

    for (I = Manifest->SegmentCount; I < RC95LDR_BIOS_IMAGE_MAX_SEGMENTS; ++I)
    {
        const uint8_t *Bytes = (const uint8_t *)&Manifest->Segments[I];
        for (J = 0; J < sizeof(Manifest->Segments[I]); ++J)
            if (Bytes[J])
                return Rc95LdrCorruptData;
    }
    return Rc95LdrSuccess;
}

/* Report the exact C return independently of the BIOS bridge: the caller
 * may be returning precisely because that bridge could not be initialized.
 * The MASM RT checkpoint occupies the first six cells of row zero. */
static RC95LDR_STATUS
Stage1ReportReturn(RC95LDR_STATUS Status, const char *Phase,
    const RC95LDR_BOOT_CONTEXT *Context)
{
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
    volatile uint16_t *Screen = (volatile uint16_t *)(uintptr_t)0xb80a0u;
    const char *Prefix = "RC95LDR: ";
    const char *Hex = "0123456789ABCDEF";
    uint32_t Values[3];
    unsigned I, J;
    Values[0] = (uint32_t)Status;
    Values[1] = Context ? (uint32_t)(Context->LastError.Status != Rc95LdrSuccess ?
        Context->LastError.Stage : Context->CurrentStage) : 0u;
    Values[2] = Context ? Context->LastError.Detail : 0u;
    for (I = 0; I < 80; ++I) Screen[I] = 0x4f20u;
    while (*Prefix) *Screen++ = 0x4f00u | (uint8_t)*Prefix++;
    while (*Phase) *Screen++ = 0x4f00u | (uint8_t)*Phase++;
    /* status / core stage / error detail, each an eight-digit hex value. */
    for (I = 0; I < 3; ++I) {
        *Screen++ = 0x4f20u;
        for (J = 0; J < 8; ++J)
            *Screen++ = 0x4f00u | (uint8_t)Hex[(Values[I] >> (28u - J * 4u)) & 15u];
    }
#else
    (void)Phase;
    (void)Context;
#endif
    return Status;
}

/*
 * Stage-1's disk loader enters this checked C ABI only after it has loaded
 * every B95I segment. This entry verifies the manifest, segment ranges and
 * CRCs before it dereferences the startup descriptor or provider. The B95H
 * object remains in low memory; the payload is identity mapped.
 */
RC95LDR_STATUS
Rc95LdrBiosStage1Main(const RC95LDR_BIOS_STAGE1_HANDOFF *Handoff)
{
    uintptr_t Address;
    RC95LDR_STATUS Status;
    RC95LDR_BIOS_STARTUP *Startup;
    const char *Phase = "B95H handoff";
    if (!Handoff)
        return Stage1ReportReturn(Rc95LdrInvalidParameter, Phase, NULL);

    Address = (uintptr_t)Handoff;
    if (Address != RC95LDR_BIOS_STAGE1_HANDOFF_PHYSICAL ||
        Address >= 0x100000u || (Address & 3u) ||
        sizeof(*Handoff) > 0x100000u - Address ||
        Handoff->Signature != RC95LDR_BIOS_STAGE1_HANDOFF_SIGNATURE ||
        Handoff->Version != RC95LDR_BIOS_STAGE1_HANDOFF_VERSION ||
        Handoff->HeaderSize != RC95LDR_BIOS_STAGE1_HANDOFF_SIZE ||
        Handoff->ExecutionMode != RC95LDR_BIOS_STAGE1_EXPECTED_MODE ||
        Handoff->Reserved0 ||
        !Handoff->StartupDescriptor || !Handoff->PlatformProvider ||
        (Handoff->StartupDescriptor & 3u) ||
        (Handoff->PlatformProvider & 3u) ||
        Handoff->StartupDescriptor < 0x100000u ||
        Handoff->PlatformProvider < 0x100000u ||
        Handoff->ProtectedStackTop < 0x100000u ||
        (Handoff->ProtectedStackTop & 0x0fu) ||
        (Handoff->SectorShift != 9u && Handoff->SectorShift != 11u) ||
        Handoff->ManifestLba <
            (Handoff->SectorShift == 9u ? 3u : 1u) ||
        Handoff->ManifestLba > UINT32_MAX)
        return Stage1ReportReturn(Rc95LdrInvalidParameter, Phase, NULL);

    Phase = "B95I validation";
    Status = Rc95LdrBiosStage1ValidateLoadedImage(Handoff);
    if (Status != Rc95LdrSuccess)
        return Stage1ReportReturn(Status, Phase, NULL);

    Startup = (RC95LDR_BIOS_STARTUP *)(uintptr_t)Handoff->StartupDescriptor;
    Status = Rc95LdrBiosStageMainInternal(
        Handoff->BootDrive, Startup,
        (const RC95LDR_BIOS_PLATFORM_PROVIDER *)(uintptr_t)Handoff->PlatformProvider,
        1, &Phase);
    return Stage1ReportReturn(Status, Phase,
        Startup->BootContext.StructureSize == sizeof(Startup->BootContext) ?
        &Startup->BootContext : NULL);
}

static RC95LDR_STATUS
Rc95LdrBiosStageMainInternal(uint8_t BootDrive,
                             RC95LDR_BIOS_STARTUP *Startup,
                             const RC95LDR_BIOS_PLATFORM_PROVIDER *Provider,
                             int Stage1HandoffActive, const char **Phase)
{
    RC95LDR_STATUS Status;
    int BuildAttempted = 0;
    size_t MinimumProviderSize =
        offsetof(RC95LDR_BIOS_PLATFORM_PROVIDER, BuildPlatform) +
        sizeof(Provider->BuildPlatform);

    if (Phase) *Phase = "provider validation";
    if (!Startup || !Provider ||
        Provider->StructureSize < MinimumProviderSize ||
        (Provider->Version != RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION &&
         Provider->Version != RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION_LEGACY) ||
        !Provider->BuildPlatform)
        return Rc95LdrInvalidParameter;

    memset(Startup, 0, sizeof(*Startup));
    Startup->StructureSize = sizeof(*Startup);
    Startup->Version = RC95LDR_BIOS_STARTUP_VERSION;

    /* BuildPlatform may allocate before it reports an error. Pair every
       attempted build with the optional version-2 release callback. */
    BuildAttempted = 1;
    if (Phase) *Phase = "provider build";
    Status = Provider->BuildPlatform(BootDrive, Startup, Provider->Context);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;

    if (Phase) *Phase = "provider callbacks";
    if (Startup->StructureSize != sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        !Startup->BiosServices ||
        Startup->BiosServices->BootDrive != BootDrive ||
        Rc95LdrBiosValidateServices(Startup->BiosServices) != Rc95LdrSuccess ||
        !Startup->MemoryReservations ||
        Startup->MemoryReservations->Count > RC95LDR_MEMORYMAP_MAX_RESERVATIONS ||
        !Startup->FirmwareMemoryRanges ||
        !Startup->FirmwareMemoryCapacity ||
        Startup->FirmwareMemoryCount > Startup->FirmwareMemoryCapacity ||
        !Startup->BuildBootRequest ||
        !Startup->ReleaseBootRequest ||
        !Startup->Platform.OpenFile ||
        !Startup->Platform.ReadFileAt ||
        !Startup->Platform.CloseFile ||
        !Startup->Platform.AllocatePages ||
        !Startup->Platform.FreePages ||
        !Startup->Platform.ValidateAllocationExtent ||
        !Startup->Platform.GetMemoryMap ||
        !Startup->Platform.BuildNativePreparation ||
        !Startup->Platform.ReleaseNativePreparation ||
        (!Startup->Platform.ExitFirmwareAndHandoff &&
         !Startup->Platform.ExitFirmwareAndValidatedHandoff))
    {
        Status = Rc95LdrInvalidParameter;
        goto Cleanup;
    }

#if defined(RC95LDR_BIOS_NATIVE_I386)
    Status = Rc95LdrBiosPrepareNativePlatform(
        Startup->BiosServices, Startup->MemoryReservations);
#elif defined(RC95LDR_BIOS_NATIVE_AMD64)
    /* The bridge provider already reserves its workspace and exclusions. */
    Status = Rc95LdrSuccess;
#else
    Status = Rc95LdrUnsupported;
#endif

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
#if defined(RC95LDR_BIOS_NATIVE_I386)
    if (Status == Rc95LdrSuccess && Stage1HandoffActive)
    {
        /* Stage 1 executes from 0x8000 within the B95S-constrained 32-KiB
           window. Keep that code window reserved after control has moved on. */
        Status = Rc95LdrReserveMemoryRange(
            Startup->MemoryReservations, 0x8000u, 0x8000u, LoaderMemoryData);
    }
#endif
    if (Status == Rc95LdrSuccess && Stage1HandoffActive)
    {
        /* The Stage-1 path must prove its loaded extents are usable E820 RAM
           and reserve them before WINLOAD's allocator is allowed to run. */
        if (Phase) *Phase = "E820 collection";
        Status = Rc95LdrBiosCollectMemoryMap(
            Startup->BiosServices, Startup->FirmwareMemoryRanges,
            Startup->FirmwareMemoryCapacity, &Startup->FirmwareMemoryCount);
        if (Status == Rc95LdrSuccess)
        {
            const RC95LDR_BIOS_IMAGE_MANIFEST *Manifest =
                (const RC95LDR_BIOS_IMAGE_MANIFEST *)(uintptr_t)
                    RC95LDR_BIOS_STAGE1_MANIFEST_PHYSICAL;
            size_t SegmentIndex, RangeIndex;
            if (!Startup->FirmwareMemoryCount ||
                Startup->FirmwareMemoryCount > Startup->FirmwareMemoryCapacity)
            {
                Status = Rc95LdrCorruptData;
                goto Cleanup;
            }
            for (RangeIndex = 0; RangeIndex < Startup->FirmwareMemoryCount; ++RangeIndex)
            {
                const RC95LDR_FIRMWARE_MEMORY_RANGE *Range =
                    &Startup->FirmwareMemoryRanges[RangeIndex];
                if (!Range->Length || Range->Base > UINT64_MAX - Range->Length ||
                    Range->Kind < Rc95LdrFirmwareMemoryAvailable ||
                    Range->Kind > Rc95LdrFirmwareMemoryLoaderTemporary)
                {
                    Status = Rc95LdrCorruptData;
                    goto Cleanup;
                }
            }
            if (Phase) *Phase = "payload reservation";
            for (SegmentIndex = 0; SegmentIndex < Manifest->SegmentCount;
                 ++SegmentIndex)
            {
                const RC95LDR_BIOS_IMAGE_SEGMENT *Segment =
                    &Manifest->Segments[SegmentIndex];
                size_t RangeIndex;
                int IsUsableRam = 0;
                for (RangeIndex = 0; RangeIndex < Startup->FirmwareMemoryCount;
                     ++RangeIndex)
                {
                    const RC95LDR_FIRMWARE_MEMORY_RANGE *Range =
                        &Startup->FirmwareMemoryRanges[RangeIndex];
                    uint64_t RangeEnd;
                    if (Range->Kind != Rc95LdrFirmwareMemoryAvailable ||
                        Range->Base > UINT64_MAX - Range->Length)
                        continue;
                    RangeEnd = Range->Base + Range->Length;
                    if (Segment->LoadAddress >= Range->Base &&
                        Segment->LoadAddress <= RangeEnd &&
                        Segment->ByteLength <= RangeEnd - Segment->LoadAddress)
                    {
                        IsUsableRam = 1;
                        break;
                    }
                }
                if (!IsUsableRam)
                {
                    Status = Rc95LdrOutOfBounds;
                    break;
                }
                Status = Rc95LdrReserveMemoryRange(
                    Startup->MemoryReservations, Segment->LoadAddress,
                    Segment->ByteLength, LoaderMemoryData);
                if (Status != Rc95LdrSuccess)
                    break;
                /* Verify the reservation actually covers the complete image
                   extent, rather than trusting the allocator's status alone. */
                IsUsableRam = 0;
                if (Startup->MemoryReservations->Count > RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
                {
                    Status = Rc95LdrCorruptData;
                    break;
                }
                for (RangeIndex = 0; RangeIndex < Startup->MemoryReservations->Count; ++RangeIndex)
                {
                    const RC95LDR_MEMORY_RESERVATION *Reservation =
                        &Startup->MemoryReservations->Entries[RangeIndex];
                    if (Reservation->MemoryType == LoaderMemoryData &&
                        Rc95LdrBiosStage1RangeContains(Reservation->Base,
                            Reservation->Length, Segment->LoadAddress, Segment->ByteLength))
                    {
                        IsUsableRam = 1;
                        break;
                    }
                }
                if (!IsUsableRam)
                {
                    Status = Rc95LdrCorruptData;
                    break;
                }
            }
        }
    }
    if (Status == Rc95LdrSuccess) {
        if (Phase) *Phase = "native boot dispatch";
        Status = Rc95LdrBiosRunDispatchedEntry(Startup);
    }
#endif

Cleanup:
    if (BuildAttempted &&
        Provider->Version >= RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION &&
        Provider->StructureSize >= sizeof(*Provider) &&
        Provider->ReleasePlatform)
        Provider->ReleasePlatform(BootDrive, Startup, Provider->Context);
    return Status;
}


RC95LDR_STATUS
Rc95LdrBiosStageMain(uint8_t BootDrive,
                     RC95LDR_BIOS_STARTUP *Startup,
                     const RC95LDR_BIOS_PLATFORM_PROVIDER *Provider)
{
    return Rc95LdrBiosStageMainInternal(BootDrive, Startup, Provider, 0, NULL);
}


