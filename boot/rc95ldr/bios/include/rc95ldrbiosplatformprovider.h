#ifndef _RC95LDR_BIOS_PLATFORM_PROVIDER_H_
#define _RC95LDR_BIOS_PLATFORM_PROVIDER_H_

#include "rc95ldrbiosmemory.h"
#include "rc95ldrbiosstage.h"

#ifdef __cplusplus
extern "C" {
#endif

struct _RC95LDR_BIOS_AMD64_BRIDGE;

#define RC95LDR_BIOS_NATIVE_PROVIDER_VERSION 1u
#define RC95LDR_BIOS_NATIVE_STARTUP_CONFIG_VERSION 1u

/*
 * Explicit wiring for the native BIOS startup transaction. The platform
 * callbacks must accept the provider context passed as their Context argument;
 * they may keep application state in an enclosing provider-owned object.
 * Memory callbacks are always supplied by the BIOS allocator and are not
 * copied from PlatformTemplate.
 */
typedef struct _RC95LDR_BIOS_NATIVE_STARTUP_CONFIG {
    uint32_t StructureSize;
    uint32_t Version;
    RC95LDR_WINLOAD_PLATFORM PlatformTemplate;
    RC95LDR_BUILD_BOOT_REQUEST BuildBootRequest;
    RC95LDR_RELEASE_BOOT_REQUEST ReleaseBootRequest;
    RC95LDR_BIOS_NTFS_BOOT_CONFIG *NtfsBoot;
    RC95LDR_BIOS_BTRFS_BOOT_CONFIG *BtrfsBoot;
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *NativeProvider;
    RC95LDR_FIRMWARE_MENU_OPS *FirmwareMenuOps;
    const char *FirmwareMenuTitle;
    const char *const *FirmwareMenuItems;
} RC95LDR_BIOS_NATIVE_STARTUP_CONFIG;

/* Use as Configure callback with ConfigureContext pointing at a persistent
 * RC95LDR_BIOS_NATIVE_STARTUP_CONFIG. This binds the actual NTFS/Btrfs
 * transaction and WINLOAD callbacks without a hand-written startup shim. */
RC95LDR_STATUS Rc95LdrBiosConfigureNativeStartup(
    void *Configuration, RC95LDR_BIOS_STARTUP *Startup);

/*
 * Caller-owned backing store for the concrete i386 BIOS BuildPlatform.
 * Keep this object, all pointed-to buffers, and callback-owned state alive
 * until Rc95LdrBiosStageMain returns. Prefer Rc95LdrBiosConfigureNativeStartup
 * as Configure; it binds the typed startup configuration below. The provider
 * itself owns BIOS services, E820 storage and page allocation.
 */
typedef struct _RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT
{
    /* Must remain first: allocator callbacks receive this same context. */
    RC95LDR_BIOS_MEMORY_ALLOCATOR Allocator;
    uint32_t StructureSize;
    uint32_t Version;
    RC95LDR_BIOS_SERVICES Services;
    RC95LDR_MEMORY_RESERVATION_SET Reservations;
    RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareMemoryRanges;
    size_t FirmwareMemoryCapacity;
    RC95LDR_STATUS (*Configure)(
        void *Context, RC95LDR_BIOS_STARTUP *Startup);
    void *ConfigureContext;
    /* AMD64 only: caller-owned, persistent long-mode BIOS bridge attached
     * with Rc95LdrBiosAmd64AttachBridge. Ignored by the i386 provider. */
    struct _RC95LDR_BIOS_AMD64_BRIDGE *Amd64Bridge;
} RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT;

/* Initialize the provider context before placing its address in
 * RC95LDR_BIOS_PLATFORM_PROVIDER.Context. Configure must populate
 * BuildBootRequest/ReleaseBootRequest and all non-memory WINLOAD callbacks.
 */
RC95LDR_STATUS Rc95LdrBiosInitializeNativeProvider(
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context,
    RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareMemoryRanges,
    size_t FirmwareMemoryCapacity,
    RC95LDR_STATUS (*Configure)(void *, RC95LDR_BIOS_STARTUP *),
    void *ConfigureContext);

RC95LDR_STATUS Rc95LdrBiosBuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup,
    void *ProviderContext);

/* Caller owns records, names and one logical-block scratch buffer. */
RC95LDR_STATUS Rc95LdrBiosEnumerateArcDisks(
    const RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_ARC_DISK_INPUT *Disks, char (*Names)[48], size_t Capacity,
    void *Scratch, size_t ScratchSize, uint32_t *Count);

/* Optical boot must not require an MBR read from its own CD or from
 * unavailable secondary media. Hard-disk boot keeps the strict policy. */
RC95LDR_STATUS Rc95LdrBiosEnumerateArcDisksForBoot(
    const RC95LDR_BIOS_SERVICES *Services, int BootIsOptical,
    RC95LDR_ARC_DISK_INPUT *Disks, char (*Names)[48], size_t Capacity,
    void *Scratch, size_t ScratchSize, uint32_t *Count);

/* Capture raw physical 0..0x4ff through the BIOS mapping gateway. */
RC95LDR_STATUS Rc95LdrBiosCaptureNativeFirmwareState(
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input);

/* Install BIOS firmware inventory callbacks after E820 collection. */
RC95LDR_STATUS Rc95LdrBiosBindPlatformInventory(
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_PLATFORM_INVENTORY_INPUT *Inventory);

/* Bind live E820 and BIOS allocator state to caller-owned native inputs.
 * Input, Context, Result and Memory must survive the WINLOAD transaction. */
RC95LDR_STATUS Rc95LdrBiosBindNativePreparation(
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Context,
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    RC95LDR_PHYSMEM_OPS *Memory);

void Rc95LdrBiosReleasePlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup,
    void *ProviderContext);

void Rc95LdrBiosInitializePlatformProvider(
    RC95LDR_BIOS_PLATFORM_PROVIDER *Provider,
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context);

/* Native BIOS resume opt-in: all disk/thunk activity must be drained,
 * and isolation must guarantee no DMA/NMI can touch destination RAM. */
typedef struct _RC95LDR_BIOS_HIBER_HANDOFF {
    RC95LDR_STATUS (*Quiesce)(void *);
    RC95LDR_STATUS (*Isolate)(void *);
    void *Context;
} RC95LDR_BIOS_HIBER_HANDOFF;
RC95LDR_STATUS Rc95LdrBiosBindHiberHandoff(
    RC95LDR_WINLOAD_PLATFORM *,RC95LDR_BIOS_HIBER_HANDOFF *,uint64_t MaxEnd);
RC95LDR_STATUS Rc95LdrBiosHiberHandoff(void *,uint64_t Entry,uint64_t Environment);

#ifdef __cplusplus
}
#endif
#endif

