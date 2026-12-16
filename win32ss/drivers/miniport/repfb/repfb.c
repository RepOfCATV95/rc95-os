/*
 * PROJECT:     Republic of CATV 95 General Framebuffer miniport
 * LICENSE:     GPL-2.0-or-later
 * FILE:        win32ss/drivers/miniport/repfb/repfb.c
 * PURPOSE:     VideoPort miniport consuming the firmware framebuffer handoff
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 *
 * The miniport deliberately does not invoke UEFI boot services. FreeLoader
 * has already discovered the GOP framebuffer and published its physical
 * resource and CM_FRAMEBUF_DEVICE_DATA in the loader ARC configuration tree.
 */

#include "repfb.h"

static ULONG
REPFbCountBits(ULONG Mask)
{
    ULONG Count = 0;

    while (Mask != 0)
    {
        Count += (Mask & 1);
        Mask >>= 1;
    }

    return Count;
}

static BOOLEAN
REPFbMultiplyUlong(ULONG A, ULONG B, PULONG Result)
{
    if ((A != 0) && (B > (MAXULONG / A)))
        return FALSE;

    *Result = A * B;
    return TRUE;
}


ULONG
NTAPI
DriverEntry(
    PVOID Context1,
    PVOID Context2)
{
    VIDEO_HW_INITIALIZATION_DATA InitData;

    VideoPortZeroMemory(&InitData, sizeof(InitData));
    InitData.HwInitDataSize = sizeof(InitData);
    InitData.AdapterInterfaceType = Internal;
    InitData.HwFindAdapter = REPFbFindAdapter;
    InitData.HwInitialize = REPFbInitialize;
    InitData.HwStartIO = REPFbStartIO;
    InitData.HwDeviceExtensionSize = sizeof(REPFb_DEVICE_EXTENSION);

    return VideoPortInitialize(Context1, Context2, &InitData, NULL);
}

VP_STATUS
NTAPI
REPFbFindAdapter(
    PVOID HwDeviceExtension,
    PVOID HwContext,
    PWSTR ArgumentString,
    PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    PUCHAR Again)
{
    PREPFb_DEVICE_EXTENSION DeviceExtension =
        (PREPFb_DEVICE_EXTENSION)HwDeviceExtension;
    VP_STATUS Status;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(ArgumentString);

    if (!ConfigInfo || ConfigInfo->Length < sizeof(VIDEO_PORT_CONFIG_INFO))
        return ERROR_INVALID_PARAMETER;

    if (Again)
        *Again = FALSE;

    VideoPortZeroMemory(DeviceExtension, sizeof(*DeviceExtension));

    /*
     * The UEFI loader publishes the display controller below its internal
     * adapter node. VpControllerData gives the miniport the controller's
     * ARC configuration resource list, including the device-specific
     * framebuffer metadata appended by FreeLoader.
     */
    Status = VideoPortGetDeviceData(HwDeviceExtension,
                                    VpControllerData,
                                    REPFbGetControllerData,
                                    DeviceExtension);
    if (Status != NO_ERROR || !DeviceExtension->AdapterFound)
        return ERROR_DEV_NOT_EXIST;

    ConfigInfo->VdmPhysicalVideoMemoryAddress =
        DeviceExtension->VideoRamPhysicalAddress;
    ConfigInfo->VdmPhysicalVideoMemoryLength =
        DeviceExtension->VideoRamLength;

    return NO_ERROR;
}

VP_STATUS
NTAPI
REPFbGetControllerData(
    PVOID HwDeviceExtension,
    PVOID Context,
    VIDEO_DEVICE_DATA_TYPE DeviceDataType,
    PVOID Identifier,
    ULONG IdentifierLength,
    PVOID ConfigurationData,
    ULONG ConfigurationDataLength,
    PVOID ComponentInformation,
    ULONG ComponentInformationLength)
{
    PREPFb_DEVICE_EXTENSION DeviceExtension =
        (PREPFb_DEVICE_EXTENSION)Context;

    UNREFERENCED_PARAMETER(HwDeviceExtension);
    UNREFERENCED_PARAMETER(ComponentInformation);
    UNREFERENCED_PARAMETER(ComponentInformationLength);

    if (DeviceDataType != VpControllerData)
        return ERROR_DEV_NOT_EXIST;

    UNREFERENCED_PARAMETER(Identifier);
    UNREFERENCED_PARAMETER(IdentifierLength);

    /*
     * Select the controller by its resource payload rather than by its
     * display-name string. ARC identifiers are not guaranteed to include
     * a terminating NUL in IdentifierLength.
     */
    if (!REPFbValidateConfiguration(DeviceExtension,
                                    ConfigurationData,
                                    ConfigurationDataLength))
    {
        return ERROR_DEV_NOT_EXIST;
    }

    DeviceExtension->AdapterFound = TRUE;
    return NO_ERROR;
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

    if (!DeviceExtension || !ConfigurationData ||
        ConfigurationDataLength < FIELD_OFFSET(CM_PARTIAL_RESOURCE_LIST,
                                                 PartialDescriptors))
    {
        return FALSE;
    }

    ResourceList = (PCM_PARTIAL_RESOURCE_LIST)ConfigurationData;

    /* The UEFI handoff currently uses resource-list version 1, revision 2. */
    if ((ResourceList->Version < 1) ||
        ((ResourceList->Version == 1) && (ResourceList->Revision < 2)) ||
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

        if ((Descriptor->Type == CmResourceTypeMemory) && !MemoryDescriptor)
            MemoryDescriptor = Descriptor;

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

    if ((MemoryDescriptor->Flags & CM_RESOURCE_MEMORY_WRITEABILITY_MASK) ==
            CM_RESOURCE_MEMORY_READ_ONLY ||
        MemoryDescriptor->u.Memory.Length == 0 ||
        FrameBufferData->ScreenWidth == 0 ||
        FrameBufferData->ScreenHeight == 0 ||
        FrameBufferData->PixelsPerScanLine < FrameBufferData->ScreenWidth)
    {
        return FALSE;
    }

    if ((FrameBufferData->BitsPerPixel != 8) &&
        (FrameBufferData->BitsPerPixel != 16) &&
        (FrameBufferData->BitsPerPixel != 24) &&
        (FrameBufferData->BitsPerPixel != 32))
    {
        return FALSE;
    }

    BytesPerPixel = (FrameBufferData->BitsPerPixel + 7) / 8;
    if (!REPFbMultiplyUlong(FrameBufferData->PixelsPerScanLine,
                            BytesPerPixel,
                            &Stride))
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

    return TRUE;
}

BOOLEAN
NTAPI
REPFbInitialize(PVOID HwDeviceExtension)
{
    PREPFb_DEVICE_EXTENSION DeviceExtension =
        (PREPFb_DEVICE_EXTENSION)HwDeviceExtension;

    if (!DeviceExtension->AdapterFound ||
        DeviceExtension->VideoRamLength == 0 ||
        DeviceExtension->FrameBufferLength == 0)
    {
        return FALSE;
    }

    DeviceExtension->Initialized = TRUE;
    return TRUE;
}

VOID
REPFbFillModeInformation(
    PREPFb_DEVICE_EXTENSION DeviceExtension,
    PVIDEO_MODE_INFORMATION ModeInformation)
{
    VideoPortZeroMemory(ModeInformation, sizeof(*ModeInformation));

    ModeInformation->Length = sizeof(*ModeInformation);
    ModeInformation->ModeIndex = 0;
    ModeInformation->VisScreenWidth = DeviceExtension->Width;
    ModeInformation->VisScreenHeight = DeviceExtension->Height;
    ModeInformation->ScreenStride = DeviceExtension->ScreenStride;
    ModeInformation->NumberOfPlanes = 1;
    ModeInformation->BitsPerPlane = DeviceExtension->BitsPerPixel;
    ModeInformation->NumberRedBits = REPFbCountBits(DeviceExtension->RedMask);
    ModeInformation->NumberGreenBits = REPFbCountBits(DeviceExtension->GreenMask);
    ModeInformation->NumberBlueBits = REPFbCountBits(DeviceExtension->BlueMask);
    ModeInformation->RedMask = DeviceExtension->RedMask;
    ModeInformation->GreenMask = DeviceExtension->GreenMask;
    ModeInformation->BlueMask = DeviceExtension->BlueMask;
    ModeInformation->AttributeFlags = VIDEO_MODE_COLOR |
                                     VIDEO_MODE_GRAPHICS |
                                     VIDEO_MODE_LINEAR |
                                     VIDEO_MODE_NO_OFF_SCREEN;
    ModeInformation->VideoMemoryBitmapWidth =
        DeviceExtension->PixelsPerScanLine;
    ModeInformation->VideoMemoryBitmapHeight = DeviceExtension->Height;
}

static BOOLEAN
REPFbQueryMode(
    PREPFb_DEVICE_EXTENSION DeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket)
{
    if (!RequestPacket->OutputBuffer ||
        RequestPacket->OutputBufferLength < sizeof(VIDEO_MODE_INFORMATION))
    {
        RequestPacket->StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
        return TRUE;
    }

    REPFbFillModeInformation(DeviceExtension,
        (PVIDEO_MODE_INFORMATION)RequestPacket->OutputBuffer);
    RequestPacket->StatusBlock->Information = sizeof(VIDEO_MODE_INFORMATION);
    RequestPacket->StatusBlock->Status = NO_ERROR;
    return TRUE;
}

BOOLEAN
NTAPI
REPFbStartIO(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket)
{
    PREPFb_DEVICE_EXTENSION DeviceExtension =
        (PREPFb_DEVICE_EXTENSION)HwDeviceExtension;
    PVIDEO_MEMORY VideoMemory;
    PVIDEO_MEMORY_INFORMATION MemoryInformation;
    ULONG InIoSpace;
    ULONG MappingLength;
    VP_STATUS Status;

    if (!RequestPacket || !RequestPacket->StatusBlock)
        return FALSE;

    RequestPacket->StatusBlock->Status = ERROR_INVALID_FUNCTION;
    RequestPacket->StatusBlock->Information = 0;

    switch (RequestPacket->IoControlCode)
    {
        case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES:
        {
            PVIDEO_NUM_MODES Modes;

            if (!RequestPacket->OutputBuffer ||
                RequestPacket->OutputBufferLength < sizeof(VIDEO_NUM_MODES))
            {
                RequestPacket->StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
                return TRUE;
            }

            Modes = (PVIDEO_NUM_MODES)RequestPacket->OutputBuffer;
            Modes->NumModes = 1;
            Modes->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
            RequestPacket->StatusBlock->Information = sizeof(*Modes);
            RequestPacket->StatusBlock->Status = NO_ERROR;
            return TRUE;
        }

        case IOCTL_VIDEO_QUERY_AVAIL_MODES:
        case IOCTL_VIDEO_QUERY_CURRENT_MODE:
            return REPFbQueryMode(DeviceExtension, RequestPacket);

        case IOCTL_VIDEO_SET_CURRENT_MODE:
        {
            PVIDEO_MODE Mode;

            if (!RequestPacket->InputBuffer ||
                RequestPacket->InputBufferLength < sizeof(VIDEO_MODE))
            {
                RequestPacket->StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
                return TRUE;
            }

            Mode = (PVIDEO_MODE)RequestPacket->InputBuffer;

            /* Fixed firmware mode: accept mode zero without touching hardware. */
            if ((Mode->RequestedMode & 0x3FFFFFFF) != 0)
            {
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }

            RequestPacket->StatusBlock->Status = NO_ERROR;
            return TRUE;
        }

        case IOCTL_VIDEO_MAP_VIDEO_MEMORY:
        {
            if (!RequestPacket->InputBuffer || !RequestPacket->OutputBuffer ||
                (RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY)) ||
                (RequestPacket->OutputBufferLength <
                    sizeof(VIDEO_MEMORY_INFORMATION)))
            {
                RequestPacket->StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
                return TRUE;
            }

            VideoMemory = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
            MemoryInformation =
                (PVIDEO_MEMORY_INFORMATION)RequestPacket->OutputBuffer;

            VideoPortZeroMemory(MemoryInformation, sizeof(*MemoryInformation));
            MemoryInformation->VideoRamBase = VideoMemory->RequestedVirtualAddress;
            MappingLength = DeviceExtension->VideoRamLength;
            InIoSpace = VIDEO_MEMORY_SPACE_MEMORY;

            Status = VideoPortMapMemory(
                HwDeviceExtension,
                DeviceExtension->VideoRamPhysicalAddress,
                &MappingLength,
                &InIoSpace,
                &MemoryInformation->VideoRamBase);

            if (Status != NO_ERROR)
            {
                RequestPacket->StatusBlock->Status = Status;
                return TRUE;
            }

            if (DeviceExtension->FrameBufferOffset > MappingLength ||
                DeviceExtension->FrameBufferLength >
                    (MappingLength - DeviceExtension->FrameBufferOffset))
            {
                VideoPortUnmapMemory(HwDeviceExtension,
                                     MemoryInformation->VideoRamBase,
                                     NULL);
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }

            MemoryInformation->VideoRamLength = MappingLength;
            MemoryInformation->FrameBufferBase =
                (PUCHAR)MemoryInformation->VideoRamBase +
                DeviceExtension->FrameBufferOffset;
            MemoryInformation->FrameBufferLength =
                DeviceExtension->FrameBufferLength;

            RequestPacket->StatusBlock->Information =
                sizeof(VIDEO_MEMORY_INFORMATION);
            RequestPacket->StatusBlock->Status = NO_ERROR;
            return TRUE;
        }

        case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
        {
            if (!RequestPacket->InputBuffer ||
                RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY))
            {
                RequestPacket->StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
                return TRUE;
            }

            VideoMemory = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
            Status = VideoPortUnmapMemory(
                HwDeviceExtension,
                VideoMemory->RequestedVirtualAddress,
                NULL);
            RequestPacket->StatusBlock->Status = Status;
            return TRUE;
        }

        case IOCTL_VIDEO_RESET_DEVICE:
            /* Preserve the firmware-programmed GOP mode. */
            RequestPacket->StatusBlock->Status = NO_ERROR;
            return TRUE;

        default:
            RequestPacket->StatusBlock->Status = ERROR_INVALID_FUNCTION;
            return TRUE;
    }
}
