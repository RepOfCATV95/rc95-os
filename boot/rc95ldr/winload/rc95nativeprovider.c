/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Native RC95 loader-block preparation provider
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <reactos/rc95ldr/loaderblock.h>
#include "include/rc95ldrrc95nativeprovider.h"
#include "include/rc95ldrkernelswitches.h"
#include "include/rc95ldri386boot.h"
#include "rc95ldrbgfx.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RC95_PROVIDER_STACK_BYTES       (64u * 1024u)
#define RC95_PROVIDER_PAGETABLE_BYTES   (9u * 1024u * 1024u)
#define RC95_PROVIDER_HEAP_BYTES        (64u * 1024u)
#define RC95_PROVIDER_METADATA_BYTES    (256u * 1024u)

/* The automatically constructed BaseInput previously left MachineType
 * zero, even though the PE loader and the RC95 wire ABI require a concrete
 * COFF machine. Preserve a supplied matching value and reject conflicts. */
RC95LDR_STATUS
Rc95LdrNormalizeRc95NativeMachine(RC95LDR_NATIVE_LOADER_INPUT *Input)
{
    uint32_t Expected;

    if (!Input)
        return Rc95LdrInvalidParameter;
    switch (Input->Architecture)
    {
        case Rc95LdrNtArchAmd64:
            Expected = RC95LDR_PE_MACHINE_AMD64;
            break;
        case Rc95LdrNtArchI386:
            Expected = RC95LDR_PE_MACHINE_I386;
            break;
        default:
            return Rc95LdrUnsupported;
    }
    if (Input->MachineType && Input->MachineType != Expected)
        return Rc95LdrInvalidImage;
    Input->MachineType = Expected;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS ProviderCheckAmd64Cpu(void *Context)
{
    const RC95LDR_RC95_CPU_INFO *Cpu = Context;
    const uint32_t Required = RC95LDR_CPU_FEATURE_CPUID |
        RC95LDR_CPU_FEATURE_CX8 | RC95LDR_CPU_FEATURE_PAE |
        RC95LDR_CPU_FEATURE_LONG_MODE | RC95LDR_CPU_FEATURE_FXSR |
        RC95LDR_CPU_FEATURE_SSE2;
    if (!Cpu || Cpu->StructureSize < sizeof(*Cpu) ||
        Cpu->Version != RC95LDR_RC95_CPU_INFO_VERSION ||
        Cpu->PagingMode != RC95LDR_CPU_PAGING_AMD64 ||
        (Cpu->FeatureFlags & Required) != Required ||
        Cpu->PhysicalAddressBits < 32u || Cpu->PhysicalAddressBits > 52u ||
        Cpu->VirtualAddressBits < 48u)
        return Rc95LdrUnsupported;
    return Rc95LdrSuccess;
}

/* Problem: ARC strings alone do not identify the selected partition.
 * Why: firmware disk ordinals can differ from enumeration order.
 * How: match the validated partition's parent identity to ARC metadata. */
static RC95LDR_STATUS
ProviderBindArcPartition(const RC95LDR_METADATA_INPUT *Metadata,
    const RC95LDR_PARTITION_INFO *Partition, char *Name, size_t Capacity)
{
    const RC95LDR_ARC_DISK_INPUT *Match = NULL;
    RC95LDR_PARTITION_IDENTITY Identity;
    uint32_t I, Number;
    size_t N, Digits = 0;
    char Reverse[10];
    RC95LDR_STATUS Status = Rc95LdrGetPartitionIdentity(Partition, &Identity);
    if (Status != Rc95LdrSuccess) return Status;
    if (!Metadata->Disks || Metadata->DiskCount > RC95LDR_ARC_DISK_MAX ||
        !Partition->NtPartitionOrdinal)
        return Rc95LdrNotFound;
    for (I = 0; I < Metadata->DiskCount; ++I) {
        const RC95LDR_ARC_DISK_INPUT *D = &Metadata->Disks[I];
        if (!D->ValidPartitionTable || !D->ArcName) continue;
        if (Identity.Kind == Rc95LdrPartitionIdGpt ?
            (D->IsGpt && !memcmp(D->GptSignature, Identity.GptDiskGuid, 16)) :
            (!D->IsGpt && D->Signature == Identity.MbrDiskSignature)) {
            if (Match) return Rc95LdrCorruptData;
            Match = D;
        }
    }
    if (!Match) return Rc95LdrNotFound;
    N = strlen(Match->ArcName);
    Number = Partition->NtPartitionOrdinal;
    do { Reverse[Digits++] = (char)('0' + Number % 10u); Number /= 10u; } while (Number);
    if (N >= Capacity || Capacity - N < 12u + Digits)
        return Rc95LdrBufferTooSmall;
    memcpy(Name, Match->ArcName, N);
    memcpy(Name + N, "partition(", 10u); N += 10u;
    while (Digits) Name[N++] = Reverse[--Digits];
    Name[N++] = ')'; Name[N] = 0;
    return Rc95LdrSuccess;
}

static uint64_t
ProviderPages(size_t Bytes)
{
    return (uint64_t)Bytes / RC95LDR_PHYSMEM_PAGE_SIZE +
           (Bytes % RC95LDR_PHYSMEM_PAGE_SIZE != 0);
}

static RC95LDR_STATUS
ProviderAllocate(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    size_t Bytes,
    uint32_t Flags,
    RC95LDR_PHYSMEM_ALLOCATION **Allocation)
{
    RC95LDR_STATUS Status;
    RC95LDR_PHYSMEM_ALLOCATION *Entry;

    if (!Result || !Allocation || !Bytes ||
        Result->AllocationCount >= RC95LDR_RC95_PROVIDER_ALLOCATION_MAX)
        return Rc95LdrBufferTooSmall;

    Entry = &Result->Allocations[Result->AllocationCount];
    Status = Rc95LdrPhysMemAllocate(&Result->PhysicalMemory,
        ProviderPages(Bytes), 1u,
        RC95LDR_PHYSMEM_ALLOC_CONTIGUOUS |
            RC95LDR_PHYSMEM_ALLOC_ZERO | Flags,
        RC95LDR_PHYSMEM_MAP_WRITABLE | RC95LDR_PHYSMEM_MAP_CACHED,
        Entry);
    if (Status != Rc95LdrSuccess)
        return Status;
    /* RC95's initial page tables and loader ABI use identity-mapped physical
       addresses. Do not publish an allocation whose writable alias would
       disappear or differ at the kernel transition. */
    if ((uint64_t)(uintptr_t)Entry->WritableMapping != Entry->PhysicalBase) {
        Rc95LdrPhysMemRelease(&Result->PhysicalMemory, Entry);
        return Rc95LdrUnsupported;
    }

    ++Result->AllocationCount;
    *Allocation = Entry;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
ProviderTrack(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    uint32_t Kind,
    uint64_t PhysicalBase,
    uint64_t Length)
{
    RC95LDR_STATUS Status;
    RC95LDR_NATIVE_ALLOCATION_SET Set;
    if (!Result || !PhysicalBase || !Length ||
        Result->NativeAllocationCount >= RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return Rc95LdrBufferTooSmall;

    memset(&Set, 0, sizeof(Set));
    Set.Count = Result->NativeAllocationCount;
    if (Set.Count)
        memcpy(Set.Entries, Result->NativeAllocations,
            Set.Count * sizeof(Set.Entries[0]));
    Status = Rc95LdrTrackNativeAllocation(&Set, Kind, PhysicalBase, Length);
    if (Status != Rc95LdrSuccess)
        return Status;
    memcpy(Result->NativeAllocations, Set.Entries,
        Set.Count * sizeof(Set.Entries[0]));
    Result->NativeAllocationCount = Set.Count;
    return Rc95LdrSuccess;
}


static RC95LDR_STATUS
ProviderTrackAllocation(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    uint32_t Kind,
    const RC95LDR_PHYSMEM_ALLOCATION *Allocation)
{
    uint64_t Length;
    if (!Allocation || Allocation->PageCount >
        UINT64_MAX / RC95LDR_PHYSMEM_PAGE_SIZE)
        return Rc95LdrInvalidParameter;
    Length = Allocation->PageCount * RC95LDR_PHYSMEM_PAGE_SIZE;
    return ProviderTrack(Result, Kind, Allocation->PhysicalBase, Length);
}

static void *
ProviderHeapTake(uint8_t *Heap, size_t Capacity, size_t *Offset,
                 size_t Bytes, size_t Alignment)
{
    size_t Aligned;
    if (!Heap || !Offset || !Alignment || (Alignment & (Alignment - 1u)) ||
        *Offset > SIZE_MAX - (Alignment - 1u))
        return NULL;
    Aligned = (*Offset + Alignment - 1u) & ~(Alignment - 1u);
    if (Aligned > Capacity || Bytes > Capacity - Aligned)
        return NULL;
    *Offset = Aligned + Bytes;
    return Heap + Aligned;
}

static const RC95LDR_LOADED_MODULE *
ProviderFindModule(const RC95LDR_NATIVE_LOADER_INPUT *Input, uint32_t Flag)
{
    uint32_t Index;
    if (!Input || !Input->Modules)
        return NULL;
    for (Index = 0; Index < Input->ModuleCount; ++Index)
        if (Input->Modules[Index].Flags & Flag)
            return &Input->Modules[Index];
    return NULL;
}

/* The first baseline is constructed before the hive driver transaction.
 * Rebuild the inactive native root after admission so late driver pages get
 * their PE protections and the retained ramdisk is explicitly mapped. */
static RC95LDR_STATUS
ProviderFinalizePageTables(void *Context,
    const RC95LDR_NATIVE_PREPARE_REQUEST *Request,
    const RC95LDR_LOADED_MODULE *Modules, uint32_t ModuleCount,
    uint64_t ConfigurationBase, uint64_t ConfigurationLength)
{
    RC95LDR_NATIVE_ALLOCATION_SET FinalAllocations;
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Context;
    RC95LDR_PHYSMEM_ALLOCATION *Arena = NULL;
    size_t Index, Used = 0;
    uint64_t Root = 0;
    RC95LDR_STATUS Status;

    if (!Result || !Request || !Modules || !ModuleCount ||
        Result->AllocationCount > RC95LDR_RC95_PROVIDER_ALLOCATION_MAX ||
        !Result->PageTableRoot)
        return Rc95LdrInvalidParameter;
    for (Index = 0; Index < Result->AllocationCount; ++Index) {
        if (Result->Allocations[Index].PhysicalBase == Result->PageTableRoot) {
            Arena = &Result->Allocations[Index];
            break;
        }
    }
    if (!Arena)
        return Rc95LdrInvalidImage;
    if (!ConfigurationBase || !ConfigurationLength ||
        !Request->NativeAllocations ||
        Request->NativeAllocationCount >= RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return Rc95LdrInvalidParameter;
    memset(&FinalAllocations, 0, sizeof(FinalAllocations));
    FinalAllocations.Count = Request->NativeAllocationCount;
    memcpy(FinalAllocations.Entries, Request->NativeAllocations,
        FinalAllocations.Count * sizeof(FinalAllocations.Entries[0]));
    /* The tree is already reserved in nativeprepare's final memory map;
       append its physical extent only to the page-table build input. */
    FinalAllocations.Entries[FinalAllocations.Count].Kind = RC95LDR_ALLOC_METADATA;
    FinalAllocations.Entries[FinalAllocations.Count].MemoryType = LoaderMemoryData;
    FinalAllocations.Entries[FinalAllocations.Count].PhysicalBase = ConfigurationBase;
    FinalAllocations.Entries[FinalAllocations.Count++].Length = ConfigurationLength;
    Status = Rc95LdrBuildBaselinePageTables(NULL, Result->BaseInput.Architecture,
        &Result->CpuInformation, NULL, Arena, Modules, ModuleCount,
        FinalAllocations.Entries, FinalAllocations.Count,
        Request->FirmwareMemoryRanges, Request->FirmwareMemoryRangeCount,
        &Used, &Root);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Root != Result->PageTableRoot || !Result->ArchitectureState ||
        !Used || Used > Arena->MappingLength)
        return Rc95LdrInvalidImage;
    if (Result->BaseInput.Architecture == Rc95LdrNtArchI386) {
        if (Result->BaseInput.FirmwareIsUefi)
            (void)Rc95LdrReserveI386EfiRuntimeTables(Arena, &Used,
                Result->CpuInformation.PagingMode);
        Result->ArchitectureState->I386PageTableBytes = Used;
    } else if (Result->BaseInput.Architecture == Rc95LdrNtArchAmd64 &&
               Result->BaseInput.FirmwareIsUefi) {
        /* Optional firmware support must not prevent normal boot. */
        (void)Rc95LdrReserveAmd64EfiRuntimeTables(Arena, &Used);
    }
    /* Architecture state and the register frame already reference this
     * exact physical root; never silently replace it with another. */
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS BeginNativeDriverTransaction(void *Context, uint64_t Id)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Context;
    if (!Result || !Id || Result->BootDriverCount || Result->DriverTransactionId)
        return Rc95LdrInvalidParameter;
    Result->DriverTransactionId = Id;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS AttestNativeDriverAllocation(void *Context,
    uint64_t Id, uint64_t AllocationId, uint64_t VirtualBase,
    uint64_t PhysicalBase, uint64_t ImageSize, uint64_t AllocationSize)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result = Context;
    const RC95LDR_LOADED_MODULE *Module;
    uint64_t Generation = 0;
    if (!Result || !Id || Id != Result->DriverTransactionId ||
        !AllocationId || AllocationId > Result->BootDriverCount ||
        AllocationId > RC95LDR_MODULE_MAX || !Result->NativeRequest.ValidateModuleAllocation)
        return Rc95LdrInvalidParameter;
    Module = &Result->BootDriverModules[AllocationId - 1u];
    if (Module->ImageBase != VirtualBase || Module->PhysicalBase != PhysicalBase ||
        Module->ImageSize != ImageSize || Module->PhysicalSize != AllocationSize)
        return Rc95LdrInvalidImage;
    if (!Result->WinloadPlatform ||
        Result->WinloadPlatform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        Result->WinloadPlatform->StructureSize < sizeof(RC95LDR_WINLOAD_PLATFORM) ||
        !Result->WinloadPlatform->AttestAllocationTransaction ||
        Result->WinloadPlatform->AttestAllocationTransaction(
            Result->WinloadPlatform->Context, Id, PhysicalBase, AllocationSize) != Rc95LdrSuccess)
        return Rc95LdrInvalidImage;
    if (!Result->WinloadPlatform->QueryAllocationGeneration ||
        Result->WinloadPlatform->QueryAllocationGeneration(Result->WinloadPlatform->Context,
            Id, PhysicalBase, AllocationSize, &Generation) != Rc95LdrSuccess ||
        !Generation || Generation != Result->BootDriverGenerations[AllocationId - 1u])
        return Rc95LdrInvalidImage;
    return Result->NativeRequest.ValidateModuleAllocation(
        Result->NativeRequest.AllocationValidationContext, VirtualBase,
        PhysicalBase, ImageSize, AllocationSize);
}

static RC95LDR_STATUS RollbackNativeBootDrivers(void *Context)
{
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result =
        (RC95LDR_RC95_NATIVE_PROVIDER_RESULT *)Context;
    /* HAL is also provider-owned when loaded by this provider. The
       existing release routine clears ownership flags and is idempotent. */
    return Rc95LdrRc95NativeReleaseBootDrivers(Result);
}

RC95LDR_STATUS
Rc95LdrReleaseRc95NativeInput(
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    uint32_t Index;
    RC95LDR_STATUS Status;
    if (!Result)
        return Rc95LdrInvalidParameter;
    if (Result->StructureSize != sizeof(*Result) ||
        Result->Version != RC95LDR_RC95_PROVIDER_VERSION ||
        Result->AllocationCount > RC95LDR_RC95_PROVIDER_ALLOCATION_MAX) {
        memset(Result, 0, sizeof(*Result));
        return Rc95LdrSuccess;
    }

    /* Boot-driver resources exist only after a platform has been bound.
     * A zero-driver partial preparation must still roll back its shared
     * firmware reservation ledger without attempting driver teardown. */
    if (Result->WinloadPlatform || Result->BootDriverCount)
    {
        Status = Rc95LdrRc95NativeReleaseBootDrivers(Result);
        if (Status != Rc95LdrSuccess) return Status;
    }
    Rc95LdrRc95NativeReleaseSupportModules(Result);
    Rc95LdrRc95NativeReleaseHalModule(Result);
    if (Result->SharedAllocationSetMerged &&
        Result->SharedNativeAllocationSet)
        *Result->SharedNativeAllocationSet =
            Result->SharedNativeAllocationSetBefore;
    for (Index = Result->AllocationCount; Index > 0; --Index)
        Rc95LdrPhysMemRelease(&Result->PhysicalMemory,
            &Result->Allocations[Index - 1u]);
    memset(Result, 0, sizeof(*Result));
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrPrepareRc95NativeInput(
    const RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    RC95LDR_STATUS Status;
    RC95LDR_PHYSMEM_ALLOCATION *StackAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *PageTableAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *HeapAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *MetadataAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *LoaderBlockAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *BiosStateAllocation = NULL;
    RC95LDR_PHYSMEM_ALLOCATION *I386TablesAllocation = NULL;
    RC95LDR_RC95_CPU_INFO Cpu;
    RC95LDR_RC95_CPU_STATE *CpuState;
    void *I386Tables = NULL;
    RC95LDR_RC95_ARCH_STATE *ArchState;
    RC95LDR_RC95_PERCPU_STATE *PerCpu;
    RC95LDR_RC95_SCHEDULER_STATE *Scheduler;
    RC95LDR_ARCH_REGISTER_FRAME *RegisterFrame;
    RC95LDR_NATIVE_LOADER_INPUT BaseInput;
    RC95LDR_NATIVE_PREPARE_REQUEST *Request;
    const RC95LDR_LOADED_MODULE *Kernel, *Hal;
    uint8_t *Heap;
    size_t HeapOffset = 0;
    uint64_t PageTableRoot = 0;
    size_t PaeMappingCount = 0;
    size_t PageTableStorageUsed = 0;
    uint32_t AllocationFlags = 0;

    if (!Input || !Result ||
        Input->StructureSize < sizeof(*Input) ||
        Input->Version != RC95LDR_RC95_PROVIDER_VERSION ||
        !Input->Profile || Input->Profile->OsFamily != Rc95LdrOsRc95 ||
        !Input->BaseInput ||
        Input->BaseInput->StructureSize < sizeof(*Input->BaseInput) ||
        Input->BaseInput->Version != RC95LDR_NATIVE_LOADER_INPUT_VERSION ||
        !Input->SystemHive || !Input->SystemHiveSize ||
        !Input->SystemHivePhysicalBase || !Input->SystemHiveAllocationSize ||
        Input->SystemHiveSize > Input->SystemHiveAllocationSize ||
        (uint64_t)(uintptr_t)Input->SystemHive != Input->SystemHivePhysicalBase ||
        (Input->SystemHivePhysicalBase & 0xfffu) ||
        (Input->SystemHiveAllocationSize & 0xfffu) ||
        (!Input->LoadBootDriver &&
         !(Input->BootFileProvider && Input->SelectedInstallation &&
           Input->WinloadPlatform)) ||
        (!Input->BootFileProvider && Input->LoadBootDriver &&
         (!Input->RollbackBootDrivers || !Input->BeginDriverTransaction ||
          !Input->AttestDriverAllocation)) ||
        !Input->ValidateModuleAllocation ||
        !Input->PhysicalMemory ||
        !Input->FirmwareRanges ||
        !Input->FirmwareRangeCount ||
        Input->FirmwareRangeCount > RC95LDR_MEMORYMAP_MAX_RAW ||
        !Input->Metadata.Nls.AnsiData || !Input->Metadata.Nls.AnsiSize ||
        !Input->Metadata.Nls.OemData || !Input->Metadata.Nls.OemSize ||
        !Input->Metadata.Nls.UnicodeData || !Input->Metadata.Nls.UnicodeSize ||
        /* A diskless ISO/WIM boot has no ARC disk signatures to report. */
        (Input->Metadata.DiskCount && !Input->Metadata.Disks) ||
        Input->Metadata.DiskCount > RC95LDR_ARC_DISK_MAX ||
        !Input->BootDevice || !Input->BootDevice[0] ||
        !Input->HalDevice || !Input->HalDevice[0] ||
        !Input->SystemRoot || !Input->SystemRoot[0] ||
        !Input->PlatformInventory.MapPhysical ||
        !Input->PlatformInventory.ReadPciConfig)
        return Rc95LdrInvalidParameter;
    if ((Input->BootFileProvider || Input->SelectedInstallation ||
         Input->WinloadPlatform) &&
        (!Input->BootFileProvider || !Input->SelectedInstallation ||
         !Input->WinloadPlatform ||
         Input->BootFileProvider->StructureSize <
             sizeof(*Input->BootFileProvider) ||
         !Input->BootFileProvider->VolumeContext ||
         !Input->BootFileProvider->Open ||
         !Input->BootFileProvider->GetFileInformation ||
         !Input->BootFileProvider->Read ||
         !Input->BootFileProvider->Seek ||
         !Input->BootFileProvider->Close ||
         Input->WinloadPlatform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
         Input->WinloadPlatform->StructureSize <
             offsetof(RC95LDR_WINLOAD_PLATFORM, ValidateAllocationExtent) +
             sizeof(Input->WinloadPlatform->ValidateAllocationExtent) ||
         !Input->WinloadPlatform->AllocatePages ||
         !Input->WinloadPlatform->FreePages ||
         !Input->WinloadPlatform->ValidateAllocationExtent ||
         Input->WinloadPlatform->StructureSize < sizeof(RC95LDR_WINLOAD_PLATFORM) ||
         !Input->WinloadPlatform->SetAllocationTransaction ||
         !Input->WinloadPlatform->AttestAllocationTransaction ||
         !Input->WinloadPlatform->QueryAllocationGeneration))
        return Rc95LdrInvalidParameter;

    memset(Result, 0, sizeof(*Result));
    Result->StructureSize = sizeof(*Result);
    Result->Version = RC95LDR_RC95_PROVIDER_VERSION;
    Result->PhysicalMemory = *Input->PhysicalMemory;
    Result->BootFileProvider = Input->BootFileProvider;
    if (Input->SelectedInstallation) {
        Result->ActiveInstallation = *Input->SelectedInstallation;
        Result->InputInstallation = &Result->ActiveInstallation;
    }
    Result->WinloadPlatform = Input->WinloadPlatform;
    Result->BootGraphicsProgress = Input->BootGraphicsProgress;
    Result->BootGraphicsProgressContext = Input->BootGraphicsProgressContext;
    BaseInput = *Input->BaseInput;
    if (Input->SystemHiveSize > UINT32_MAX ||
        Input->Profile->StructureSize < sizeof(*Input->Profile) ||
        Input->Profile->Version != RC95LDR_OS_PROFILE_VERSION ||
        BaseInput.ModuleCount > RC95LDR_MODULE_MAX || !BaseInput.Modules ||
        !Input->KernelVirtualBase || !Input->KernelPhysicalBase ||
        !Input->KernelImageSize || !Input->KernelAllocationSize ||
        Input->KernelAllocationSize < Input->KernelImageSize ||
        !Input->KernelEntry || Input->KernelImageSize > UINT32_MAX ||
        !Input->KernelPeSections ||
        !Input->KernelPeSectionCount ||
        Input->KernelPeSectionCount > RC95LDR_PE_MAX_SECTIONS ||
        !Input->KernelPeSizeOfHeaders ||
        (Input->KernelVirtualBase & 0xfffu) ||
        (Input->KernelPhysicalBase & 0xfffu) ||
        (Input->KernelAllocationSize & 0xfffu) ||
        Input->KernelVirtualBase > UINT64_MAX - Input->KernelImageSize ||
        Input->KernelEntry < Input->KernelVirtualBase ||
        Input->KernelEntry >= Input->KernelVirtualBase + Input->KernelImageSize ||
        Input->KernelPhysicalBase > UINT64_MAX - Input->KernelAllocationSize)
        return Rc95LdrInvalidParameter;
    Result->Profile = *Input->Profile;
    if (Input->Profile->Firmware == Rc95LdrFirmwareUefi &&
        !Input->SharedNativeAllocationSet)
        return Rc95LdrInvalidParameter;
    memcpy(Result->Modules, BaseInput.Modules,
        BaseInput.ModuleCount * sizeof(Result->Modules[0]));
    BaseInput.Modules = Result->Modules;

    Status = Rc95LdrNormalizeRc95NativeMachine(&BaseInput);
    if (Status != Rc95LdrSuccess)
        return Status;
    if ((BaseInput.Architecture == Rc95LdrNtArchAmd64 && sizeof(void *) != 8u) ||
        (BaseInput.Architecture == Rc95LdrNtArchI386 && sizeof(void *) != 4u))
        return Rc95LdrUnsupported;

    {
        uint32_t KernelCount = 0, HalCount = 0, ModuleIndex;
        for (ModuleIndex = 0; ModuleIndex < BaseInput.ModuleCount; ++ModuleIndex) {
            RC95LDR_LOADED_MODULE *M = &Result->Modules[ModuleIndex];
            if (M->Flags & RC95LDR_MODULE_KERNEL) {
                ++KernelCount;
                M->ImageBase = Input->KernelVirtualBase;
                M->PhysicalBase = Input->KernelPhysicalBase;
                M->ImageSize = Input->KernelImageSize;
                M->PhysicalSize = Input->KernelAllocationSize;
                M->EntryPoint = Input->KernelEntry;
                M->PeSections = Input->KernelPeSections;
                M->PeSectionCount = Input->KernelPeSectionCount;
                M->PeSizeOfHeaders = Input->KernelPeSizeOfHeaders;
            }
            if (M->Flags & RC95LDR_MODULE_HAL)
                ++HalCount;
        }
        if (KernelCount != 1u || HalCount != 1u)
            return Rc95LdrInvalidImage;
        for (ModuleIndex = 0; ModuleIndex < BaseInput.ModuleCount; ++ModuleIndex) {
            const RC95LDR_LOADED_MODULE *M = &Result->Modules[ModuleIndex];
            if (!M->ImageBase || !M->ImageSize || M->ImageSize > UINT32_MAX ||
                !M->PeSections || !M->PeSectionCount ||
                M->PeSectionCount > RC95LDR_PE_MAX_SECTIONS ||
                !M->PeSizeOfHeaders || M->PeSizeOfHeaders > M->ImageSize ||
                !M->PhysicalBase || !M->PhysicalSize ||
                (M->ImageBase & 0xfffu) || (M->PhysicalBase & 0xfffu) ||
                (M->PhysicalSize & 0xfffu) ||
                M->ImageBase > UINT64_MAX - M->ImageSize ||
                M->PhysicalBase > UINT64_MAX - M->PhysicalSize ||
                (M->EntryPoint &&
                 (M->EntryPoint < M->ImageBase ||
                  M->EntryPoint >= M->ImageBase + M->ImageSize)) ||
                Input->ValidateModuleAllocation(
                    Input->AllocationValidationContext, M->ImageBase,
                    M->PhysicalBase, M->ImageSize, M->PhysicalSize) !=
                    Rc95LdrSuccess)
                return Rc95LdrInvalidImage;
        }
    }
    Kernel = ProviderFindModule(&BaseInput, RC95LDR_MODULE_KERNEL);
    Hal = ProviderFindModule(&BaseInput, RC95LDR_MODULE_HAL);
    if (!Kernel || !Hal || !Kernel->ImageBase || !Kernel->EntryPoint ||
        !Kernel->ImageSize || !Kernel->PhysicalBase || !Kernel->PhysicalSize ||
        !Hal->ImageBase || !Hal->ImageSize || !Hal->PhysicalBase ||
        !Hal->PhysicalSize)
        return Rc95LdrInvalidImage;
    if (Input->ValidateModuleAllocation(Input->AllocationValidationContext,
            Kernel->ImageBase, Kernel->PhysicalBase, Kernel->ImageSize,
            Kernel->PhysicalSize) != Rc95LdrSuccess)
        return Rc95LdrInvalidImage;

    if (Input->Profile->Firmware == Rc95LdrFirmwareUefi) {
        if (!Input->FirmwareSystemTable || !Input->FirmwareRuntimeServices ||
            !Input->FirmwareMapAddress || !Input->FirmwareMapSize ||
            !Input->FirmwareMapDescriptorSize ||
            Input->FirmwareMapSize % Input->FirmwareMapDescriptorSize ||
            !Input->UefiMapPhysicalBase || !Input->UefiMapAllocationSize ||
            Input->FirmwareMapAddress != Input->UefiMapPhysicalBase ||
            Input->FirmwareMapSize > Input->UefiMapAllocationSize ||
            (Input->UefiMapPhysicalBase & 0xfffu) ||
            (Input->UefiMapAllocationSize & 0xfffu))
            return Rc95LdrInvalidParameter;
        {
            size_t MapIndex;
            int FoundMap = 0;
            if (Input->SharedNativeAllocationSet->Count >
                RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
                return Rc95LdrInvalidParameter;
            for (MapIndex = 0;
                 MapIndex < Input->SharedNativeAllocationSet->Count;
                 ++MapIndex) {
                const RC95LDR_NATIVE_ALLOCATION *A =
                    &Input->SharedNativeAllocationSet->Entries[MapIndex];
                if (A->Kind == RC95LDR_ALLOC_UEFI_MAP &&
                    A->MemoryType == LoaderMemoryData &&
                    A->PhysicalBase == Input->UefiMapPhysicalBase &&
                    A->Length == Input->UefiMapAllocationSize)
                    FoundMap = 1;
            }
            if (!FoundMap)
                return Rc95LdrInvalidParameter;
        }
    } else if (Input->Profile->Firmware == Rc95LdrFirmwareBios) {
        if (!Input->BiosFirmwareState || Input->BiosFirmwareStateSize < 16u ||
            Input->BiosFirmwareStateVersion != 1u ||
            Input->BiosFirmwareStateSize > (1024u * 1024u))
            return Rc95LdrInvalidParameter;
    } else {
        return Rc95LdrUnsupported;
    }

    memset(&Cpu, 0, sizeof(Cpu));
    Cpu.StructureSize = sizeof(Cpu);
    Cpu.Version = RC95LDR_RC95_CPU_INFO_VERSION;
    Status = Input->QueryCpu ?
        Input->QueryCpu(Input->CpuContext, BaseInput.Architecture, &Cpu) :
        Rc95LdrQueryX86Cpu(NULL, BaseInput.Architecture, &Cpu);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (BaseInput.Architecture == Rc95LdrNtArchI386 &&
        !Input->QueryCpu &&
        !Input->PaeWindow.VirtualBase && !Input->PaeWindow.Length) {
#ifdef _X86PAE_
        /* A PAE build must not silently boot with a two-level CR3. */
        if (Cpu.PagingMode != RC95LDR_CPU_PAGING_I386_PAE ||
            (Cpu.FeatureFlags & (RC95LDR_CPU_FEATURE_MSR | RC95LDR_CPU_FEATURE_NX)) !=
                (RC95LDR_CPU_FEATURE_MSR | RC95LDR_CPU_FEATURE_NX))
            return Rc95LdrUnsupported;
#else
        /* The shipped IA-32 kernel uses two-level PTEs. A CPU advertising
           PAE is not evidence that this OS image was built for PAE. */
        Cpu.PagingMode = RC95LDR_CPU_PAGING_I386_NONPAE;
        Cpu.PhysicalAddressBits = Cpu.VirtualAddressBits = 32u;
#endif
    }
    if (Cpu.StructureSize < sizeof(Cpu) ||
        Cpu.Version != RC95LDR_RC95_CPU_INFO_VERSION ||
        !(Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_CPUID) ||
        !(Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_CX8) ||
        !Cpu.PhysicalAddressBits || Cpu.PhysicalAddressBits > 52u)
        return Rc95LdrUnsupported;
    if (BaseInput.Architecture == Rc95LdrNtArchAmd64) {
        if (ProviderCheckAmd64Cpu(&Cpu) != Rc95LdrSuccess)
            return Rc95LdrUnsupported;
        /* CPUID describes the maximum supported virtual-address width,
           not the active paging format. When built for LA57 (ntkrla57.exe),
           require and preserve 57-bit addressing; otherwise keep the
           four-level PML4 width (48 bits). */
#if defined(_AMD64_LA57_)
        if (Cpu.VirtualAddressBits < 57u)
            return Rc95LdrUnsupported;
        Cpu.VirtualAddressBits = 57u;
#else
        Cpu.VirtualAddressBits = 48u;
#endif
    } else if (!(Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_TSC)) {
        /* The native IA-32 kernel reads TSC at its first entry point. */
        return Rc95LdrUnsupported;
    } else if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
        if (!(Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_PAE) ||
            Cpu.PhysicalAddressBits < 32u)
            return Rc95LdrUnsupported;
        /* Keep the 32-bit provider's own pointer-backed allocations below
           4 GiB; the PAE kernel page tables can map high RAM separately. */
        AllocationFlags |= RC95LDR_PHYSMEM_ALLOC_BELOW_4GB;
    } else if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_NONPAE) {
        if (Cpu.PhysicalAddressBits != 32u)
            return Rc95LdrUnsupported;
        AllocationFlags |= RC95LDR_PHYSMEM_ALLOC_BELOW_4GB;
    } else {
        return Rc95LdrUnsupported;
    }
    Result->CpuInformation = Cpu;
    Result->PaeWindow = Input->PaeWindow;

    Status = ProviderAllocate(Result, RC95_PROVIDER_STACK_BYTES,
        AllocationFlags, &StackAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;
    Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_LOADER_STACK,
        StackAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;

    Status = ProviderAllocate(Result, RC95_PROVIDER_PAGETABLE_BYTES,
        AllocationFlags, &PageTableAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;
    Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_PAGE_TABLES,
        PageTableAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;

    Status = ProviderAllocate(Result, RC95_PROVIDER_HEAP_BYTES,
        AllocationFlags, &HeapAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;
    Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_LOADER_HEAP,
        HeapAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;

    Status = ProviderAllocate(Result, RC95_PROVIDER_METADATA_BYTES,
        AllocationFlags, &MetadataAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;
    Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_NLS,
        MetadataAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;

    Status = ProviderAllocate(Result, RC95LDR_RC95_LOADER_BLOCK_ALLOCATION_SIZE,
        AllocationFlags, &LoaderBlockAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;
    Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_LOADER_BLOCK,
        LoaderBlockAllocation);
    if (Status != Rc95LdrSuccess) goto Failure;

    if (Input->Profile->Firmware == Rc95LdrFirmwareBios) {
        Status = ProviderAllocate(Result, Input->BiosFirmwareStateSize,
            AllocationFlags, &BiosStateAllocation);
        if (Status != Rc95LdrSuccess) goto Failure;
        if (BiosStateAllocation->MappingLength < Input->BiosFirmwareStateSize) {
            Status = Rc95LdrBufferTooSmall;
            goto Failure;
        }
        memcpy(BiosStateAllocation->WritableMapping, Input->BiosFirmwareState,
            Input->BiosFirmwareStateSize);
        Status = ProviderTrackAllocation(Result,
            RC95LDR_ALLOC_BIOS_FIRMWARE_STATE, BiosStateAllocation);
        if (Status != Rc95LdrSuccess) goto Failure;
        Result->BiosFirmwareStateAddress =
            (uint64_t)(uintptr_t)BiosStateAllocation->WritableMapping;
        Result->BiosFirmwareStateSize = Input->BiosFirmwareStateSize;
        Result->BiosFirmwareStateVersion = Input->BiosFirmwareStateVersion;
    }

    Status = ProviderTrack(Result, RC95LDR_ALLOC_REGISTRY,
        Input->SystemHivePhysicalBase, Input->SystemHiveAllocationSize);
    if (Status != Rc95LdrSuccess) goto Failure;
    if (Input->Profile->Firmware == Rc95LdrFirmwareUefi) {
        Status = ProviderTrack(Result, RC95LDR_ALLOC_UEFI_MAP,
            Input->UefiMapPhysicalBase, Input->UefiMapAllocationSize);
        if (Status != Rc95LdrSuccess) goto Failure;
    }

    Heap = (uint8_t *)HeapAllocation->WritableMapping;
    /* The architecture handoff ABI requires both RC95 processor-control
       records to begin on distinct physical-page boundaries. */
    PerCpu = (RC95LDR_RC95_PERCPU_STATE *)ProviderHeapTake(
        Heap, HeapAllocation->MappingLength, &HeapOffset, sizeof(*PerCpu),
        RC95LDR_PHYSMEM_PAGE_SIZE);
    Scheduler = (RC95LDR_RC95_SCHEDULER_STATE *)ProviderHeapTake(
        Heap, HeapAllocation->MappingLength, &HeapOffset, sizeof(*Scheduler),
        RC95LDR_PHYSMEM_PAGE_SIZE);
    ArchState = (RC95LDR_RC95_ARCH_STATE *)ProviderHeapTake(
        Heap, HeapAllocation->MappingLength, &HeapOffset, sizeof(*ArchState), 64u);
    CpuState = (RC95LDR_RC95_CPU_STATE *)ProviderHeapTake(
        Heap, HeapAllocation->MappingLength, &HeapOffset, sizeof(*CpuState), 64u);
    RegisterFrame = (RC95LDR_ARCH_REGISTER_FRAME *)ProviderHeapTake(
        Heap, HeapAllocation->MappingLength, &HeapOffset,
        sizeof(*RegisterFrame), 16u);
    if (!PerCpu || !Scheduler || !ArchState || !CpuState || !RegisterFrame) {
        Status = Rc95LdrBufferTooSmall;
        goto Failure;
    }

    if (BaseInput.Architecture == Rc95LdrNtArchI386) {
        /* NTOSKRNL continues using the bootstrap GDT, IDT, KPCR and TSS
           after MmFreeLoaderBlock reclaims LoaderOsloaderHeap. Keep these
           live hardware tables in their own LoaderMemoryData allocation. */
        Status = ProviderAllocate(Result, RC95LDR_I386_BOOT_TABLES_BYTES,
            AllocationFlags, &I386TablesAllocation);
        if (Status != Rc95LdrSuccess) goto Failure;
        Status = ProviderTrackAllocation(Result, RC95LDR_ALLOC_I386_BOOT_TABLES,
            I386TablesAllocation);
        if (Status != Rc95LdrSuccess) goto Failure;
        I386Tables = I386TablesAllocation->WritableMapping;
    }
    Result->StackBase = (uint64_t)(uintptr_t)StackAllocation->WritableMapping;
    Result->StackSize = StackAllocation->MappingLength;
    Result->StackPointer = (Result->StackBase + Result->StackSize) & ~15ULL;
    Result->LoaderBlockPhysicalBase = LoaderBlockAllocation->PhysicalBase;
    Result->MetadataPhysicalBase = MetadataAllocation->PhysicalBase;

    PerCpu->Signature = RC95LDR_RC95_PERCPU_SIGNATURE;
    PerCpu->Size = sizeof(*PerCpu);
    PerCpu->Version = 1u;
    PerCpu->ProcessorId = Cpu.ProcessorId;
    PerCpu->HardwareId = Cpu.HardwareId;
    PerCpu->KernelStackBase = Result->StackBase;
    PerCpu->KernelStackSize = Result->StackSize;
    PerCpu->FeatureFlags = Cpu.FeatureFlags;

    Scheduler->Signature = RC95LDR_RC95_SCHED_SIGNATURE;
    Scheduler->Size = sizeof(*Scheduler);
    Scheduler->Version = 1u;
    Scheduler->ProcessorCount = 1u;
    /* Thread objects and queue links are kernel-owned and are deliberately
       left empty until RC95-OS initializes its idle thread after entry. */
    Scheduler->IdleStackBase = Result->StackBase;
    Scheduler->IdleStackSize = Result->StackSize;
    Scheduler->Quantum = 10u;
    Scheduler->Flags = 1u; /* RC95 scheduler must finish idle-thread bootstrap. */
    PerCpu->Flags = 1u;    /* Bootstrap processor; APs are not yet online. */

    CpuState->Signature = RC95LDR_RC95_CPU_SIGNATURE;
    CpuState->Size = sizeof(*CpuState);
    CpuState->Version = 2u;
    CpuState->ProcessorId = Cpu.ProcessorId;
    CpuState->FeatureFlags = Cpu.FeatureFlags;
    CpuState->PhysicalAddressBits = Cpu.PhysicalAddressBits;
    memcpy(CpuState->Vendor, Cpu.Vendor, sizeof(Cpu.Vendor));
    CpuState->PagingMode = Cpu.PagingMode;
    CpuState->VirtualAddressBits = Cpu.VirtualAddressBits;
    CpuState->Leaf1Ecx = Cpu.Leaf1Ecx;
    CpuState->Leaf1Edx = Cpu.Leaf1Edx;
    CpuState->Leaf7Ebx = Cpu.Leaf7Ebx;
    CpuState->Leaf7Ecx = Cpu.Leaf7Ecx;
    CpuState->Leaf7Edx = Cpu.Leaf7Edx;
    CpuState->ExtendedLeaf1Ecx = Cpu.ExtendedLeaf1Ecx;
    CpuState->ExtendedLeaf1Edx = Cpu.ExtendedLeaf1Edx;
    CpuState->ProcessorFamily = Cpu.ProcessorFamily;
    CpuState->ProcessorModel = Cpu.ProcessorModel;
    CpuState->ProcessorStepping = Cpu.ProcessorStepping;
    CpuState->MaxBasicLeaf = Cpu.MaxBasicLeaf;
    CpuState->MaxExtendedLeaf = Cpu.MaxExtendedLeaf;
    CpuState->ProcessorSignature = Cpu.ProcessorSignature;
    CpuState->InitialStackPointer = Result->StackPointer;
    CpuState->InitialInstructionPointer = Kernel->EntryPoint;

    if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE &&
        (Input->PaeWindow.VirtualBase || Input->PaeWindow.Length)) {
        if (!Input->PaeWindow.VirtualBase || !Input->PaeWindow.Length ||
            (Input->PaeWindow.VirtualBase & 0xfffu) ||
            (Input->PaeWindow.Length & 0xfffu) ||
            Input->PaeWindow.VirtualBase >= 0x100000000ULL ||
            Input->PaeWindow.Length > 0x100000000ULL -
                Input->PaeWindow.VirtualBase) {
            Status = Rc95LdrInvalidParameter;
            goto Failure;
        }
        Status = Rc95LdrBuildI386PaeWindowMappings(&Cpu,
            &Input->PaeWindow, BaseInput.Modules, BaseInput.ModuleCount,
            Result->NativeAllocations, Result->NativeAllocationCount,
            Input->FirmwareRanges, Input->FirmwareRangeCount,
            Result->PaeMappings, RC95LDR_PAE_WINDOW_MAPPING_MAX,
            &PaeMappingCount);
        if (Status != Rc95LdrSuccess) goto Failure;
        Result->PaeMappingCount = PaeMappingCount;
    } else if (Input->PaeWindow.VirtualBase || Input->PaeWindow.Length) {
        Status = Rc95LdrInvalidParameter;
        goto Failure;
    }
    Status = (Input->BuildPageTables ? Input->BuildPageTables :
        Rc95LdrBuildBaselinePageTables)(
        Input->BuildPageTables ? Input->PageTableContext : NULL,
        BaseInput.Architecture, &Cpu,
        Input->PaeWindow.VirtualBase ? &Input->PaeWindow : NULL,
        PageTableAllocation, BaseInput.Modules,
        BaseInput.ModuleCount, Result->NativeAllocations,
        Result->NativeAllocationCount, Input->FirmwareRanges,
        Input->FirmwareRangeCount, &PageTableStorageUsed, &PageTableRoot);
    if (Status != Rc95LdrSuccess) goto Failure;
    /* A successful callback must have built a complete root page inside the
       consumed portion of the supplied arena. Reject empty, truncated,
       unaligned or out-of-arena results before modifying its page tables. */
    if (!PageTableRoot ||
        (PageTableRoot & (RC95LDR_PHYSMEM_PAGE_SIZE - 1u)) ||
        PageTableStorageUsed < RC95LDR_PHYSMEM_PAGE_SIZE ||
        (PageTableStorageUsed & (RC95LDR_PHYSMEM_PAGE_SIZE - 1u)) ||
        PageTableStorageUsed > PageTableAllocation->MappingLength ||
        PageTableRoot < PageTableAllocation->PhysicalBase ||
        PageTableRoot - PageTableAllocation->PhysicalBase >
            PageTableStorageUsed - RC95LDR_PHYSMEM_PAGE_SIZE) {
        Status = Rc95LdrInvalidImage;
        goto Failure;
    }
    if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE &&
        Input->PaeWindow.VirtualBase) {
        Status = Rc95LdrInstallI386PaeWindowMappings(&Cpu,
            &Result->PaeWindow, Result->PaeMappings,
            Result->PaeMappingCount, PageTableAllocation, PageTableRoot,
            &PageTableStorageUsed);
        if (Status != Rc95LdrSuccess) goto Failure;
    }
    if (PageTableStorageUsed > PageTableAllocation->MappingLength ||
        (PageTableStorageUsed & (RC95LDR_PHYSMEM_PAGE_SIZE - 1u))) {
        Status = Rc95LdrInvalidImage;
        goto Failure;
    }
    Result->PageTableRoot = PageTableRoot;

    ArchState->Signature = RC95LDR_RC95_ARCH_SIGNATURE;
    ArchState->Size = sizeof(*ArchState);
    ArchState->Version = 2u;
    ArchState->Architecture = BaseInput.Architecture;
    ArchState->PageTableRoot = PageTableRoot;
    ArchState->KernelEntry = Kernel->EntryPoint;
    ArchState->LoaderBlock =
        (uint64_t)(uintptr_t)LoaderBlockAllocation->WritableMapping;
    ArchState->StackBase = Result->StackBase;
    ArchState->StackSize = Result->StackSize;
    ArchState->StackPointer = Result->StackPointer;
    ArchState->PhysicalAddressBits = Cpu.PhysicalAddressBits;
    ArchState->FeatureFlags = Cpu.FeatureFlags;
    ArchState->PagingMode = Cpu.PagingMode;
    ArchState->VirtualAddressBits = Cpu.VirtualAddressBits;
    if (I386Tables) {
        ArchState->I386BootTables = (uint64_t)(uintptr_t)I386Tables;
        ArchState->I386BootTablesVirtual = ArchState->I386BootTables;
        ArchState->I386BootTablesSize = RC95LDR_I386_BOOT_TABLES_BYTES;
        ArchState->I386PageTableBase = PageTableAllocation->PhysicalBase;
        ArchState->I386PageTableBytes = PageTableStorageUsed;
        if ((Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_NONPAE ||
             (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE && !Input->PaeWindow.VirtualBase)) &&
            Kernel->PhysicalBase < RC95LDR_RC95_I386_BOOT_LIMIT &&
            Kernel->ImageBase == RC95LDR_RC95_I386_BOOT_BASE + Kernel->PhysicalBase)
            ArchState->I386BootTablesVirtual += RC95LDR_RC95_I386_BOOT_BASE;
    }

    PerCpu->SchedulerState = (uint64_t)(uintptr_t)Scheduler;
    PerCpu->CpuState = (uint64_t)(uintptr_t)CpuState;
    PerCpu->ArchitectureState = (uint64_t)(uintptr_t)ArchState;
    Result->PerCpu = PerCpu;
    Result->Scheduler = Scheduler;
    Result->ArchitectureState = ArchState;
    Result->CpuState = CpuState;

    memset(&Result->ArchitectureHandoff, 0,
        sizeof(Result->ArchitectureHandoff));
    Result->ArchitectureHandoff.StructureSize =
        sizeof(Result->ArchitectureHandoff);
    Result->ArchitectureHandoff.Version =
        RC95LDR_ARCH_HANDOFF_INPUT_VERSION;
    Result->ArchitectureHandoff.Architecture = BaseInput.Architecture;
    Result->ArchitectureHandoff.StackBase = Result->StackBase;
    Result->ArchitectureHandoff.StackSize = Result->StackSize;
    Result->ArchitectureHandoff.StackPointer = Result->StackPointer;
    Result->ArchitectureHandoff.PageTableRoot = PageTableRoot;
    Result->ArchitectureHandoff.ArchitectureState =
        (uint64_t)(uintptr_t)ArchState;
    Result->ArchitectureHandoff.CpuState = (uint64_t)(uintptr_t)CpuState;
    Result->ArchitectureHandoff.KernelEntry = Kernel->EntryPoint;
    Result->ArchitectureHandoff.LoaderBlockArgument =
        (uint64_t)(uintptr_t)LoaderBlockAllocation->WritableMapping;
    Result->ArchitectureHandoff.RegisterFrameBuffer = RegisterFrame;
    Result->ArchitectureHandoff.RegisterFrameCapacity =
        sizeof(*RegisterFrame);
    Result->ArchitectureHandoff.EnableNx =
        (Cpu.PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE &&
         (Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_NX) &&
         (Cpu.FeatureFlags & RC95LDR_CPU_FEATURE_MSR)) ? 1u : 0u;
    if (BaseInput.Architecture == Rc95LdrNtArchAmd64) {
        Result->ArchitectureHandoff.ProcessorControl.Rc95Amd64.Signature =
            RC95LDR_RC95_PROCESSOR_STATE_SIGNATURE;
        Result->ArchitectureHandoff.ProcessorControl.Rc95Amd64.PerCpuDataAddress =
            (uint64_t)(uintptr_t)PerCpu;
        Result->ArchitectureHandoff.ProcessorControl.Rc95Amd64.PerCpuDataSize =
            sizeof(*PerCpu);
        Result->ArchitectureHandoff.ProcessorControl.Rc95Amd64.SchedulerStateAddress =
            (uint64_t)(uintptr_t)Scheduler;
        Result->ArchitectureHandoff.ProcessorControl.Rc95Amd64.SchedulerStateSize =
            sizeof(*Scheduler);
    } else {
        Result->ArchitectureHandoff.ProcessorControl.Rc95I386.Signature =
            RC95LDR_RC95_PROCESSOR_STATE_SIGNATURE;
        Result->ArchitectureHandoff.ProcessorControl.Rc95I386.PerCpuDataAddress =
            (uint64_t)(uintptr_t)PerCpu;
        Result->ArchitectureHandoff.ProcessorControl.Rc95I386.PerCpuDataSize =
            sizeof(*PerCpu);
        Result->ArchitectureHandoff.ProcessorControl.Rc95I386.SchedulerStateAddress =
            (uint64_t)(uintptr_t)Scheduler;
        Result->ArchitectureHandoff.ProcessorControl.Rc95I386.SchedulerStateSize =
            sizeof(*Scheduler);
    }

    Result->MetadataInput = Input->Metadata;
    Result->MetadataInput.StructureSize = sizeof(Result->MetadataInput);
    Result->MetadataInput.Version = RC95LDR_METADATA_VERSION;
    Result->MetadataInput.Buffer = MetadataAllocation->WritableMapping;
    Result->MetadataInput.BufferSize = MetadataAllocation->MappingLength;

    Result->Rc95LoaderStateInput.StructureSize =
        sizeof(Result->Rc95LoaderStateInput);
    Result->Rc95LoaderStateInput.Version =
        RC95LDR_RC95_LOADERSTATE_VERSION;
    Result->Rc95LoaderStateInput.PhysicalMemory = &Result->PhysicalMemory;

    memset(&Result->NativeRequest, 0, sizeof(Result->NativeRequest));
    Request = &Result->NativeRequest;
    Request->StructureSize = sizeof(*Request);
    Request->Version = RC95LDR_NATIVE_PREPARE_VERSION;
    Request->Profile = &Result->Profile;
    if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_NONPAE)
        Request->PhysicalMemoryLimit = UINT64_C(0x100000000);
    else if (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE &&
             !Input->PaeWindow.VirtualBase)
        Request->PhysicalMemoryLimit = Cpu.PhysicalAddressBits <= 33 ?
            (UINT64_C(1) << Cpu.PhysicalAddressBits) : RC95LDR_RC95_I386_PAE_MEMORY_LIMIT;
    if (BaseInput.Architecture == Rc95LdrNtArchAmd64) {
        Request->CheckAmd64CpuSupport = ProviderCheckAmd64Cpu;
        Request->CpuFeatureContext = &Result->CpuInformation;
    }
    if ((BaseInput.Architecture == Rc95LdrNtArchAmd64 ||
         (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_NONPAE ||
          (Cpu.PagingMode == RC95LDR_CPU_PAGING_I386_PAE && !Input->PaeWindow.VirtualBase))) &&
        !Input->BuildPageTables) {
        Request->FinalizePageTables = ProviderFinalizePageTables;
        Request->FinalizePageTablesContext = Result;
    }
    Request->BaseInput = &Result->BaseInput;
    Request->SystemHiveBytes = Input->SystemHive;
    Request->SystemHiveSize = Input->SystemHiveSize;
    Request->SystemHiveAllocationSize = Input->SystemHiveAllocationSize;
    Request->LoaderBlockBuffer = LoaderBlockAllocation->WritableMapping;
    Request->LoaderBlockCapacity = LoaderBlockAllocation->MappingLength;
    if (Input->BootFileProvider) {
        Request->LoadBootDriver = Rc95LdrRc95NativeLoadBootDriver;
        if (BaseInput.Architecture == Rc95LdrNtArchI386 ||
            BaseInput.Architecture == Rc95LdrNtArchAmd64)
            Request->BindBootDriverImports = Rc95LdrRc95NativeBindBootDriverImports;
        Request->RollbackBootDrivers = RollbackNativeBootDrivers;
        Request->BeginDriverTransaction = BeginNativeDriverTransaction;
        Request->AttestDriverAllocation = AttestNativeDriverAllocation;
        Request->DriverLoadContext = Result;
    } else {
        Request->LoadBootDriver = Input->LoadBootDriver;
        Request->RollbackBootDrivers = Input->RollbackBootDrivers;
        Request->BeginDriverTransaction = Input->BeginDriverTransaction;
        Request->AttestDriverAllocation = Input->AttestDriverAllocation;
        Request->DriverLoadContext = Input->DriverLoadContext;
    }
    Request->ValidateModuleAllocation = Input->ValidateModuleAllocation;
    Request->AllocationValidationContext = Input->AllocationValidationContext;
    Request->BootResourceModule = Input->BootResourceModule;
    Request->FirmwareSystemTable = Input->FirmwareSystemTable;
    Request->Rc95LoaderStateInput = &Result->Rc95LoaderStateInput;
    Request->ArchitectureHandoffInput = &Result->ArchitectureHandoff;
    /* The adapter passes a stack-local ProviderInput. Keep the inventory
     * descriptor in the transaction result until native preparation ends. */
    Result->PlatformInventoryInput = Input->PlatformInventory;
    Request->PlatformInventoryInput = &Result->PlatformInventoryInput;
    Request->MetadataInput = &Result->MetadataInput;
    Request->NativeAllocations = Result->NativeAllocations;
    Request->NativeAllocationCount = Result->NativeAllocationCount;
    Request->MemoryReservations = &Result->MemoryReservations;
    Request->FirmwareMemoryRanges = Input->FirmwareRanges;
    Request->FirmwareMemoryRangeCount = Input->FirmwareRangeCount;
    Request->KernelPhysicalBase = Kernel->PhysicalBase;
    Request->KernelPhysicalSize = Kernel->PhysicalSize;
    Request->BiosFirmwareStateAddress = Result->BiosFirmwareStateAddress;
    Request->BiosFirmwareStateSize = Result->BiosFirmwareStateSize;
    Request->BiosFirmwareStateVersion = Result->BiosFirmwareStateVersion;
    if (BiosStateAllocation) {
        Request->BiosFirmwareStatePhysicalBase = BiosStateAllocation->PhysicalBase;
        Request->BiosFirmwareStateAllocationSize =
            BiosStateAllocation->PageCount * RC95LDR_PHYSMEM_PAGE_SIZE;
    }
    if (Input->Profile->Firmware == Rc95LdrFirmwareUefi) {
        BaseInput.FirmwareIsUefi = 1u;
        BaseInput.FirmwareSystemTable = Input->FirmwareSystemTable;
        BaseInput.VirtualEfiRuntimeServices = Input->FirmwareRuntimeServices;
        BaseInput.FirmwareMapAddress = Input->FirmwareMapAddress;
        BaseInput.FirmwareMapSize = Input->FirmwareMapSize;
        BaseInput.FirmwareMapDescriptorSize = Input->FirmwareMapDescriptorSize;
        Request->FirmwareSystemTable = Input->FirmwareSystemTable;
    } else {
        BaseInput.FirmwareIsUefi = 0u;
        BaseInput.FirmwareSystemTable = 0;
        BaseInput.VirtualEfiRuntimeServices = 0;
        BaseInput.FirmwareMapAddress = 0;
        BaseInput.FirmwareMapSize = 0;
        BaseInput.FirmwareMapDescriptorSize = 0;
        Request->FirmwareSystemTable = 0;
    }
    BaseInput.RegistryBase = Input->SystemHive;
    BaseInput.RegistryLength = (uint32_t)Input->SystemHiveSize;
    BaseInput.ConfigurationRoot = 0;
    BaseInput.NlsData = 0;
    BaseInput.ArcDiskInformation = 0;
    if (Input->BootDevice) BaseInput.ArcBootDevice = Input->BootDevice;
    if (Input->HalDevice) BaseInput.ArcHalDevice = Input->HalDevice;
    if (Input->SystemRoot) BaseInput.NtBootPath = Input->SystemRoot;
    if (Input->LoadOptions) BaseInput.LoadOptions = Input->LoadOptions;
    if (Input->SelectedInstallation &&
        (Input->SelectedInstallation->BootOptionsCharacters ||
         Input->SelectedInstallation->KernelSwitches[0])) {
        /* Preserve explicitly supplied legacy options, then append mapped
         * BCD switches using the same case-insensitive key deduplication. */
        if (BaseInput.LoadOptions && BaseInput.LoadOptions[0]) {
            size_t Ch;
            for (Ch = 0; Ch < RC95LDR_MAX_BCD_STRING_CHARS - 1 &&
                 BaseInput.LoadOptions[Ch]; ++Ch)
                Result->ActiveInstallation.BootOptionsUtf16[Ch] =
                    (uint8_t)BaseInput.LoadOptions[Ch];
            if (BaseInput.LoadOptions[Ch]) {
                Status = Rc95LdrBufferTooSmall;
                goto Failure;
            }
            Result->ActiveInstallation.BootOptionsUtf16[Ch] = 0;
            Result->ActiveInstallation.BootOptionsCharacters = (uint32_t)Ch;
        }
        Status = Rc95LdrBuildKernelLoadOptions(&Result->ActiveInstallation,
            Result->BcdLoadOptions, sizeof(Result->BcdLoadOptions));
        if (Status != Rc95LdrSuccess) goto Failure;
        BaseInput.LoadOptions = Result->BcdLoadOptions;
    }

    /* Preserve the selected BCD object identity independently of Default.
       The private token is appended only to RC95's native handoff, never
       to the stored load-options element. Direct/WIM fallback requests
       without an actual BCD object do not advertise a current entry. */
    if (BaseInput.LoadOptions) {
        size_t Ch = 0;
        while (Ch < RC95_BCD_CURRENT_OPTIONS_LIMIT && BaseInput.LoadOptions[Ch]) ++Ch;
        if (Ch == RC95_BCD_CURRENT_OPTIONS_LIMIT ||
            Rc95BcdCurrentScan(BaseInput.LoadOptions, Ch, NULL) != 0) {
            Status = Rc95LdrCorruptData;
            goto Failure;
        }
    }
    if (Input->SelectedInstallation) {
        const RC95BCD_GUID *Id = &Result->ActiveInstallation.BootEntryId;
        char Guid[39];
        if (Rc95BcdCurrentFormat(Id->Data1, Id->Data2, Id->Data3, Id->Data4, Guid)) {
            if (!Rc95BcdCurrentAppend(BaseInput.LoadOptions, Result->BcdLoadOptions,
                                      sizeof(Result->BcdLoadOptions), Guid)) {
                Status = Rc95LdrCorruptData;
                goto Failure;
            }
            BaseInput.LoadOptions = Result->BcdLoadOptions;
        }
    }

    Result->BaseInput = BaseInput;
    Request->BaseInput = &Result->BaseInput;

    /* Preserve the UEFI frontend's map allocation and merge all allocations
       owned by this RC95 provider into the same ledger before osload publishes
       the native request. */
    if (Input->SharedNativeAllocationSet) {
        RC95LDR_NATIVE_ALLOCATION_SET Shared =
            *Input->SharedNativeAllocationSet;
        size_t AllocationIndex;
        Result->SharedNativeAllocationSet =
            Input->SharedNativeAllocationSet;
        Result->SharedNativeAllocationSetBefore = Shared;
        Result->SharedAllocationSetMerged = 1u;
        for (AllocationIndex = 0;
             AllocationIndex < Result->NativeAllocationCount;
             ++AllocationIndex) {
            const RC95LDR_NATIVE_ALLOCATION *A =
                &Result->NativeAllocations[AllocationIndex];
            Status = Rc95LdrTrackNativeAllocation(&Shared, A->Kind,
                A->PhysicalBase, A->Length);
            if (Status != Rc95LdrSuccess)
                goto Failure;
        }
        *Input->SharedNativeAllocationSet = Shared;
        Request->NativeAllocations = Shared.Entries;
        Request->NativeAllocationCount = Shared.Count;
    }

    return Rc95LdrSuccess;

Failure:
    {
        RC95LDR_STATUS CleanupStatus = Rc95LdrReleaseRc95NativeInput(Result);
        return CleanupStatus != Rc95LdrSuccess ? CleanupStatus : Status;
    }
}


static RC95LDR_STATUS
ProviderValidateModuleAllocation(
    void *Opaque, uint64_t VirtualBase, uint64_t PhysicalBase,
    uint64_t ImageSize, uint64_t AllocationSize)
{
    const RC95LDR_WINLOAD_PLATFORM *Platform =
        (const RC95LDR_WINLOAD_PLATFORM *)Opaque;
    if (!Platform ||
        Platform->StructureSize <
            offsetof(RC95LDR_WINLOAD_PLATFORM, ValidateAllocationExtent) +
            sizeof(Platform->ValidateAllocationExtent) ||
        !Platform->ValidateAllocationExtent)
        return Rc95LdrUnsupported;
    return Platform->ValidateAllocationExtent(Platform->Context,
        VirtualBase, PhysicalBase, ImageSize, AllocationSize);
}

RC95LDR_STATUS
Rc95LdrRc95NativeBuildPreparation(
    void *Opaque,
    const RC95LDR_WINLOAD_REQUEST *WinloadRequest,
    uint64_t KernelVirtualBase,
    uint64_t KernelPhysicalBase,
    uint64_t KernelImageSize,
    uint64_t KernelAllocationSize,
    uint64_t KernelEntry,
    RC95LDR_NATIVE_PREPARE_REQUEST *PrepareRequest)
{
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Context =
        (RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *)Opaque;
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT ProviderInput;
    RC95LDR_WINDOWS_INSTALLATION ActiveInstallation;
    char BoundBootArc[128], BoundHalArc[128];
    RC95LDR_NATIVE_LOADER_INPUT BaseInput;
    RC95LDR_LOADED_MODULE BaseModules[RC95LDR_MODULE_MAX];
    RC95LDR_LOADED_MODULE LoadedHal;
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *HalLoadContext;
    RC95LDR_OS_IDENTITY Identity;
    RC95LDR_STATUS Status;
    uint32_t ModuleIndex, HalCount = 0;
    int HalLoadedHere = 0;

    if (!PrepareRequest) return Rc95LdrInvalidParameter;
    memset(PrepareRequest, 0, sizeof(*PrepareRequest));
    if (sizeof(void *) == 4u)
        PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_INPUT;
    if (!Context || !Context->Input || !Context->Input->Profile ||
        !Context->Result || !WinloadRequest ||
        WinloadRequest->StructureSize < sizeof(*WinloadRequest) ||
        WinloadRequest->OsFamily != Rc95LdrOsRc95 ||
        WinloadRequest->Firmware != Context->Input->Profile->Firmware ||
        WinloadRequest->BootEntryKind != Rc95LdrEntryRc95Winload)
        return Rc95LdrInvalidParameter;

    memset(&Identity, 0, sizeof(Identity));
    Identity.StructureSize = sizeof(Identity);
    Identity.Version = RC95LDR_OS_PROFILE_VERSION;
    Identity.OsFamily = WinloadRequest->OsFamily;
    Identity.Firmware = WinloadRequest->Firmware;
    Identity.BootEntry = (RC95LDR_BOOT_ENTRY_KIND)WinloadRequest->BootEntryKind;
    Identity.OsMajorVersion = WinloadRequest->OsMajorVersion;
    Identity.OsMinorVersion = WinloadRequest->OsMinorVersion;
    Identity.OsBuildNumber = WinloadRequest->OsBuildNumber;
    Status = Rc95LdrSelectOsProfile(&Identity, &Context->Profile);
    if (Status != Rc95LdrSuccess)
        return Status;

    if (Context->Result->StructureSize ==
            sizeof(*Context->Result) &&
        Context->Result->Version == RC95LDR_RC95_PROVIDER_VERSION) {
        Status = Rc95LdrReleaseRc95NativeInput(Context->Result);
        if (Status != Rc95LdrSuccess) return Status;
    }

    Rc95LdrReleaseAcquiredBootMetadata(Context->Input->PhysicalMemory,
        &Context->AcquiredMetadata);
    ProviderInput = *Context->Input;
    if (!ProviderInput.SystemRoot) {
        size_t N = 0;
        const uint16_t *Root = WinloadRequest->SystemRoot;
        if (!Root || Root[0] != '\\') return Rc95LdrInvalidParameter;
        while (N < RC95LDR_MAX_SYSTEM_ROOT_CHARS && Root[N]) {
            uint16_t Ch = Root[N];
            if (Ch < 32u || Ch > 126u || Ch == ':' || Ch == '/' ||
                Ch == '*' || Ch == '?' || Ch == '"')
                return Rc95LdrInvalidParameter;
            Context->SystemRootPath[N++] = (char)Ch;
        }
        if (N == RC95LDR_MAX_SYSTEM_ROOT_CHARS)
            return Rc95LdrBufferTooSmall;
        Context->SystemRootPath[N] = 0;
        ProviderInput.SystemRoot = Context->SystemRootPath;
    }
    ProviderInput.Profile = &Context->Profile;
    ProviderInput.KernelVirtualBase = KernelVirtualBase;
    ProviderInput.KernelPhysicalBase = KernelPhysicalBase;
    ProviderInput.KernelImageSize = KernelImageSize;
    ProviderInput.KernelAllocationSize = KernelAllocationSize;
    ProviderInput.KernelEntry = KernelEntry;
    ProviderInput.KernelPeSections = WinloadRequest->KernelPeSections;
    ProviderInput.KernelPeSectionCount = WinloadRequest->KernelPeSectionCount;
    ProviderInput.KernelPeSizeOfHeaders = WinloadRequest->KernelPeSizeOfHeaders;
    ProviderInput.BootGraphicsProgress = WinloadRequest->BootGraphicsProgress;
    ProviderInput.BootGraphicsProgressContext = WinloadRequest->BootGraphicsProgressContext;
    if (!ProviderInput.BootFileProvider)
        ProviderInput.BootFileProvider = Rc95LdrGetFileProvider();
    if (!ProviderInput.SelectedInstallation &&
        ProviderInput.BootFileProvider) {
        size_t RootLength = 0;
        if (!WinloadRequest->SystemRoot)
            return Rc95LdrInvalidParameter;
        memset(&ActiveInstallation, 0, sizeof(ActiveInstallation));
        while (RootLength < RC95LDR_MAX_SYSTEM_ROOT_CHARS &&
               WinloadRequest->SystemRoot[RootLength]) {
            ActiveInstallation.SystemRootUtf16[RootLength] =
                WinloadRequest->SystemRoot[RootLength];
            ++RootLength;
        }
        if (!RootLength || RootLength >= RC95LDR_MAX_SYSTEM_ROOT_CHARS)
            return Rc95LdrInvalidImage;
        ActiveInstallation.SystemRootCharacters = (uint32_t)RootLength;
        ProviderInput.SelectedInstallation = &ActiveInstallation;
    }

    /*
     * The selected kernel is already mapped by osload. Complete the module
     * set here: if the caller did not pre-populate the HAL record, load the
     * selected WinloadRequest->HalPath through the same PE mapper used for
     * boot-start drivers. The helper records the allocator-returned extent;
     * the common module validator below attests it through the platform
     * allocation ledger before page tables or the loader block can consume it.
     */
    if (!ProviderInput.BaseInput) {
        memset(&BaseInput, 0, sizeof(BaseInput));
        memset(&BaseModules[0], 0, sizeof(BaseModules[0]));
        BaseInput.StructureSize = sizeof(BaseInput);
        BaseInput.Version = RC95LDR_NATIVE_LOADER_INPUT_VERSION;
        BaseInput.OsMajorVersion = WinloadRequest->OsMajorVersion;
        BaseInput.OsMinorVersion = WinloadRequest->OsMinorVersion;
        BaseInput.OsBuildNumber = WinloadRequest->OsBuildNumber;
        BaseInput.Architecture = sizeof(void *) == 8u ?
            Rc95LdrNtArchAmd64 : Rc95LdrNtArchI386;
        BaseInput.FirmwareIsUefi =
            WinloadRequest->Firmware == Rc95LdrFirmwareUefi;
        BaseModules[0].ImageBase = KernelVirtualBase;
        BaseModules[0].PhysicalBase = KernelPhysicalBase;
        BaseModules[0].ImageSize = KernelImageSize;
        BaseModules[0].PhysicalSize = KernelAllocationSize;
        BaseModules[0].EntryPoint = KernelEntry;
        BaseModules[0].Flags = RC95LDR_MODULE_KERNEL;
        BaseModules[0].Path = "ntoskrnl.exe";
        BaseModules[0].PeSections = WinloadRequest->KernelPeSections;
        BaseModules[0].PeSectionCount = WinloadRequest->KernelPeSectionCount;
        BaseModules[0].PeSizeOfHeaders = WinloadRequest->KernelPeSizeOfHeaders;
        BaseInput.ModuleCount = 1u;
        BaseInput.Modules = BaseModules;
    } else {
        if (ProviderInput.BaseInput->StructureSize < sizeof(*ProviderInput.BaseInput) ||
            ProviderInput.BaseInput->Version != RC95LDR_NATIVE_LOADER_INPUT_VERSION ||
            ProviderInput.BaseInput->ModuleCount > RC95LDR_MODULE_MAX ||
            !ProviderInput.BaseInput->Modules)
            return Rc95LdrInvalidParameter;
        BaseInput = *ProviderInput.BaseInput;
        memcpy(BaseModules, BaseInput.Modules,
            BaseInput.ModuleCount * sizeof(BaseModules[0]));
        BaseInput.Modules = BaseModules;
    }
    /* Establish the machine before the HAL and dependency PE loads,
       and carry it through the final native loader-block construction. */
    Status = Rc95LdrNormalizeRc95NativeMachine(&BaseInput);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (WinloadRequest->RamdiskSdiFlags == 2u &&
        WinloadRequest->WimImageIndex) {
        ProviderInput.BootDevice = "ramdisk(0)";
        ProviderInput.HalDevice = "ramdisk(0)";
    }
    else {
        /* BIOS and UEFI must both supply a resolved installation.
         * Never substitute a caller-provided default ARC path. */
        if (!ProviderInput.SelectedInstallation ||
            !ProviderInput.SelectedInstallation->OsPartition.Style ||
            !ProviderInput.SelectedInstallation->BootPartition.Style)
            return Rc95LdrNotFound;
        Status = ProviderBindArcPartition(&ProviderInput.Metadata,
            &ProviderInput.SelectedInstallation->OsPartition,
            BoundBootArc, sizeof(BoundBootArc));
        if (Status != Rc95LdrSuccess) return Status;
        Status = ProviderBindArcPartition(&ProviderInput.Metadata,
            &ProviderInput.SelectedInstallation->BootPartition,
            BoundHalArc, sizeof(BoundHalArc));
        if (Status != Rc95LdrSuccess) return Status;
        ProviderInput.BootDevice = BoundBootArc;
        ProviderInput.HalDevice = BoundHalArc;
    }
    {
        uint32_t KernelCount = 0;
        for (ModuleIndex = 0; ModuleIndex < BaseInput.ModuleCount; ++ModuleIndex) {
            RC95LDR_LOADED_MODULE *M = &BaseModules[ModuleIndex];
            if (M->Flags & RC95LDR_MODULE_HAL) ++HalCount;
            if (M->Flags & RC95LDR_MODULE_KERNEL) {
                ++KernelCount;
                /* The freshly mapped kernel is authoritative, including when
                   the provider supplied a base module list. */
                M->ImageBase = KernelVirtualBase;
                M->PhysicalBase = KernelPhysicalBase;
                M->ImageSize = KernelImageSize;
                M->PhysicalSize = KernelAllocationSize;
                M->EntryPoint = KernelEntry;
                M->PeSections = WinloadRequest->KernelPeSections;
                M->PeSectionCount = WinloadRequest->KernelPeSectionCount;
                M->PeSizeOfHeaders = WinloadRequest->KernelPeSizeOfHeaders;
            }
        }
        if (KernelCount != 1u || HalCount > 1u)
            return Rc95LdrInvalidImage;
    }

    HalLoadContext = &Context->HalScratch;
    memset(HalLoadContext, 0, sizeof(*HalLoadContext));
    HalLoadContext->BaseInput = BaseInput;
    HalLoadContext->BootFileProvider = ProviderInput.BootFileProvider;
    HalLoadContext->InputInstallation = ProviderInput.SelectedInstallation;
    HalLoadContext->WinloadPlatform = ProviderInput.WinloadPlatform;
    HalLoadContext->BootGraphicsProgress = ProviderInput.BootGraphicsProgress;
    HalLoadContext->BootGraphicsProgressContext = ProviderInput.BootGraphicsProgressContext;
    PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_HAL;
    if (HalCount == 0u) {
        if (BaseInput.ModuleCount >= RC95LDR_MODULE_MAX)
            return Rc95LdrBufferTooSmall;
        if (!WinloadRequest->HalPath || !ProviderInput.BootFileProvider ||
            !ProviderInput.WinloadPlatform ||
            !ProviderInput.SelectedInstallation)
            return Rc95LdrNotFound;

        Status = Rc95LdrRc95NativeLoadHalModule(HalLoadContext,
            WinloadRequest->HalPath, &LoadedHal);
        if (Status != Rc95LdrSuccess)
            return Status;
        BaseModules[BaseInput.ModuleCount++] = LoadedHal;
        BaseInput.Modules = BaseModules;
        HalLoadedHere = 1;
    } else if (Rc95LdrWinloadRequiresBootContract(ProviderInput.WinloadPlatform)) {
        /* A platform-provided HAL cannot bypass the production boot check. */
        for (ModuleIndex = 0; ModuleIndex < BaseInput.ModuleCount; ++ModuleIndex) {
            if (BaseModules[ModuleIndex].Flags & RC95LDR_MODULE_HAL) {
                Status = Rc95LdrWinloadValidateResidentHal(
                    ProviderInput.WinloadPlatform, &BaseModules[ModuleIndex],
                    (uint16_t)BaseInput.MachineType);
                if (Status != Rc95LdrSuccess) return Status;
            }
        }
    }

    PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_KERNEL;
    if (WinloadRequest->KernelImportsDeferred) {
        /* Bind only after both images are mapped, before building page
           tables or handing any module to the operating system. */
        HalLoadContext->BaseInput = BaseInput;
        HalLoadContext->WinloadPlatform = ProviderInput.WinloadPlatform;
        if ((BaseInput.Architecture != Rc95LdrNtArchAmd64 &&
             BaseInput.Architecture != Rc95LdrNtArchI386) ||
            !ProviderInput.WinloadPlatform ||
            !ProviderInput.WinloadPlatform->ValidateAllocationExtent ||
            ProviderInput.WinloadPlatform->ValidateAllocationExtent(
                ProviderInput.WinloadPlatform->Context, KernelVirtualBase,
                KernelPhysicalBase, KernelImageSize, KernelAllocationSize) !=
                Rc95LdrSuccess)
            Status = Rc95LdrInvalidImage;
        else {
            RC95LDR_BGFX_FRAMEBUFFER BootDisplay;
            int LinearBootVideo = BaseInput.FirmwareIsUefi ||
                Rc95LdrWinloadAcquireFramebuffer(ProviderInput.WinloadPlatform,
                    WinloadRequest, &BootDisplay) == Rc95LdrSuccess;
            PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_KERNEL_DLLS;
            Status = Rc95LdrRc95NativeLoadKernelSupport(HalLoadContext,
                BaseModules, &BaseInput.ModuleCount, KernelPhysicalBase,
                KernelImageSize, LinearBootVideo);
            if (Status == Rc95LdrSuccess) {
                PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_IMPORTS;
                Status = Rc95LdrRc95NativeBindKernelImports(HalLoadContext,
                    KernelVirtualBase, KernelImageSize);
            }
        }
        if (Status != Rc95LdrSuccess) {
            Rc95LdrRc95NativeReleaseSupportModules(HalLoadContext);
            if (HalLoadedHere)
                Rc95LdrRc95NativeReleaseHalModule(HalLoadContext);
            return Status;
        }
    }
    if (BaseInput.Architecture != Rc95LdrNtArchI386)
        PrepareRequest->ProviderFailureDetail = 0;
    if (WinloadRequest->BootGraphicsProgress)
        WinloadRequest->BootGraphicsProgress(WinloadRequest->BootGraphicsProgressContext);
    ProviderInput.BaseInput = &BaseInput;
    if (ProviderInput.WinloadPlatform &&
        ProviderInput.WinloadPlatform->StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ValidateAllocationExtent) +
            sizeof(ProviderInput.WinloadPlatform->ValidateAllocationExtent) &&
        ProviderInput.WinloadPlatform->ValidateAllocationExtent) {
        ProviderInput.ValidateModuleAllocation =
            ProviderValidateModuleAllocation;
        ProviderInput.AllocationValidationContext =
            (void *)ProviderInput.WinloadPlatform;
    }

    if (BaseInput.Architecture == Rc95LdrNtArchI386)
        PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_METADATA;
    if (!ProviderInput.SystemHive && !ProviderInput.Metadata.Nls.AnsiData &&
        !ProviderInput.Metadata.Nls.OemData && !ProviderInput.Metadata.Nls.UnicodeData) {
        Status = Rc95LdrAcquireNativeBootMetadata(&ProviderInput,
            WinloadRequest->SystemRoot, &Context->AcquiredMetadata);
        if (Status != Rc95LdrSuccess) {
            Rc95LdrRc95NativeReleaseSupportModules(HalLoadContext);
            if (HalLoadedHere)
                Rc95LdrRc95NativeReleaseHalModule(HalLoadContext);
            return Status;
        }
    }
    if (WinloadRequest->BootGraphicsProgress)
        WinloadRequest->BootGraphicsProgress(WinloadRequest->BootGraphicsProgressContext);
    if (BaseInput.Architecture == Rc95LdrNtArchI386 ||
        BaseInput.Architecture == Rc95LdrNtArchAmd64)
        PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_BOOT_DLLS;
    if ((BaseInput.Architecture == Rc95LdrNtArchAmd64 ||
         BaseInput.Architecture == Rc95LdrNtArchI386) &&
        ProviderInput.BootFileProvider && ProviderInput.SystemHive) {
        HalLoadContext->BaseInput = BaseInput;
        Status = Rc95LdrRc95NativeLoadBootSupport(HalLoadContext, BaseModules,
            &BaseInput.ModuleCount, ProviderInput.SystemHive, ProviderInput.SystemHiveSize);
        if (Status != Rc95LdrSuccess) {
            if (BaseInput.Architecture == Rc95LdrNtArchI386 ||
                BaseInput.Architecture == Rc95LdrNtArchAmd64)
                memcpy(PrepareRequest->ProviderFailurePath,
                    HalLoadContext->SupportFailurePath,
                    sizeof(PrepareRequest->ProviderFailurePath));
            Rc95LdrReleaseAcquiredBootMetadata(ProviderInput.PhysicalMemory,
                &Context->AcquiredMetadata);
            Rc95LdrRc95NativeReleaseSupportModules(HalLoadContext);
            if (HalLoadedHere) Rc95LdrRc95NativeReleaseHalModule(HalLoadContext);
            return Status;
        }
    }
    /* The frontend snapshot predates WIM loading, kernel/HAL loading and
       metadata acquisition. Refresh it after those operations while boot
       services are still available. Subsequent retained allocations are
       overlaid by the native allocation ledger; the final raw EFI map is
       separately acquired by the strict ExitBootServices loop. */
    if (ProviderInput.Profile->Firmware == Rc95LdrFirmwareUefi &&
        ProviderInput.WinloadPlatform &&
        ProviderInput.WinloadPlatform->StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, GetMemoryMap) +
            sizeof(ProviderInput.WinloadPlatform->GetMemoryMap) &&
        ProviderInput.WinloadPlatform->GetMemoryMap) {
        size_t RangeCount = 0, Index;
        const RC95LDR_WINLOAD_PLATFORM *Platform = ProviderInput.WinloadPlatform;
        Status = Platform->GetMemoryMap(Platform->Context,
            Context->FirmwareMapScratch, RC95LDR_MEMORYMAP_MAX_RAW, &RangeCount);
        if (Status == Rc95LdrSuccess &&
            (!RangeCount || RangeCount > RC95LDR_MEMORYMAP_MAX_RAW))
            Status = Rc95LdrCorruptData;
        if (Status != Rc95LdrSuccess) {
            Rc95LdrReleaseAcquiredBootMetadata(ProviderInput.PhysicalMemory,
                &Context->AcquiredMetadata);
            Rc95LdrRc95NativeReleaseSupportModules(HalLoadContext);
            if (HalLoadedHere) Rc95LdrRc95NativeReleaseHalModule(HalLoadContext);
            return Status;
        }
        for (Index = 0; Index < RangeCount; ++Index) {
            const RC95LDR_WINLOAD_MEMORY_RANGE *Source =
                &Context->FirmwareMapScratch[Index];
            RC95LDR_FIRMWARE_MEMORY_RANGE *Target =
                &Context->RefreshedFirmwareRanges[Index];
            Target->Base = Source->Base;
            Target->Length = Source->Length;
            Target->Kind = Source->Type;
            Target->Attributes = Source->Attributes;
        }
        ProviderInput.FirmwareRanges = Context->RefreshedFirmwareRanges;
        ProviderInput.FirmwareRangeCount = RangeCount;
    }
    if (BaseInput.Architecture == Rc95LdrNtArchI386 ||
        BaseInput.Architecture == Rc95LdrNtArchAmd64)
        PrepareRequest->ProviderFailureDetail = RC95LDR_PREPARE_DETAIL_STATE;
    Status = Rc95LdrPrepareRc95NativeInput(&ProviderInput, Context->Result);
    if (Status != Rc95LdrSuccess) {
        Rc95LdrReleaseAcquiredBootMetadata(ProviderInput.PhysicalMemory,
            &Context->AcquiredMetadata);
        Rc95LdrRc95NativeReleaseSupportModules(HalLoadContext);
        if (HalLoadedHere)
            Rc95LdrRc95NativeReleaseHalModule(HalLoadContext);
        return Status;
    }

    if (WinloadRequest->BootGraphicsProgress)
        WinloadRequest->BootGraphicsProgress(WinloadRequest->BootGraphicsProgressContext);
    if (HalLoadedHere) {
        Context->Result->HalModule = HalLoadContext->HalModule;
        memcpy(Context->Result->HalModulePath, HalLoadContext->HalModulePath,
            sizeof(Context->Result->HalModulePath));
        Context->Result->HalModule.Path = Context->Result->HalModulePath;
        Context->Result->HalModuleLoaded = 1u;
        HalLoadContext->HalModuleLoaded = 0u; /* Ownership moved to Result. */
        for (ModuleIndex = 0;
             ModuleIndex < Context->Result->BaseInput.ModuleCount;
             ++ModuleIndex) {
            if (Context->Result->Modules[ModuleIndex].Flags & RC95LDR_MODULE_HAL)
                Context->Result->Modules[ModuleIndex].Path =
                    Context->Result->HalModulePath;
        }
    }

    /* Move ownership and rebase dynamic dependency paths out of scratch. */
    Context->Result->SupportModuleCount = HalLoadContext->SupportModuleCount;
    memcpy(Context->Result->SupportModules, HalLoadContext->SupportModules,
        sizeof(Context->Result->SupportModules));
    memcpy(Context->Result->SupportModulePaths,HalLoadContext->SupportModulePaths,
        sizeof(Context->Result->SupportModulePaths));
    memcpy(Context->Result->SupportImportsDeferred,HalLoadContext->SupportImportsDeferred,
        sizeof(Context->Result->SupportImportsDeferred));
    {
        uint32_t I,J;
        for (I=0;I<Context->Result->SupportModuleCount;++I) {
            RC95LDR_LOADED_MODULE *Module=&Context->Result->SupportModules[I];
            if (!Context->Result->SupportImportsDeferred[I]) continue;
            Module->Path=Context->Result->SupportModulePaths[I];
            for (J=0;J<Context->Result->BaseInput.ModuleCount;++J)
                if (Context->Result->Modules[J].PhysicalBase==Module->PhysicalBase)
                    Context->Result->Modules[J].Path=Module->Path;
        }
    }
    HalLoadContext->SupportModuleCount = 0;
    memset(HalLoadContext->SupportModules, 0, sizeof(HalLoadContext->SupportModules));

    *PrepareRequest = Context->Result->NativeRequest;
    /* Problem: WIM routing replaces the original provider ARC path.
     * Why: the virtual boot device cannot identify the original media.
     * How: retain the original path as an advisory hint, not proof that
     * the WIM archive was acquired from that device. */
    if (WinloadRequest->RamdiskSdiFlags == 2u &&
        WinloadRequest->WimImageIndex && ProviderInput.SelectedInstallation &&
        ProviderInput.SelectedInstallation->WimSourcePartition.Style) {
        char SourceArc[sizeof(PrepareRequest->WimSourceArcHint)];
        memset(SourceArc, 0, sizeof(SourceArc));
        if (ProviderBindArcPartition(&ProviderInput.Metadata,
                &ProviderInput.SelectedInstallation->WimSourcePartition,
                SourceArc, sizeof(SourceArc)) == Rc95LdrSuccess)
            memcpy(PrepareRequest->WimSourceArcHint, SourceArc, sizeof(SourceArc));
    } else if (WinloadRequest->RamdiskSdiFlags == 2u &&
        WinloadRequest->WimImageIndex && Context->Input->BootDevice) {
        const char *Source = Context->Input->BootDevice;
        size_t N = 0;
        while (N < sizeof(PrepareRequest->WimSourceArcHint) && Source[N]) {
            unsigned char Ch = (unsigned char)Source[N];
            if (!((Ch >= 'a' && Ch <= 'z') || (Ch >= 'A' && Ch <= 'Z') ||
                  (Ch >= '0' && Ch <= '9') || Ch == '(' || Ch == ')'))
                break;
            ++N;
        }
        if (N && N < sizeof(PrepareRequest->WimSourceArcHint) && !Source[N] &&
            memcmp(Source, "ramdisk(", N < 8u ? N : 8u))
            memcpy(PrepareRequest->WimSourceArcHint, Source, N + 1u);
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrRc95NativeReleasePreparation(
    void *Opaque,
    RC95LDR_NATIVE_PREPARE_REQUEST *PrepareRequest)
{
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Context =
        (RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *)Opaque;
    RC95LDR_STATUS Status;
    if (!Context || !Context->Result) return Rc95LdrInvalidParameter;
    Status = Rc95LdrReleaseRc95NativeInput(Context->Result);
    if (Status != Rc95LdrSuccess) return Status;
    if (Context && Context->Input)
        Rc95LdrReleaseAcquiredBootMetadata(Context->Input->PhysicalMemory,
            &Context->AcquiredMetadata);
    if (PrepareRequest)
        memset(PrepareRequest, 0, sizeof(*PrepareRequest));
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrAttachRc95NativeProvider(
    RC95LDR_WINLOAD_PLATFORM *Platform,
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Context)
{
    if (!Platform || !Context ||
        Platform->StructureSize <
            offsetof(RC95LDR_WINLOAD_PLATFORM, NativePreparationContext) +
            sizeof(Platform->NativePreparationContext) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Context->Input || !Context->Result || !Context->Input->Profile ||
        Context->Input->Profile->OsFamily != Rc95LdrOsRc95)
        return Rc95LdrInvalidParameter;
    if (Context->Input->Profile->Firmware == Rc95LdrFirmwareUefi) {
        if (!Platform->NativeAllocationSet ||
            Context->Input->SharedNativeAllocationSet !=
                (RC95LDR_NATIVE_ALLOCATION_SET *)(uintptr_t)
                    Platform->NativeAllocationSet ||
            !Platform->FirmwareSystemTable ||
            !Platform->FirmwareRuntimeServices ||
            Context->Input->FirmwareSystemTable !=
                Platform->FirmwareSystemTable ||
            Context->Input->FirmwareRuntimeServices !=
                Platform->FirmwareRuntimeServices)
            return Rc95LdrInvalidParameter;
    }

    if (Context->Result->StructureSize == sizeof(*Context->Result) &&
        Context->Result->Version == RC95LDR_RC95_PROVIDER_VERSION) {
        RC95LDR_STATUS Status = Rc95LdrRc95NativeReleasePreparation(Context, NULL);
        if (Status != Rc95LdrSuccess) return Status;
    }
    memset(Context->Result, 0, sizeof(*Context->Result));
    memset(&Context->AcquiredMetadata, 0, sizeof(Context->AcquiredMetadata));
    Platform->BuildNativePreparation = Rc95LdrRc95NativeBuildPreparation;
    Platform->ReleaseNativePreparation = Rc95LdrRc95NativeReleasePreparation;
    Platform->NativePreparationContext = Context;
    return Rc95LdrSuccess;
}




