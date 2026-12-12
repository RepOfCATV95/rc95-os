#include "include/rc95ldrbiosplatformprovider.h"
#include "include/rc95ldrbiosamd64provider.h"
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
 * Shared by the i386 and AMD64 providers: validate the provider/startup
 * objects, rebind every pointer from provider-owned persistent storage and
 * reset the per-entry state. The Stage coordinator clears Startup before
 * calling BuildPlatform, so nothing may be assumed from a previous entry.
 */
static RC95LDR_STATUS
BiosValidateBuildPlatform(
    RC95LDR_BIOS_STARTUP *Startup, RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context)
{
    if (!Context || Context->StructureSize < sizeof(*Context) ||
        Context->Version != RC95LDR_BIOS_NATIVE_PROVIDER_VERSION ||
        !Context->FirmwareMemoryRanges || !Context->FirmwareMemoryCapacity ||
        Context->FirmwareMemoryCapacity > SIZE_MAX / sizeof(Context->FirmwareMemoryRanges[0]) ||
        (!Context->Configure) || !Startup ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION)
        return Rc95LdrInvalidParameter;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosBeginBuildPlatform(
    RC95LDR_BIOS_STARTUP *Startup, RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context)
{
    RC95LDR_STATUS Status = BiosValidateBuildPlatform(Startup, Context);

    if (Status != Rc95LdrSuccess)
        return Status;
    memset(&Context->Reservations, 0, sizeof(Context->Reservations));
    memset(Context->FirmwareMemoryRanges, 0,
        Context->FirmwareMemoryCapacity * sizeof(Context->FirmwareMemoryRanges[0]));
    return Rc95LdrSuccess;
}

/* Everything after the architecture-specific BIOS services exist. */
static RC95LDR_STATUS
BiosFinishBuildPlatform(
    RC95LDR_BIOS_STARTUP *Startup, RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context)
{
    RC95LDR_STATUS Status;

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

/*
 * AMD64: the long-mode BIOS bridge supplies InvokeInterrupt. Services are
 * initialized first (the bridge refuses calls until a workspace exists), then
 * the workspace is established, which itself needs one BIOS call to read the
 * E820 map; only then is the shared tail run. Any failure tears the bridge's
 * workspace down so no half-built transition environment survives.
 */
#if !defined(RC95LDR_BIOS_NATIVE_I386)
RC95LDR_STATUS
Rc95LdrBiosAmd64BuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context =
        (RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *)ProviderContext;
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge;
    RC95LDR_STATUS Status;

    /* Reject a missing/unusable bridge before any caller storage is cleared. */
    Status = BiosValidateBuildPlatform(Startup, Context);
    if (Status != Rc95LdrSuccess)
        return Status;
    Bridge = (RC95LDR_BIOS_AMD64_BRIDGE *)Context->Amd64Bridge;
    if (!Bridge || Bridge->StructureSize < sizeof(*Bridge) ||
        Bridge->Version != RC95LDR_BIOS_AMD64_PROVIDER_VERSION ||
        !Bridge->Ops || Bridge->WorkspaceReady)
        return Rc95LdrInvalidParameter;
    Status = BiosBeginBuildPlatform(Startup, Context);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95LdrBiosAmd64InitializeServices(
        &Context->Services, Bridge, BootDrive);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95LdrBiosAmd64EstablishWorkspace(Bridge, &Context->Services,
        Context->FirmwareMemoryRanges, Context->FirmwareMemoryCapacity,
        &Context->Reservations);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = BiosFinishBuildPlatform(Startup, Context);
    if (Status != Rc95LdrSuccess) {
        /* Release the workspace mapping; reservations die with the context. */
        Rc95LdrBiosAmd64ReleaseWorkspace(Bridge);
        return Status;
    }
    return Rc95LdrSuccess;
}
#endif /* !RC95LDR_BIOS_NATIVE_I386 */

/*
 * The concrete low-level provider targets the i386 protected-mode BIOS
 * gateway or, for AMD64, the long-mode bridge above. Any other architecture
 * must supply its own bridge rather than inherit either by accident.
 */
#if defined(RC95LDR_BIOS_NATIVE_I386)
RC95LDR_STATUS
Rc95LdrBiosBuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context =
        (RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *)ProviderContext;
    RC95LDR_STATUS Status = BiosBeginBuildPlatform(Startup, Context);

    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95LdrBiosInitializeNativeServices(&Context->Services, BootDrive);
    if (Status != Rc95LdrSuccess)
        return Status;
    return BiosFinishBuildPlatform(Startup, Context);
}
#elif defined(RC95LDR_BIOS_NATIVE_AMD64)
RC95LDR_STATUS
Rc95LdrBiosBuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext)
{
    return Rc95LdrBiosAmd64BuildPlatform(BootDrive, Startup, ProviderContext);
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
#if !defined(RC95LDR_BIOS_NATIVE_I386)
    if (Context->Amd64Bridge)
        Rc95LdrBiosAmd64ReleaseWorkspace(Context->Amd64Bridge);
#endif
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
