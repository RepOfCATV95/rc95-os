/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    AMD64 handoff and transition declarations
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95LDR_AMD64_TRANSFER_H_
#define _RC95LDR_AMD64_TRANSFER_H_

#include "rc95ldrarchprepare.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Read-only preflight while firmware services are still available. The
 * transfer repeats validation because its actual stack frame may differ. */
RC95LDR_STATUS Rc95LdrAmd64PreflightTransfer(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

/* Privileged helper: callers must already be executing in long mode. */
uint64_t Rc95LdrAmd64ReadCr4(void);
/* Mask interrupts immediately after ExitBootServices, before using the
 * final map or invoking runtime firmware. No firmware cleanup may follow. */
void Rc95LdrAmd64DisableInterrupts(void);

/*
 * Validates the complete, OS-profile-specific handoff before entering the
 * native AMD64 transfer stub. On success this routine never returns.
 *
 * The caller must be executing in long mode with usable segment state.
 * Non-RC95 targets require their expected selectors already installed;
 * RC95 installs its resident kernel GDT/TSS during its BSP entry. The
 * register frame, target stack, current transfer code, kernel entry and
 * loader block must remain mapped by PageTableRoot. Frame.Rsp is the
 * aligned stack top, with at least 48 bytes available below it.
 * The frame's RCX must identify LoaderBlockAddress and its RIP must identify
 * KernelEntry. Firmware teardown (including UEFI ExitBootServices) is owned
 * by the firmware-specific WINLOAD platform callback before this function
 * is invoked.
 */
RC95LDR_STATUS Rc95LdrAmd64TransferKernel(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff);

#ifdef __cplusplus
}
#endif
#endif

