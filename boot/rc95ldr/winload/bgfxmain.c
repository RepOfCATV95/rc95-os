/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Acquire the current firmware boot framebuffer
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

/* Firmware-neutral, non-destructive WINLOAD framebuffer acquisition. */
#include "rc95ldrwinload.h"
#include "rc95ldrbgfx.h"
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

