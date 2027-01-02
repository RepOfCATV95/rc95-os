/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Acquire the current firmware boot framebuffer
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

/* Firmware-neutral, non-destructive WINLOAD framebuffer acquisition. */
#include "rc95ldrwinload.h"
#include "rc95ldrbgfx.h"
#include "rc95ldrpolicy.h"
#include <stddef.h>
#include <string.h>

RC95LDR_STATUS
Rc95LdrWinloadAcquireFramebuffer(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const RC95LDR_WINLOAD_REQUEST *Request,
    RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    RC95LDR_BGFX_FRAMEBUFFER Candidate;
    RC95LDR_STATUS Status;
    uint32_t BytesPerPixel;

    if (!Framebuffer) return Rc95LdrInvalidParameter;
    memset(Framebuffer, 0, sizeof(*Framebuffer));
    if (!Platform || !Request ||
        Request->StructureSize < offsetof(RC95LDR_WINLOAD_REQUEST, OsFamily) +
                                 sizeof(Request->OsFamily))
        return Rc95LdrInvalidParameter;
    if (Request->OsFamily != Rc95LdrOsRc95)
        return Rc95LdrUnsupported;
    /* Missing policy defaults to graphics enabled. Explicit disable wins. */
    if (Request->StructureSize >=
        offsetof(RC95LDR_WINLOAD_REQUEST, GraphicsModePolicyValid) +
        sizeof(Request->GraphicsModePolicyValid)) {
        if (Request->GraphicsModePolicyValid > 1u ||
            Request->GraphicsModeDisabled > 1u)
            return Rc95LdrInvalidParameter;
        if (Request->GraphicsModePolicyValid && Request->GraphicsModeDisabled)
            return Rc95LdrUnsupported;
    }
    if (Platform->StructureSize <
        offsetof(RC95LDR_WINLOAD_PLATFORM, BootFramebufferContext) +
        sizeof(Platform->BootFramebufferContext) ||
        !Platform->AcquireBootFramebuffer)
        return Rc95LdrUnsupported;

    memset(&Candidate, 0, sizeof(Candidate));
    Status = Platform->AcquireBootFramebuffer(
        Platform->BootFramebufferContext, &Candidate);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrBgfxValidateFramebuffer(&Candidate);
    if (Status != Rc95LdrSuccess) return Status;
    /* Match the ARC display producer and kernel BGFX surface contract. */
    BytesPerPixel = Candidate.PixelFormat == RC95LDR_BGFX_PIXEL_RGB565 ? 2u : 4u;
    if (((uintptr_t)Candidate.Base & (BytesPerPixel - 1u)) ||
        Candidate.PixelsPerScanLine > UINT32_MAX / BytesPerPixel ||
        Candidate.Height > UINT32_MAX / (Candidate.PixelsPerScanLine * BytesPerPixel))
        return Rc95LdrUnsupported;
    *Framebuffer = Candidate;
    return Rc95LdrSuccess;
}



/* Presentation is distinct from acquisition: quietboot and SOS still allow
 * a validated already-active framebuffer to be published to the kernel. */
int
Rc95LdrWinloadBootPresentationEnabled(const RC95LDR_WINLOAD_REQUEST *Request)
{
    if (!Request || Request->StructureSize <
        offsetof(RC95LDR_WINLOAD_REQUEST, OsFamily) + sizeof(Request->OsFamily) ||
        Request->OsFamily != Rc95LdrOsRc95)
        return 0;
    if (Request->StructureSize >=
        offsetof(RC95LDR_WINLOAD_REQUEST, GraphicsModePolicyValid) +
        sizeof(Request->GraphicsModePolicyValid) &&
        (Request->GraphicsModePolicyValid > 1u || Request->GraphicsModeDisabled > 1u ||
         (Request->GraphicsModePolicyValid && Request->GraphicsModeDisabled)))
        return 0;
    if (Request->StructureSize >=
        offsetof(RC95LDR_WINLOAD_REQUEST, BootPresentationDisabled) +
        sizeof(Request->BootPresentationDisabled) && Request->BootPresentationDisabled)
        return 0;
    return 1;
}

RC95LDR_STATUS
Rc95LdrWinloadPrepareFramebuffer(const RC95LDR_WINLOAD_PLATFORM *Platform,
    const RC95LDR_WINLOAD_REQUEST *Request, RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    RC95LDR_STATUS Status;
    int CanPrepare;
    if (!Framebuffer) return Rc95LdrInvalidParameter;
    memset(Framebuffer, 0, sizeof(*Framebuffer));
    if (!Platform || !Request ||
        Request->StructureSize < offsetof(RC95LDR_WINLOAD_REQUEST, OsFamily) +
                                 sizeof(Request->OsFamily))
        return Rc95LdrInvalidParameter;
    if (Request->StructureSize >=
        offsetof(RC95LDR_WINLOAD_REQUEST, GraphicsModePolicyValid) +
        sizeof(Request->GraphicsModePolicyValid) &&
        (Request->GraphicsModePolicyValid > 1u || Request->GraphicsModeDisabled > 1u))
        return Rc95LdrInvalidParameter;
    CanPrepare = Platform->StructureSize >=
        offsetof(RC95LDR_WINLOAD_PLATFORM, PrepareBootDisplay) +
        sizeof(Platform->PrepareBootDisplay) && Platform->PrepareBootDisplay;
    if (!Rc95LdrWinloadBootPresentationEnabled(Request)) {
        /* Restore BIOS text output for explicit text-only policy. Never
         * activate GOP/VBE for quietboot/SOS, other OSes or malformed policy. */
        if (CanPrepare && Request->StructureSize >=
            offsetof(RC95LDR_WINLOAD_REQUEST, GraphicsModePolicyValid) +
            sizeof(Request->GraphicsModePolicyValid) &&
            Request->OsFamily == Rc95LdrOsRc95 &&
            Request->GraphicsModePolicyValid == 1u &&
            Request->GraphicsModeDisabled == 1u)
            (void)Platform->PrepareBootDisplay(Platform->BootFramebufferContext, 1u);
        return Rc95LdrUnsupported;
    }
    Status = Rc95LdrWinloadAcquireFramebuffer(Platform, Request, Framebuffer);
    if (Status == Rc95LdrSuccess) {
        if (Framebuffer->Width >= 320u && Framebuffer->Height >= 200u)
            return Rc95LdrSuccess;
        memset(Framebuffer, 0, sizeof(*Framebuffer));
        Status = Rc95LdrUnsupported;
    }
    if (!CanPrepare) return Status;
    Status = Platform->PrepareBootDisplay(Platform->BootFramebufferContext, 0u);
    if (Status != Rc95LdrSuccess) return Status;
    /* Mode selection is not evidence of a usable physical framebuffer. */
    Status = Rc95LdrWinloadAcquireFramebuffer(Platform, Request, Framebuffer);
    if (Status == Rc95LdrSuccess &&
        (Framebuffer->Width < 320u || Framebuffer->Height < 200u)) {
        memset(Framebuffer, 0, sizeof(*Framebuffer));
        return Rc95LdrUnsupported;
    }
    return Status;
}

/* RC95LDR's pre-WINLOAD UI for direct boot and selected RC95 WIM entries. */
void
Rc95LdrShowBootManagerProgress(const RC95LDR_WINLOAD_PLATFORM *Platform,
    const RC95LDR_WINDOWS_INSTALLATION *Installation, const char *Operation,
    uint32_t Percent)
{
    RC95LDR_WINLOAD_REQUEST Request;
    RC95LDR_BGFX_FRAMEBUFFER Framebuffer;
    if (!Platform || !Operation) return;
    memset(&Request, 0, sizeof(Request));
    Request.StructureSize = sizeof(Request);
    Request.OsFamily = Rc95LdrOsRc95;
    if (Installation && Rc95LdrApplyInstallationGraphicsPolicy(
            Installation, &Request) != Rc95LdrSuccess)
        return;
    if (Rc95LdrWinloadPrepareFramebuffer(Platform, &Request, &Framebuffer) ==
            Rc95LdrSuccess &&
        Rc95LdrBgfxShowProgress(&Framebuffer, "RC95LDR", Operation, Percent) ==
            Rc95LdrSuccess)
        return;
    if (Platform->StructureSize >= offsetof(RC95LDR_WINLOAD_PLATFORM, TextUi) +
            sizeof(Platform->TextUi) && Platform->TextUi)
        (void)Rc95LdrTextUiUpdateProgress(Platform->TextUi, Operation, Percent);
}
