#ifndef _RC95LDR_NATIVE_PREPARE_H_
#define _RC95LDR_NATIVE_PREPARE_H_
#include "rc95ldrloaderblock.h"
#include "rc95ldrsystemhive.h"
#include "rc95ldrhandoff.h"
#include "rc95ldrloaderstate.h"
#include "rc95ldrrc95loaderstate.h"
#include "rc95ldrarchprepare.h"
#include "rc95ldrplatforminventory.h"
#include "rc95ldrmetadata.h"
#include "rc95ldrmemorymap.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_NATIVE_PREPARE_VERSION 27u
/* IA-32 provider failure details (reported only when BuildNativePreparation fails). */
#define RC95LDR_PREPARE_DETAIL_INPUT       0x230u
#define RC95LDR_PREPARE_DETAIL_HAL         0x231u
#define RC95LDR_PREPARE_DETAIL_KERNEL      0x232u
#define RC95LDR_PREPARE_DETAIL_KERNEL_DLLS 0x233u
#define RC95LDR_PREPARE_DETAIL_IMPORTS     0x234u
#define RC95LDR_PREPARE_DETAIL_METADATA    0x235u
#define RC95LDR_PREPARE_DETAIL_BOOT_DLLS   0x236u
#define RC95LDR_PREPARE_DETAIL_STATE       0x237u
typedef struct _RC95LDR_NATIVE_PREPARE_REQUEST RC95LDR_NATIVE_PREPARE_REQUEST;
typedef RC95LDR_STATUS (*RC95LDR_LAUNCH_ROSLOAD)(void *Context, const RC95LDR_NATIVE_PREPARE_REQUEST *Request);
typedef void (*RC95LDR_REPORT_BOOT_ERROR)(void *Context, const char *Message);
/* Platform provider performs CPUID-based AMD64 long-mode detection. */
typedef RC95LDR_STATUS (*RC95LDR_CHECK_AMD64_CPU_SUPPORT)(void *Context);
typedef RC95LDR_STATUS (*RC95LDR_LOAD_HIVE_BOOT_DRIVER)(
    void *Context, const RC95LDR_HIVE_BOOT_DRIVER *Driver,
    RC95LDR_LOADED_MODULE *LoadedModule);
typedef RC95LDR_STATUS (*RC95LDR_VALIDATE_MODULE_ALLOCATION)(
    void *Context, uint64_t VirtualBase, uint64_t PhysicalBase,
    uint64_t ImageSize, uint64_t AllocationSize);
/* Validates the optional resource-only bootres.dll module before loader-list insertion. */
RC95LDR_STATUS Rc95LdrValidateBootResourceModule(
    const RC95LDR_LOADED_MODULE *Module,
    RC95LDR_VALIDATE_MODULE_ALLOCATION ValidateAllocation,
    void *ValidationContext);
/* Optional RC95 bootres handoff policy. A NULL module represents
 * graphicsmodedisabled and leaves the load-order module array unchanged.
 * Invalid/unattested optional resources are omitted without failing boot. */
RC95LDR_STATUS Rc95LdrAppendBootResourceModule(
    const RC95LDR_LOADED_MODULE *Module,
    RC95LDR_VALIDATE_MODULE_ALLOCATION ValidateAllocation,
    void *ValidationContext,
    RC95LDR_LOADED_MODULE *Modules,
    uint32_t *ModuleCount,
    uint32_t ModuleCapacity,
    uint32_t *Added);
struct _RC95LDR_NATIVE_PREPARE_REQUEST {
    uint32_t StructureSize, Version;
    const RC95LDR_OS_PROFILE *Profile;
    const uint16_t *RosLoadPath;
    const RC95LDR_NATIVE_LOADER_INPUT *BaseInput;
    const void *SystemHiveBytes;
    size_t SystemHiveSize;
    uint64_t SystemHiveAllocationSize;
    void *LoaderBlockBuffer;
    size_t LoaderBlockCapacity;
    RC95LDR_LOAD_HIVE_BOOT_DRIVER LoadBootDriver;
    void *DriverLoadContext;
    RC95LDR_VALIDATE_MODULE_ALLOCATION ValidateModuleAllocation;
    void *AllocationValidationContext;
    RC95LDR_LAUNCH_ROSLOAD LaunchRosLoad;
    void *RosLoadContext;
    uint64_t FirmwareSystemTable;
    /* BIOS snapshot virtual handoff address plus its physical reservation. */
    uint64_t BiosFirmwareStateAddress;
    uint32_t BiosFirmwareStateSize, BiosFirmwareStateVersion;
    uint64_t BiosFirmwareStatePhysicalBase, BiosFirmwareStateAllocationSize;
    const RC95LDR_LOADERSTATE_INPUT *LoaderStateInput; /* NT profiles only */
    const RC95LDR_RC95_LOADERSTATE_INPUT *Rc95LoaderStateInput; /* RC95 profile only */
    const RC95LDR_ARCH_HANDOFF_INPUT *ArchitectureHandoffInput;
    const RC95LDR_PLATFORM_INVENTORY_INPUT *PlatformInventoryInput;
    const RC95LDR_METADATA_INPUT *MetadataInput;
    /* Optional synchronous fatal-error display callback; message is ASCII. */
    RC95LDR_REPORT_BOOT_ERROR ReportBootError;
    void *BootErrorContext;
    /* Required only for AMD64 profiles; never queried for I386. */
    RC95LDR_CHECK_AMD64_CPU_SUPPORT CheckAmd64CpuSupport;
    void *CpuFeatureContext;
    /* Physical extents for registry/NLS/heap/stack/page tables/loader block/UEFI map. */
    const RC95LDR_NATIVE_ALLOCATION *NativeAllocations;
    size_t NativeAllocationCount;
    RC95LDR_MEMORY_RESERVATION_SET *MemoryReservations;
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareMemoryRanges;
    size_t FirmwareMemoryRangeCount;
    /* Exact physical allocation returned for the kernel image by AllocatePages. */
    uint64_t KernelPhysicalBase, KernelPhysicalSize; /* allocator-returned physical extent */
    uint64_t RamdiskPhysicalBase, RamdiskAllocationSize;
    uint64_t RamdiskImageOffset, RamdiskImageLength;
    uint32_t WimImageIndex; /* nonzero identifies raw WIM, not a sector disk */
    /* Original provider ARC path, advisory only; never a verified disk ID. */
    char WimSourceArcHint[128];
    const RC95LDR_LOADED_MODULE *BootResourceModule;
    void (*BootGraphicsProgress)(void *);
    void *BootGraphicsProgressContext;
    /* Borrowed identity-mapped firmware surface, serialized before handoff. */
    const struct _RC95LDR_BGFX_FRAMEBUFFER *BootFramebuffer;

    /* Roll back driver allocations made by this attempt, including rejected modules.
     * Must be idempotent; must not release borrowed kernel/HAL/resources. */
    RC95LDR_STATUS (*RollbackBootDrivers)(void *Context);
    /* Begin before acquiring drivers; attest against provider-owned live records,
     * not merely against the module supplied by the preparation core. */
    RC95LDR_STATUS (*BeginDriverTransaction)(void *Context, uint64_t TransactionId);
    RC95LDR_STATUS (*AttestDriverAllocation)(void *Context,
        uint64_t TransactionId, uint64_t AllocationId,
        uint64_t VirtualBase, uint64_t PhysicalBase,
        uint64_t ImageSize, uint64_t AllocationSize);
    /* Optional platform finalization after all modules and backing ranges
     * are admitted. The callback must retain the already published root. */
    RC95LDR_STATUS (*FinalizePageTables)(void *Context,
        const RC95LDR_NATIVE_PREPARE_REQUEST *Request,
        const RC95LDR_LOADED_MODULE *Modules, uint32_t ModuleCount,
        uint64_t ConfigurationBase, uint64_t ConfigurationLength);
    void *FinalizePageTablesContext;
    /* IA-32 paging ceiling only: zero leaves firmware memory unrestricted.
     * AMD64 must leave this zero; its boot alias limit is not a RAM limit. */
    uint64_t PhysicalMemoryLimit;
    /* Provider-owned diagnostic, not published in the kernel loader block. */
    uint32_t ProviderFailureDetail;
    char ProviderFailurePath[128];
    /* IA-32 native provider maps all boot images before resolving imports.
       Required when the provider returns deferred driver images. */
    RC95LDR_STATUS (*BindBootDriverImports)(void *Context,
        char *FailurePath, size_t FailurePathCapacity);
    /* Optional synchronous, bounded read of the selected installation's
       driver shim database. No allocation or pointer survives this callback. */
    RC95LDR_STATUS (*ReadDriverDatabase)(void *, void *, size_t, size_t *);
    void *DriverDatabaseContext;
    RC95LDR_STATUS (*QueryMonotonicMilliseconds)(void *, uint64_t *);
    void *MonotonicClockContext;
    uint64_t StartMilliseconds;
    uint8_t StartTimeValid, BootIdentifier[16];
};
/* Core admission record, not a substitute for allocator attestation.
 * AllocationId is unique within TransactionId; zero is invalid. */
typedef struct _RC95LDR_PREPARE_OWNERSHIP {
    uint64_t TransactionId, AllocationId;
    uint64_t PhysicalBase, PhysicalSize, VirtualBase, ImageSize;
} RC95LDR_PREPARE_OWNERSHIP;
typedef struct _RC95LDR_NATIVE_PREPARE_RESULT {
    uint32_t StructureSize, Version;
    void *LoaderBlock;
    size_t LoaderBlockSize;
    uint32_t LoadedBootDriverCount;
    uint32_t HandoffReady;
    char ErrorMessage[256];
    RC95LDR_LOADERSTATE_RESULT LoaderState; /* Windows NT profiles only */
    RC95LDR_RC95_LOADERSTATE_RESULT Rc95LoaderState; /* RC95-OS profile only */
    RC95LDR_PLATFORM_INVENTORY_RESULT PlatformInventory;
    RC95LDR_METADATA_RESULT Metadata;
    RC95LDR_KERNEL_HANDOFF_CONTEXT Handoff;
    RC95LDR_MEMORYMAP_RESULT FinalMemoryMap;
    /* Per-result storage keeps module RegistryPath pointers valid across
     * independent preparation transactions without global mutable state. */
    char DriverRegistryPaths[RC95LDR_MODULE_MAX][320];
    uint32_t LoadedBootResource;
    uint64_t TransactionId;
    uint32_t OwnershipCount;
    RC95LDR_PREPARE_OWNERSHIP Ownership[RC95LDR_MODULE_MAX];
    uint8_t DriverDatabaseScratch[RC95LDR_NT6_DRIVER_DB_MAX];
} RC95LDR_NATIVE_PREPARE_RESULT;
/* ReactOS delegates to rosload.exe through LaunchRosLoad. Other profiles
 * parse SYSTEM, resolve Select\\Current, load Start=0 kernel/filesystem
 * services through the caller's image loader, and build the selected ABI.
 * The result includes a preflight context; this function never jumps. */
RC95LDR_STATUS Rc95LdrPrepareNativeLoaderBlock(
    const RC95LDR_NATIVE_PREPARE_REQUEST *Request,
    RC95LDR_NATIVE_PREPARE_RESULT *Result);
/* Releases owned loader-state mappings before returning their physical pages.
 * Safe after a failed or partially completed preparation. */
void Rc95LdrReleaseNativePrepareResult(RC95LDR_NATIVE_PREPARE_RESULT *Result);
#ifdef __cplusplus
}
#endif
#endif


