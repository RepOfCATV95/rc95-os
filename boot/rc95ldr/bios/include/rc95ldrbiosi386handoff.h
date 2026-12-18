/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Declare the BIOS i386 validated handoff adapter
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_BIOS_I386_HANDOFF_H_
#define _RC95LDR_BIOS_I386_HANDOFF_H_

#include "rc95ldrhandoff.h"

#ifdef __cplusplus
extern "C" {
#endif

RC95LDR_STATUS Rc95LdrBiosI386TransferHandoff(
    void *Context, RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

#ifdef __cplusplus
}
#endif
#endif
