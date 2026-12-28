/*
 * PROJECT:    RC95-OS UEFI Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    winload.efi (UEFI) module entry point and EFI image wrapper
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldruefientry.h"
#include "../winload/include/rc95ldrwinloadmodule.h"

RC95LDR_STATUS RC95LDR_MODULE_ABI
Rc95WinloadModuleEntry(const RC95LDR_MODULE_HANDOFF *Handoff)
{
    return Rc95LdrWinloadModuleRun(Handoff, Rc95LdrModuleUefi,
                                   Rc95LdrUefiWinloadEntry);
}

/*
 * EFI entry of winload.efi. Firmware loads the image; the parent
 * (RC95LDR) passes the V2 handoff as LoadOptions. Anything that is not a
 * well-formed WINLOAD handoff for this architecture is refused before the
 * policy layer runs.
 */
EFI_STATUS EFIAPI
Rc95LdrUefiWinloadImageEntry(EFI_HANDLE ImageHandle,
                             EFI_SYSTEM_TABLE *SystemTable)
{
    RC95LDR_UEFI_IMAGE_CONTEXT Image;
    const RC95LDR_MODULE_HANDOFF_V2 *Handoff = NULL;
    RC95LDR_STATUS Status;
    UINT32 Architecture;

#if defined(_M_IX86) || defined(__i386__)
    Architecture = Rc95LdrModuleI386;
#elif defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || \
      defined(__x86_64__) || defined(__amd64__)
    Architecture = Rc95LdrModuleAmd64;
#else
    (void)ImageHandle; (void)SystemTable;
    return EFI_UNSUPPORTED;
#endif

    Status = Rc95LdrUefiInitializeImage(ImageHandle, SystemTable, &Image);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrUefiStatusToEfi(Status);
    Status = Rc95LdrUefiGetModuleHandoffV2(&Image, Rc95LdrModuleWinload,
        Architecture, &Handoff);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrUefiStatusToEfi(Status);
    return Rc95LdrUefiStatusToEfi(Rc95WinloadModuleEntry(&Handoff->V1));
}
