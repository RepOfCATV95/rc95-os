/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WINLOAD loadable-module contract (winload.exe / winload.efi)
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_WINLOAD_MODULE_H_
#define _RC95LDR_WINLOAD_MODULE_H_

#include "rc95ldrentry.h"
#include "rc95ldr_appsvc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A WINLOAD module is started by RC95LDR (BIOS module loader or UEFI
 * LoadImage/StartImage) with a V2 module handoff. The handoff's
 * ApplicationServices point at an RC95LDR_APP_SERVICES table (console and
 * block devices, for diagnostics) that is the prefix of the structure below.
 * The extension carries the parent-prepared WINLOAD startup contract. The
 * parent owns every pointer and keeps it valid until the module returns; a
 * successful kernel handoff never returns.
 */
#define RC95LDR_WINLOAD_MODULE_EXT_SIGNATURE 0x57353952u /* R95W */
#define RC95LDR_WINLOAD_MODULE_EXT_VERSION 1u

typedef struct _RC95LDR_WINLOAD_APP_SERVICES {
    RC95LDR_APP_SERVICES Base;   /* Base.StructureSize covers this whole record. */
    uint32_t ExtSignature;
    uint32_t ExtVersion;
    const RC95LDR_WINLOAD_STARTUP *Startup;
    RC95LDR_WINLOAD_RESULT *Result;
} RC95LDR_WINLOAD_APP_SERVICES;

typedef RC95LDR_STATUS (*RC95LDR_WINLOAD_MODULE_RUN)(
    const RC95LDR_WINLOAD_STARTUP *Startup, RC95LDR_WINLOAD_RESULT *Result);

/*
 * Firmware-neutral module body: validates the handoff (kind WINLOAD, the
 * expected firmware, a supported architecture, V2 layout and bounds), the
 * extension, and that the startup record names the same firmware, then calls
 * Run. Rc95LdrBiosWinloadEntry and Rc95LdrUefiWinloadEntry are the two
 * callers' Run functions.
 */
RC95LDR_STATUS Rc95LdrWinloadModuleRun(
    const RC95LDR_MODULE_HANDOFF *Handoff,
    uint32_t ExpectedFirmware,
    RC95LDR_WINLOAD_MODULE_RUN Run);

/* PE entry of winload.exe (BIOS) and the module body of winload.efi (UEFI).
 * Each firmware's image links exactly one definition. */
RC95LDR_STATUS RC95LDR_MODULE_ABI Rc95WinloadModuleEntry(
    const RC95LDR_MODULE_HANDOFF *Handoff);

#ifdef __cplusplus
}
#endif
#endif
