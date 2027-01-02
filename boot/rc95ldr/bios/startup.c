/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BIOS native boot and WIM acquisition
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldrbiosstartup.h"
#include "include/rc95ldrbiosplatformprovider.h"
#include "include/rc95ldrbiosmodule.h"
#include "include/rc95ldrbioscd.h"
#include "include/rc95ldrbiosmemory.h"
#include "include/rc95ldrbioswim.h"
#include "../fs/include/rc95ldr_wim_provider.h"
#include "rc95ldr_sdi.h"
#include "rc95ldrkernelswitches.h"
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#include "include/rc95ldrbiosamd64handoff.h"
#elif defined(RC95LDR_BIOS_NATIVE_I386)
#include "include/rc95ldrbiosi386handoff.h"
#endif
#include <string.h>
#include <stddef.h>

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
extern uint32_t Rc95LdrBiosReadClockTick(void);

/* BIOS data-area timer, approximately 18.2065 Hz; unwrap midnight. */
static RC95LDR_STATUS BiosQueryMonotonicMilliseconds(void *Context,uint64_t *Ms)
{
    RC95LDR_BIOS_STARTUP *S=(RC95LDR_BIOS_STARTUP *)Context;
    uint32_t Tick,Delta;
    if(!S||!Ms)return Rc95LdrInvalidParameter;
    Tick=Rc95LdrBiosReadClockTick();
    if(Tick>=0x1800b0u)return Rc95LdrUnsupported;
    if(!S->ClockInitialized){S->ClockInitialized=1;S->ClockLastTick=Tick;S->ClockElapsedTicks=0;}
    Delta=Tick>=S->ClockLastTick?Tick-S->ClockLastTick:0x1800b0u-S->ClockLastTick+Tick;
    S->ClockLastTick=Tick;
    S->ClockElapsedTicks+=Delta;
    *Ms=(S->ClockElapsedTicks/1193182u)*65536000u+
        (S->ClockElapsedTicks%1193182u)*65536000u/1193182u;
    return Rc95LdrSuccess;
}
#endif


static int
BiosThermalProbe(void *Context)
{
    (void)Context;
#if defined(RC95LDR_BIOS_HOST_TEST)
    return 0; /* Host fixtures must never execute privileged thermal MSRs. */
#else
    return Rc95LdrNativeCpuThermalCritical();
#endif
}

static RC95LDR_STATUS
BiosThermalDelay(void *Context)
{
    RC95LDR_BIOS_TEXT *Text=Context;
    RC95LDR_BIOS_REGISTERS R;
    RC95LDR_STATUS Status;
    memset(&R,0,sizeof(R));
    R.Eax=0x8600u;
    R.Ecx=1u;
    R.Edx=0x86a0u; /* 100,000 microseconds */
    Status=Text->Services->InvokeInterrupt(Text->Services->Context,0x15,&R);
    return Status==Rc95LdrSuccess && (R.Eflags&1u)?Rc95LdrIoError:Status;
}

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
    if(OptionIndex==RC95LDR_ADVANCED_BTRFS){Startup->LaunchBtrfsUtility=1u;return Rc95LdrSuccess;}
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
static int
Rc95LdrBiosWimRootMatches(const uint16_t *SystemRoot,
                           const RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    size_t Index;
    if (!SystemRoot || !Installation || !Installation->SystemRootCharacters ||
        Installation->SystemRootCharacters >= RC95LDR_MAX_SYSTEM_ROOT_CHARS)
        return 0;
    for (Index = 0; Index <= Installation->SystemRootCharacters; ++Index) {
        uint16_t Actual = SystemRoot[Index];
        uint16_t Wanted = Installation->SystemRootUtf16[Index];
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
        !Rc95LdrBiosWimRootMatches(Request->SystemRoot, Flow->SelectedInstallation))
        return Rc95LdrInvalidImage;
    if (!Flow->WimBytes || !Flow->WimSize || !Flow->WimIndex)
        return Rc95LdrInvalidImage;
    /* A WIM setup image is not an installed OS resume volume. */
    Request->ResumePolicy = Rc95LdrResumeDisabled;
    Request->RamdiskSdiImage = Flow->WimBytes;
    Request->RamdiskSdiImageSize = Flow->WimSize;
    Request->RamdiskSdiDiskOffset = 0;
    Request->RamdiskSdiDiskLength = Flow->WimSize;
    Request->RamdiskSdiMemoryType = 1;
    Request->RamdiskSdiFlags = 2;
    Request->WimImageIndex = Flow->WimIndex;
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
BiosStartWim(const RC95LDR_WINLOAD_STARTUP *Startup,
    const RC95LDR_VOLUME *BootVolume, const char *WimPath,
    const RC95LDR_PARTITION_INFO *SourcePartition, uint8_t SourceDrive,
    const RC95LDR_WINDOWS_INSTALLATION *Selected,
    void (*ReleaseVolume)(void *), void *ReleaseContext,
    RC95LDR_WINLOAD_RESULT *Result)
{
    static const uint16_t SystemRoot[] =
        { '\\', 'W', 'i', 'n', 'd', 'o', 'w', 's', 0 };
    RC95LDR_WIM_CONTEXT Wim;
    RC95LDR_WIM_ALLOCATOR Allocator;
    /* This BIOS entry path is non-reentrant; keep large persistent state off its bootstrap stack. */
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
    uint32_t Detail = 0x57494d01u; /* WIM open */

    if (!Startup || !BootVolume || !BootVolume->FileSystem || !WimPath ||
        !Startup->Platform || !Startup->Platform->AllocatePages ||
        !Startup->Platform->FreePages || !Startup->Platform->ValidateAllocationExtent ||
        !Startup->BuildBootRequest || !Startup->ReleaseBootRequest || !Result) {
        if (ReleaseVolume) ReleaseVolume(ReleaseContext);
        return Rc95LdrInvalidParameter;
    }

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

    Rc95LdrShowBootManagerProgress(Startup->Platform, Selected,
        "Loading boot image...", 10u);
    Status = Rc95LdrWimOpenFile(&Wim, BootVolume, WimPath,
        RC95LDR_WIM_DEFAULT_MAX_IMAGE_SIZE,
        RC95LDR_WIM_DEFAULT_MAX_RESOURCE_SIZE,
        RC95LDR_WIM_DEFAULT_MAX_FILE_SIZE, &Allocator, NULL);
    if (Status == Rc95LdrSuccess && SourcePartition) {
        RC95LDR_STATUS Capture = Rc95LdrWimCapturePartitionIdentity(&Wim, SourcePartition);
        if (Selected && Selected->HasWimSource) Status = Capture;
    }
    if (ReleaseVolume) ReleaseVolume(ReleaseContext);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    Detail = 0x57494d02u; /* boot index */
    Status = Rc95LdrWimFindBootImage(&Wim, &ImageIndex);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;
    Detail = 0x57494d03u; /* catalogue */
    Status = Rc95LdrWimSelectImage(&Wim, ImageIndex, &WimVolume, NULL);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;

    if (Selected)
        Installation = *Selected;
    else {
        memcpy(Installation.SystemRootUtf16, SystemRoot, sizeof(SystemRoot));
        Installation.SystemRootCharacters =
            (uint32_t)(sizeof(SystemRoot) / sizeof(SystemRoot[0]) - 1u);
        Rc95LdrApplyDirectWimPolicy(&Installation, WimPath);
    }
    if (!Selected && SourcePartition && Wim.SourcePartitionIdentityValid) {
        Installation.WimSourcePartition = *SourcePartition;
        Installation.WimTarget.BackingPartition.Identity = Wim.SourcePartitionIdentity;
    }
    Detail = 0x57494d04u; /* file provider */
    Status = Rc95LdrInitializeVolumeFileProvider(
        &WimVolume, &ProviderContext, &Provider);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;
    Detail = 0x57494d05u; /* provider scope */
    Status = Rc95LdrBeginFileProviderScope(&Provider, &Scope);
    if (Status != Rc95LdrSuccess)
        goto Cleanup;

    Detail = 0x57494d06u; /* native provider binding */
    Flow.CallerContext = Startup->Context;
    Flow.SelectedInstallation = &Installation;
    Flow.WimVolume = &WimVolume;
    if (ImageIndex >= UINT32_MAX) { Status = Rc95LdrInvalidImage; goto Cleanup; }
    Flow.WimBytes = Wim.Image;
    Flow.WimSize = Wim.ImageSize;
    /* libwim uses zero-based catalogue positions; the kernel uses WIM INDEX. */
    Flow.WimIndex = (uint32_t)ImageIndex + 1u;
    Flow.SourcePartitionIdentity = Wim.SourcePartitionIdentity;
    Flow.SourcePartitionIdentityValid = Wim.SourcePartitionIdentityValid;
    Flow.SourceBiosDrive = SourceDrive;
    Flow.SourceWholeMedia = SourcePartition == NULL;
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

    Rc95LdrShowBootManagerProgress(&BoundPlatform, &Installation,
        "Starting WINLOAD...", 100u);
    Detail = 0x57494d07u; /* WINLOAD entry */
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
    Rc95LdrBiosWimReleaseAll(&AllocatorContext);
    if ((Status == Rc95LdrSuccess || Status == Rc95LdrOutOfMemory) &&
        AllocatorContext.CallbackStatus != Rc95LdrSuccess)
        Status = AllocatorContext.CallbackStatus;
    if (Status != Rc95LdrSuccess && Startup->BootContext &&
        Startup->BootContext->LastError.Status == Rc95LdrSuccess)
        Rc95LdrFail(Startup->BootContext, Status, Detail);
    return Status;
}

RC95LDR_STATUS
Rc95LdrBiosStartRc95WimWithSource(const RC95LDR_WINLOAD_STARTUP *Startup,
    const RC95LDR_VOLUME *Volume, const RC95LDR_PARTITION_INFO *Partition,
    uint8_t Drive, RC95LDR_WINLOAD_RESULT *Result)
{
    return BiosStartWim(Startup, Volume, "sources/boot.wim", Partition,
        Drive, NULL, NULL, NULL, Result);
}

typedef struct _BIOS_WIM_MOUNT {
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *Allocator;
    RC95LDR_BIOS_FAT32_VOLUME Fat;
    RC95LDR_NTFS_VOLUME Ntfs;
    RC95LDR_NTFS_PROVIDER_CONTEXT Provider;
    RC95LDR_VOLUME Volume;
    RC95LDR_BLOCK_DEVICE PartitionDevice;
    const RC95LDR_BLOCK_DEVICE *DiskDevice;
    uint64_t StartLba;
    void *Workspace;
} BIOS_WIM_MOUNT;

/* The NTFS provider exposes the whole EDD disk as its block device.
 * Supply a read-only partition view to WIM fingerprint/geometry capture. */
static RC95LDR_STATUS
BiosWimReadPartition(void *Context, uint64_t Lba, uint32_t Count,
                     void *Buffer, size_t Bytes)
{
    BIOS_WIM_MOUNT *Mount = Context;
    if (!Mount || !Mount->DiskDevice ||
        Lba > Mount->PartitionDevice.BlockCount ||
        Count > Mount->PartitionDevice.BlockCount - Lba ||
        Lba > UINT64_MAX - Mount->StartLba)
        return Rc95LdrOutOfBounds;
    return Rc95LdrReadBlocks(Mount->DiskDevice, Mount->StartLba + Lba,
                            Count, Buffer, Bytes);
}

static void
BiosWimUnmount(void *Context)
{
    BIOS_WIM_MOUNT *Mount = Context;
    if (Mount->Provider.Initialized)
        Rc95LdrNtfsDestroyFileSystem(&Mount->Provider);
    if (Mount->Ntfs.Mounted)
        Rc95LdrBiosUnmountNtfs(&Mount->Ntfs);
    if (Mount->Workspace)
        Rc95LdrBiosWimFree(Mount->Allocator, Mount->Workspace);
    if (Mount->Fat.Fat32.Mounted)
        Rc95LdrBiosUnmountFat32(&Mount->Fat);
    memset(Mount, 0, sizeof(*Mount));
}

static RC95LDR_STATUS
BiosWimMount(RC95LDR_BIOS_DISK_DISCOVERY *Discovery,
    const RC95LDR_PARTITION_INFO *Partition,
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *Allocator, BIOS_WIM_MOUNT *Mount)
{
    RC95LDR_STATUS Status;
    size_t WorkspaceSize;
    memset(Mount, 0, sizeof(*Mount));
    Mount->Allocator = Allocator;
    if (Partition->FileSystem == Rc95LdrFsFat32) {
        Status = Rc95LdrBiosMountFat32(Discovery, Partition, &Mount->Fat);
        if (Status == Rc95LdrSuccess)
            Mount->Volume = Mount->Fat.Volume;
    } else if (Partition->FileSystem == Rc95LdrFsNtfs) {
        Status = Rc95LdrBiosMountNtfs(Discovery, Partition, &Mount->Ntfs);
        if (Status == Rc95LdrSuccess)
            Status = Rc95LdrNtfsFileSystemWorkspaceSize(&Mount->Ntfs, &WorkspaceSize);
        if (Status == Rc95LdrSuccess) {
            Mount->Workspace = Rc95LdrBiosWimAllocate(Allocator, WorkspaceSize);
            if (!Mount->Workspace) Status = Rc95LdrOutOfMemory;
        }
        if (Status == Rc95LdrSuccess)
            Status = Rc95LdrNtfsBindVolume(&Mount->Ntfs, &Mount->Provider,
                Mount->Workspace, WorkspaceSize, &Mount->Volume);
        if (Status == Rc95LdrSuccess) {
            Mount->DiskDevice = &Discovery->Device;
            Mount->StartLba = Partition->StartLba;
            Mount->PartitionDevice.DeviceContext = Mount;
            Mount->PartitionDevice.BlockSize = Partition->BlockSize;
            Mount->PartitionDevice.BlockCount = Partition->BlockCount;
            Mount->PartitionDevice.Read = BiosWimReadPartition;
            Mount->Volume.BlockDevice = &Mount->PartitionDevice;
        }
    } else {
        Status = Rc95LdrUnsupported;
    }
    if (Status != Rc95LdrSuccess) BiosWimUnmount(Mount);
    return Status;
}

RC95LDR_STATUS
Rc95LdrBiosStartBcdWim(const RC95LDR_WINLOAD_STARTUP *Startup,
    RC95LDR_BIOS_DISK_DISCOVERY *Discovery,
    const RC95LDR_WINDOWS_INSTALLATION *Selected,
    RC95LDR_WINLOAD_RESULT *Result)
{
    static BIOS_WIM_MOUNT Mount;
    static RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT Allocator;
    const RC95LDR_FILESYSTEM *Fs;
    RC95LDR_SDI_IMAGE_INFO Sdi;
    void *File = NULL, *Bytes = NULL;
    uint64_t Size = 0;
    char WimPath[RC95BCD_RAMDISK_MAX_PATH_CHARS], SdiPath[RC95BCD_RAMDISK_MAX_PATH_CHARS];
    RC95LDR_STATUS Status;

    if (!Startup || !Startup->Platform || !Startup->Platform->AllocatePages ||
        !Startup->Platform->FreePages || !Startup->Platform->ValidateAllocationExtent ||
        !Discovery || !Discovery->Disk || !Selected || !Selected->HasWimSource || !Selected->HasRamdiskSdi ||
        !Selected->HasRamdiskOptions || !Result)
        return Rc95LdrInvalidParameter;
    memset(&Allocator, 0, sizeof(Allocator));
    Allocator.Platform = Startup->Platform;
    Allocator.CallbackStatus = Rc95LdrSuccess;
    Status = Rc95LdrBcdFilePath(Selected->WimTarget.WimPath,
        Selected->WimTarget.WimPathCharacters, WimPath, sizeof(WimPath));
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrBcdFilePath(Selected->RamdiskSdiPathUtf16,
        Selected->RamdiskSdiPathCharacters, SdiPath, sizeof(SdiPath));
    if (Status != Rc95LdrSuccess) return Status;

    /* Validate the explicitly selected SDI before acquiring the WIM. SDI is
       not handed off as the backing device for native raw-WIM boot. */
    Status = BiosWimMount(Discovery, &Selected->RamdiskSdiPartition, &Allocator, &Mount);
    if (Status != Rc95LdrSuccess) return Status;
    Fs = Mount.Volume.FileSystem;
    if (!Fs || !Fs->OpenRead || !Fs->ReadAt || !Fs->Close) {
        Status = Rc95LdrUnsupported;
        goto SdiDone;
    }
    Status = Fs->OpenRead(Fs->FileSystemContext, SdiPath, &File, &Size);
    if (Status != Rc95LdrSuccess) goto SdiDone;
    if (!File || Size < 4096u || Size > RC95LDR_WINLOAD_MAX_SDI_IMAGE ||
        Size > SIZE_MAX) {
        Status = Rc95LdrCorruptData;
        goto SdiDone;
    }
    Bytes = Rc95LdrBiosWimAllocate(&Allocator, (size_t)Size);
    if (!Bytes) {
        Status = Rc95LdrOutOfMemory;
        goto SdiDone;
    }
    Status = Fs->ReadAt(Fs->FileSystemContext, File, 0, Bytes, (size_t)Size);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrSdiParse(Bytes, (size_t)Size, RC95LDR_WINLOAD_MAX_SDI_IMAGE, &Sdi);
SdiDone:
    if (File) Fs->Close(Fs->FileSystemContext, File);
    if (Bytes) Rc95LdrBiosWimFree(&Allocator, Bytes);
    BiosWimUnmount(&Mount);
    Rc95LdrBiosWimReleaseAll(&Allocator);
    if (Status != Rc95LdrSuccess) return Status;
    if (Allocator.CallbackStatus != Rc95LdrSuccess) return Allocator.CallbackStatus;

    Status = BiosWimMount(Discovery, &Selected->WimSourcePartition, &Allocator, &Mount);
    if (Status != Rc95LdrSuccess) return Status;
    /* BiosStartWim owns the source-release callback even on failure. */
    Status = BiosStartWim(Startup, &Mount.Volume, WimPath,
        &Selected->WimSourcePartition, Discovery->Disk->Drive, Selected,
        BiosWimUnmount, &Mount, Result);
    Rc95LdrBiosWimReleaseAll(&Allocator);
    if (Status == Rc95LdrSuccess && Allocator.CallbackStatus != Rc95LdrSuccess)
        Status = Allocator.CallbackStatus;
    return Status;
}
#else
RC95LDR_STATUS
Rc95LdrBiosStartBcdWim(const RC95LDR_WINLOAD_STARTUP *Startup,
    RC95LDR_BIOS_DISK_DISCOVERY *Discovery,
    const RC95LDR_WINDOWS_INSTALLATION *Selected,
    RC95LDR_WINLOAD_RESULT *Result)
{
    (void)Startup; (void)Discovery; (void)Selected; (void)Result;
    return Rc95LdrUnsupported;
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
    Startup->TextUiExtension.DebugModeOutput=&Startup->BootDebugMode;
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
/* A hybrid ISO keeps its 2048-byte logical geometry even on a BIOS
 * hard disk. Expose a separate read-only view, not a mutated EDD device. */
static RC95LDR_STATUS
BiosReadHybridIso(void *Context, uint64_t Lba, uint32_t Count,
                  void *Buffer, size_t Length)
{
    const RC95LDR_BLOCK_DEVICE *Disk = Context;
    if (Lba > Disk->BlockCount / 4u ||
        Count > Disk->BlockCount / 4u - Lba ||
        Count > UINT32_MAX / 4u)
        return Rc95LdrOutOfBounds;
    return Rc95LdrReadBlocks(Disk, Lba * 4u, Count * 4u, Buffer, Length);
}

RC95LDR_STATUS
Rc95LdrPrepareNativePlatform(RC95LDR_BIOS_STARTUP *Startup,
                             RC95LDR_WINLOAD_RESULT *Result)
{
    RC95LDR_STATUS Status;
    uint32_t BlockDetail = 0;
    RC95LDR_WINLOAD_STARTUP WinloadStartup;
    RC95LDR_BLOCK_DEVICE HybridIsoDevice;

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

    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStagePlatform);
    (void)Rc95LdrBiosInitializeKeyboard(Startup->BiosServices);
    if (BiosThermalProbe(NULL)) {
        RC95LDR_BIOS_REGISTERS Registers;
        if(Rc95LdrBiosInitializeTextUi(Startup->BiosServices,&Startup->TextContext,
                                     &Startup->TextUi,&Startup->TextUiExtension)==Rc95LdrSuccess){
            (void)Rc95LdrBiosSetTextMode(&Startup->TextContext,80u,50u);
            (void)Rc95LdrBiosShowErrorScreen(&Startup->TextContext,&Startup->TextUi,
                "THERMAL SHUTDOWN","Critical processor temperature detected.",
                Rc95LdrThermalShutdown,0,
                "Press any key to continue if the critical temperature has cleared.");
            if (Startup->TextUiExtension.ReadKey &&
                Rc95LdrWaitThermalContinue(&Startup->TextContext,BiosThermalProbe,
                                           Rc95LdrBiosPollKey,BiosThermalDelay)) {
                (void)Rc95LdrBiosClearText(&Startup->TextContext);
                goto ThermalCleared;
            }
        }
        Rc95LdrFail(&Startup->BootContext,Rc95LdrThermalShutdown,0);
        /* APM real-mode connection and system power-off for active/unacknowledged trips. */
        memset(&Registers,0,sizeof(Registers)); Registers.Eax=0x5301u;
        (void)Startup->BiosServices->InvokeInterrupt(Startup->BiosServices->Context,0x15,&Registers);
        memset(&Registers,0,sizeof(Registers)); Registers.Eax=0x5307u;
        Registers.Ebx=1u; Registers.Ecx=3u;
        (void)Startup->BiosServices->InvokeInterrupt(Startup->BiosServices->Context,0x15,&Registers);
        Rc95LdrHaltThermalShutdown();
        return Rc95LdrThermalShutdown;
    }
ThermalCleared:
    Status = Rc95LdrBiosCollectMemoryMap(
        Startup->BiosServices, Startup->FirmwareMemoryRanges,
        Startup->FirmwareMemoryCapacity, &Startup->FirmwareMemoryCount);
    if (Status != Rc95LdrSuccess) goto Cleanup;

    /* Prefer the native ISO9660 provider when this is an El Torito
       no-emulation boot. Emulated El Torito media remain visible through the
       ordinary EDD disk path; non-CD hard-disk boots are unchanged. */
    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStageBlockIo);
    BlockDetail = 0x301u; /* El Torito query/probe/ISO mount */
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
        BlockDetail = 0x302u; /* EDD probe */
        Status = Rc95LdrBiosProbeDisk(
            Startup->BiosServices, Startup->BiosServices->BootDrive,
            &Startup->Disk);
        if (Status != Rc95LdrSuccess) goto Cleanup;
        BlockDetail = 0x303u; /* block device initialization */
        Status = Rc95LdrBiosInitializeBlockDevice(
            Startup->BiosServices, &Startup->Disk,
            &Startup->BlockContext, &Startup->BlockDevice);
        if (Status != Rc95LdrSuccess) goto Cleanup;

        /* Some BIOSes omit INT 13h 4B01h even for a valid El Torito disc.
           A 2048-byte EDD device can still be recognized by its ISO PVD. */
        if (Startup->Disk.BytesPerSector ==
            RC95LDR_ISO9660_LOGICAL_BLOCK_SIZE)
        {
            BlockDetail = 0x304u; /* ISO PVD read */
            Status = Rc95LdrIso9660Mount(
                &Startup->IsoVolume, &Startup->BlockDevice);
            if (Status == Rc95LdrSuccess)
                Startup->IsoMounted = 1;
            else if (Status != Rc95LdrInvalidImage &&
                     Status != Rc95LdrNotFound)
                goto Cleanup;
        }
        else if (Startup->Disk.BytesPerSector == 512u)
        {
            uint8_t Mbr[512];
            /* A normal hard disk must not be mistaken for an ISO. The
               native MBR tag at byte 428 identifies the hybrid layout. */
            Status = Rc95LdrReadBlocks(&Startup->BlockDevice, 0, 1,
                                       Mbr, sizeof(Mbr));
            if (Status == Rc95LdrSuccess &&
                Mbr[510] == 0x55 && Mbr[511] == 0xaa &&
                memcmp(Mbr + 428, "R95H", 4) == 0)
            {
                memset(&HybridIsoDevice, 0, sizeof(HybridIsoDevice));
                HybridIsoDevice.DeviceContext = &Startup->BlockDevice;
                HybridIsoDevice.BlockCount = Startup->BlockDevice.BlockCount / 4u;
                HybridIsoDevice.BlockSize = RC95LDR_ISO9660_LOGICAL_BLOCK_SIZE;
                HybridIsoDevice.Read = BiosReadHybridIso;
                BlockDetail = 0x304u;
                Status = Rc95LdrIso9660Mount(&Startup->IsoVolume, &HybridIsoDevice);
                if (Status != Rc95LdrSuccess) goto Cleanup;
                Startup->IsoMounted = 1;
            }
        }
    }
    else
        goto Cleanup;

    BlockDetail = 0;
    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStagePlatform);
    Status = Rc95LdrBiosInitializeTextUi(
        Startup->BiosServices, &Startup->TextContext,
        &Startup->TextUi, &Startup->TextUiExtension);
    if (Status != Rc95LdrSuccess) goto Cleanup;

    /* Bind video now, but defer mode changes until the actual selected
       boot route is known. Direct WIM boots explicitly activate BGFX below;
       BCD menus and WINLOAD apply the selected entry's policy. */
    Status = Rc95LdrBiosInitializeVideo(Startup->BiosServices,
        &Startup->VideoContext, &Startup->VideoPlatform);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    Status = Rc95LdrBiosSetTextMode(&Startup->TextContext, 80u, 50u);
    if (Status != Rc95LdrSuccess) goto Cleanup;

#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStageBlockIo);
    BlockDetail = 0x305u; /* ARC disk identity enumeration */
    Status = Rc95LdrBiosEnumerateArcDisksForBoot(Startup->BiosServices,
        Startup->IsoMounted, Startup->ArcDisks, Startup->ArcDiskNames, RC95LDR_ARC_DISK_MAX,
        Startup->ArcDiskScratch, sizeof(Startup->ArcDiskScratch),
        &Startup->ArcDiskCount);
    if (Status != Rc95LdrSuccess) goto Cleanup;
    BlockDetail = 0;
#endif

    /* Bind the RC95-OS provider into WINLOAD before copying the startup
       descriptor. Its callbacks and dedicated context are RC95-owned; no
       FreeLoader loader-block structures or construction routines are used. */
    Startup->Platform.TextUi = &Startup->TextUi;
    if (Startup->Platform.StructureSize >=
        offsetof(RC95LDR_WINLOAD_PLATFORM, PrepareBootDisplay) +
        sizeof(Startup->Platform.PrepareBootDisplay))
        Startup->Platform.PrepareBootDisplay = Rc95LdrBiosPrepareBootDisplay;
    if (Startup->Platform.StructureSize >=
        offsetof(RC95LDR_WINLOAD_PLATFORM, BootFramebufferContext) +
        sizeof(Startup->Platform.BootFramebufferContext)) {
        /* Query the actual current VBE mode, not the menu cache. */
        Startup->Platform.AcquireBootFramebuffer = Rc95LdrBiosQueryFramebuffer;
        Startup->Platform.BootFramebufferContext = Startup->VideoPlatform.Context;
    }
    if (Startup->Platform.StructureSize >= sizeof(Startup->Platform)) {
        Startup->ClockInitialized=0;
        Startup->Platform.QueryMonotonicMilliseconds=BiosQueryMonotonicMilliseconds;
        Startup->Platform.MonotonicClockContext=Startup;
    }
    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStageOsPrepare);
    if (Startup->NativeProvider) {
        if (!Startup->NativeProvider->Input ||
            !Startup->NativeProvider->Input->Profile ||
            Startup->NativeProvider->Input->Profile->Firmware !=
                Rc95LdrFirmwareBios) {
            Status = Rc95LdrInvalidParameter;
            goto Cleanup;
        }
        RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *Native = Startup->NativeProvider;
        Startup->DiscoveredNativeInput = *Native->Input;
        if (Startup->ArcDiskCount) {
            Startup->DiscoveredNativeInput.Metadata.Disks = Startup->ArcDisks;
            Startup->DiscoveredNativeInput.Metadata.DiskCount = Startup->ArcDiskCount;
        }
        Startup->NativeProvider = NULL;
        Status = Rc95LdrBiosBindNativePreparation(Startup,
            &Startup->DiscoveredNativeInput, Native, Native->Result,
            &Startup->NativePhysicalMemory);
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

    Rc95LdrSetStage(&Startup->BootContext, Rc95LdrStageFilesystem);
    if (Startup->IsoMounted)
    {
#if defined(RC95LDR_BIOS_NATIVE_I386) || defined(RC95LDR_BIOS_NATIVE_AMD64)
        RC95LDR_VOLUME BootVolume;
        memset(&BootVolume, 0, sizeof(BootVolume));
        Status = Rc95LdrIso9660BindVolume(&Startup->IsoVolume, &BootVolume);
        if (Status == Rc95LdrSuccess)
            Status = Rc95LdrBiosStartRc95WimWithSource(
                &WinloadStartup, &BootVolume, NULL,
                Startup->BiosServices->BootDrive, Result);
#else
        Status = Rc95LdrUnsupported;
#endif
    }
    else if (Startup->WimSourcePartition)
    {
        static RC95LDR_PARTITION_INFO Parts[RC95LDR_BIOS_PARTITION_MAX];
        static RC95LDR_BIOS_FAT32_VOLUME Mounted;
        static uint8_t Scratch[65536];
        RC95LDR_BIOS_DISK_DISCOVERY Discovery;
        size_t Count = 0, Index;
        memset(&Discovery, 0, sizeof(Discovery));
        memset(&Mounted, 0, sizeof(Mounted));
        Discovery.BlockContext = &Startup->BlockContext;
        Discovery.Disk = &Startup->Disk;
        Discovery.Device = Startup->BlockDevice;
        Discovery.Scratch = Scratch;
        Discovery.ScratchLength = sizeof(Scratch);
        Status = Rc95LdrBiosEnumeratePartitions(&Discovery, Parts,
            RC95LDR_BIOS_PARTITION_MAX, &Count);
        if (Status != Rc95LdrSuccess) goto Cleanup;
        Status = Rc95LdrResolvePartition(Parts, Count,
            Startup->WimSourcePartition, Rc95LdrFsFat32, &Index);
        if (Status != Rc95LdrSuccess) goto Cleanup;
        Status = Rc95LdrBiosMountFat32(&Discovery, &Parts[Index], &Mounted);
        if (Status != Rc95LdrSuccess) goto Cleanup;
        Status = Rc95LdrBiosStartRc95WimWithSource(&WinloadStartup,
            &Mounted.Volume, &Parts[Index], Startup->BiosServices->BootDrive,
            Result);
        Rc95LdrBiosUnmountFat32(&Mounted);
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
    if (Status != Rc95LdrSuccess && BlockDetail &&
        Startup->BootContext.LastError.Status == Rc95LdrSuccess)
        Rc95LdrFail(&Startup->BootContext, Status, BlockDetail);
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
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
    /* The Stage-1 return diagnostic writes to VGA text memory. If the
       native route already selected VBE graphics, restore text on error
       while the BIOS bridge is still available. Never replace the error. */
    if (Status != Rc95LdrSuccess &&
        Startup->TextContext.Services == Startup->BiosServices)
        (void)Rc95LdrBiosSetTextMode(&Startup->TextContext, 80u, 50u);
#endif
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


