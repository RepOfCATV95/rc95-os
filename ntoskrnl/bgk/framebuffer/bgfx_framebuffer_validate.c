/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Validate firmware framebuffer geometry and MMIO ranges
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

/*
 * Pure BGK framebuffer descriptor validation.
 *
 * Kept separate from MMIO discovery/mapping so the exact production checks
 * can be exercised by the host regression harness.
 */
#include <ntoskrnl.h>
#include "../include/bgfx_framebuffer.h"

static
BOOLEAN
BgfxIsEightBitMask(
    _In_ ULONG Mask)
{
    while (Mask && !(Mask & 1))
        Mask >>= 1;
    return Mask == 0xFF;
}

static
BOOLEAN
BgfxMasksAreValid(
    _In_ const CM_FRAMEBUF_DEVICE_DATA *VideoData)
{
    ULONG Combined;

    /* Firmware adapters expose the canonical RGB565 layout, not arbitrary
       16-bit masks. Preserve the existing 32-bit RGB/BGR contract. */
    if (VideoData->BitsPerPixel == 16)
        return VideoData->PixelMasks.RedMask == 0xF800 &&
               VideoData->PixelMasks.GreenMask == 0x07E0 &&
               VideoData->PixelMasks.BlueMask == 0x001F &&
               VideoData->PixelMasks.ReservedMask == 0;

    if (VideoData->BitsPerPixel != 32)
        return FALSE;

    if (VideoData->PixelMasks.RedMask == 0 ||
        VideoData->PixelMasks.GreenMask == 0 ||
        VideoData->PixelMasks.BlueMask == 0)
        return FALSE;

    Combined = VideoData->PixelMasks.RedMask |
               VideoData->PixelMasks.GreenMask |
               VideoData->PixelMasks.BlueMask |
               VideoData->PixelMasks.ReservedMask;

    if ((VideoData->PixelMasks.RedMask & VideoData->PixelMasks.GreenMask) ||
        (VideoData->PixelMasks.RedMask & VideoData->PixelMasks.BlueMask) ||
        (VideoData->PixelMasks.GreenMask & VideoData->PixelMasks.BlueMask) ||
        (VideoData->PixelMasks.ReservedMask &
         (VideoData->PixelMasks.RedMask |
          VideoData->PixelMasks.GreenMask |
          VideoData->PixelMasks.BlueMask)))
        return FALSE;

    /* The initial renderer packs 8-bit RGB channels into 32-bit pixels. */
    return Combined != 0 &&
           BgfxIsEightBitMask(VideoData->PixelMasks.RedMask) &&
           BgfxIsEightBitMask(VideoData->PixelMasks.GreenMask) &&
           BgfxIsEightBitMask(VideoData->PixelMasks.BlueMask);
}

NTSTATUS
NTAPI
BgfxValidateFramebuffer(
    _In_ const CM_FRAMEBUF_DEVICE_DATA *VideoData,
    _In_ ULONG VideoRamSize,
    _Out_ PBGFX_FRAMEBUFFER Validated)
{
    ULONGLONG BytesPerPixel, Pitch, FrameBufferBytes, EndOffset;

    if (Validated == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Validated, sizeof(*Validated));

    if (VideoData == NULL || VideoRamSize == 0)
        return STATUS_INVALID_PARAMETER;

    if (VideoData->ScreenWidth == 0 ||
        VideoData->ScreenHeight == 0 ||
        VideoData->PixelsPerScanLine < VideoData->ScreenWidth)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    if (!BgfxMasksAreValid(VideoData))
        return STATUS_NOT_SUPPORTED;

    BytesPerPixel = VideoData->BitsPerPixel / 8;
    Pitch = (ULONGLONG)VideoData->PixelsPerScanLine * BytesPerPixel;
    if (Pitch == 0 || Pitch > MAXULONG)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    FrameBufferBytes = Pitch * VideoData->ScreenHeight;
    if (FrameBufferBytes == 0 || FrameBufferBytes > MAXULONG)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    EndOffset = (ULONGLONG)VideoData->FrameBufferOffset + FrameBufferBytes;
    if (EndOffset > VideoRamSize)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Validated->Width = VideoData->ScreenWidth;
    Validated->Height = VideoData->ScreenHeight;
    Validated->PixelsPerScanLine = VideoData->PixelsPerScanLine;
    Validated->BitsPerPixel = VideoData->BitsPerPixel;
    Validated->BytesPerPixel = (ULONG)BytesPerPixel;
    Validated->Pitch = (ULONG)Pitch;
    Validated->FrameBufferOffset = VideoData->FrameBufferOffset;
    Validated->FrameBufferSize = (ULONG)FrameBufferBytes;
    Validated->RedMask = VideoData->PixelMasks.RedMask;
    Validated->GreenMask = VideoData->PixelMasks.GreenMask;
    Validated->BlueMask = VideoData->PixelMasks.BlueMask;
    Validated->ReservedMask = VideoData->PixelMasks.ReservedMask;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
BgfxValidateMmioRange(PHYSICAL_ADDRESS Address, ULONG ApertureSize,
    const BGFX_FRAMEBUFFER *Surface, PPHYSICAL_ADDRESS AlignedAddress,
    PULONG MapOffset, PULONG MapSize)
{
    ULONGLONG Base, Aligned, Offset, Span, End;
    if (!Surface || !AlignedAddress || !MapOffset || !MapSize)
        return STATUS_INVALID_PARAMETER;
    AlignedAddress->QuadPart = 0;
    *MapOffset = *MapSize = 0;
    if (Address.QuadPart <= 0 || !ApertureSize ||
        !Surface->FrameBufferSize ||
        (Surface->BytesPerPixel != 2 && Surface->BytesPerPixel != 4) ||
        (ULONGLONG)Surface->FrameBufferOffset + Surface->FrameBufferSize > ApertureSize)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Base = (ULONGLONG)Address.QuadPart;
    if (Base > 0x7fffffffffffffffULL - ApertureSize ||
        ((Base + Surface->FrameBufferOffset) & (Surface->BytesPerPixel - 1)))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Aligned = Base & ~((ULONGLONG)PAGE_SIZE - 1);
    Offset = Base - Aligned;
    /* Map only the pages touched by the visible surface and its prefix. */
    End = Offset + Surface->FrameBufferOffset + Surface->FrameBufferSize;
    Span = (End + PAGE_SIZE - 1) & ~((ULONGLONG)PAGE_SIZE - 1);
    if (!Span || Span > MAXULONG || Aligned > 0x7fffffffffffffffULL - Span)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    AlignedAddress->QuadPart = Aligned;
    *MapOffset = (ULONG)Offset;
    *MapSize = (ULONG)Span;
    return STATUS_SUCCESS;
}
