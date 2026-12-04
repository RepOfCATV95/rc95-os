#include "include/rc95ldrbiosplatformprovider.h"
#include <string.h>
#include <stddef.h>
#include <stdint.h>

RC95LDR_STATUS
Rc95LdrBiosInitializeNativeProvider(
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context,
    RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareMemoryRanges,
    size_t FirmwareMemoryCapacity,
    RC95LDR_STATUS (*Configure)(void *, RC95LDR_BIOS_STARTUP *),
    void *ConfigureContext)
{
    if (!Context || !FirmwareMemoryRanges || !FirmwareMemoryCapacity ||
        !Configure)
        return Rc95LdrInvalidParameter;

    if (FirmwareMemoryCapacity > SIZE_MAX / sizeof(FirmwareMemoryRanges[0]))
        return Rc95LdrIntegerOverflow;

    memset(Context, 0, sizeof(*Context));
    Context->StructureSize = sizeof(*Context);
    Context->Version = RC95LDR_BIOS_NATIVE_PROVIDER_VERSION;
    Context->FirmwareMemoryRanges = FirmwareMemoryRanges;
    Context->FirmwareMemoryCapacity = FirmwareMemoryCapacity;
    Context->Configure = Configure;
    Context->ConfigureContext = ConfigureContext;
    return Rc95LdrSuccess;
}

/*
 * Bind the existing concrete BIOS boot transactions into the startup
 * descriptor. The caller supplies only OS-specific request construction and
 * the WINLOAD operations that genuinely vary by target; disk discovery,
 * NTFS/Btrfs mounting, file-provider scopes, allocator and memory-map wiring
 * remain in the shared BIOS implementation.
 */
RC95LDR_STATUS
Rc95LdrBiosConfigureNativeStartup(
    void *Opaque, RC95LDR_BIOS_STARTUP *Startup)
{
    const RC95LDR_BIOS_NATIVE_STARTUP_CONFIG *Config =
        (const RC95LDR_BIOS_NATIVE_STARTUP_CONFIG *)Opaque;
    RC95LDR_WINLOAD_PLATFORM MemoryPlatform;
    size_t CopySize;

    if (!Config || !Startup ||
        Config->StructureSize < sizeof(*Config) ||
        Config->Version != RC95LDR_BIOS_NATIVE_STARTUP_CONFIG_VERSION ||
        !Config->BuildBootRequest || !Config->ReleaseBootRequest ||
        (Config->NtfsBoot && Config->BtrfsBoot) ||
        Config->PlatformTemplate.StructureSize <
            sizeof(RC95LDR_WINLOAD_PLATFORM) ||
        Config->PlatformTemplate.Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Config->PlatformTemplate.OpenFile ||
        !Config->PlatformTemplate.ReadFileAt ||
        !Config->PlatformTemplate.CloseFile ||
        !Config->PlatformTemplate.BuildNativePreparation ||
        !Config->PlatformTemplate.ReleaseNativePreparation ||
        (!Config->PlatformTemplate.ExitFirmwareAndHandoff &&
         !Config->PlatformTemplate.ExitFirmwareAndValidatedHandoff))
        return Rc95LdrInvalidParameter;

    /* Preserve the four allocator callbacks already installed by BuildPlatform.
       The template contributes every other WINLOAD operation and optional
       platform extension, but cannot redirect allocation to another context. */
    MemoryPlatform = Startup->Platform;
    CopySize = Config->PlatformTemplate.StructureSize;
    if (CopySize > sizeof(Startup->Platform))
        CopySize = sizeof(Startup->Platform);
    memcpy(&Startup->Platform, &Config->PlatformTemplate, CopySize);
    Startup->Platform.StructureSize = (uint32_t)CopySize;
    Startup->Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;
    Startup->Platform.Context = Startup->Context;
    Startup->Platform.AllocatePages = MemoryPlatform.AllocatePages;
    Startup->Platform.FreePages = MemoryPlatform.FreePages;
    Startup->Platform.ValidateAllocationExtent =
        MemoryPlatform.ValidateAllocationExtent;
    Startup->Platform.GetMemoryMap = MemoryPlatform.GetMemoryMap;

    Startup->BuildBootRequest = Config->BuildBootRequest;
    Startup->ReleaseBootRequest = Config->ReleaseBootRequest;
    Startup->NtfsBoot = Config->NtfsBoot;
    Startup->BtrfsBoot = Config->BtrfsBoot;
    Startup->NativeProvider = Config->NativeProvider;
    Startup->FirmwareMenuOps = Config->FirmwareMenuOps;
    Startup->FirmwareMenuTitle = Config->FirmwareMenuTitle;
    Startup->FirmwareMenuItems = Config->FirmwareMenuItems;
    return Rc95LdrSuccess;
}

/*
 * The concrete low-level provider currently targets the i386 protected-mode
 * BIOS gateway. AMD64 must supply its own long-mode interrupt bridge rather
 * than accidentally inheriting the i386 real-mode thunk.
 */
#if defined(RC95LDR_BIOS_NATIVE_I386)
/*
 * BuildPlatform is intentionally deterministic and allocation-free. The
 * Stage coordinator clears Startup before calling us, so every pointer and
 * callback is rebound from provider-owned persistent storage on each entry.
 */
RC95LDR_STATUS
Rc95LdrBiosBuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context =
        (RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *)ProviderContext;
    RC95LDR_STATUS Status;

    if (!Context || Context->StructureSize < sizeof(*Context) ||
        Context->Version != RC95LDR_BIOS_NATIVE_PROVIDER_VERSION ||
        !Context->FirmwareMemoryRanges || !Context->FirmwareMemoryCapacity ||
        Context->FirmwareMemoryCapacity > SIZE_MAX / sizeof(Context->FirmwareMemoryRanges[0]) ||
        (!Context->Configure) || !Startup ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION)
        return Rc95LdrInvalidParameter;

    memset(&Context->Reservations, 0, sizeof(Context->Reservations));
    memset(Context->FirmwareMemoryRanges, 0,
        Context->FirmwareMemoryCapacity * sizeof(Context->FirmwareMemoryRanges[0]));

    Status = Rc95LdrBiosInitializeNativeServices(&Context->Services, BootDrive);
    if (Status != Rc95LdrSuccess)
        return Status;

    Startup->Context = Context;
    Startup->BiosServices = &Context->Services;
    Startup->MemoryReservations = &Context->Reservations;
    Startup->FirmwareMemoryRanges = Context->FirmwareMemoryRanges;
    Startup->FirmwareMemoryCapacity = Context->FirmwareMemoryCapacity;
    Startup->FirmwareMemoryCount = 0;

    Status = Rc95LdrBiosInitializeMemoryAllocator(
        &Context->Allocator, Startup);
    if (Status != Rc95LdrSuccess)
        return Status;

    Startup->Platform.StructureSize = sizeof(Startup->Platform);
    Startup->Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;
    Startup->Platform.Context = Context;
    Status = Rc95LdrBiosInstallMemoryCallbacks(
        &Context->Allocator, &Startup->Platform);
    if (Status != Rc95LdrSuccess)
        return Status;

    /*
     * Configure must fill file access, native preparation/release and final
     * handoff callbacks, plus BuildBootRequest/ReleaseBootRequest and any
     * NTFS/Btrfs workspaces. It may not replace Platform.Context: all memory
     * callbacks use the provider context whose first member is Allocator.
     */
    Status = Context->Configure(Context->ConfigureContext, Startup);
    if (Status != Rc95LdrSuccess)
        return Status;

    Startup->Context = Context;
    Startup->Platform.Context = Context;
    Startup->Platform.StructureSize = sizeof(Startup->Platform);
    Startup->Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;

    if (!Startup->BuildBootRequest || !Startup->ReleaseBootRequest ||
        !Startup->Platform.OpenFile || !Startup->Platform.ReadFileAt ||
        !Startup->Platform.CloseFile || !Startup->Platform.AllocatePages ||
        !Startup->Platform.FreePages ||
        !Startup->Platform.ValidateAllocationExtent ||
        !Startup->Platform.GetMemoryMap ||
        !Startup->Platform.BuildNativePreparation ||
        !Startup->Platform.ReleaseNativePreparation ||
        (!Startup->Platform.ExitFirmwareAndHandoff &&
         !Startup->Platform.ExitFirmwareAndValidatedHandoff))
        return Rc95LdrInvalidParameter;

    /* The Configure hook may customize the BIOS filesystem transaction, but
       it cannot replace the allocator callbacks with unrelated contexts. */
    if (Startup->Platform.AllocatePages != Rc95LdrBiosAllocatePages ||
        Startup->Platform.FreePages != Rc95LdrBiosFreePages ||
        Startup->Platform.ValidateAllocationExtent !=
            Rc95LdrBiosValidateAllocationExtent ||
        Startup->Platform.GetMemoryMap != Rc95LdrBiosGetMemoryMap)
        return Rc95LdrInvalidParameter;

    return Rc95LdrSuccess;
}

#else
RC95LDR_STATUS
Rc95LdrBiosBuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    (void)BootDrive;
    (void)Startup;
    (void)ProviderContext;
    return Rc95LdrUnsupported;
}
#endif

void
Rc95LdrBiosReleasePlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context =
        (RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *)ProviderContext;
    (void)BootDrive;
    (void)Startup;
    if (!Context || Context->StructureSize < sizeof(*Context))
        return;
    /* WINLOAD releases individual page extents through FreePages. Clear only
       provider bookkeeping after the transaction has completely unwound. */
    memset(Context->Allocator.Allocations, 0,
        sizeof(Context->Allocator.Allocations));
}

void
Rc95LdrBiosInitializePlatformProvider(
    RC95LDR_BIOS_PLATFORM_PROVIDER *Provider,
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context)
{
    if (!Provider)
        return;
    memset(Provider, 0, sizeof(*Provider));
    Provider->StructureSize = sizeof(*Provider);
    Provider->Version = RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION;
    Provider->Context = Context;
    Provider->BuildPlatform = Rc95LdrBiosBuildPlatform;
    Provider->ReleasePlatform = Rc95LdrBiosReleasePlatform;
}
