#include "include/rc95ldruefiimageboot.h"
#include "include/rc95ldruefientry.h"
#include "rc95ldrentry.h"
#include <string.h>

typedef struct _RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT
{
    EFI_HANDLE ImageHandle;
    EFI_SYSTEM_TABLE *SystemTable;
    RC95LDR_UEFI_IMAGE_CONTEXT Image;
    RC95LDR_UEFI_NATIVE_DISCOVERY_CONTEXT Discovery;
    RC95LDR_UEFI_IMAGE_BOOT_CONFIG *Configuration;
} RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT;

static RC95LDR_STATUS
UefiDispatchInitialize(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *Context =
        (RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *)Opaque;
    (void)BootContext;
    if (!Context || !Context->ImageHandle || !Context->SystemTable ||
        !Context->Configuration)
        return Rc95LdrInvalidParameter;
    memset(&Context->Image, 0, sizeof(Context->Image));
    memset(&Context->Discovery, 0, sizeof(Context->Discovery));
    return Rc95LdrUefiInitializeImage(
        Context->ImageHandle, Context->SystemTable, &Context->Image);
}

static RC95LDR_STATUS
UefiDispatchBoot(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *Context =
        (RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *)Opaque;
    RC95LDR_UEFI_IMAGE_BOOT_CONFIG *C;
    (void)BootContext;
    if (!Context || !Context->Configuration)
        return Rc95LdrInvalidParameter;
    C = Context->Configuration;
    Rc95LdrSetStage(BootContext, Rc95LdrStageBlockIo);
    *C->Startup.BootContext = *BootContext;
    {
        RC95LDR_STATUS Status = Rc95LdrUefiNativeDiscoverAndStartWindows(
            &Context->Discovery, &Context->Image, C->Architecture,
            C->Partitions, C->PartitionCapacity,
            C->Candidates, C->CandidateCapacity, &C->CandidateCount,
            C->HiveBuffer, C->HiveCapacity, &C->Startup, &C->Result,
            &C->SelectedInstallation, &C->SelectedEspIndex, C->TextUi);
        *BootContext = *C->Startup.BootContext;
        return Status;
    }
}

static RC95LDR_STATUS
UefiDispatchShutdown(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    (void)Opaque;
    (void)BootContext;
    /* NativeDiscoverAndStartWindows tears down its discovery context itself. */
    return Rc95LdrSuccess;
}

static int UefiArchitectureMatches(uint32_t Architecture)
{
#if defined(_M_IX86) || defined(__i386__)
    return Architecture == Rc95LdrModuleI386;
#elif defined(_M_AMD64) || defined(_M_X64) || \
      defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
    return Architecture == Rc95LdrModuleAmd64;
#else
    (void)Architecture;
    return 0;
#endif
}

RC95LDR_STATUS
Rc95LdrUefiValidateImageBootConfig(
    const RC95LDR_UEFI_IMAGE_BOOT_CONFIG *C,
    uint32_t NativeArchitecture)
{
    if (!C || C->Signature != RC95LDR_UEFI_IMAGE_BOOT_CONFIG_SIGNATURE ||
        C->StructureSize < sizeof(*C) ||
        C->Version != RC95LDR_UEFI_IMAGE_BOOT_CONFIG_VERSION ||
        C->Architecture != NativeArchitecture ||
        !UefiArchitectureMatches(NativeArchitecture) ||
        !C->Partitions || !C->PartitionCapacity ||
        !C->Candidates || !C->CandidateCapacity ||
        !C->HiveBuffer || !C->HiveCapacity ||
        C->Startup.StructureSize < sizeof(C->Startup) ||
        C->Startup.Version != RC95LDR_STARTUP_ABI_VERSION ||
        C->Startup.Firmware != Rc95LdrFirmwareUefi ||
        !C->Startup.BootContext || !C->Startup.Platform ||
        !C->Startup.BuildBootRequest || !C->Startup.ReleaseBootRequest)
        return Rc95LdrInvalidParameter;
    return Rc95LdrSuccess;
}

static EFI_STATUS UefiStatusFromLoaderStatus(RC95LDR_STATUS Status)
{
    switch (Status)
    {
    case Rc95LdrSuccess: return EFI_SUCCESS;
    case Rc95LdrInvalidParameter: return EFI_INVALID_PARAMETER;
    case Rc95LdrOutOfMemory: return EFI_OUT_OF_RESOURCES;
    case Rc95LdrNotFound: return EFI_NOT_FOUND;
    case Rc95LdrUnsupported: return EFI_UNSUPPORTED;
    case Rc95LdrBufferTooSmall: return EFI_BUFFER_TOO_SMALL;
    default: return EFI_LOAD_ERROR;
    }
}

EFI_STATUS EFIAPI
Rc95LdrUefiImageEntry(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT Adapter;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    RC95LDR_BOOT_CONTEXT BootContext;
    RC95LDR_STATUS Status;
    uint32_t Architecture;
    RC95LDR_ARCHITECTURE CoreArchitecture;

#if defined(_M_IX86) || defined(__i386__)
    Architecture = Rc95LdrModuleI386;
    CoreArchitecture = Rc95LdrArchitectureI386;
#elif defined(_M_AMD64) || defined(_M_X64) || \
      defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
    Architecture = Rc95LdrModuleAmd64;
    CoreArchitecture = Rc95LdrArchitectureAmd64;
#else
    (void)ImageHandle;
    (void)SystemTable;
    return EFI_UNSUPPORTED;
#endif

    Status = Rc95LdrUefiValidateImageBootConfig(
        &Rc95LdrUefiImageBootConfiguration, Architecture);
    if (Status != Rc95LdrSuccess)
        return EFI_INVALID_PARAMETER;

    memset(&Adapter, 0, sizeof(Adapter));
    Adapter.ImageHandle = ImageHandle;
    Adapter.SystemTable = SystemTable;
    Adapter.Configuration = &Rc95LdrUefiImageBootConfiguration;

    memset(&Dispatch, 0, sizeof(Dispatch));
    Dispatch.StructureSize = sizeof(Dispatch);
    Dispatch.Version = RC95LDR_PLATFORM_DISPATCH_VERSION;
    Dispatch.Platform = Rc95LdrPlatformUefi;
    Dispatch.ArchitectureMask =
        (CoreArchitecture == Rc95LdrArchitectureI386) ?
        RC95LDR_PLATFORM_ARCH_I386 : RC95LDR_PLATFORM_ARCH_AMD64;
    Dispatch.PlatformContext = &Adapter;
    Dispatch.Initialize = UefiDispatchInitialize;
    Dispatch.Boot = UefiDispatchBoot;
    Dispatch.Shutdown = UefiDispatchShutdown;

    Rc95LdrInitializeContext(&BootContext, NULL);
    Status = Rc95LdrDispatchPlatform(
        &BootContext, &Dispatch, CoreArchitecture);
    return UefiStatusFromLoaderStatus(Status);
}
