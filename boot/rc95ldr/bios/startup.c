#include "include/rc95ldrbiosstartup.h"
#include "include/rc95ldrbiosmodule.h"
#include "include/rc95ldrbioscd.h"
#include "include/rc95ldrbiosmemory.h"
#include "../fs/include/rc95ldr_wim_provider.h"
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#include "include/rc95ldrbiosamd64handoff.h"
#elif defined(RC95LDR_BIOS_NATIVE_I386)
#include "include/rc95ldrbiosi386handoff.h"
#endif
#include <string.h>
#include <stddef.h>

static RC95LDR_STATUS
Rc95LdrBiosRestartSystem(void *Context)
{
    RC95LDR_BIOS_SERVICES *Services=(RC95LDR_BIOS_SERVICES*)Context;
    RC95LDR_BIOS_REGISTERS Registers;
    RC95LDR_STATUS Status;
    if(!Services || Rc95LdrBiosValidateServices(Services)!=Rc95LdrSuccess ||
       !Services->InvokeInterrupt) return Rc95LdrInvalidParameter;
    memset(&Registers,0,sizeof(Registers));
    /* INT 19h re-enters the BIOS bootstrap loader. A conforming BIOS normally
       does not return; report failure if firmware unexpectedly does. */
    Status=Services->InvokeInterrupt(Services->Context,0x19u,&Registers);
    return Status==Rc95LdrSuccess ? Rc95LdrIoError : Status;
}

static RC95LDR_STATUS
BiosMenuEnumerateModes(void *Context,RC95LDR_FIRMWARE_VIDEO_MODE *Modes,
    size_t Capacity,size_t *Count)
{
    RC95LDR_BIOS_STARTUP *S=(RC95LDR_BIOS_STARTUP *)Context;
    if(!S)return Rc95LdrInvalidParameter;
    return Rc95LdrBiosEnumerateFirmwareModes(&S->VideoContext,Modes,Capacity,Count);
}
static RC95LDR_STATUS
BiosMenuSetMode(void *Context,uint32_t ModeId)
{
    RC95LDR_BIOS_STARTUP *S=(RC95LDR_BIOS_STARTUP *)Context;
    if(!S)return Rc95LdrInvalidParameter;
    return Rc95LdrBiosSetFirmwareVideoMode(&S->VideoContext,ModeId);
}
static RC95LDR_STATUS
BiosMenuMapFramebuffer(void *Context,uint64_t Base,uint64_t Size,void **Mapping)
{
    RC95LDR_BIOS_STARTUP *S=(RC95LDR_BIOS_STARTUP *)Context;
    if(!S)return Rc95LdrInvalidParameter;
    return Rc95LdrBiosMapFirmwareFramebuffer(&S->VideoContext,Base,Size,Mapping);
}
static RC95LDR_STATUS
BiosMenuSelectAdvancedOption(void *Context,size_t OptionIndex)
{
    RC95LDR_BIOS_TEXT *Text=(RC95LDR_BIOS_TEXT *)Context;
    RC95LDR_BIOS_STARTUP *Startup;
    if(!Text || !Text->Startup)return Rc95LdrInvalidParameter;
    Startup=Text->Startup;
    if(OptionIndex==5u){Startup->LaunchBtrfsUtility=1u;return Rc95LdrSuccess;}
    if(OptionIndex<5u && Startup->FirmwareMenuAdvancedOption)
        return Startup->FirmwareMenuAdvancedOption(
            Startup->FirmwareMenuAdvancedOptionContext,OptionIndex);
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS
BiosMenuReadKey(void *Context,uint32_t *Key)
{
    RC95LDR_BIOS_STARTUP *S=(RC95LDR_BIOS_STARTUP *)Context;
    if(!S)return Rc95LdrInvalidParameter;
    return Rc95LdrBiosReadKey(&S->TextContext,Key);
}

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
typedef struct _RC95LDR_BIOS_WIM_ALLOCATION {
    uint64_t Base;
    uint64_t Length;
} RC95LDR_BIOS_WIM_ALLOCATION;

typedef struct _RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT {
    const RC95LDR_WINLOAD_PLATFORM *Platform;
    RC95LDR_BIOS_WIM_ALLOCATION Allocations[
        RC95LDR_BIOS_MEMORY_ALLOCATIONS];
    RC95LDR_STATUS CallbackStatus;
} RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT;

typedef struct _RC95LDR_BIOS_WIM_WINLOAD_CONTEXT {
    void *CallerContext;
    const RC95LDR_WINDOWS_INSTALLATION *SelectedInstallation;
    const RC95LDR_VOLUME *WimVolume;
    RC95LDR_BUILD_BOOT_REQUEST BuildBootRequest;
    RC95LDR_RELEASE_BOOT_REQUEST ReleaseBootRequest;
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT NativeProviderInput;
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *NativeProvider;
    const RC95LDR_RC95_NATIVE_PROVIDER_INPUT *PreviousNativeProviderInput;
} RC95LDR_BIOS_WIM_WINLOAD_CONTEXT;

static void *
Rc95LdrBiosWimAllocate(void *Opaque, size_t Size)
{
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *Context =
        (RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *)Opaque;
    const uint64_t PageMask = RC95LDR_BIOS_PAGE_SIZE - 1u;
    uint64_t Rounded, PhysicalAddress = 0;
    size_t Index, Slot = RC95LDR_BIOS_MEMORY_ALLOCATIONS;
    RC95LDR_STATUS Status;

    if (!Context || !Context->Platform || !Size ||
        Size > UINT64_MAX - PageMask) {
        if (Context)
            Context->CallbackStatus = Rc95LdrInvalidParameter;
        return NULL;
    }

    Rounded = ((uint64_t)Size + PageMask) & ~PageMask;
    if (!Rounded || Rounded > SIZE_MAX) {
        Context->CallbackStatus = Rc95LdrOutOfBounds;
        return NULL;
    }
    for (Index = 0; Index < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++Index) {
        if (!Context->Allocations[Index].Base) {
            Slot = Index;
            break;
        }
    }
    if (Slot == RC95LDR_BIOS_MEMORY_ALLOCATIONS) {
        Context->CallbackStatus = Rc95LdrOutOfMemory;
        return NULL;
    }

    Status = Context->Platform->AllocatePages(Context->Platform->Context,
        Rounded, RC95LDR_BIOS_PAGE_SIZE, &PhysicalAddress);
    if (Status != Rc95LdrSuccess) {
        Context->CallbackStatus = Status;
        return NULL;
    }
    if (!PhysicalAddress ||
        (PhysicalAddress & PageMask) ||
        PhysicalAddress > UINTPTR_MAX ||
        Rounded - 1u > (uint64_t)UINTPTR_MAX - PhysicalAddress) {
        Context->Platform->FreePages(Context->Platform->Context,
            PhysicalAddress, Rounded);
        Context->CallbackStatus = Rc95LdrOutOfBounds;
        return NULL;
    }
    Status = Context->Platform->ValidateAllocationExtent(
        Context->Platform->Context, PhysicalAddress, PhysicalAddress,
        Rounded, RC95LDR_BIOS_PAGE_SIZE);
    if (Status != Rc95LdrSuccess) {
        Context->Platform->FreePages(Context->Platform->Context,
            PhysicalAddress, Rounded);
        Context->CallbackStatus = Status;
        return NULL;
    }

    memset((void *)(uintptr_t)PhysicalAddress, 0, (size_t)Rounded);
    Context->Allocations[Slot].Base = PhysicalAddress;
    Context->Allocations[Slot].Length = Rounded;
    return (void *)(uintptr_t)PhysicalAddress;
}

static void
Rc95LdrBiosWimFree(void *Opaque, void *Allocation)
{
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *Context =
        (RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *)Opaque;
    uint64_t Base = (uint64_t)(uintptr_t)Allocation;
    size_t Index;

    if (!Context || !Context->Platform || !Allocation)
        return;
    for (Index = 0; Index < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++Index) {
        RC95LDR_BIOS_WIM_ALLOCATION *Entry =
            &Context->Allocations[Index];
        if (Entry->Base == Base) {
            Context->Platform->FreePages(Context->Platform->Context,
                Entry->Base, Entry->Length);
            memset(Entry, 0, sizeof(*Entry));
            return;
        }
    }
    Context->CallbackStatus = Rc95LdrInvalidParameter;
}

static int
Rc95LdrBiosWimRootMatches(const uint16_t *SystemRoot)
{
    static const uint16_t Expected[] =
        { '\\', 'W', 'i', 'n', 'd', 'o', 'w', 's', 0 };
    size_t Index;
    if (!SystemRoot)
        return 0;
    for (Index = 0; Index < sizeof(Expected) / sizeof(Expected[0]); ++Index) {
        uint16_t Actual = SystemRoot[Index];
        uint16_t Wanted = Expected[Index];
        if (Actual >= 'A' && Actual <= 'Z')
            Actual = (uint16_t)(Actual + ('a' - 'A'));
        if (Wanted >= 'A' && Wanted <= 'Z')
            Wanted = (uint16_t)(Wanted + ('a' - 'A'));
        if (Actual != Wanted)
            return 0;
    }
    return 1;
}

static RC95LDR_STATUS
Rc95LdrBiosWimBuildRequest(void *Opaque, RC95LDR_WINLOAD_REQUEST *Request)
{
    RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *Flow =
        (RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *)Opaque;
    RC95LDR_STATUS Status;
    if (!Flow || !Flow->BuildBootRequest || !Request)
        return Rc95LdrInvalidParameter;
    Status = Flow->BuildBootRequest(Flow, Request);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Request->StructureSize < sizeof(*Request) ||
        Request->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        Request->OsFamily != Rc95LdrOsRc95 ||
        Request->Firmware != Rc95LdrFirmwareBios ||
        Request->BootEntryKind != Rc95LdrEntryRc95Winload ||
        !Rc95LdrBiosWimRootMatches(Request->SystemRoot))
        return Rc95LdrInvalidImage;
    return Rc95LdrSuccess;
}

static void
Rc95LdrBiosWimReleaseRequest(void *Opaque, RC95LDR_WINLOAD_REQUEST *Request)
{
    RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *Flow =
        (RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *)Opaque;
    if (Flow && Flow->ReleaseBootRequest)
        Flow->ReleaseBootRequest(Flow, Request);
}

static RC95LDR_STATUS
Rc95LdrBiosStartRc95Wim(
    const RC95LDR_WINLOAD_STARTUP *Startup,
    const RC95LDR_VOLUME *BootVolume,
    RC95LDR_WINLOAD_RESULT *Result)
{
    static const uint16_t SystemRoot[] =
        { '\\', 'W', 'i', 'n', 'd', 'o', 'w', 's', 0 };
    RC95LDR_WIM_CONTEXT Wim;
    RC95LDR_WIM_ALLOCATOR Allocator;
    /* This BIOS entry path is non-reentrant; keep large state off its 16 KiB stack. */
    static RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT AllocatorContext;
    static RC95LDR_WINDOWS_INSTALLATION Installation;
    RC95LDR_VOLUME WimVolume;
    RC95LDR_VOLUME_PROVIDER_CONTEXT ProviderContext;
    RC95LDR_FILE_PROVIDER Provider;
    RC95LDR_FILE_PROVIDER_SCOPE Scope;
    RC95LDR_BIOS_WIM_WINLOAD_CONTEXT Flow;
    RC95LDR_WINLOAD_STARTUP BoundStartup;
    RC95LDR_WINLOAD_PLATFORM BoundPlatform;
    size_t ImageIndex, PlatformSize;
    RC95LDR_STATUS Status, CleanupStatus;

    if (!Startup || !BootVolume || !BootVolume->FileSystem ||
        !Startup->Platform || !Startup->BuildBootRequest ||
        !Startup->ReleaseBootRequest || !Result)
        return Rc95LdrInvalidParameter;

    memset(&Wim, 0, sizeof(Wim));
    memset(&AllocatorContext, 0, sizeof(AllocatorContext));
    memset(&Installation, 0, sizeof(Installation));
    memset(&WimVolume, 0, sizeof(WimVolume));
    memset(&ProviderContext, 0, sizeof(ProviderContext));
    memset(&Provider, 0, sizeof(Provider));
    memset(&Scope, 0, sizeof(Scope));
    memset(&Flow, 0, sizeof(Flow));

    AllocatorContext.Platform = Startup->Platform;
    AllocatorContext.CallbackStatus = Rc95LdrSuccess;
    Allocator.Context = &AllocatorContext;
    Allocator.Allocate = Rc95LdrBiosWimAllocate;
    Allocator.Free = Rc95LdrBiosWimFree;

    Status = Rc95LdrWimOpenFile(&Wim, BootVolume, "sources/boot.wim",
        RC95LDR_WIM_DEFAULT_MAX_IMAGE_SIZE,
        RC95LDR_WIM_DEFAULT_MAX_RESOURCE_SIZE,
        RC95LDR_WIM_DEFAULT_MAX_FILE_SIZE, &Allocator, NULL);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;
    Status = Rc95LdrWimFindImageByName(&Wim, "RC95-OS", &ImageIndex);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;
    Status = Rc95LdrWimSelectImage(&Wim, ImageIndex, &WimVolume, NULL);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;

    memcpy(Installation.SystemRootUtf16, SystemRoot, sizeof(SystemRoot));
    Installation.SystemRootCharacters =
        (uint32_t)(sizeof(SystemRoot) / sizeof(SystemRoot[0]) - 1u);
    Status = Rc95LdrInitializeVolumeFileProvider(
        &WimVolume, &ProviderContext, &Provider);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;
    Status = Rc95LdrBeginFileProviderScope(&Provider, &Scope);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;

    Flow.CallerContext = Startup->Context;
    Flow.SelectedInstallation = &Installation;
    Flow.WimVolume = &WimVolume;
    Flow.BuildBootRequest = Startup->BuildBootRequest;
    Flow.ReleaseBootRequest = Startup->ReleaseBootRequest;

    BoundStartup = *Startup;
    PlatformSize = Startup->Platform->StructureSize;
    if (PlatformSize > sizeof(BoundPlatform))
        PlatformSize = sizeof(BoundPlatform);
    memset(&BoundPlatform, 0, sizeof(BoundPlatform));
    memcpy(&BoundPlatform, Startup->Platform, PlatformSize);
    BoundPlatform.StructureSize = (uint32_t)PlatformSize;
    BoundStartup.Platform = &BoundPlatform;
    BoundStartup.Context = &Flow;
    BoundStartup.BuildBootRequest = Rc95LdrBiosWimBuildRequest;
    BoundStartup.ReleaseBootRequest = Rc95LdrBiosWimReleaseRequest;
    BoundStartup.SelectedInstallation = &Installation;

    if (BoundPlatform.BuildNativePreparation ==
            Rc95LdrRc95NativeBuildPreparation) {
        Flow.NativeProvider =
            (RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *)
                BoundPlatform.NativePreparationContext;
        if (!Flow.NativeProvider || !Flow.NativeProvider->Input ||
            !Flow.NativeProvider->Result ||
            Flow.NativeProvider->Input->StructureSize <
                sizeof(RC95LDR_RC95_NATIVE_PROVIDER_INPUT) ||
            Flow.NativeProvider->Input->Version !=
                RC95LDR_RC95_PROVIDER_VERSION ||
            !Flow.NativeProvider->Input->Profile ||
            Flow.NativeProvider->Input->Profile->Firmware !=
                Rc95LdrFirmwareBios) {
            Status = Rc95LdrInvalidParameter;
            goto Cleanup;
        }
        Flow.PreviousNativeProviderInput = Flow.NativeProvider->Input;
        Flow.NativeProviderInput = *Flow.NativeProvider->Input;
        Flow.NativeProviderInput.SelectedInstallation = &Installation;
        Flow.NativeProviderInput.BootFileProvider = &Provider;
        Flow.NativeProviderInput.WinloadPlatform = &BoundPlatform;
        Flow.NativeProvider->Input = &Flow.NativeProviderInput;
    }

    Status = Rc95LdrBiosWinloadEntry(&BoundStartup, Result);

Cleanup:
    if (Scope.Active) {
        CleanupStatus = Rc95LdrEndFileProviderScope(&Scope);
        if (Status == Rc95LdrSuccess)
            Status = CleanupStatus;
    }
    if (Flow.NativeProvider && Flow.PreviousNativeProviderInput)
        Flow.NativeProvider->Input = Flow.PreviousNativeProviderInput;
    Rc95LdrWimUnmount(&Wim);
    if ((Status == Rc95LdrSuccess || Status == Rc95LdrOutOfMemory) &&
        AllocatorContext.CallbackStatus != Rc95LdrSuccess)
        Status = AllocatorContext.CallbackStatus;
    return Status;
}
#endif

static RC95LDR_STATUS
Rc95LdrBiosDispatchInitialize(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT *DispatchContext =
        (RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT *)Opaque;
    RC95LDR_BIOS_STARTUP *Startup;
    RC95LDR_STATUS Status;

    if (!DispatchContext || !DispatchContext->Startup || !BootContext)
        return Rc95LdrInvalidParameter;
    Startup = DispatchContext->Startup;
    if (Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        !Startup->BiosServices || !Startup->MemoryReservations ||
        !Startup->FirmwareMemoryRanges || !Startup->FirmwareMemoryCapacity ||
        !Startup->BuildBootRequest || !Startup->ReleaseBootRequest ||
        Startup->Platform.StructureSize <
            offsetof(RC95LDR_WINLOAD_PLATFORM, TextUi) ||
        Startup->Platform.Version != RC95LDR_WINLOAD_ABI_VERSION)
        return Rc95LdrInvalidParameter;

    Status = Rc95LdrBiosValidateServices(Startup->BiosServices);
    if (Status != Rc95LdrSuccess)
        return Status;
    Startup->BootContext = *BootContext;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95LdrBiosDispatchBoot(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT *DispatchContext =
        (RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT *)Opaque;
    RC95LDR_STATUS Status;
    if (!DispatchContext || !DispatchContext->Startup || !BootContext)
        return Rc95LdrInvalidParameter;
    DispatchContext->Startup->BootContext = *BootContext;
#if defined(RC95LDR_BIOS_NATIVE_I386) || \
    defined(RC95LDR_BIOS_NATIVE_AMD64)
    /* Host policy builds may run on x86 but do not link privileged entry asm. */
    Status = Rc95LdrBiosInvokeNativeEntry(DispatchContext->Startup);
#else
    Status = Rc95LdrUnsupported;
#endif
    *BootContext = DispatchContext->Startup->BootContext;
    return Status;
}

static RC95LDR_STATUS
Rc95LdrBiosDispatchShutdown(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    (void)Opaque;
    (void)BootContext;
    /* PrepareNativePlatform owns and unwinds its temporary mounts/providers. */
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosCreatePlatformDispatch(
    RC95LDR_BIOS_PLATFORM_DISPATCH_CONTEXT *DispatchContext,
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_PLATFORM_DISPATCH *Dispatch)
{
    if (!DispatchContext || !Startup || !Dispatch)
        return Rc95LdrInvalidParameter;

    DispatchContext->Startup = Startup;
    memset(Dispatch, 0, sizeof(*Dispatch));
    Dispatch->StructureSize = sizeof(*Dispatch);
    Dispatch->Version = RC95LDR_PLATFORM_DISPATCH_VERSION;
    Dispatch->Platform = Rc95LdrPlatformBios;
#if defined(RC95LDR_BIOS_NATIVE_I386)
    Dispatch->ArchitectureMask = RC95LDR_PLATFORM_ARCH_I386;
#elif defined(RC95LDR_BIOS_NATIVE_AMD64)
    Dispatch->ArchitectureMask = RC95LDR_PLATFORM_ARCH_AMD64;
#else
    Dispatch->ArchitectureMask = RC95LDR_PLATFORM_ARCH_I386 |
                                 RC95LDR_PLATFORM_ARCH_AMD64;
#endif
    Dispatch->PlatformContext = DispatchContext;
    Dispatch->Initialize = Rc95LdrBiosDispatchInitialize;
    Dispatch->Boot = Rc95LdrBiosDispatchBoot;
    Dispatch->Shutdown = Rc95LdrBiosDispatchShutdown;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosBindFirmwareMenuOps(RC95LDR_BIOS_STARTUP *Startup,
                               RC95LDR_FIRMWARE_MENU_OPS *MenuOps)
{
    RC95LDR_STATUS Status;
    if (!Startup || !MenuOps ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        MenuOps->StructureSize < sizeof(*MenuOps) ||
        MenuOps->Version != RC95LDR_FIRMWARE_MENU_VERSION)
        return Rc95LdrInvalidParameter;

    /* The menu writes the BCD value for the entry actually selected. Keep
       this pointer attached to caller-owned startup storage until dispatch. */
    /* A host/test caller may supply its own complete firmware operations.
       Preserve that provider; native BIOS services are installed only when
       the caller leaves the adapter slots empty. */
    Startup->FirmwareMenuAdvancedOption=MenuOps->SelectAdvancedOption;
    Startup->FirmwareMenuAdvancedOptionContext=MenuOps->Context;
    if(Startup->BiosServices){
        Status=Rc95LdrBiosValidateServices(Startup->BiosServices);
        if(Status!=Rc95LdrSuccess)return Status;
        if(!MenuOps->EnumerateModes&&!MenuOps->SetMode&&
           !MenuOps->MapFramebuffer&&!MenuOps->ReadKey&&
           !MenuOps->TextUi&&!MenuOps->TextUiExtension){
            if(!Startup->TextContext.Services){
                Status=Rc95LdrBiosInitializeTextUi(Startup->BiosServices,
                    &Startup->TextContext,&Startup->TextUi,&Startup->TextUiExtension);
                if(Status!=Rc95LdrSuccess)return Status;
            }
            if(!Startup->VideoContext.Text.Services){
                Status=Rc95LdrBiosInitializeVideo(Startup->BiosServices,
                    &Startup->VideoContext,&Startup->VideoPlatform);
                if(Status!=Rc95LdrSuccess)return Status;
            }
            MenuOps->Context=Startup;
            MenuOps->EnumerateModes=BiosMenuEnumerateModes;
            MenuOps->SetMode=BiosMenuSetMode;
            MenuOps->MapFramebuffer=BiosMenuMapFramebuffer;
            MenuOps->ReadKey=BiosMenuReadKey;
            MenuOps->TextUi=&Startup->TextUi;
            MenuOps->TextUiExtension=&Startup->TextUiExtension;
        }else if(!MenuOps->EnumerateModes||!MenuOps->SetMode||
                 !MenuOps->MapFramebuffer||!MenuOps->ReadKey||
                 !MenuOps->TextUi||!MenuOps->TextUiExtension){
            return Rc95LdrInvalidParameter;
        }
        if(!MenuOps->RestartSystem){
            MenuOps->RestartContext=Startup->BiosServices;
            MenuOps->RestartSystem=Rc95LdrBiosRestartSystem;
        }
    }
    Startup->TextContext.Startup=Startup;
    Startup->TextUiExtension.Context=&Startup->TextContext;
    Startup->TextUiExtension.SelectAdvancedOption=BiosMenuSelectAdvancedOption;
    MenuOps->GraphicsModeDisabledOutput = &Startup->GraphicsModeDisabled;
    return Rc95LdrSuccess;
}

typedef struct _RC95LDR_BIOS_APP_PLATFORM_CONTEXT {
    const RC95LDR_WINLOAD_PLATFORM *Platform;
} RC95LDR_BIOS_APP_PLATFORM_CONTEXT;

static RC95LDR_STATUS
BiosAppPlatformOpenFile(void *Opaque,const uint16_t *Path,
                        RC95LDR_WINLOAD_FILE *File)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    return (!C||!C->Platform)?Rc95LdrInvalidParameter:
        Rc95LdrWinloadFileOpen(C->Platform,Path,File);
}
static RC95LDR_STATUS
BiosAppPlatformReadFileAt(void *Opaque,const RC95LDR_WINLOAD_FILE *File,
                          uint64_t Offset,void *Buffer,size_t Length)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    return (!C||!C->Platform)?Rc95LdrInvalidParameter:
        Rc95LdrWinloadFileReadAt(C->Platform,File,Offset,Buffer,Length);
}
static void
BiosAppPlatformCloseFile(void *Opaque,RC95LDR_WINLOAD_FILE *File)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    if(C&&C->Platform)Rc95LdrWinloadFileClose(C->Platform,File);
}
static RC95LDR_STATUS
BiosAppPlatformAllocatePages(void *Opaque,uint64_t Size,uint64_t Alignment,
                             uint64_t *Base)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    return (!C||!C->Platform||!C->Platform->AllocatePages)?
        Rc95LdrInvalidParameter:C->Platform->AllocatePages(
            C->Platform->Context,Size,Alignment,Base);
}
static void
BiosAppPlatformFreePages(void *Opaque,uint64_t Base,uint64_t Size)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    if(C&&C->Platform&&C->Platform->FreePages)
        C->Platform->FreePages(C->Platform->Context,Base,Size);
}
static RC95LDR_STATUS
BiosAppPlatformValidateExtent(void *Opaque,uint64_t Physical,uint64_t Virtual,
                              uint64_t Size,uint64_t Alignment)
{
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT *C=(RC95LDR_BIOS_APP_PLATFORM_CONTEXT*)Opaque;
    return (!C||!C->Platform||!C->Platform->ValidateAllocationExtent)?
        Rc95LdrInvalidParameter:C->Platform->ValidateAllocationExtent(
            C->Platform->Context,Physical,Virtual,Size,Alignment);
}

RC95LDR_STATUS
Rc95LdrBiosLaunchPendingApplication(
    RC95LDR_BIOS_STARTUP *Startup,
    const RC95LDR_WINLOAD_PLATFORM *Platform)
{
    static const uint16_t Path[]={'\\','m','k','b','t','r','f','s','.','e','x','e',0};
    RC95LDR_WINLOAD_FILE File;
    RC95LDR_WINLOAD_PLATFORM ApplicationPlatform;
    RC95LDR_BIOS_APP_PLATFORM_CONTEXT ApplicationPlatformContext;
    RC95LDR_STATUS Status;
    uint32_t Architecture;
    if(!Startup || !Startup->LaunchBtrfsUtility)return Rc95LdrSuccess;
    if(!Platform)return Rc95LdrInvalidParameter;
    Startup->LaunchBtrfsUtility=0;
    if(Platform->StructureSize<sizeof(*Platform) ||
       Platform->Version!=RC95LDR_WINLOAD_ABI_VERSION ||
       !Platform->AllocatePages || !Platform->FreePages ||
       !Platform->ValidateAllocationExtent)
        return Rc95LdrInvalidParameter;
    /* Rc95LdrWinloadFileOpen prefers the active, scoped selected-volume
       provider. Do not probe the boot partition or an unrelated default root. */
    memset(&File,0,sizeof(File));
    Status=Rc95LdrWinloadFileOpen(Platform,Path,&File);
    if(Status!=Rc95LdrSuccess)return Status;
    Rc95LdrWinloadFileClose(Platform,&File);
    ApplicationPlatform=*Platform;
    ApplicationPlatformContext.Platform=Platform;
    ApplicationPlatform.Context=&ApplicationPlatformContext;
    ApplicationPlatform.OpenFile=BiosAppPlatformOpenFile;
    ApplicationPlatform.ReadFileAt=BiosAppPlatformReadFileAt;
    ApplicationPlatform.CloseFile=BiosAppPlatformCloseFile;
    ApplicationPlatform.AllocatePages=BiosAppPlatformAllocatePages;
    ApplicationPlatform.FreePages=BiosAppPlatformFreePages;
    ApplicationPlatform.ValidateAllocationExtent=BiosAppPlatformValidateExtent;
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
    Architecture=Rc95LdrModuleAmd64;
#elif defined(RC95LDR_BIOS_NATIVE_I386)
    Architecture=Rc95LdrModuleI386;
#else
    return Rc95LdrUnsupported;
#endif
    return Rc95LdrBiosLoadAndInvokeNativeApplication(
        &ApplicationPlatform,Startup->BiosServices,Path,
        Rc95LdrModuleApplication,Architecture,NULL,0);
}

/* Keep binding and menu invocation together so the ordering cannot be
 * accidentally reversed by the BIOS boot coordinator. */
RC95LDR_STATUS
Rc95LdrBiosRunCandidateMenu(
    RC95LDR_BIOS_STARTUP *Startup,
    RC95LDR_FIRMWARE_MENU_OPS *MenuOps,
    const RC95BCD_HIVE *Hive,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidates,
    size_t CandidateCount,
    const char *Title,
    const char *const *Items,
    const RC95LDR_BCD_BOOT_CANDIDATE **Selected)
{
    RC95LDR_STATUS Status;
    if (!Startup || !MenuOps || !Candidates || !CandidateCount ||
        !Items || !Selected)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrBiosBindFirmwareMenuOps(Startup, MenuOps);
    if (Status != Rc95LdrSuccess)
        return Status;
    Startup->FirmwareMenuOps=MenuOps;
    return Rc95LdrRunBiosCandidateMenu(MenuOps, Hive, Candidates,
        CandidateCount, Title, Items, Selected);
}

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
RC95LDR_STATUS
Rc95LdrPrepareNativePlatform(RC95LDR_BIOS_STARTUP *Startup,
                             RC95LDR_WINLOAD_RESULT *Result)
{
    RC95LDR_STATUS Status;
    RC95LDR_WINLOAD_STARTUP WinloadStartup;

    if (!Startup || !Result ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        !Startup->BiosServices || !Startup->MemoryReservations ||
        !Startup->FirmwareMemoryRanges || !Startup->FirmwareMemoryCapacity ||
        !Startup->BuildBootRequest || !Startup->ReleaseBootRequest ||
        Startup->Platform.StructureSize < offsetof(RC95LDR_WINLOAD_PLATFORM, TextUi) ||
        Startup->Platform.Version != RC95LDR_WINLOAD_ABI_VERSION)
        return Rc95LdrInvalidParameter;

    Startup->FirmwareMemoryCount = 0;
    memset(&Startup->Disk, 0, sizeof(Startup->Disk));
    memset(&Startup->BlockContext, 0, sizeof(Startup->BlockContext));
    memset(&Startup->BlockDevice, 0, sizeof(Startup->BlockDevice));
    memset(&Startup->ElTorito, 0, sizeof(Startup->ElTorito));
    memset(&Startup->IsoVolume, 0, sizeof(Startup->IsoVolume));
    memset(&Startup->FileProviderScope, 0, sizeof(Startup->FileProviderScope));
    Startup->IsoMounted = 0;
    memset(&Startup->TextContext, 0, sizeof(Startup->TextContext));
    memset(&Startup->VideoContext, 0, sizeof(Startup->VideoContext));
    memset(&Startup->VideoPlatform, 0, sizeof(Startup->VideoPlatform));
    memset(&Startup->Framebuffer, 0, sizeof(Startup->Framebuffer));
    memset(&Startup->TextUi, 0, sizeof(Startup->TextUi));
    memset(&Startup->TextUiExtension, 0, sizeof(Startup->TextUiExtension));

    /* The reservation is committed before the gateway can be installed or
       any BIOS scratch buffer can be used by the memory-map collector. */
#if defined(RC95LDR_BIOS_NATIVE_I386)
    /* The i386 first-stage coordinator has already installed the gateway
       and committed its low-memory reservations before entering this ABI. */
    Status = Rc95LdrBiosValidateServices(Startup->BiosServices);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    if (Startup->Platform.StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ExitFirmwareAndValidatedHandoff) +
            sizeof(Startup->Platform.ExitFirmwareAndValidatedHandoff) &&
        !Startup->Platform.ExitFirmwareAndValidatedHandoff)
        Startup->Platform.ExitFirmwareAndValidatedHandoff =
            Rc95LdrBiosI386TransferHandoff;
    if (Startup->Platform.StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ExitFirmwareContext) +
            sizeof(Startup->Platform.ExitFirmwareContext) &&
        !Startup->Platform.ExitFirmwareContext)
        Startup->Platform.ExitFirmwareContext = Startup->Context;
#elif defined(RC95LDR_BIOS_NATIVE_AMD64)
    /*
     * The AMD64 provider (Rc95LdrBiosAmd64BuildPlatform) has already
     * established the reserved low-memory transition workspace and proved the
     * long-mode -> real-mode -> long-mode bridge with the first BIOS call (the
     * E820 collection that placed the final workspace). Services here are the
     * bridge's, not an unverified generic callback. Every BIOS request below
     * runs through it and is accepted only when the RT64 image proved the
     * caller's complete CPU context was restored (see AMD64-BIOS-BRIDGE.md).
     *
     * Keep this separate from the i386 gateway: the services' Context is the
     * AMD64 bridge, and the handoff is the long-mode kernel transfer.
     */
    Status = Rc95LdrBiosValidateServices(Startup->BiosServices);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    if (Startup->Platform.StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ExitFirmwareAndValidatedHandoff) +
            sizeof(Startup->Platform.ExitFirmwareAndValidatedHandoff) &&
        !Startup->Platform.ExitFirmwareAndValidatedHandoff)
        Startup->Platform.ExitFirmwareAndValidatedHandoff =
            Rc95LdrBiosAmd64TransferHandoff;
    if (Startup->Platform.StructureSize >=
            offsetof(RC95LDR_WINLOAD_PLATFORM, ExitFirmwareContext) +
            sizeof(Startup->Platform.ExitFirmwareContext) &&
        !Startup->Platform.ExitFirmwareContext)
        Startup->Platform.ExitFirmwareContext = Startup->Context;
#else
    Status = Rc95LdrUnsupported;
    goto Cleanup;
#endif

    Status = Rc95LdrBiosCollectMemoryMap(
        Startup->BiosServices, Startup->FirmwareMemoryRanges,
        Startup->FirmwareMemoryCapacity, &Startup->FirmwareMemoryCount);
    if (Status != Rc95LdrSuccess) goto Cleanup;

    /* Prefer the native ISO9660 provider when this is an El Torito
       no-emulation boot. Emulated El Torito media remain visible through the
       ordinary EDD disk path; non-CD hard-disk boots are unchanged. */
    Status = Rc95LdrBiosMountElToritoIso(
        Startup->BiosServices, Startup->BiosServices->BootDrive,
        &Startup->ElTorito, &Startup->Disk, &Startup->BlockContext,
        &Startup->BlockDevice, &Startup->IsoVolume);
    if (Status == Rc95LdrSuccess)
        Startup->IsoMounted = 1;
    else if (Status == Rc95LdrNotFound ||
             (Status == Rc95LdrUnsupported &&
              Startup->ElTorito.MediaType != 0))
    {
        Status = Rc95LdrBiosProbeDisk(
            Startup->BiosServices, Startup->BiosServices->BootDrive,
            &Startup->Disk);
        if (Status != Rc95LdrSuccess) goto Cleanup;
        Status = Rc95LdrBiosInitializeBlockDevice(
            Startup->BiosServices, &Startup->Disk,
            &Startup->BlockContext, &Startup->BlockDevice);
        if (Status != Rc95LdrSuccess) goto Cleanup;

        /* Some BIOSes omit INT 13h 4B01h even for a valid El Torito disc.
           A 2048-byte EDD device can still be recognized by its ISO PVD. */
        if (Startup->Disk.BytesPerSector ==
            RC95LDR_ISO9660_LOGICAL_BLOCK_SIZE)
        {
            Status = Rc95LdrIso9660Mount(
                &Startup->IsoVolume, &Startup->BlockDevice);
            if (Status == Rc95LdrSuccess)
                Startup->IsoMounted = 1;
            else if (Status != Rc95LdrInvalidImage &&
                     Status != Rc95LdrNotFound)
                goto Cleanup;
        }
    }
    else
        goto Cleanup;

    Status = Rc95LdrBiosInitializeTextUi(
        Startup->BiosServices, &Startup->TextContext,
        &Startup->TextUi, &Startup->TextUiExtension);
    if (Status != Rc95LdrSuccess) goto Cleanup;

    /* Initialize the native RC95LDR VBE adapter. The BCD-derived
       graphicsmodedisabled policy is BIOS-only; otherwise request exact XGA
       1024x768. A missing VBE mode falls back to the native 80x50 console. */
    Status = Rc95LdrBiosInitializeVideo(Startup->BiosServices,
        &Startup->VideoContext, &Startup->VideoPlatform);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    {
        RC95LDR_BGFX_CONFIG VideoConfig;
        memset(&VideoConfig, 0, sizeof(VideoConfig));
        VideoConfig.StructureSize = sizeof(VideoConfig);
        VideoConfig.Version = RC95LDR_BGFX_VERSION;
        VideoConfig.GraphicsModeDisabled = Startup->GraphicsModeDisabled;
        VideoConfig.PreferredWidth = RC95LDR_BGFX_DEFAULT_WIDTH;
        VideoConfig.PreferredHeight = RC95LDR_BGFX_DEFAULT_HEIGHT;
        Status = Rc95LdrBgfxInitialize(&Startup->VideoPlatform,
            &VideoConfig, RC95LDR_BGFX_FIRMWARE_BIOS,
            &Startup->Framebuffer);
        if (Status == Rc95LdrUnsupported &&
            Startup->GraphicsModeDisabled)
            Status = Rc95LdrSuccess; /* 80x50 text mode was selected. */
        else if (Status == Rc95LdrUnsupported || Status == Rc95LdrNotFound ||
                 Status == Rc95LdrIoError)
            Status = Rc95LdrBiosSetTextMode(&Startup->TextContext, 80u, 50u);
        if (Status != Rc95LdrSuccess) goto Cleanup;
    }

    /* Bind the RC95-OS provider into WINLOAD before copying the startup
       descriptor. Its callbacks and dedicated context are RC95-owned; no
       FreeLoader loader-block structures or construction routines are used. */
    Startup->Platform.TextUi = &Startup->TextUi;
    if (Startup->NativeProvider) {
        if (!Startup->NativeProvider->Input ||
            !Startup->NativeProvider->Input->Profile ||
            Startup->NativeProvider->Input->Profile->Firmware !=
                Rc95LdrFirmwareBios) {
            Status = Rc95LdrInvalidParameter;
            goto Cleanup;
        }
        Status = Rc95LdrAttachRc95NativeProvider(
            &Startup->Platform, Startup->NativeProvider);
        if (Status != Rc95LdrSuccess) goto Cleanup;
    }

    memset(&WinloadStartup, 0, sizeof(WinloadStartup));
    WinloadStartup.StructureSize = sizeof(WinloadStartup);
    WinloadStartup.Version = RC95LDR_STARTUP_ABI_VERSION;
    WinloadStartup.Firmware = Rc95LdrFirmwareBios;
    WinloadStartup.Context = Startup->Context;
    WinloadStartup.BootContext = &Startup->BootContext;
    WinloadStartup.Platform = &Startup->Platform;
    WinloadStartup.BuildBootRequest = Startup->BuildBootRequest;
    WinloadStartup.ReleaseBootRequest = Startup->ReleaseBootRequest;

    if (Startup->IsoMounted)
    {
#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
        RC95LDR_VOLUME BootVolume;
        memset(&BootVolume, 0, sizeof(BootVolume));
        Status = Rc95LdrIso9660BindVolume(&Startup->IsoVolume, &BootVolume);
        if (Status == Rc95LdrSuccess)
            Status = Rc95LdrBiosStartRc95Wim(
                &WinloadStartup, &BootVolume, Result);
#else
        Status = Rc95LdrUnsupported;
#endif
    }
    else
    {
        /* Hard-disk boots must select exactly one BCD-backed native
           filesystem transaction; never build a request against an
           unspecified or ambiguous volume. */
        if (!!Startup->NtfsBoot == !!Startup->BtrfsBoot) {
            Status = Rc95LdrInvalidParameter;
            goto Cleanup;
        }
        /* A menu is opt-in, but partial configuration is rejected rather
           than silently reverting to automatic default selection. */
        if(Startup->FirmwareMenuOps || Startup->FirmwareMenuTitle ||
           Startup->FirmwareMenuItems){
            if(!Startup->FirmwareMenuOps){
                Status=Rc95LdrInvalidParameter;
                goto Cleanup;
            }
        }
        if (Startup->NtfsBoot){
            Startup->NtfsBoot->MenuStartup =
                Startup->FirmwareMenuOps ? Startup : NULL;
            Status = Rc95LdrBiosStartWindowsFromNtfs(
                &Startup->BlockContext, &Startup->Disk, &Startup->TextUi,
                &WinloadStartup, Startup->NtfsBoot, Result);
        }else{
            Startup->BtrfsBoot->MenuStartup =
                Startup->FirmwareMenuOps ? Startup : NULL;
            Status = Rc95LdrBiosStartWindowsFromBtrfs(
                &Startup->BlockContext, &Startup->Disk, &Startup->TextUi,
                &WinloadStartup, Startup->BtrfsBoot, Result);
        }
    }

Cleanup:
    /*
     * Unwind in reverse acquisition order. The provider scope may still own
     * file handles when WINLOAD fails; close it before unmounting its volume.
     * Preserve the first operational error, but surface cleanup failure when
     * the boot operation itself otherwise succeeded.
     */
    if (Startup->FileProviderScope.Active)
    {
        RC95LDR_STATUS ScopeStatus =
            Rc95LdrEndFileProviderScope(&Startup->FileProviderScope);
        if (Status == Rc95LdrSuccess)
            Status = ScopeStatus;
    }
    if (Startup->IsoMounted)
    {
        Rc95LdrIso9660Unmount(&Startup->IsoVolume);
        Startup->IsoMounted = 0;
    }
    return Status;
}
#else
/* Host-side BIOS service tests use an injected InvokeInterrupt implementation. */
RC95LDR_STATUS
Rc95LdrPrepareNativePlatform(RC95LDR_BIOS_STARTUP *Startup,
                             RC95LDR_WINLOAD_RESULT *Result)
{
    if (!Startup || !Result) return Rc95LdrInvalidParameter;
    return Rc95LdrUnsupported;
}
#endif
