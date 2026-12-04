/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validated i386 BIOS kernel handoff adapter
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldrbiosi386handoff.h"
#include "../winload/include/rc95ldri386transfer.h"

RC95LDR_STATUS
Rc95LdrBiosI386TransferHandoff(
    void *Context, RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    (void)Context;
    if (!Handoff || Handoff->OsFamily != Rc95LdrOsRc95 ||
        Handoff->Firmware != Rc95LdrFirmwareBios ||
        Handoff->Architecture != Rc95LdrNtArchI386)
        return Rc95LdrInvalidParameter;
    return Rc95LdrI386TransferKernel(Handoff);
}
