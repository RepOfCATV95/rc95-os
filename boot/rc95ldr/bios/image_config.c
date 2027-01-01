/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Image configuration of the final rc95ldr.sys payload
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * BIOS counterpart of uefi/image_config.c. It supplies the storage and the
 * static wiring the Stage-1 disk loader needs and that no library can own:
 *
 *   - the RC95LDR_BIOS_STARTUP descriptor (Rc95LdrBiosImageStartup),
 *   - the version-2 platform provider (Rc95LdrBiosImageProvider) bound to
 *     Rc95LdrBiosBuildPlatform / Rc95LdrBiosReleasePlatform,
 *   - the provider context with its E820 range storage and the typed native
 *     startup configuration (Rc95LdrBiosImageState),
 *   - the architecture-sized native bootstrap stack,
 *   - RC95-OS boot-request construction for the sources\boot.wim route.
 *
 * Everything is statically initialized because the payload is entered at
 * Rc95LdrBiosStage1Main with no C runtime. bios/image.ld places the three
 * sections below first, inside the one B95I segment.
 *
 * Native provider storage is image-owned. The startup coordinator binds live
 * firmware inputs after discovery; preparation fails closed until then.
 *
 * This file depends only on boot/rc95ldr and the NT headers; it includes and
 * calls nothing from FreeLoader.
 */

#include "include/rc95ldrbiosimage.h"
#include "include/rc95ldrbioswim.h"
#if defined(RC95LDR_BIOS_NATIVE_I386)
#include "include/rc95ldrbiosi386handoff.h"
#endif
#include <string.h>
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#include "include/rc95ldrbiosamd64provider.h"
#include "include/rc95ldrbiosamd64stage1.h"
#include "include/rc95ldrbiosamd64handoff.h"
#endif


/* ELF and PE/COFF accept a bare section name. Other object formats (Mach-O
 * needs "segment,section") only ever build this file for host-side tests, so
 * they keep the alignment and drop the placement. */
#if defined(_MSC_VER)
#pragma section(".b95st", read, write)
#pragma section(".b95pv", read, write)
#pragma section(".b95sk", read, write)
#define IMAGE_SECTION(Name, Alignment) \
    __declspec(allocate(Name)) __declspec(align(Alignment))
#elif defined(__ELF__) || defined(__MINGW32__) || defined(_WIN32)
#define IMAGE_SECTION(Name, Alignment) \
    __attribute__((section(Name), aligned(Alignment), used))
#else
#define IMAGE_SECTION(Name, Alignment) \
    __attribute__((aligned(Alignment), used))
#endif

/* ------------------------------------------------------------------ */
/* Request construction                                                 */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
ImageJoinPath(uint16_t *Out, const uint16_t *Root, uint32_t RootChars,
              const char *Suffix)
{
    size_t I = 0, K = 0;

    if (!RootChars || RootChars >= RC95LDR_MAX_SYSTEM_ROOT_CHARS)
        return Rc95LdrInvalidImage;
    for (; I < RootChars; ++I) {
        if (!Root[I])
            return Rc95LdrInvalidImage;
        if (I >= RC95LDR_BIOS_IMAGE_PATH_CHARS - 1u)
            return Rc95LdrOutOfBounds;
        Out[I] = Root[I];
    }
    if (Root[RootChars])
        return Rc95LdrInvalidImage; /* NUL terminated at the stated length */
    while (Suffix[K]) {
        if ((unsigned char)Suffix[K] > 0x7fu)
            return Rc95LdrInvalidParameter;
        if (I + K >= RC95LDR_BIOS_IMAGE_PATH_CHARS - 1u)
            return Rc95LdrOutOfBounds;
        Out[I + K] = (uint16_t)(unsigned char)Suffix[K];
        ++K;
    }
    Out[I + K] = 0;
    return Rc95LdrSuccess;
}

static RC95LDR_BIOS_IMAGE_STATE *
ImageState(void *Opaque)
{
    RC95LDR_BIOS_IMAGE_STATE *State = (RC95LDR_BIOS_IMAGE_STATE *)Opaque;

    if (!State || State != &Rc95LdrBiosImageState ||
        State->StructureSize < sizeof(*State) ||
        State->Version != RC95LDR_BIOS_IMAGE_STATE_VERSION)
        return NULL;
    return State;
}

/*
 * Shared by the boot-from-WIM, NTFS and Btrfs routes: each one passes a flow
 * context whose first two members are CallerContext and SelectedInstallation.
 * The WIM route additionally checks Firmware/OsFamily/BootEntryKind and the
 * "\Windows" root itself (Rc95LdrBiosWimBuildRequest).
 */
static RC95LDR_STATUS
ImageBuildRequest(void *FlowContext, RC95LDR_WINLOAD_REQUEST *Request)
{
    const RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *Flow =
        (const RC95LDR_BIOS_WIM_WINLOAD_CONTEXT *)FlowContext;
    RC95LDR_BIOS_IMAGE_STATE *S;
    const RC95LDR_WINDOWS_INSTALLATION *I;
    RC95LDR_STATUS Status;

    if (!Flow || !Request || !Flow->SelectedInstallation)
        return Rc95LdrInvalidParameter;
    S = ImageState(Flow->CallerContext);
    if (!S)
        return Rc95LdrInvalidParameter;
    I = Flow->SelectedInstallation;

    Status = ImageJoinPath(S->KernelPath, I->SystemRootUtf16,
        I->SystemRootCharacters, "\\System32\\ntoskrnl.exe");
    if (Status == Rc95LdrSuccess)
        Status = ImageJoinPath(S->HalPath, I->SystemRootUtf16,
            I->SystemRootCharacters, "\\System32\\hal.dll");
    if (Status == Rc95LdrSuccess)
        Status = ImageJoinPath(S->BootDriverDirectory, I->SystemRootUtf16,
            I->SystemRootCharacters, "\\System32\\drivers");
    if (Status == Rc95LdrSuccess)
        Status = ImageJoinPath(S->SystemHivePath, I->SystemRootUtf16,
            I->SystemRootCharacters, "\\System32\\Config\\SYSTEM");
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(Request, 0, sizeof(*Request));
    Request->StructureSize = sizeof(*Request);
    Request->Version = RC95LDR_WINLOAD_ABI_VERSION;
    /* Identity per winload/profile.c: RC95-OS, RC95-owned loader chain; the
       NT version fields stay zero. */
    Request->OsFamily = Rc95LdrOsRc95;
    Request->Firmware = Rc95LdrFirmwareBios;
    Request->BootEntryKind = Rc95LdrEntryRc95Winload;
    /* Common WINLOAD entry selects read-only inspection for the bound
       native provider; no destructive resume before the safe handoff exists. */
    Request->ResumePolicy = Rc95LdrResumeDisabled;
    Request->SystemRoot = I->SystemRootUtf16;
    Request->KernelPath = S->KernelPath;
    Request->HalPath = S->HalPath;
    Request->BootDriverDirectory = S->BootDriverDirectory;
    Request->SystemHivePath = S->SystemHivePath;
    return Rc95LdrSuccess;
}

static void
ImageReleaseRequest(void *FlowContext, RC95LDR_WINLOAD_REQUEST *Request)
{
    /* The path buffers are image-owned and static; nothing to free. */
    (void)FlowContext;
    if (Request)
        memset(Request, 0, sizeof(*Request));
}

/* ------------------------------------------------------------------ */
/* WINLOAD platform template                                            */
/* ------------------------------------------------------------------ */

/* WINLOAD reads through the scoped file provider the boot flow installs, but
 * request validation still needs the platform's own file operations to exist.
 * They provide no ambient access: a read outside the provider scope fails
 * closed instead of touching a BIOS handle. */
static RC95LDR_STATUS
ImageOpenFile(void *Opaque, const uint16_t *Path, RC95LDR_WINLOAD_FILE *File)
{
    (void)Opaque; (void)Path;
    if (File)
        memset(File, 0, sizeof(*File));
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS
ImageReadFileAt(void *Opaque, const RC95LDR_WINLOAD_FILE *File,
                uint64_t Offset, void *Buffer, size_t Length)
{
    (void)Opaque; (void)File; (void)Offset; (void)Buffer; (void)Length;
    return Rc95LdrUnsupported;
}

static void
ImageCloseFile(void *Opaque, RC95LDR_WINLOAD_FILE *File)
{
    (void)Opaque;
    if (File)
        memset(File, 0, sizeof(*File));
}

/* Native preparation: deliberately unavailable (see the file comment). Fail
 * closed: nothing has left the loader's control. */
static RC95LDR_STATUS
ImageBuildNativePreparation(void *Context,
    const struct _RC95LDR_WINLOAD_REQUEST *Request, uint64_t KernelVirtual,
    uint64_t KernelPhysical, uint64_t KernelImageSize,
    uint64_t KernelAllocationSize, uint64_t KernelEntry,
    struct _RC95LDR_NATIVE_PREPARE_REQUEST *Prepare)
{
    (void)Context; (void)Request; (void)KernelVirtual; (void)KernelPhysical;
    (void)KernelImageSize; (void)KernelAllocationSize; (void)KernelEntry;
    (void)Prepare;
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS
ImageReleaseNativePreparation(void *Context,
    struct _RC95LDR_NATIVE_PREPARE_REQUEST *Prepare)
{
    (void)Context; (void)Prepare; /* BuildNativePreparation allocates nothing */
    return Rc95LdrSuccess;
}

#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#define IMAGE_TRANSFER_HANDOFF Rc95LdrBiosAmd64TransferHandoff
#elif !defined(RC95LDR_BIOS_NATIVE_I386)
/* Host/non-i386 builds keep the image linkable; the callback is never run. */
static RC95LDR_STATUS
ImageUnsupportedHandoff(void *Context,
    struct _RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    (void)Context; (void)Handoff;
    return Rc95LdrUnsupported;
}
#define IMAGE_TRANSFER_HANDOFF ImageUnsupportedHandoff
#else
#define IMAGE_TRANSFER_HANDOFF Rc95LdrBiosI386TransferHandoff
#endif

static RC95LDR_RC95_NATIVE_PROVIDER_INPUT ImageNativeInput;
static RC95LDR_RC95_NATIVE_PROVIDER_RESULT ImageNativeResult;
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
/* Preparation bookkeeping only. The Stage-1 payload reservation protects
 * this storage; the actual kernel loader block is independently allocated. */
static RC95LDR_NATIVE_PREPARE_RESULT ImagePrepareWorkspace;
#endif
static RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT ImageNativeContext;
static RC95LDR_OS_PROFILE ImageNativeProfile;

/* ------------------------------------------------------------------ */
/* Static storage                                                       */
/* ------------------------------------------------------------------ */

/* The only configuration the image selects: boot-from-WIM through the El
 * Torito ISO. NtfsBoot/BtrfsBoot stay NULL, so a hard-disk boot is rejected
 * (Rc95LdrPrepareNativePlatform requires exactly one) rather than guessed;
 * NativeProvider points to persistent image-owned storage. */
IMAGE_SECTION(RC95LDR_BIOS_IMAGE_STARTUP_SECTION, 16)
RC95LDR_BIOS_STARTUP Rc95LdrBiosImageStartup;

IMAGE_SECTION(RC95LDR_BIOS_IMAGE_STACK_SECTION, 16)
unsigned char Rc95LdrBiosImageStack[RC95LDR_BIOS_IMAGE_STACK_SIZE];

IMAGE_SECTION(RC95LDR_BIOS_IMAGE_PROVIDER_SECTION, 16)
RC95LDR_BIOS_IMAGE_STATE Rc95LdrBiosImageState = {
    /* Provider: what Rc95LdrBiosInitializeNativeProvider would produce. */
    {
        .StructureSize = sizeof(RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT),
        .Version = RC95LDR_BIOS_NATIVE_PROVIDER_VERSION,
        .FirmwareMemoryRanges = Rc95LdrBiosImageState.FirmwareRanges,
        .FirmwareMemoryCapacity = RC95LDR_BIOS_IMAGE_FIRMWARE_RANGES,
        .Configure = Rc95LdrBiosImageConfigure,
        .ConfigureContext = &Rc95LdrBiosImageState.StartupConfig,
    },
    .StructureSize = sizeof(RC95LDR_BIOS_IMAGE_STATE),
    .Version = RC95LDR_BIOS_IMAGE_STATE_VERSION,
    .StartupConfig = {
        .StructureSize = sizeof(RC95LDR_BIOS_NATIVE_STARTUP_CONFIG),
        .Version = RC95LDR_BIOS_NATIVE_STARTUP_CONFIG_VERSION,
        .PlatformTemplate = {
            .StructureSize = sizeof(RC95LDR_WINLOAD_PLATFORM),
            .Version = RC95LDR_WINLOAD_ABI_VERSION,
            .OpenFile = ImageOpenFile,
            .ReadFileAt = ImageReadFileAt,
            .CloseFile = ImageCloseFile,
            .BuildNativePreparation = ImageBuildNativePreparation,
            .ReleaseNativePreparation = ImageReleaseNativePreparation,
            .ExitFirmwareAndValidatedHandoff = IMAGE_TRANSFER_HANDOFF,
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
            .NativePrepareWorkspace = &ImagePrepareWorkspace,
            .NativePrepareWorkspaceSize = sizeof(ImagePrepareWorkspace),
#endif
        },
        .NativeProvider = &ImageNativeContext,
        .BuildBootRequest = ImageBuildRequest,
        .ReleaseBootRequest = ImageReleaseRequest,
    },
};

#if defined(RC95LDR_BIOS_NATIVE_AMD64)
static RC95LDR_BIOS_AMD64_STAGE1_MAPPER ImageMapper;
static RC95LDR_BIOS_AMD64_PLATFORM_OPS ImageOps;
static RC95LDR_BIOS_AMD64_BRIDGE ImageBridge;
static const RC95LDR_BIOS_AMD64_LOW_EXCLUSION ImageExclusions[] = {
    { 0x8000u, 0x8000u },
    { RC95LDR_BIOS_AMD64_S1_AREA_BASE, RC95LDR_BIOS_AMD64_S1_AREA_LENGTH }
};

static RC95LDR_STATUS
ImageBuildAmd64Platform(uint8_t Drive, RC95LDR_BIOS_STARTUP *Startup, void *Context)
{
    RC95LDR_STATUS Status;
    if (Context != &Rc95LdrBiosImageState)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrBiosAmd64InitializeStage1Mapper(&ImageMapper);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrBiosAmd64InitializeStage1PlatformOps(&ImageOps,
            &ImageMapper, ImageExclusions,
            sizeof(ImageExclusions) / sizeof(ImageExclusions[0]));
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrBiosAmd64InitializeBridge(&ImageBridge, &ImageOps);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrBiosAmd64AttachBridge(&Rc95LdrBiosImageState.Provider,
            &ImageBridge);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrBiosBuildPlatform(Drive, Startup, Context);
    if (Status != Rc95LdrSuccess && Startup) {
        /* Preserve a bridge rejection code for the Stage-1 return screen,
           even when the normal platform dispatcher was never reached. */
        Rc95LdrInitializeContext(&Startup->BootContext, NULL);
        Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStagePlatform);
        Rc95LdrFail(&Startup->BootContext, Status, ImageBridge.LastRt64Error);
    }
    return Status;
}
#endif

IMAGE_SECTION(RC95LDR_BIOS_IMAGE_PROVIDER_SECTION, 16)
RC95LDR_BIOS_PLATFORM_PROVIDER Rc95LdrBiosImageProvider = {
    .StructureSize = sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER),
    .Version = RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION,
    .Context = &Rc95LdrBiosImageState,
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
    .BuildPlatform = ImageBuildAmd64Platform,
#else
    .BuildPlatform = Rc95LdrBiosBuildPlatform,
#endif
    .ReleasePlatform = Rc95LdrBiosReleasePlatform,
};

/* ------------------------------------------------------------------ */
/* Configure callback                                                   */
/* ------------------------------------------------------------------ */

/*
 * Called by Rc95LdrBiosBuildPlatform with ConfigureContext (the typed startup
 * configuration). It checks that the context is this image's own state, so a
 * corrupted or foreign provider cannot select different callbacks, then lets
 * the shared binder wire the WINLOAD platform without replacing the
 * allocator callbacks.
 */
RC95LDR_STATUS
Rc95LdrBiosImageConfigure(void *Context, RC95LDR_BIOS_STARTUP *Startup)
{
    if (!ImageState(Startup ? Startup->Context : NULL) ||
        Context != &Rc95LdrBiosImageState.StartupConfig)
        return Rc95LdrInvalidParameter;
    RC95LDR_OS_IDENTITY Identity;
    RC95LDR_STATUS Status;
    memset(&Identity, 0, sizeof(Identity));
    Identity.StructureSize = sizeof(Identity);
    Identity.Version = RC95LDR_OS_PROFILE_VERSION;
    Identity.OsFamily = Rc95LdrOsRc95;
    Identity.Firmware = Rc95LdrFirmwareBios;
    Identity.BootEntry = Rc95LdrEntryRc95Winload;
    Status = Rc95LdrSelectOsProfile(&Identity, &ImageNativeProfile);
    if (Status != Rc95LdrSuccess)
        return Status;
    memset(&ImageNativeInput, 0, sizeof(ImageNativeInput));
    memset(&ImageNativeContext, 0, sizeof(ImageNativeContext));
    ImageNativeInput.StructureSize = sizeof(ImageNativeInput);
    ImageNativeInput.Version = RC95LDR_RC95_PROVIDER_VERSION;
    ImageNativeInput.Profile = &ImageNativeProfile;
    ImageNativeContext.Input = &ImageNativeInput;
    ImageNativeContext.Result = &ImageNativeResult;
    return Rc95LdrBiosConfigureNativeStartup(Context, Startup);
}

