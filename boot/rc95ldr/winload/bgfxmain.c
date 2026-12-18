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
    /* BGK currently accepts only 32-bit RGB/BGR with eight-bit channels. */
    if (Candidate.PixelFormat != RC95LDR_BGFX_PIXEL_RGBX8888 &&
        Candidate.PixelFormat != RC95LDR_BGFX_PIXEL_BGRX8888)
        return Rc95LdrUnsupported;
    if (((uintptr_t)Candidate.Base & 3u) ||
        Candidate.PixelsPerScanLine > UINT32_MAX / 4u)
        return Rc95LdrUnsupported;
    *Framebuffer = Candidate;
    return Rc95LdrSuccess;
}

