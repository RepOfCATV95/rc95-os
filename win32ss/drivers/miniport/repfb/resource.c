/*
 * PROJECT:     Republic of CATV 95 General Framebuffer miniport
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Validate the firmware ARC framebuffer resource
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "repfb.h"
#include <reactos/rc95ldr/bootedid.h>

static BOOLEAN
REPFbMultiplyUlong(ULONG A, ULONG B, PULONG Result)
{
    if ((A != 0) && (B > (MAXULONG / A)))
        return FALSE;

    *Result = A * B;
    return TRUE;
}

BOOLEAN
REPFbValidateConfiguration(
    PREPFb_DEVICE_EXTENSION DeviceExtension,
    PVOID ConfigurationData,
    ULONG ConfigurationDataLength)
{
    PCM_PARTIAL_RESOURCE_LIST ResourceList;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR MemoryDescriptor = NULL;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR DeviceSpecificDescriptor = NULL;
    PCM_FRAMEBUF_DEVICE_DATA FrameBufferData;
    ULONG HeaderLength;
    ULONG DescriptorBytes;
    ULONG RequiredLength;
    ULONG Index;
    ULONG BytesPerPixel;
    ULONG Stride;
    ULONG FrameBufferLength;
    ULONGLONG PhysicalBase;

    if (!DeviceExtension || !ConfigurationData ||
        ConfigurationDataLength < FIELD_OFFSET(CM_PARTIAL_RESOURCE_LIST,
                                                 PartialDescriptors))
    {
        return FALSE;
    }

    ResourceList = (PCM_PARTIAL_RESOURCE_LIST)ConfigurationData;

    /* RC95LDR VBE and GOP use resource-list version 1, revision 2. */
    if ((ResourceList->Version != 1) ||
        (ResourceList->Revision < 2) ||
        (ResourceList->Count == 0))
    {
        return FALSE;
    }

    HeaderLength = FIELD_OFFSET(CM_PARTIAL_RESOURCE_LIST, PartialDescriptors);
    if (ResourceList->Count > ((MAXULONG - HeaderLength) /
                               sizeof(CM_PARTIAL_RESOURCE_DESCRIPTOR)))
    {
        return FALSE;
    }

    DescriptorBytes = ResourceList->Count *
                      sizeof(CM_PARTIAL_RESOURCE_DESCRIPTOR);
    RequiredLength = HeaderLength + DescriptorBytes;
    if (RequiredLength > ConfigurationDataLength)
        return FALSE;

    for (Index = 0; Index < ResourceList->Count; ++Index)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor =
            &ResourceList->PartialDescriptors[Index];

        if (Descriptor->Type == CmResourceTypeMemory)
        {
            if (MemoryDescriptor)
                return FALSE; /* The framebuffer aperture must be unambiguous. */
            MemoryDescriptor = Descriptor;
        }

        if (Descriptor->Type == CmResourceTypeDeviceSpecific)
        {
            if (Index != ResourceList->Count - 1)
                return FALSE;

            DeviceSpecificDescriptor = Descriptor;
            break;
        }
    }

    if (!MemoryDescriptor || !DeviceSpecificDescriptor ||
        DeviceSpecificDescriptor->u.DeviceSpecificData.DataSize <
            sizeof(CM_FRAMEBUF_DEVICE_DATA))
    {
        return FALSE;
    }

    if (DeviceSpecificDescriptor->u.DeviceSpecificData.DataSize >
        (ConfigurationDataLength - RequiredLength))
    {
        return FALSE;
    }

    FrameBufferData =
        (PCM_FRAMEBUF_DEVICE_DATA)(DeviceSpecificDescriptor + 1);

    if ((MemoryDescriptor->Flags & CM_RESOURCE_MEMORY_WRITEABILITY_MASK) !=
            CM_RESOURCE_MEMORY_READ_WRITE ||
        MemoryDescriptor->u.Memory.Length == 0 ||
        FrameBufferData->Version != 1 || FrameBufferData->Revision != 2 ||
        FrameBufferData->ScreenWidth == 0 ||
        FrameBufferData->ScreenHeight == 0 ||
        FrameBufferData->ScreenWidth > MAXLONG ||
        FrameBufferData->ScreenHeight > MAXLONG ||
        FrameBufferData->PixelsPerScanLine < FrameBufferData->ScreenWidth)
    {
        return FALSE;
    }

    /* Match the loader's direct-color formats; no palette or BLT-only mode. */
    if (FrameBufferData->BitsPerPixel == 16)
    {
        if (FrameBufferData->PixelMasks.RedMask != 0xF800 ||
            FrameBufferData->PixelMasks.GreenMask != 0x07E0 ||
            FrameBufferData->PixelMasks.BlueMask != 0x001F ||
            FrameBufferData->PixelMasks.ReservedMask != 0)
            return FALSE;
    }
    else if (FrameBufferData->BitsPerPixel == 32)
    {
        if (FrameBufferData->PixelMasks.GreenMask != 0x0000FF00 ||
            !((FrameBufferData->PixelMasks.RedMask == 0x000000FF &&
               FrameBufferData->PixelMasks.BlueMask == 0x00FF0000) ||
              (FrameBufferData->PixelMasks.RedMask == 0x00FF0000 &&
               FrameBufferData->PixelMasks.BlueMask == 0x000000FF)) ||
            (FrameBufferData->PixelMasks.ReservedMask != 0 &&
             FrameBufferData->PixelMasks.ReservedMask != 0xFF000000))
            return FALSE;
    }
    else
        return FALSE;

    PhysicalBase = (ULONGLONG)MemoryDescriptor->u.Memory.Start.QuadPart;
    if (!PhysicalBase || PhysicalBase > 0x7FFFFFFFFFFFFFFFULL ||
        MemoryDescriptor->u.Memory.Length - 1 > 0x7FFFFFFFFFFFFFFFULL - PhysicalBase)
        return FALSE;
#if defined(_M_IX86) && !defined(_X86PAE_)
    /* Non-PAE IA-32 cannot map above 4GB. */
    if (PhysicalBase + MemoryDescriptor->u.Memory.Length - 1 > MAXULONG)
        return FALSE;
#elif defined(_X86PAE_)
    /* The PAE kernel enforces the actual CPUID physical address limit. */
    if (PhysicalBase + MemoryDescriptor->u.Memory.Length - 1 >= (1ULL << 38))
        return FALSE;
#endif

    BytesPerPixel = (FrameBufferData->BitsPerPixel + 7) / 8;
    if (!REPFbMultiplyUlong(FrameBufferData->PixelsPerScanLine,
                            BytesPerPixel,
                            &Stride) || Stride > MAXLONG)
    {
        return FALSE;
    }

    if (!REPFbMultiplyUlong(Stride,
                            FrameBufferData->ScreenHeight,
                            &FrameBufferLength))
    {
        return FALSE;
    }

    if (FrameBufferLength == 0 ||
        ((PhysicalBase + FrameBufferData->FrameBufferOffset) & (BytesPerPixel - 1)) ||
        (FrameBufferData->FrameBufferOffset >
         MemoryDescriptor->u.Memory.Length) ||
        (FrameBufferLength >
         (MemoryDescriptor->u.Memory.Length -
          FrameBufferData->FrameBufferOffset)))
    {
        return FALSE;
    }

    DeviceExtension->VideoRamPhysicalAddress =
        MemoryDescriptor->u.Memory.Start;
    DeviceExtension->VideoRamLength = MemoryDescriptor->u.Memory.Length;
    DeviceExtension->FrameBufferOffset = FrameBufferData->FrameBufferOffset;
    DeviceExtension->FrameBufferLength = FrameBufferLength;
    DeviceExtension->Width = FrameBufferData->ScreenWidth;
    DeviceExtension->Height = FrameBufferData->ScreenHeight;
    DeviceExtension->PixelsPerScanLine = FrameBufferData->PixelsPerScanLine;
    DeviceExtension->BitsPerPixel = FrameBufferData->BitsPerPixel;
    DeviceExtension->BytesPerPixel = BytesPerPixel;
    DeviceExtension->ScreenStride = Stride;
    DeviceExtension->RedMask = FrameBufferData->PixelMasks.RedMask;
    DeviceExtension->GreenMask = FrameBufferData->PixelMasks.GreenMask;
    DeviceExtension->BlueMask = FrameBufferData->PixelMasks.BlueMask;
    DeviceExtension->ReservedMask = FrameBufferData->PixelMasks.ReservedMask;
    {
        const UCHAR *Block = Rc95EdidSuffix((const UCHAR *)(FrameBufferData + 1),
            DeviceSpecificDescriptor->u.DeviceSpecificData.DataSize - sizeof(*FrameBufferData));
        unsigned int i;
        for (i = 0; i < RC95_EDID_BYTES; ++i)
            DeviceExtension->Edid[i] = Block ? Block[i] : 0;
    }

    return TRUE;
}
