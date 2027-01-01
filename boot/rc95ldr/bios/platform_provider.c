#include "include/rc95ldrbiosplatformprovider.h"
#include "include/rc95ldrbiosamd64provider.h"
#include <string.h>
#include <stddef.h>
#include <stdint.h>
#include "rc95ldrx86intrin.h"
#include "rc95ldrresume.h"

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
extern unsigned int Rc95LdrBiosReadPhysicalZero(void);
#endif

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
    Startup->Platform.SetAllocationTransaction = MemoryPlatform.SetAllocationTransaction;
    Startup->Platform.AttestAllocationTransaction = MemoryPlatform.AttestAllocationTransaction;
    Startup->Platform.QueryAllocationGeneration = MemoryPlatform.QueryAllocationGeneration;
    Startup->Platform.ReleaseAllocationGeneration = MemoryPlatform.ReleaseAllocationGeneration;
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

#if !defined(RC95LDR_BIOS_NATIVE_I386)
static RC95LDR_STATUS
BiosValidateIdentityExtent(void *Opaque, uint64_t Base, uint64_t Length)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = Opaque;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    RC95LDR_STATUS Status;
    uint64_t Generation = 0;
    if (!Bridge || !Bridge->Ops || !Bridge->Ops->ReadPagingContext)
        return Rc95LdrInvalidParameter;
    memset(&Paging, 0, sizeof(Paging));
    Status = Bridge->Ops->ReadPagingContext(Bridge->Ops->Context, &Paging);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Bridge->Ops->ReadMappingGeneration)
        Generation = Bridge->Ops->ReadMappingGeneration(Bridge->Ops->Context);
    if (!Generation) {
        memset(&Bridge->TranslationCache, 0, sizeof(Bridge->TranslationCache));
        return Rc95LdrBiosAmd64ValidateIdentityExtent(&Paging, Base, Length);
    }
    return Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &Paging, Base, Length, &Bridge->TranslationCache, Generation);
}
#endif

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

#if !defined(RC95LDR_BIOS_NATIVE_I386)
    if (Context->Amd64Bridge) {
        Context->Allocator.ValidateIdentityExtent = BiosValidateIdentityExtent;
        Context->Allocator.IdentityContext = Context->Amd64Bridge;
    }
#endif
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

/* BIOS physical memory is identity mapped by the native entry contract. */
static RC95LDR_STATUS
BiosNativeAllocate(void *Context, uint64_t Pages, uint64_t Alignment,
    uint32_t Flags, void **Token, uint64_t *Base)
{
    RC95LDR_STATUS Status;
    uint64_t Bytes;
    if (!Token || !Base || !Pages || Pages > SIZE_MAX / 4096u ||
        !Alignment || Alignment > UINT64_MAX / 4096u)
        return Rc95LdrInvalidParameter;
    *Token = NULL;
    *Base = 0;
    Bytes = Pages * 4096u;
    Status = Rc95LdrBiosAllocatePages(Context, Bytes, Alignment * 4096u, Base);
    if (Status != Rc95LdrSuccess) return Status;
    if (!*Base || *Base > UINTPTR_MAX || Bytes - 1u > UINTPTR_MAX - *Base ||
        ((Flags & RC95LDR_PHYSMEM_ALLOC_BELOW_4GB) &&
         (*Base >= 0x100000000ULL || Bytes > 0x100000000ULL - *Base))) {
        Rc95LdrBiosFreePages(Context, *Base, Bytes);
        *Base = 0;
        return Rc95LdrOutOfBounds;
    }
    *Token = (void *)(uintptr_t)*Base;
    if (Flags & RC95LDR_PHYSMEM_ALLOC_ZERO)
        memset(*Token, 0, (size_t)Bytes);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosNativeMap(void *Context, void *Token, uint64_t Base, uint64_t Pages,
    uint32_t Flags, void **Mapping, size_t *Length)
{
    RC95LDR_STATUS Status;
    (void)Flags;
    if (!Mapping || !Length || !Token || (uint64_t)(uintptr_t)Token != Base ||
        !Pages || Pages > SIZE_MAX / 4096u)
        return Rc95LdrInvalidParameter;
    *Mapping = NULL;
    *Length = 0;
    Status = Rc95LdrBiosValidateAllocationExtent(Context, Base, Base,
        Pages * 4096u, Pages * 4096u);
    if (Status != Rc95LdrSuccess) return Status;
    *Mapping = Token;
    *Length = (size_t)(Pages * 4096u);
    return Rc95LdrSuccess;
}

static void
BiosNativeUnmap(void *Context, void *Token, void *Mapping, size_t Length)
{
    (void)Context; (void)Token; (void)Mapping; (void)Length;
}

static void
BiosNativeRelease(void *Context, void *Token, uint64_t Base, uint64_t Pages)
{
    if (Token && (uint64_t)(uintptr_t)Token == Base &&
        Pages && Pages <= UINT64_MAX / 4096u)
        Rc95LdrBiosFreePages(Context, Base, Pages * 4096u);
}

/* Native BIOS stage runs with identity-addressed physical memory. Restrict
 * legacy scans to the BDA, conventional memory and system ROM window;
 * higher table addresses must be covered by an eligible E820 range. */
static const void *
BiosInventoryMap(void *Opaque, uint64_t Base, size_t Length)
{
    RC95LDR_BIOS_STARTUP *S = Opaque;
    size_t I;
    if (!S || !Base || !Length || Base > UINT32_MAX ||
        Length - 1u > UINT32_MAX - Base ||
        !S->FirmwareMemoryRanges ||
        S->FirmwareMemoryCount > S->FirmwareMemoryCapacity)
        return NULL;
    if ((Base >= 0x400u && Base < 0xa0000u &&
         Length <= 0xa0000u - Base) ||
        (Base >= 0xe0000u && Base < 0x100000u &&
         Length <= 0x100000u - Base))
        return (const void *)(uintptr_t)Base;
    for (I = 0; I < S->FirmwareMemoryCount; ++I) {
        const RC95LDR_FIRMWARE_MEMORY_RANGE *R = &S->FirmwareMemoryRanges[I];
        if (R->Kind != Rc95LdrFirmwareMemoryAcpiReclaim &&
            R->Kind != Rc95LdrFirmwareMemoryAcpiNvs &&
            R->Kind != Rc95LdrFirmwareMemoryAvailable) continue;
        if (Base >= R->Base && Base - R->Base < R->Length &&
            Length <= R->Length - (Base - R->Base))
            return (const void *)(uintptr_t)Base;
    }
    return NULL;
}

/* PCI BIOS INT 1Ah configuration services, conventional segment zero.
 * Use firmware gateway rather than compiler-specific port I/O intrinsics. */
static RC95LDR_STATUS
BiosInventoryPci(void *Opaque, uint16_t Segment, uint8_t Bus,
    uint8_t Device, uint8_t Function, uint16_t Offset, uint8_t Width,
    int Write, uint32_t *Value)
{
    RC95LDR_BIOS_STARTUP *S = Opaque;
    RC95LDR_BIOS_REGISTERS R;
    RC95LDR_STATUS Status;
    if (!S || !Value || !S->BiosServices ||
        !S->BiosServices->InvokeInterrupt || Device > 31u || Function > 7u ||
        (Width != 2u && Width != 4u) || (Offset & (Width - 1u)))
        return Rc95LdrInvalidParameter;
    if (Segment || Offset > 256u - Width) return Rc95LdrUnsupported;
    memset(&R, 0, sizeof(R));
    R.Eax = Write ? (Width == 2u ? 0xb10cu : 0xb10du) :
                    (Width == 2u ? 0xb109u : 0xb10au);
    R.Ebx = ((uint32_t)Bus << 8) | ((uint32_t)Device << 3) | Function;
    R.Edi = Offset;
    if (Write) R.Ecx = *Value;
    Status = S->BiosServices->InvokeInterrupt(S->BiosServices->Context,
        0x1au, &R);
    if (Status != Rc95LdrSuccess) return Status;
    if ((R.Eflags & 1u) || (R.Eax & 0xff00u)) {
        /* PCI BIOS device-not-found: conventional absent-function value. */
        if (!Write && ((R.Eax >> 8) & 0xffu) == 0x86u) {
            *Value = Width == 2u ? 0xffffu : 0xffffffffu;
            return Rc95LdrSuccess;
        }
        return Rc95LdrIoError;
    }
    if (!Write) *Value = Width == 2u ? R.Ecx & 0xffffu : R.Ecx;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosInventoryReadPci(void *Opaque, uint16_t Segment, uint8_t Bus,
    uint8_t Device, uint8_t Function, uint16_t Offset, uint32_t *Value)
{
    return BiosInventoryPci(Opaque, Segment, Bus, Device, Function,
        Offset, 4u, 0, Value);
}

static RC95LDR_STATUS
BiosInventoryWritePci(void *Opaque, uint16_t Segment, uint8_t Bus,
    uint8_t Device, uint8_t Function, uint16_t Offset, uint8_t Width,
    uint32_t Value)
{
    if (Width == 2u && Value > 0xffffu) return Rc95LdrInvalidParameter;
    return BiosInventoryPci(Opaque, Segment, Bus, Device, Function,
        Offset, Width, 1, &Value);
}

#if defined(RC95LDR_BIOS_NATIVE_I386)
static RC95LDR_STATUS
BiosInventoryQueryApm(void *Opaque, uint16_t *Version, uint16_t *Flags)
{
    RC95LDR_BIOS_STARTUP *Startup = Opaque;
    if (!Startup)
        return Rc95LdrInvalidParameter;
    return Rc95LdrBiosQueryApm(Startup->BiosServices, Version, Flags);
}
#endif

RC95LDR_STATUS
Rc95LdrBiosBindPlatformInventory(RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_PLATFORM_INVENTORY_INPUT *Inventory)
{
    if (!Startup || !Inventory || !Startup->BiosServices ||
        !Startup->BiosServices->InvokeInterrupt ||
        !Startup->FirmwareMemoryRanges || !Startup->FirmwareMemoryCount ||
        Startup->FirmwareMemoryCount > Startup->FirmwareMemoryCapacity)
        return Rc95LdrInvalidParameter;
    if (Inventory->MapPhysical || Inventory->ReadPciConfig)
        return Inventory->MapPhysical && Inventory->ReadPciConfig ?
            Rc95LdrSuccess : Rc95LdrInvalidParameter;
    Inventory->StructureSize = sizeof(*Inventory);
    Inventory->Version = RC95LDR_PLATFORM_INVENTORY_VERSION;
    Inventory->FirmwareContext = Startup;
    Inventory->MapPhysical = BiosInventoryMap;
    Inventory->ReadPciConfig = BiosInventoryReadPci;
    Inventory->WritePciConfig = BiosInventoryWritePci;
    Inventory->ScanLegacyFirmwareTables = 1;
#if defined(RC95LDR_BIOS_NATIVE_I386)
    Inventory->QueryApm = BiosInventoryQueryApm;
#endif
    Inventory->PciSegment = 0;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosCaptureNativeFirmwareState(RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input)
{
    const RC95LDR_BIOS_SERVICES *Services;
    RC95LDR_STATUS Status;
    void *Mapping = NULL;
    if (!Startup || !Input || !Startup->BiosServices)
        return Rc95LdrInvalidParameter;
    Services = Startup->BiosServices;
    if (!Services->MapLowMemory || !Services->UnmapLowMemory)
        return Rc95LdrUnsupported;
    if (Input->BiosFirmwareState)
        return Input->BiosFirmwareStateVersion == 1u &&
            Input->BiosFirmwareStateSize >= 16u &&
            Input->BiosFirmwareStateSize <= 1024u * 1024u ?
            Rc95LdrSuccess : Rc95LdrInvalidParameter;
    Status = Services->MapLowMemory(Services->Context, 0,
        sizeof(Startup->FirmwareStateSnapshot), &Mapping);
    if (Status != Rc95LdrSuccess) return Status;
    if (Mapping) {
        memcpy(Startup->FirmwareStateSnapshot, Mapping,
            sizeof(Startup->FirmwareStateSnapshot));
        Services->UnmapLowMemory(Services->Context, Mapping,
            sizeof(Startup->FirmwareStateSnapshot));
    } else {
        Services->UnmapLowMemory(Services->Context, Mapping,
            sizeof(Startup->FirmwareStateSnapshot));
#if (defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)) && \
    !defined(RC95LDR_BIOS_HOST_TEST)
        /* Confirm the identity mapping using a nonzero address. Never pass
         * a null pointer to memcpy, even in a freestanding build. */
        Status = Services->MapLowMemory(Services->Context, 1u,
            sizeof(Startup->FirmwareStateSnapshot) - 1u, &Mapping);
        if (Status != Rc95LdrSuccess) return Status;
        if ((uintptr_t)Mapping != 1u) {
            Services->UnmapLowMemory(Services->Context, Mapping,
                sizeof(Startup->FirmwareStateSnapshot) - 1u);
            return Rc95LdrUnsupported;
        }
        Startup->FirmwareStateSnapshot[0] =
            (uint8_t)Rc95LdrBiosReadPhysicalZero();
        memcpy(Startup->FirmwareStateSnapshot + 1, Mapping,
            sizeof(Startup->FirmwareStateSnapshot) - 1u);
        Services->UnmapLowMemory(Services->Context, Mapping,
            sizeof(Startup->FirmwareStateSnapshot) - 1u);
#else
        /* Host builds must never read the process's null page. */
        return Rc95LdrUnsupported;
#endif
    }
    Input->BiosFirmwareState = Startup->FirmwareStateSnapshot;
    Input->BiosFirmwareStateSize = sizeof(Startup->FirmwareStateSnapshot);
    Input->BiosFirmwareStateVersion = 1u;
    /* Provider allocates and reserves the final physical copy. */
    Input->BiosFirmwareStatePhysicalBase = 0;
    Input->BiosFirmwareStateAllocationSize = 0;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosInspectHiberRange(void *Opaque, uint64_t Base, uint64_t Length)
{
    RC95LDR_BIOS_STARTUP *S=Opaque;
    if(!S||S->FirmwareMemoryCount>S->FirmwareMemoryCapacity)
        return Rc95LdrInvalidParameter;
    return Rc95LdrInspectHiberRamRange(S->FirmwareMemoryRanges,
                                       S->FirmwareMemoryCount,Base,Length);
}

static RC95LDR_STATUS
BiosInspectHiberTopology(void *Opaque,const uint32_t *Ids,uint32_t Count,uint64_t Base)
{
    RC95LDR_BIOS_STARTUP *S=Opaque;
    RC95LDR_FIRMWARE_TOPOLOGY Topology;
    RC95LDR_STATUS Status;
#if RC95LDR_BUILD_X86
    uint32_t A,B,C,D;
    if(!S||!S->NativeProvider||!S->NativeProvider->Input)
        return Rc95LdrInvalidParameter;
    if(!Rc95LdrCpuidQuery(1,0,&A,&B,&C,&D)||!(D&(1u<<9)))
        return Rc95LdrUnsupported;
    Status=Rc95LdrReadHiberTopology(&S->NativeProvider->Input->PlatformInventory,&Topology);
    if(Status!=Rc95LdrSuccess)return Status;
    return Rc95LdrValidateHiberProcessorTopology(&Topology,Ids,Count,B>>24,Base);
#else
    (void)S;(void)Topology;(void)Status;(void)Ids;(void)Count;(void)Base;
    return Rc95LdrUnsupported;
#endif
}

RC95LDR_STATUS
Rc95LdrBiosBindNativePreparation(
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Context,
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result,
    RC95LDR_PHYSMEM_OPS *Memory)
{
    RC95LDR_STATUS Status;
    if (!Startup || Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        !Startup->Context || !Input || !Context || !Result || !Memory ||
        Startup->NativeProvider ||
        Input->StructureSize < sizeof(*Input) ||
        Input->Version != RC95LDR_RC95_PROVIDER_VERSION ||
        !Input->Profile || Input->Profile->Firmware != Rc95LdrFirmwareBios ||
        Input->Profile->OsFamily != Rc95LdrOsRc95 ||
        !Startup->FirmwareMemoryRanges || !Startup->FirmwareMemoryCount ||
        Startup->FirmwareMemoryCount > Startup->FirmwareMemoryCapacity ||
        Startup->FirmwareMemoryCount > RC95LDR_MEMORYMAP_MAX_RAW ||
        Startup->Platform.AllocatePages != Rc95LdrBiosAllocatePages ||
        Startup->Platform.FreePages != Rc95LdrBiosFreePages)
        return Rc95LdrInvalidParameter;
    memset(Memory, 0, sizeof(*Memory));
    Memory->StructureSize = sizeof(*Memory);
    Memory->AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
    Memory->Context = Startup->Platform.Context;
    Memory->AllocatePages = BiosNativeAllocate;
    Memory->MapWritable = BiosNativeMap;
    Memory->Unmap = BiosNativeUnmap;
    Memory->ReleasePages = BiosNativeRelease;
    Input->PhysicalMemory = Memory;
    Input->WinloadPlatform = &Startup->Platform;
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
    Startup->Platform.KernelVirtualBias = Input->BuildPageTables ? 0 :
        RC95LDR_RC95_AMD64_BOOT_BASE;
#elif defined(RC95LDR_BIOS_NATIVE_I386)
    Startup->Platform.KernelVirtualBias =
        (Input->BuildPageTables || Input->QueryCpu || Input->PaeWindow.VirtualBase ||
         Input->PaeWindow.Length) ? 0 : RC95LDR_RC95_I386_BOOT_BASE;
#endif
    Input->FirmwareRanges = Startup->FirmwareMemoryRanges;
    Input->FirmwareRangeCount = Startup->FirmwareMemoryCount;
    Status = Rc95LdrBiosCaptureNativeFirmwareState(Startup, Input);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrBiosBindPlatformInventory(Startup, &Input->PlatformInventory);
    if (Status != Rc95LdrSuccess) return Status;
    memset(Context, 0, sizeof(*Context));
    Context->Input = Input;
    Context->Result = Result;
    Status = Rc95LdrAttachRc95NativeProvider(&Startup->Platform, Context);
    if (Status == Rc95LdrSuccess) {
        Startup->NativeProvider = Context;
        Startup->Platform.InspectHiberRange = BiosInspectHiberRange;
        Startup->Platform.InspectHiberTopology = BiosInspectHiberTopology;
        Startup->Platform.HiberInspectionContext = Startup;
        Startup->Platform.AllocateHiberArenaAt = Rc95LdrBiosAllocateHiberArenaAt;
    }
    return Status;
}

/* Enumerate BIOS hard disks independently of the selected boot volume.
 * Names and records are caller-owned; publish count only on success. */
RC95LDR_STATUS
Rc95LdrBiosEnumerateArcDisksForBoot(const RC95LDR_BIOS_SERVICES *Services,
    int BootIsOptical,
    RC95LDR_ARC_DISK_INPUT *Disks, char (*Names)[48], size_t Capacity,
    void *Scratch, size_t ScratchSize, uint32_t *Count)
{
    unsigned Drive;
    uint32_t Found = 0;
    if (!Services || !Disks || !Names || !Capacity || !Scratch || !Count)
        return Rc95LdrInvalidParameter;
    *Count = 0;
    for (Drive = 0x80u; Drive <= 0xffu; ++Drive) {
        RC95LDR_BIOS_DISK Disk;
        RC95LDR_BIOS_BLOCK_CONTEXT BlockContext;
        RC95LDR_BLOCK_DEVICE Block;
        RC95LDR_STATUS Status;
        unsigned Number = Drive - 0x80u;
        char *P;
        static const char Prefix[] = "multi(0)disk(0)rdisk(";
        /* The mounted El Torito/ISO volume is not an ARC MBR/GPT disk.
           Some BIOSes expose its EDD geometry but reject reads of LBA 0. */
        if (BootIsOptical && Drive == Services->BootDrive)
            continue;
        memset(&Disk, 0, sizeof(Disk));
        Status = Rc95LdrBiosProbeDisk(Services, (uint8_t)Drive, &Disk);
        if (Status != Rc95LdrSuccess) continue;
        if (Found >= Capacity || Found >= RC95LDR_ARC_DISK_MAX)
            return Rc95LdrBufferTooSmall;
        Status = Rc95LdrBiosInitializeBlockDevice(Services, &Disk,
            &BlockContext, &Block);
        if (Status != Rc95LdrSuccess) return Status;
        memcpy(Names[Found], Prefix, sizeof(Prefix));
        P = Names[Found] + sizeof(Prefix) - 1u;
        if (Number >= 100u) *P++ = (char)('0' + Number / 100u);
        if (Number >= 10u) *P++ = (char)('0' + Number / 10u % 10u);
        *P++ = (char)('0' + Number % 10u);
        *P++ = ')'; *P = 0;
        Status = Rc95LdrAcquireArcDiskIdentity(&Block, Names[Found],
            Disk.EddSupported, Scratch, ScratchSize, &Disks[Found]);
        if (Status != Rc95LdrSuccess) {
            /* Optical/WIM boot does not depend on a secondary disk's MBR.
               Do not publish a fabricated identity or change rdisk ordinals. */
            if (BootIsOptical && Status == Rc95LdrIoError)
                continue;
            return Status;
        }
        /* Reject duplicate physical identities before exposing the inventory. */
        if (Disks[Found].ValidPartitionTable) {
            uint32_t I;
            for (I = 0; I < Found; ++I) {
                if (!Disks[I].ValidPartitionTable ||
                    Disks[I].IsGpt != Disks[Found].IsGpt) continue;
                if (Disks[Found].IsGpt ?
                    !memcmp(Disks[I].GptSignature, Disks[Found].GptSignature, 16) :
                    (Disks[Found].Signature != 0 &&
                     Disks[I].Signature == Disks[Found].Signature))
                    return Rc95LdrCorruptData;
            }
        }
        ++Found;
    }
    *Count = Found;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosEnumerateArcDisks(const RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_ARC_DISK_INPUT *Disks, char (*Names)[48], size_t Capacity,
    void *Scratch, size_t ScratchSize, uint32_t *Count)
{
    return Rc95LdrBiosEnumerateArcDisksForBoot(Services, 0, Disks, Names,
        Capacity, Scratch, ScratchSize, Count);
}

RC95LDR_STATUS Rc95LdrBiosBindHiberHandoff(RC95LDR_WINLOAD_PLATFORM *p,
    RC95LDR_BIOS_HIBER_HANDOFF *c,uint64_t max)
{
    if(!p||p->StructureSize<sizeof(*p)||!c||!c->Quiesce||!c->Isolate||
       !p->AllocateHiberArenaAt||max<0x100000u||max>UINT64_C(0x100000000))
        return Rc95LdrInvalidParameter;
    p->ExitHiberFirmwareAndTransfer=Rc95LdrBiosHiberHandoff;
    p->HiberFirmwareContext=c;p->HiberMaxPhysical=max;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrBiosHiberHandoff(void *opaque,uint64_t entry,uint64_t env)
{
#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
    RC95LDR_BIOS_HIBER_HANDOFF *c=opaque;
    RC95LDR_STATUS s;
    if(!c||!c->Quiesce||!c->Isolate||!env||env>UINT32_MAX-4096u||
       entry!=env+4096u||(env&4095u))return Rc95LdrInvalidParameter;
    s=c->Quiesce(c->Context);
    if(s!=Rc95LdrSuccess)return s;
    /* No BIOS calls after successful isolation. If isolation fails it
       must have rolled back its hardware changes before returning. */
    s=c->Isolate(c->Context);
    if(s!=Rc95LdrSuccess)return s;
    Rc95LdrHiberEnterEnvironment(entry,env);
#else
    (void)opaque;(void)entry;(void)env;
    return Rc95LdrUnsupported;
#endif
}
