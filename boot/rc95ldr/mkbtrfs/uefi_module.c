/*
 * PROJECT:    RC95-OS Bootloader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    mkbtrfs.efi EFI application wrapper for the V2 module handoff
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "../uefi/include/rc95ldruefientry.h"
#include "mkbtrfs.h"

EFI_STATUS EFIAPI
Rc95LdrUefiMkBtrfsImageEntry(EFI_HANDLE ImageHandle,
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
    (void)ImageHandle;
    (void)SystemTable;
    return EFI_UNSUPPORTED;
#endif

    Status = Rc95LdrUefiInitializeImage(ImageHandle, SystemTable, &Image);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrUefiStatusToEfi(Status);
    Status = Rc95LdrUefiGetModuleHandoffV2(&Image, Rc95LdrModuleApplication,
                                           Architecture, &Handoff);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrUefiStatusToEfi(Status);
    return Rc95LdrUefiStatusToEfi(Rc95MkBtrfsModuleEntry(&Handoff->V1));
}
