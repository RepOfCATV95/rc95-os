/*
 * PROJECT:    RC95-OS UEFI Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Platform configuration source for the final rc95ldr.efi
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * Defines the one writable Rc95LdrUefiImageBootConfiguration the PE/COFF
 * entry shim consumes. It selects the production RC95-OS boot-from-WIM flow
 * and supplies, from UEFI alone, everything the WINLOAD startup contract
 * needs: allocator and ledger, firmware memory map, physical-memory
 * operations, ExitBootServices with the validated native x86 kernel handoff, and
 * RC95-OS request construction (uefi/winload_platform.c).
 *
 * This file has no FreeLoader dependency: it includes and calls nothing
 * outside boot/rc95ldr and the UEFI/NT headers, and tests/
 * check_freeldr_isolation.cmake keeps it that way. Native preparation uses image-owned storage and the live platform binder.
 * Binding failures unwind before firmware exit.
 */

#include "include/rc95ldruefiimageboot.h"
#include "include/rc95ldruefiwinloadplatform.h"
#include "include/rc95ldruefiservices.h"
#include <string.h>

#if defined(_M_IX86) || defined(__i386__)
#define RC95LDR_UEFI_IMAGE_ARCHITECTURE Rc95LdrModuleI386
#elif defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || \
      defined(__x86_64__) || defined(__amd64__)
#define RC95LDR_UEFI_IMAGE_ARCHITECTURE Rc95LdrModuleAmd64
#else
#error rc95ldr.efi supports only i386 and AMD64 UEFI images
#endif

static RC95LDR_BOOT_CONTEXT Rc95LdrUefiImageBootContext;
static RC95LDR_UEFI_WINLOAD_PLATFORM_STATE Rc95LdrUefiImagePlatformState;
static RC95LDR_RC95_NATIVE_PROVIDER_RESULT ImageNativeResult;
static RC95LDR_RC95_NATIVE_PROVIDER_INPUT ImageNativeInput;
static RC95LDR_OS_PROFILE ImageNativeProfile;

static int
UefiThermalProbe(void *Context)
{
    (void)Context;
    return Rc95LdrNativeCpuThermalCritical();
}

static RC95LDR_STATUS
UefiThermalPoll(void *Context)
{
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image=Context;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input=Image->SystemTable->ConIn;
    EFI_INPUT_KEY Key;
    EFI_STATUS Status;
    if (!Input || !Input->ReadKeyStroke) return Rc95LdrUnsupported;
    Status=Input->ReadKeyStroke(Input,&Key);
    if (Status==EFI_NOT_READY) return Rc95LdrNotFound;
    return EFI_ERROR(Status)?Rc95LdrIoError:Rc95LdrSuccess;
}

static RC95LDR_STATUS
UefiThermalDelay(void *Context)
{
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image=Context;
    if (!Image->BootServices || !Image->BootServices->Stall) return Rc95LdrUnsupported;
    return EFI_ERROR(Image->BootServices->Stall(100000u))?Rc95LdrIoError:Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95LdrUefiImagePreparePlatform(
    void *PlatformContext,
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_MODULE_SERVICES *Services,
    RC95LDR_WINLOAD_STARTUP *Startup)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State = PlatformContext;
    RC95LDR_OS_IDENTITY Identity;
    RC95LDR_STATUS Status;
    if (Rc95LdrNativeCpuThermalCritical()) {
        EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out = Image->SystemTable->ConOut;
        UINTN PreviousAttribute=Out && Out->Mode ? (UINTN)Out->Mode->Attribute : EFI_LIGHTGRAY;
        if (Out) {
            if(Out->SetAttribute) Out->SetAttribute(Out,EFI_TEXT_ATTR(EFI_WHITE,EFI_RED));
            if(Out->ClearScreen) Out->ClearScreen(Out);
            (void)Rc95LdrUefiWriteConsole((void *)Image,
                "REPUBLIC OF CATV 95 OS LOADER\n\nTHERMAL SHUTDOWN\n"
                "Critical processor temperature detected.\n"
                "Press any key to continue if the critical temperature has cleared.\n");
        }
        if (Rc95LdrWaitThermalContinue((void *)Image,UefiThermalProbe,
                                     UefiThermalPoll,UefiThermalDelay))
        {
            if (Out && Out->SetAttribute) Out->SetAttribute(Out,PreviousAttribute);
            if (Out && Out->ClearScreen) Out->ClearScreen(Out);
        }
        else
        {
            if(Image->SystemTable->RuntimeServices && Image->SystemTable->RuntimeServices->ResetSystem)
                Image->SystemTable->RuntimeServices->ResetSystem(EfiResetShutdown,EFI_SUCCESS,0,NULL);
            Rc95LdrHaltThermalShutdown();
            return Rc95LdrThermalShutdown;
        }
    }
    memset(&Identity, 0, sizeof(Identity));
    Identity.StructureSize = sizeof(Identity);
    Identity.Version = RC95LDR_OS_PROFILE_VERSION;
    Identity.OsFamily = Rc95LdrOsRc95;
    Identity.Firmware = Rc95LdrFirmwareUefi;
    Identity.BootEntry = Rc95LdrEntryRc95Winload;
    Status = Rc95LdrSelectOsProfile(&Identity, &ImageNativeProfile);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95LdrUefiWinloadPlatformPrepare(State, Image, Services, Startup);
    if (Status != Rc95LdrSuccess)
        return Status;
    memset(&ImageNativeInput, 0, sizeof(ImageNativeInput));
    ImageNativeInput.StructureSize = sizeof(ImageNativeInput);
    ImageNativeInput.Version = RC95LDR_RC95_PROVIDER_VERSION;
    ImageNativeInput.Profile = &ImageNativeProfile;
    Status = Rc95LdrUefiBindNativePreparation(State, &ImageNativeInput,
        &ImageNativeResult);
    if (Status != Rc95LdrSuccess)
        Rc95LdrUefiWinloadPlatformRelease(State, Startup);
    return Status;
}

static void
Rc95LdrUefiImageReleasePlatform(
    void *PlatformContext, RC95LDR_WINLOAD_STARTUP *Startup)
{
    Rc95LdrUefiWinloadPlatformRelease(
        (RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *)PlatformContext, Startup);
}

RC95LDR_UEFI_IMAGE_BOOT_CONFIG Rc95LdrUefiImageBootConfiguration = {
    .Signature = RC95LDR_UEFI_IMAGE_BOOT_CONFIG_SIGNATURE,
    .StructureSize = sizeof(RC95LDR_UEFI_IMAGE_BOOT_CONFIG),
    .Version = RC95LDR_UEFI_IMAGE_BOOT_CONFIG_VERSION,
    .Architecture = RC95LDR_UEFI_IMAGE_ARCHITECTURE,
    /* WindowsBcd scratch and all output structures are zero-initialized. */
    .Startup = {
        sizeof(RC95LDR_WINLOAD_STARTUP),
        RC95LDR_STARTUP_ABI_VERSION,
        Rc95LdrFirmwareUefi,
        &Rc95LdrUefiImagePlatformState,          /* Context (rebound at boot) */
        &Rc95LdrUefiImageBootContext,
        &Rc95LdrUefiImagePlatformState.Platform, /* populated by Prepare */
        Rc95LdrUefiBuildRc95BootRequest,
        Rc95LdrUefiReleaseRc95BootRequest,
        NULL,                                    /* SelectedInstallation: set by the flow */
        NULL                                     /* FirmwareHandoffContext: set by Prepare */
    },
    .BootMode = Rc95LdrUefiBootRc95Wim,
    .PreparePlatform = Rc95LdrUefiImagePreparePlatform,
    .ReleasePlatform = Rc95LdrUefiImageReleasePlatform,
    .PlatformContext = &Rc95LdrUefiImagePlatformState
};
