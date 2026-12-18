/*
 * PROJECT:    RC95-OS VENEER
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    VENEER loadable-module contract (veneer.exe / veneer.efi)
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_VENEER_MODULE_H_
#define _RC95LDR_VENEER_MODULE_H_

#include "veneer.h"
#include "rc95ldr_appsvc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_VENEER_MODULE_MAX_DEVICES 32u

/*
 * Module body. Probes every block device the parent exposes through its
 * application services for a Btrfs superblock (whole device; partition-aware
 * probing remains the loader's job because only it knows the partition map),
 * reports each hit on the parent's console, and counts them. Read-only: block
 * writes are never issued. Returns Rc95LdrSuccess when at least one device
 * holds a valid Btrfs superblock, Rc95LdrNotFound when none does.
 */
RC95LDR_STATUS Rc95LdrVeneerModuleRun(
    const RC95LDR_APP_SERVICES *Services, uint32_t *DevicesFound);

/* PE entry of veneer.exe (BIOS) and module body of veneer.efi (UEFI). */
RC95LDR_STATUS RC95LDR_MODULE_ABI Rc95VeneerModuleEntry(
    const RC95LDR_MODULE_HANDOFF *Handoff);

#ifdef __cplusplus
}
#endif
#endif
