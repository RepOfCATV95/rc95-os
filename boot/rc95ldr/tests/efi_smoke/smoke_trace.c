/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Linker-wrap tracing for the EFI smoke build only
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/* Reports each wrapped function's return status on QEMU's debug console
 * (port 0xE9). Linked with -Wl,--wrap=<name>; never part of a shipped image. */
#include "rc95ldrentry.h"
#include "rc95ldr_wim_provider.h"
#include "rc95ldruefiwinloadplatform.h"
#include "rc95ldrwinload.h"

static void Out(char C) { __asm__ volatile("outb %0, $0xe9" : : "a"(C)); }
static void Str(const char *S) { while (*S) Out(*S++); }
static void Hex(unsigned V) { int I; Str("0x"); for (I = 28; I >= 0; I -= 4) Out("0123456789abcdef"[(V >> I) & 15u]); }
static void Trace(const char *N, unsigned S) { Str("TRACE "); Str(N); Str(" -> "); Hex(S); Out('\n'); }

#define WRAP(RET, NAME, PARAMS, ARGS) \
    RET __real_##NAME PARAMS; \
    RET __wrap_##NAME PARAMS { RET Ret_ = __real_##NAME ARGS; Trace(#NAME, (unsigned)Ret_); return Ret_; }

WRAP(RC95LDR_STATUS, Rc95LdrWinloadStart,
     (const RC95LDR_WINLOAD_STARTUP *S, RC95LDR_WINLOAD_RESULT *R), (S, R))
WRAP(RC95LDR_STATUS, Rc95LdrUefiWinloadEntry,
     (const RC95LDR_WINLOAD_STARTUP *S, RC95LDR_WINLOAD_RESULT *R), (S, R))
WRAP(RC95LDR_STATUS, Rc95LdrWimFindImageByName,
     (RC95LDR_WIM_CONTEXT *C, const char *N, size_t *I), (C, N, I))
WRAP(RC95LDR_STATUS, Rc95LdrWimSelectImage,
     (RC95LDR_WIM_CONTEXT *C, size_t I, RC95LDR_VOLUME *V, WIM_IMAGE_INFO *Info), (C, I, V, Info))
WRAP(RC95LDR_STATUS, Rc95LdrUefiBuildRc95BootRequest,
     (void *F, RC95LDR_WINLOAD_REQUEST *R), (F, R))
WRAP(RC95LDR_STATUS, Rc95LdrApplyInstallationGraphicsPolicy,
     (const RC95LDR_WINDOWS_INSTALLATION *I, struct _RC95LDR_WINLOAD_REQUEST *R), (I, R))
WRAP(RC95LDR_STATUS, Rc95LdrLoadAndBootWindows,
     (RC95LDR_BOOT_CONTEXT *B, const RC95LDR_WINLOAD_PLATFORM *P, const RC95LDR_WINLOAD_REQUEST *R, RC95LDR_WINLOAD_RESULT *O), (B, P, R, O))
WRAP(RC95LDR_STATUS, Rc95LdrUefiSetWinloadProviderAttestation,
     (RC95LDR_WINLOAD_PLATFORM *P, const RC95LDR_WINDOWS_INSTALLATION *I, int V), (P, I, V))
