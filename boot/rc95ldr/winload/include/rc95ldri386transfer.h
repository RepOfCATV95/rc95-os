/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Declare validated i386 kernel-transfer operations
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_I386_TRANSFER_H_
#define _RC95LDR_I386_TRANSFER_H_

#include "rc95ldrarchprepare.h"

#ifdef __cplusplus
extern "C" {
#endif

RC95LDR_STATUS Rc95LdrValidateI386Transfer(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

/* Non-mutating checks before the irreversible UEFI firmware exit. */
RC95LDR_STATUS Rc95LdrI386PreflightTransfer(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

/* A validated transfer does not return unless validation fails. */
RC95LDR_STATUS Rc95LdrI386TransferKernel(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

#ifdef __cplusplus
}
#endif
#endif
