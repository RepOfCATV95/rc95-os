/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Read-only UEFI El Torito parent optical volume
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95LDR_UEFI_OPTICAL_H_
#define _RC95LDR_UEFI_OPTICAL_H_

#include "rc95ldruefientry.h"
#include "rc95ldr_iso9660.h"
#include <BlockIo.h>

typedef struct _RC95LDR_UEFI_OPTICAL_VOLUME {
    EFI_BOOT_SERVICES *BootServices;
    EFI_BLOCK_IO_PROTOCOL *Block;
    UINT32 MediaId;
    UINT32 BlockSize;
    UINT32 IoAlign;
    EFI_PHYSICAL_ADDRESS ScratchBase;
    UINTN ScratchPages;
    void *Scratch;
    RC95LDR_BLOCK_DEVICE Device;
    RC95LDR_ISO9660 Iso;
} RC95LDR_UEFI_OPTICAL_VOLUME;

/* Match the loaded image's CD-ROM media node to its exact parent device.
 * No other disk or optical drive is considered a boot source. */
RC95LDR_STATUS Rc95LdrUefiMountBootOpticalVolume(
    const RC95LDR_UEFI_IMAGE_CONTEXT *, RC95LDR_UEFI_OPTICAL_VOLUME *,
    RC95LDR_VOLUME *);
RC95LDR_STATUS Rc95LdrUefiUnmountBootOpticalVolume(
    RC95LDR_UEFI_OPTICAL_VOLUME *);

#endif
