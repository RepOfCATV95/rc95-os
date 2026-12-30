/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bind and render the firmware boot framebuffer
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

/*
 * RC95-OS BGK framebuffer validation and surface binding.
 *
 * This module validates CM_FRAMEBUF_DEVICE_DATA and owns the ARC framebuffer
 * discovery, bus translation, and mapping needed by the BGK renderer.
 */

#include <ntoskrnl.h>
#include "../include/bgfx_framebuffer.h"

#define NDEBUG
#include <debug.h>

extern BOOLEAN InbvBootDriverInstalled;

static BGFX_FRAMEBUFFER BgfxFrameBuffer;
static BOOLEAN BgfxFrameBufferReady;
static PVOID BgfxMappedFrameBuffer;
static ULONG BgfxMappedFrameBufferSize;

/* Implemented by the shared ARC boot-display discovery helper. */
NTSTATUS FindBootDisplay(PPHYSICAL_ADDRESS VideoRamAddress, PULONG VideoRamSize, PCM_FRAMEBUF_DEVICE_DATA VideoConfigData, PCM_MONITOR_DEVICE_DATA MonitorConfigData, PINTERFACE_TYPE Interface, PULONG BusNumber, PUCHAR Edid);
BOOLEAN NTAPI BootTranslateBusAddress(INTERFACE_TYPE InterfaceType, ULONG BusNumber, PHYSICAL_ADDRESS BusAddress, PULONG AddressSpace, PPHYSICAL_ADDRESS TranslatedAddress);

static
ULONG
BgfxMaskShift(
    _In_ ULONG Mask)
{
    ULONG Shift = 0;
    while (Mask && !(Mask & 1))
    {
        Mask >>= 1;
        ++Shift;
    }
    return Shift;
}

/* Convert canonical 0x00RRGGBB colors without touching reserved RGB565 bits. */
static ULONG
BgfxPackPixel(ULONG Rgb)
{
    if (BgfxFrameBuffer.BytesPerPixel == 2)
        return ((Rgb >> 8) & 0xF800) | ((Rgb >> 5) & 0x07E0) | ((Rgb >> 3) & 0x001F);

    return (((Rgb >> 16) & 0xFF) << BgfxMaskShift(BgfxFrameBuffer.RedMask)) |
           (((Rgb >> 8) & 0xFF) << BgfxMaskShift(BgfxFrameBuffer.GreenMask)) |
           ((Rgb & 0xFF) << BgfxMaskShift(BgfxFrameBuffer.BlueMask)) |
           BgfxFrameBuffer.ReservedMask;
}

NTSTATUS
NTAPI
BgfxSetFramebuffer(
    _In_ PVOID MappedFrameBuffer,
    _In_ const BGFX_FRAMEBUFFER *Validated)
{
    CM_FRAMEBUF_DEVICE_DATA VideoData;
    BGFX_FRAMEBUFFER Checked;
    ULONGLONG ApertureSize;
    ULONG_PTR Base;

    if (MappedFrameBuffer == NULL || Validated == NULL)
        goto Invalid;

    /* Never bind unvalidated geometry or masks, including direct callers. */
    RtlZeroMemory(&VideoData, sizeof(VideoData));
    VideoData.ScreenWidth = Validated->Width;
    VideoData.ScreenHeight = Validated->Height;
    VideoData.PixelsPerScanLine = Validated->PixelsPerScanLine;
    VideoData.BitsPerPixel = Validated->BitsPerPixel;
    VideoData.FrameBufferOffset = Validated->FrameBufferOffset;
    VideoData.PixelMasks.RedMask = Validated->RedMask;
    VideoData.PixelMasks.GreenMask = Validated->GreenMask;
    VideoData.PixelMasks.BlueMask = Validated->BlueMask;
    VideoData.PixelMasks.ReservedMask = Validated->ReservedMask;
    ApertureSize = (ULONGLONG)Validated->FrameBufferOffset + Validated->FrameBufferSize;
    Base = (ULONG_PTR)MappedFrameBuffer;
    if (ApertureSize > MAXULONG ||
        ApertureSize > (ULONG_PTR)-1 - Base ||
        !NT_SUCCESS(BgfxValidateFramebuffer(&VideoData, (ULONG)ApertureSize, &Checked)) ||
        Checked.BytesPerPixel != Validated->BytesPerPixel ||
        Checked.Pitch != Validated->Pitch ||
        Checked.FrameBufferSize != Validated->FrameBufferSize ||
        ((Base + Checked.FrameBufferOffset) & (Checked.BytesPerPixel - 1)))
        goto Invalid;

    /* A valid replacement must not orphan an old MMIO mapping. If it is
       another surface within that very mapping, retain ownership instead. */
    if (BgfxMappedFrameBuffer)
    {
        ULONG_PTR OldBase = (ULONG_PTR)BgfxMappedFrameBuffer;
        if (Base >= OldBase && Base - OldBase < BgfxMappedFrameBufferSize)
        {
            if (ApertureSize > BgfxMappedFrameBufferSize - (Base - OldBase))
                goto Invalid;
        }
        else
            BgfxResetFramebuffer();
    }
    BgfxFrameBuffer = *Validated;
    BgfxFrameBuffer.Base =
        (PUCHAR)MappedFrameBuffer + Validated->FrameBufferOffset;
    BgfxFrameBufferReady = TRUE;
    return STATUS_SUCCESS;

Invalid:
    BgfxResetFramebuffer();
    return STATUS_INVALID_PARAMETER;
}

VOID
NTAPI
BgfxResetFramebuffer(VOID)
{
    RtlZeroMemory(&BgfxFrameBuffer, sizeof(BgfxFrameBuffer));
    BgfxFrameBufferReady = FALSE;
    if (BgfxMappedFrameBuffer)
    {
        MmUnmapIoSpace(BgfxMappedFrameBuffer, BgfxMappedFrameBufferSize);
        BgfxMappedFrameBuffer = NULL;
        BgfxMappedFrameBufferSize = 0;
    }
}

/* Return only a verified copy; never retain a loader-block pointer. */
BOOLEAN NTAPI
BgfxGetEdid(_Out_ PUCHAR Edid)
{
    if (!Edid || !BgfxFrameBufferReady || !Rc95EdidValid(BgfxFrameBuffer.Edid))
        return FALSE;
    RtlCopyMemory(Edid, BgfxFrameBuffer.Edid, RC95_EDID_BYTES);
    return TRUE;
}

BOOLEAN
NTAPI
BgfxFillRectangle(
    _In_ ULONG Left,
    _In_ ULONG Top,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG RgbColor)
{
    ULONG Right, Bottom, X, Y;
    ULONG Pixel;

    if (!BgfxFrameBufferReady || Width == 0 || Height == 0)
        return FALSE;

    if (Left >= BgfxFrameBuffer.Width || Top >= BgfxFrameBuffer.Height ||
        Width > BgfxFrameBuffer.Width - Left ||
        Height > BgfxFrameBuffer.Height - Top)
    {
        return FALSE;
    }

    Right = Left + Width;
    Bottom = Top + Height;
    Pixel = BgfxPackPixel(RgbColor);

    for (Y = Top; Y < Bottom; ++Y)
    {
        PUCHAR ScanLine = BgfxFrameBuffer.Base + (SIZE_T)Y * BgfxFrameBuffer.Pitch;
        if (BgfxFrameBuffer.BytesPerPixel == 2)
        {
            volatile USHORT *Destination = (volatile USHORT *)ScanLine;
            for (X = Left; X < Right; ++X)
                Destination[X] = (USHORT)Pixel;
        }
        else
        {
            volatile ULONG *Destination = (volatile ULONG *)ScanLine;
            for (X = Left; X < Right; ++X)
                Destination[X] = Pixel;
        }
    }

    KeMemoryBarrier();
    return TRUE;
}


VOID NTAPI
BgfxClearAndResetFramebuffer(VOID)
{
    if (BgfxFrameBufferReady)
        BgfxFillRectangle(0, 0, BgfxFrameBuffer.Width, BgfxFrameBuffer.Height, 0);
    BgfxResetFramebuffer();
}


ULONG
NTAPI
BgfxGetFramebufferWidth(VOID)
{
    return BgfxFrameBufferReady ? BgfxFrameBuffer.Width : 0;
}

ULONG
NTAPI
BgfxGetFramebufferHeight(VOID)
{
    return BgfxFrameBufferReady ? BgfxFrameBuffer.Height : 0;
}

BOOLEAN
NTAPI
BgfxBlitBitmap(
    _In_ ULONG Left,
    _In_ ULONG Top,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_reads_(Width * Height) const ULONG *Pixels)
{
    ULONG X, Y;
    if (!BgfxFrameBufferReady || !Pixels || !Width || !Height ||
        (ULONGLONG)Width * Height > (SIZE_T)-1 / sizeof(*Pixels) ||
        Left >= BgfxFrameBuffer.Width || Top >= BgfxFrameBuffer.Height ||
        Width > BgfxFrameBuffer.Width - Left ||
        Height > BgfxFrameBuffer.Height - Top)
        return FALSE;

    for (Y = 0; Y < Height; ++Y)
    {
        PUCHAR ScanLine = BgfxFrameBuffer.Base + (SIZE_T)(Top + Y) * BgfxFrameBuffer.Pitch;
        const ULONG *Source = Pixels + (SIZE_T)Y * Width;
        if (BgfxFrameBuffer.BytesPerPixel == 2)
        {
            volatile USHORT *Destination = (volatile USHORT *)ScanLine + Left;
            for (X = 0; X < Width; ++X)
                Destination[X] = (USHORT)BgfxPackPixel(Source[X]);
        }
        else
        {
            volatile ULONG *Destination = (volatile ULONG *)ScanLine + Left;
            for (X = 0; X < Width; ++X)
                Destination[X] = BgfxPackPixel(Source[X]);
        }
    }
    KeMemoryBarrier();
    return TRUE;
}

/*
 * Read-only cache policy selection. The MM PTE helpers use PAT index 1
 * for WC and index 3 for UC. Never reprogram firmware MTRRs or PAT here.
 * Conservatively reject mixed or unfamiliar MTRR types, even where a
 * more sophisticated effective-type calculation could permit WC.
 */
static MEMORY_CACHING_TYPE
BgfxSelectMmioCachePolicy(PHYSICAL_ADDRESS Address, ULONG Size)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    int Cpu[4];
    ULONG Bits, Index, Count, Type;
    ULONGLONG Base, End, Limit, Mask, Cap, Default, Pat;
    ULONGLONG RawBase, RawMask, RangeBase, RangeSize, RangeEnd, AddressMask;
    /* No completed cross-CPU MSR rendezvous is available on all targets.
       Never certify WC from a BSP-only snapshot on an SMP-capable build,
       including before secondary processors become active. */
#ifdef CONFIG_SMP
    return MmNonCached;
#endif
    if (KeNumberProcessors != 1 ||
        !(KeFeatureBits & KF_PAT) || Address.QuadPart < 0x100000 || !Size)
        return MmNonCached;
    __cpuid(Cpu, 0);
    if ((ULONG)Cpu[0] < 1) return MmNonCached;
    __cpuid(Cpu, 1);
    /* MSR, MTRR and PAT must all be available. */
    if ((Cpu[3] & 0x11020) != 0x11020) return MmNonCached;
    __cpuid(Cpu, (int)0x80000000u);
    if ((ULONG)Cpu[0] < 0x80000008u) return MmNonCached;
    __cpuid(Cpu, (int)0x80000008u);
    Bits = Cpu[0] & 0xff;
    if (Bits < 32 || Bits > 52) return MmNonCached;
    Limit = 1ULL << Bits;
    Base = (ULONGLONG)Address.QuadPart;
    if (Base >= Limit || Size > Limit - Base) return MmNonCached;
    End = Base + Size;
    Pat = __readmsr(0x277);
    if (Pat != 0x0007010600070106ULL) return MmNonCached;
    Cap = __readmsr(0xfe);
    Default = __readmsr(0x2ff);
    if (!(Cap & 0x400) || !(Default & 0x800))
        return MmNonCached;
    Count = (ULONG)(Cap & 0xff);
    AddressMask = (Limit - 1) & ~0xfffULL;
    /* Resolve each interval bounded by a variable MTRR endpoint.
       Fixed ranges cannot apply above 1 MiB. UC dominates; mixed
       WB/WT resolves to WT; other mixed types are conservatively rejected. */
    while (Base < End)
    {
        ULONGLONG Next = End;
        ULONG Types = 0;
        for (Index = 0; Index < Count; ++Index)
        {
            RawMask = __readmsr(0x201 + Index * 2);
            if (!(RawMask & 0x800)) continue;
            RawBase = __readmsr(0x200 + Index * 2);
            if ((RawMask & ~(AddressMask | 0x800ULL)) ||
                (RawBase & ~(AddressMask | 0xffULL)))
                return MmNonCached;
            Mask = RawMask & AddressMask;
            RangeSize = ((~Mask) & (Limit - 1)) + 1;
            RangeBase = RawBase & AddressMask;
            if (RangeSize < PAGE_SIZE || (RangeSize & (RangeSize - 1)) ||
                (RangeBase & (RangeSize - 1)) || RangeSize > Limit - RangeBase)
                return MmNonCached;
            RangeEnd = RangeBase + RangeSize;
            if (RangeBase > Base && RangeBase < Next) Next = RangeBase;
            if (RangeEnd > Base && RangeEnd < Next) Next = RangeEnd;
            if (Base < RangeBase || Base >= RangeEnd) continue;
            Type = (ULONG)(RawBase & 0xff);
            if (Type != 0 && Type != 1 && Type != 4 && Type != 5 && Type != 6)
                return MmNonCached;
            Types |= 1u << Type;
        }
        if (!Types)
            Type = (ULONG)(Default & 0xff);
        else if (Types & 1u)
            Type = 0;
        else if (Types == ((1u << 4) | (1u << 6)))
            Type = 4;
        else if (Types == (1u << 1))
            Type = 1;
        else if (Types == (1u << 6))
            Type = 6;
        else
            return MmNonCached;
        if (Type != 1 && Type != 6) return MmNonCached;
        Base = Next;
    }
    return MmWriteCombined;
#else
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(Size);
    return MmNonCached;
#endif
}

BOOLEAN NTAPI
BgfxHasBootFramebuffer(VOID)
{
    PHYSICAL_ADDRESS Address;
    ULONG Size;
    CM_FRAMEBUF_DEVICE_DATA Data;
    BGFX_FRAMEBUFFER Validated;
    return NT_SUCCESS(FindBootDisplay(&Address, &Size, &Data, NULL, NULL, NULL, NULL)) &&
           NT_SUCCESS(BgfxValidateFramebuffer(&Data, Size, &Validated));
}

/*
 * Discover the same ARC boot display data consumed by the generic framebuffer
 * BOOTVID driver, validate it, translate its bus address, and map video RAM.
 */
NTSTATUS
NTAPI
BgfxInitializeFramebuffer(VOID)
{
    PHYSICAL_ADDRESS VideoRamAddress, TranslatedAddress, AlignedAddress;
    CM_FRAMEBUF_DEVICE_DATA VideoData;
    INTERFACE_TYPE InterfaceType;
    ULONG VideoRamSize, BusNumber, AddressSpace, MapOffset, MapSize;
    PHYSICAL_ADDRESS BusEnd, TranslatedEnd;
    ULONG EndSpace;
    PVOID Mapping;
    MEMORY_CACHING_TYPE CachePolicy;
    BGFX_FRAMEBUFFER Validated;
    UCHAR Edid[RC95_EDID_BYTES];
    NTSTATUS Status;

    BgfxResetFramebuffer();
    RtlZeroMemory(&VideoData, sizeof(VideoData));
    Status = FindBootDisplay(&VideoRamAddress,
                             &VideoRamSize,
                             &VideoData,
                             NULL,
                             &InterfaceType,
                             &BusNumber, Edid);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = BgfxValidateFramebuffer(&VideoData, VideoRamSize, &Validated);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlCopyMemory(Validated.Edid, Edid, sizeof(Edid));

    /* Internal ARC bus resources already contain system physical addresses.
       For other buses, require a contiguous translation of the aperture. */
    Status = BgfxValidateMmioRange(VideoRamAddress, VideoRamSize, &Validated,
                                  &AlignedAddress, &MapOffset, &MapSize);
    if (!NT_SUCCESS(Status))
        return Status;
    AddressSpace = EndSpace = 0;
    if (InterfaceType == Internal)
        TranslatedAddress = VideoRamAddress;
    else
    {
        BusEnd.QuadPart = VideoRamAddress.QuadPart + VideoRamSize - 1;
        if (!BootTranslateBusAddress(InterfaceType, BusNumber, VideoRamAddress,
                                     &AddressSpace, &TranslatedAddress) ||
            !BootTranslateBusAddress(InterfaceType, BusNumber, BusEnd,
                                     &EndSpace, &TranslatedEnd) ||
            AddressSpace || EndSpace ||
            TranslatedAddress.QuadPart <= 0 ||
            TranslatedEnd.QuadPart < TranslatedAddress.QuadPart ||
            (ULONGLONG)(TranslatedEnd.QuadPart - TranslatedAddress.QuadPart) != VideoRamSize - 1)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Status = BgfxValidateMmioRange(TranslatedAddress, VideoRamSize, &Validated,
                                  &AlignedAddress, &MapOffset, &MapSize);
    if (!NT_SUCCESS(Status))
        return Status;

    /* PAE uses the MM mapper's CPUID- and PFN-width-aware physical limit. */
#if !defined(_M_AMD64) && !defined(_X86PAE_)
    if ((ULONGLONG)AlignedAddress.QuadPart + MapSize > 0x100000000ULL)
        return STATUS_NOT_SUPPORTED;
#endif
    CachePolicy = InbvBootDriverInstalled ? MmNonCached :
        BgfxSelectMmioCachePolicy(AlignedAddress, MapSize);
    Mapping = MmMapIoSpace(AlignedAddress, MapSize, CachePolicy);
    if (!Mapping && CachePolicy == MmWriteCombined)
        Mapping = MmMapIoSpace(AlignedAddress, MapSize, MmNonCached);
    if (!Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = BgfxSetFramebuffer((PUCHAR)Mapping + MapOffset, &Validated);
    if (!NT_SUCCESS(Status))
    {
        MmUnmapIoSpace(Mapping, MapSize);
        return Status;
    }

    BgfxMappedFrameBuffer = Mapping;
    BgfxMappedFrameBufferSize = MapSize;
    return STATUS_SUCCESS;
}

/* Discover and map the same ARC framebuffer data used by generic BOOTVID. */
