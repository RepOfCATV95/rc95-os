#include "include/rc95ldruefiimageboot.h"
#include "include/rc95ldruefientry.h"
#include "include/rc95ldruefiservices.h"
#include "include/rc95ldruefioptical.h"
#include "include/rc95ldruefinativediscovery.h"
#include "../core/include/rc95ldrentry.h"
#include <string.h>

#define RC95LDR_UEFI_WIM_OPEN_SLOTS 4u

typedef struct _RC95LDR_UEFI_WIM_FILE_SLOT {
    RC95LDR_MODULE_FILE File;
    UINT32 InUse;
} RC95LDR_UEFI_WIM_FILE_SLOT;

typedef struct _RC95LDR_UEFI_WIM_BOOT_SOURCE {
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image;
    RC95LDR_UEFI_SERVICE_CONTEXT ServicesContext;
    RC95LDR_MODULE_SERVICES Services;
    RC95LDR_FILESYSTEM FileSystem;
    RC95LDR_VOLUME Volume;
    RC95LDR_UEFI_OPTICAL_VOLUME Optical;
    RC95LDR_UEFI_WIM_FILE_SLOT Files[RC95LDR_UEFI_WIM_OPEN_SLOTS];
    UINT32 Initialized;
    UINT32 Released;
} RC95LDR_UEFI_WIM_BOOT_SOURCE;

typedef struct _RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT
{
    EFI_HANDLE ImageHandle;
    EFI_SYSTEM_TABLE *SystemTable;
    RC95LDR_UEFI_IMAGE_CONTEXT Image;
    RC95LDR_UEFI_WIM_BOOT_SOURCE BootSource;
    RC95LDR_UEFI_IMAGE_BOOT_CONFIG *Configuration;
} RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT;

static RC95LDR_UEFI_WIM_FILE_SLOT *
UefiWimFindFileSlot(RC95LDR_UEFI_WIM_BOOT_SOURCE *Source, void *Handle)
{
    UINTN Index;
    if (!Source || !Handle)
        return NULL;
    for (Index = 0; Index < RC95LDR_UEFI_WIM_OPEN_SLOTS; ++Index) {
        RC95LDR_UEFI_WIM_FILE_SLOT *Slot = &Source->Files[Index];
        if (Slot->InUse && Slot == Handle)
            return Slot;
    }
    return NULL;
}

static RC95LDR_STATUS
UefiWimSourceOpenRead(void *Opaque, const char *Path,
                      void **Handle, uint64_t *FileSize)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    uint16_t FirmwarePath[RC95LDR_UEFI_FILE_PATH_CHARS];
    size_t PathLength = 0, PathIndex, OutputIndex = 1;
    UINTN SlotIndex;

    if (!Source || !Source->Initialized || Source->Released ||
        !Path || !Handle || !FileSize)
        return Rc95LdrInvalidParameter;
    *Handle = NULL;
    *FileSize = 0;
    FirmwarePath[0] = '\\';
    while (Path[PathLength]) {
        unsigned char Character = (unsigned char)Path[PathLength];
        if (PathLength + 2u >= RC95LDR_UEFI_FILE_PATH_CHARS ||
            Character < 0x20u || Character > 0x7eu || Character == ':')
            return Rc95LdrOutOfBounds;
        ++PathLength;
    }
    if (!PathLength)
        return Rc95LdrInvalidParameter;
    for (PathIndex = 0; PathIndex < PathLength; ++PathIndex) {
        char Character = Path[PathIndex];
        FirmwarePath[OutputIndex++] =
            (uint16_t)(Character == '/' ? '\\' : Character);
    }
    FirmwarePath[OutputIndex] = 0;

    for (SlotIndex = 0; SlotIndex < RC95LDR_UEFI_WIM_OPEN_SLOTS;
         ++SlotIndex) {
        RC95LDR_UEFI_WIM_FILE_SLOT *Slot = &Source->Files[SlotIndex];
        RC95LDR_STATUS Status;
        if (Slot->InUse)
            continue;
        memset(&Slot->File, 0, sizeof(Slot->File));
        Status = Source->Services.OpenFile(
            Source->Services.Context, FirmwarePath, &Slot->File);
        if (Status != Rc95LdrSuccess)
            return Status;
        Slot->InUse = 1;
        *Handle = Slot;
        *FileSize = Slot->File.FileSize;
        return Rc95LdrSuccess;
    }
    return Rc95LdrOutOfMemory;
}

static RC95LDR_STATUS
UefiWimSourceReadAt(void *Opaque, void *Handle, uint64_t Offset,
                    void *Buffer, size_t Length)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    RC95LDR_UEFI_WIM_FILE_SLOT *Slot =
        UefiWimFindFileSlot(Source, Handle);
    if (!Source || !Slot || Source->Released || (!Buffer && Length))
        return Rc95LdrInvalidParameter;
    if (Offset > Slot->File.FileSize ||
        (uint64_t)Length > Slot->File.FileSize - Offset)
        return Rc95LdrOutOfBounds;
    return Source->Services.ReadFileAt(Source->Services.Context,
        &Slot->File, Offset, Buffer, Length);
}

static void
UefiWimSourceClose(void *Opaque, void *Handle)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    RC95LDR_UEFI_WIM_FILE_SLOT *Slot =
        UefiWimFindFileSlot(Source, Handle);
    if (!Slot || Source->Released)
        return;
    Source->Services.CloseFile(Source->Services.Context, &Slot->File);
    memset(Slot, 0, sizeof(*Slot));
}

static RC95LDR_STATUS
UefiWimPoolAllocate(void *Opaque, size_t Size, void **Allocation)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    EFI_STATUS Status;
    if (!Source || !Source->Image || !Source->Image->BootServices ||
        !Source->Image->BootServices->AllocatePool || !Size || !Allocation)
        return Rc95LdrInvalidParameter;
    *Allocation = NULL;
    Status = Source->Image->BootServices->AllocatePool(
        EfiLoaderData, (UINTN)Size, Allocation);
    if (!EFI_ERROR(Status) && *Allocation)
        return Rc95LdrSuccess;
    if (Status == EFI_OUT_OF_RESOURCES || !EFI_ERROR(Status))
        return Rc95LdrOutOfMemory;
    return Rc95LdrIoError;
}

static void
UefiWimPoolFree(void *Opaque, void *Allocation)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    if (Source && Source->Image && Source->Image->BootServices &&
        Source->Image->BootServices->FreePool && Allocation)
        Source->Image->BootServices->FreePool(Allocation);
}

static RC95LDR_STATUS
UefiWimSourceRelease(void *Opaque)
{
    RC95LDR_UEFI_WIM_BOOT_SOURCE *Source =
        (RC95LDR_UEFI_WIM_BOOT_SOURCE *)Opaque;
    RC95LDR_STATUS Status;
    if (!Source)
        return Rc95LdrInvalidParameter;
    if (Source->Released)
        return Rc95LdrSuccess;
    Status = Rc95LdrUefiUnmountBootOpticalVolume(&Source->Optical);
    if (Source->Initialized) {
        RC95LDR_STATUS ServiceStatus =
            Rc95LdrUefiQuiesceModuleServices(&Source->ServicesContext);
        Rc95LdrUefiDestroyModuleServices(&Source->ServicesContext);
        Source->Initialized = 0;
        if (Status == Rc95LdrSuccess) Status = ServiceStatus;
    }
    if (Status == Rc95LdrSuccess) Source->Released = 1;
    return Status;
}

static RC95LDR_STATUS
UefiDispatchInitialize(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *Context =
        (RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *)Opaque;
    RC95LDR_STATUS Status;
    (void)BootContext;
    if (!Context || !Context->ImageHandle || !Context->SystemTable ||
        !Context->Configuration)
        return Rc95LdrInvalidParameter;
    memset(&Context->Image, 0, sizeof(Context->Image));
    memset(&Context->BootSource, 0, sizeof(Context->BootSource));
    Status=Rc95LdrUefiInitializeImage(
        Context->ImageHandle, Context->SystemTable, &Context->Image);
    if (Status==Rc95LdrSuccess)
    {
        /* Initialize firmware console input once, before presenting any menu.
         * Headless firmware remains bootable even without a keyboard. */
        EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input=Context->SystemTable->ConIn;
        if (Input && Input->Reset) (void)Input->Reset(Input,FALSE);
    }
    return Status;
}

static RC95LDR_STATUS
UefiDispatchBoot(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *Context =
        (RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *)Opaque;
    RC95LDR_UEFI_IMAGE_BOOT_CONFIG *C;
    RC95LDR_UEFI_DISCOVERY_OPS WimOperations;
    RC95LDR_PARTITION_INFO SourcePartition;
    const RC95LDR_PARTITION_INFO *SourceIdentity = NULL;
    RC95LDR_STATUS Status;
    int OpticalSource = 0;
    if (!Context || !Context->Configuration)
        return Rc95LdrInvalidParameter;
    C = Context->Configuration;
    Rc95LdrSetStage(BootContext, Rc95LdrStageBlockIo);
    *C->Startup.BootContext = *BootContext;

    /* Windows uses the native Block I/O -> GPT/MBR -> ESP/BCD -> NTFS
       discovery path. It owns and destroys its provider context before
       returning; the RC95 WIM file-provider path below remains independent. */
    if (C->BootMode == Rc95LdrUefiBootWindowsBcd) {
        static RC95LDR_UEFI_NATIVE_DISCOVERY_CONTEXT WindowsDiscovery;
        Status = Rc95LdrUefiNativeDiscoverAndStartWindows(
            &WindowsDiscovery, &Context->Image, C->Architecture,
            C->Partitions, C->PartitionCapacity,
            C->Candidates, C->CandidateCapacity, &C->CandidateCount,
            C->HiveBuffer, C->HiveCapacity, &C->Startup, &C->Result,
            &C->SelectedInstallation, &C->SelectedEspIndex, C->TextUi);
        *BootContext = *C->Startup.BootContext;
        return Status;
    }
    if (C->BootMode != Rc95LdrUefiBootRc95Wim)
        return Rc95LdrInvalidParameter;

    Context->BootSource.Image = &Context->Image;
    memset(&Context->BootSource.ServicesContext, 0,
           sizeof(Context->BootSource.ServicesContext));
    memset(&Context->BootSource.Services, 0,
           sizeof(Context->BootSource.Services));
    Status = Rc95LdrUefiInitializeModuleServices(&Context->Image,
        C->Architecture, &Context->BootSource.ServicesContext,
        &Context->BootSource.Services);
    if (Status != Rc95LdrSuccess) {
        if (Context->BootSource.ServicesContext.BootServices)
            Rc95LdrUefiDestroyModuleServices(
                &Context->BootSource.ServicesContext);
        *C->Startup.BootContext = *BootContext;
        return Status;
    }
    Context->BootSource.Initialized = 1;
    Context->BootSource.FileSystem.FileSystemContext = &Context->BootSource;
    Context->BootSource.FileSystem.OpenRead = UefiWimSourceOpenRead;
    Context->BootSource.FileSystem.ReadAt = UefiWimSourceReadAt;
    Context->BootSource.FileSystem.Close = UefiWimSourceClose;
    Context->BootSource.Volume.FileSystem = &Context->BootSource.FileSystem;

    /* El Torito launches the EFI executable from a small FAT image, while
       sources/boot.wim lives in the containing ISO9660 filesystem. Probe
       the loaded-image root first for ordinary disk/USB installations. */
    Rc95LdrSetStage(BootContext, Rc95LdrStageFilesystem);
    {
        void *Handle = NULL;
        uint64_t Size = 0;
        Status = UefiWimSourceOpenRead(&Context->BootSource,
            "sources/boot.wim", &Handle, &Size);
        if (Status == Rc95LdrSuccess)
            UefiWimSourceClose(&Context->BootSource, Handle);
        else if (Status == Rc95LdrNotFound) {
            Status = Rc95LdrUefiMountBootOpticalVolume(&Context->Image,
                &Context->BootSource.Optical, &Context->BootSource.Volume);
            if (Status == Rc95LdrSuccess)
                OpticalSource = 1;
        }
        if (Status != Rc95LdrSuccess) {
            (void)UefiWimSourceRelease(&Context->BootSource);
            Rc95LdrFail(BootContext, Status, 0x401u); /* WIM source */
            *C->Startup.BootContext = *BootContext;
            return Status;
        }
    }
    *C->Startup.BootContext = *BootContext;
    if (C->PreparePlatform) {
        Status = C->PreparePlatform(C->PlatformContext, &Context->Image,
            &Context->BootSource.Services, &C->Startup);
        if (Status != Rc95LdrSuccess) {
            (void)UefiWimSourceRelease(&Context->BootSource);
            Rc95LdrFail(BootContext, Status, 0x402u); /* platform preparation */
            *C->Startup.BootContext = *BootContext;
            return Status;
        }
    }
    memset(&WimOperations, 0, sizeof(WimOperations));
    WimOperations.Context = &Context->BootSource;
    WimOperations.AllocatePool = UefiWimPoolAllocate;
    WimOperations.FreePool = UefiWimPoolFree;
    if (!OpticalSource &&
        Rc95LdrUefiQuerySourcePartition(&Context->BootSource.ServicesContext,
                                       &SourcePartition) == Rc95LdrSuccess)
        SourceIdentity = &SourcePartition;
    Status = Rc95LdrUefiStartRc95WimWithSource(&WimOperations,
        &Context->BootSource.Volume, "sources/boot.wim", SourceIdentity,
        UefiWimSourceRelease, &Context->BootSource, &C->Startup, &C->Result,
        &C->SelectedInstallation);
    if (Status == Rc95LdrSuccess && !Context->BootSource.Released)
        Status = UefiWimSourceRelease(&Context->BootSource);
    if (C->PreparePlatform && C->ReleasePlatform)
        C->ReleasePlatform(C->PlatformContext, &C->Startup);
    *BootContext = *C->Startup.BootContext;
    if (Status != Rc95LdrSuccess && BootContext->LastError.Status == Rc95LdrSuccess)
        Rc95LdrFail(BootContext, Status, 0x403u); /* WIM opening/selection */
    return Status;
}

static RC95LDR_STATUS
UefiDispatchShutdown(void *Opaque, RC95LDR_BOOT_CONTEXT *BootContext)
{
    RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *Context =
        (RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT *)Opaque;
    (void)BootContext;
    return Context ? UefiWimSourceRelease(&Context->BootSource) :
        Rc95LdrInvalidParameter;
}

/* A boot that fails must say why: print the loader status, the stage it
 * failed in and the failure detail on the firmware console (if there is one).
 * Firmware itself only sees a generic EFI_STATUS. */
static UINTN
UefiAppendText(CHAR16 *Text, UINTN N, const char *S)
{
    while (*S) Text[N++] = (CHAR16)(unsigned char)*S++;
    return N;
}

static UINTN
UefiAppendHex(CHAR16 *Text, UINTN N, UINT32 V)
{
    UINTN I;
    for (I = 8; I; --I) {
        UINT32 D = (V >> ((I - 1u) * 4u)) & 0xFu;
        Text[N++] = (CHAR16)(D < 10u ? '0' + D : 'A' + D - 10u);
    }
    return N;
}

static void
UefiReportFailure(EFI_SYSTEM_TABLE *SystemTable, RC95LDR_STATUS Status,
                  const RC95LDR_ERROR *LastError)
{
    CHAR16 Text[128];
    UINTN N = 0;

    if (!SystemTable || !SystemTable->ConOut || !SystemTable->ConOut->OutputString)
        return;
    N = UefiAppendText(Text, N, "RC95LDR: boot failed, loader status 0x");
    N = UefiAppendHex(Text, N, (UINT32)Status);
    if (LastError && LastError->Status != Rc95LdrSuccess) {
        N = UefiAppendText(Text, N, ", stage 0x");
        N = UefiAppendHex(Text, N, (UINT32)LastError->Stage);
        N = UefiAppendText(Text, N, ", detail 0x");
        N = UefiAppendHex(Text, N, LastError->Detail);
    }
    Text[N++] = 13; Text[N++] = 10; Text[N] = 0;
    (void)SystemTable->ConOut->OutputString(SystemTable->ConOut, Text);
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
        C->Startup.StructureSize < sizeof(C->Startup) ||
        C->Startup.Version != RC95LDR_STARTUP_ABI_VERSION ||
        C->Startup.Firmware != Rc95LdrFirmwareUefi ||
        !C->Startup.BootContext || !C->Startup.Platform ||
        !C->Startup.BuildBootRequest || !C->Startup.ReleaseBootRequest ||
        (C->BootMode != Rc95LdrUefiBootRc95Wim &&
         C->BootMode != Rc95LdrUefiBootWindowsBcd) ||
        C->Reserved != 0u)
        return Rc95LdrInvalidParameter;

    /* A firmware-bound WIM image must acquire and release its platform
     * resources as a pair. A half-configured pair can leak boot-services
     * allocations or leave stale firmware pointers in WINLOAD. */
    if (C->BootMode == Rc95LdrUefiBootRc95Wim &&
        ((C->PreparePlatform == NULL) != (C->ReleasePlatform == NULL)))
        return Rc95LdrInvalidParameter;

    if (C->BootMode == Rc95LdrUefiBootWindowsBcd &&
        (!C->Partitions || !C->PartitionCapacity ||
         !C->Candidates || !C->CandidateCapacity ||
         !C->HiveBuffer || !C->HiveCapacity))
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
    /* The service inventory and ISO state are too large for a firmware stack. */
    static RC95LDR_UEFI_IMAGE_DISPATCH_CONTEXT Adapter;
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
    if (Status != Rc95LdrSuccess)
        UefiReportFailure(SystemTable, Status, &BootContext.LastError);
    return UefiStatusFromLoaderStatus(Status);
}
