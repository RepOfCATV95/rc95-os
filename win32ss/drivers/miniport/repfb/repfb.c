/*
 * PROJECT:     Republic of CATV 95 General Framebuffer miniport
 * LICENSE:     GPL-2.0-or-later
 * FILE:        win32ss/drivers/miniport/repfb/repfb.c
 * PURPOSE:     VideoPort miniport consuming the firmware framebuffer handoff
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 *
 * The miniport deliberately does not invoke firmware services. RC95LDR
 * has already discovered the VBE or GOP framebuffer and published its physical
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

/*
 * Configuration Data in the hardware registry is a full resource descriptor,
 * whereas VideoPortGetDeviceData supplies just the partial list. The registry
 * remains available after the kernel releases its loader configuration tree.
 */
static NTSTATUS
NTAPI
REPFbQueryRegistryController(
    PVOID Context,
    PUNICODE_STRING PathName,
    INTERFACE_TYPE BusType,
    ULONG BusNumber,
    PKEY_VALUE_FULL_INFORMATION *BusInformation,
    CONFIGURATION_TYPE ControllerType,
    ULONG ControllerNumber,
    PKEY_VALUE_FULL_INFORMATION *ControllerInformation,
    CONFIGURATION_TYPE PeripheralType,
    ULONG PeripheralNumber,
    PKEY_VALUE_FULL_INFORMATION *PeripheralInformation)
{
    PREPFb_DEVICE_EXTENSION Extension = Context;
    PKEY_VALUE_FULL_INFORMATION Value;
    PCM_FULL_RESOURCE_DESCRIPTOR Resource;
    ULONG Header = FIELD_OFFSET(CM_FULL_RESOURCE_DESCRIPTOR, PartialResourceList);

    UNREFERENCED_PARAMETER(PathName);
    UNREFERENCED_PARAMETER(BusNumber);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ControllerNumber);
    UNREFERENCED_PARAMETER(PeripheralType);
    UNREFERENCED_PARAMETER(PeripheralNumber);
    UNREFERENCED_PARAMETER(PeripheralInformation);

    if (Extension->AdapterFound || BusType != Internal ||
        ControllerType != DisplayController || !ControllerInformation)
        return STATUS_SUCCESS;

    Value = ControllerInformation[IoQueryDeviceConfigurationData];
    if (!Value || Value->Type != REG_FULL_RESOURCE_DESCRIPTOR ||
        Value->DataOffset < FIELD_OFFSET(KEY_VALUE_FULL_INFORMATION, Name) ||
        Value->DataLength < Header ||
        Value->DataOffset > MAXULONG - Value->DataLength)
        return STATUS_SUCCESS;

    Resource = (PCM_FULL_RESOURCE_DESCRIPTOR)((PUCHAR)Value + Value->DataOffset);
    if (Resource->InterfaceType == Internal &&
        REPFbValidateConfiguration(Extension,
                                   &Resource->PartialResourceList,
                                   Value->DataLength - Header))
        Extension->AdapterFound = TRUE;

    /* Continue past unrelated or malformed display controllers. */
    return STATUS_SUCCESS;
}

/* The firmware exposes one boot display. Enumerate its monitor without
 * issuing any video BIOS or GOP calls after ExitBootServices. */
static VP_STATUS NTAPI
REPFbGetVideoChildDescriptor(PVOID HwDeviceExtension,
    PVIDEO_CHILD_ENUM_INFO Info, PVIDEO_CHILD_TYPE ChildType,
    PUCHAR Descriptor, PULONG UId, PULONG Unused)
{
    PREPFb_DEVICE_EXTENSION Extension = HwDeviceExtension;
    UNREFERENCED_PARAMETER(Unused);
    if (!Extension || !Extension->AdapterFound || !Info ||
        Info->Size < sizeof(*Info) || Info->ChildIndex != 1 ||
        !Rc95EdidValid(Extension->Edid))
        return VIDEO_ENUM_NO_MORE_DEVICES;
    if (!Descriptor || !ChildType || !UId || Info->ChildDescriptorSize < RC95_EDID_BYTES)
        return VIDEO_ENUM_INVALID_DEVICE;
    VideoPortZeroMemory(Descriptor, Info->ChildDescriptorSize);
    VideoPortMoveMemory(Descriptor, Extension->Edid, RC95_EDID_BYTES);
    *ChildType = Monitor;
    *UId = 1;
    return VIDEO_ENUM_MORE_DEVICES;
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
    InitData.HwGetVideoChildDescriptor = REPFbGetVideoChildDescriptor;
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
     * RC95LDR publishes the VBE/GOP display controller below its internal
     * adapter node. Use the ARC tree while it exists, then the persistent
     * hardware-description registry snapshot for later driver starts.
     */
    Status = VideoPortGetDeviceData(HwDeviceExtension,
                                    VpControllerData,
                                    REPFbGetControllerData,
                                    DeviceExtension);
    if (Status != NO_ERROR || !DeviceExtension->AdapterFound)
    {
        INTERFACE_TYPE BusType = Internal;
        CONFIGURATION_TYPE ControllerType = DisplayController;
        ULONG BusNumber = ConfigInfo->SystemIoBusNumber;

        IoQueryDeviceDescription(&BusType, &BusNumber, &ControllerType,
                                 NULL, NULL, NULL,
                                 REPFbQueryRegistryController, DeviceExtension);
        if (!DeviceExtension->AdapterFound)
            return ERROR_DEV_NOT_EXIST;
    }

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

/* A fixed GOP/VBE aperture cannot be reprogrammed after firmware exit.
 * Check the saved geometry before accepting a mode reassertion or mapping. */
static BOOLEAN
REPFbModeUsable(PREPFb_DEVICE_EXTENSION Device)
{
    return Device && Device->AdapterFound && Device->VideoRamLength &&
           Device->FrameBufferLength && Device->ScreenStride &&
           Device->Width && Device->Height && Device->BytesPerPixel &&
           Device->PixelsPerScanLine >= Device->Width &&
           Device->PixelsPerScanLine <= Device->ScreenStride / Device->BytesPerPixel &&
           Device->Height <= Device->FrameBufferLength / Device->ScreenStride &&
           Device->FrameBufferOffset <= Device->VideoRamLength &&
           Device->FrameBufferLength <= Device->VideoRamLength - Device->FrameBufferOffset;
}

BOOLEAN
NTAPI
REPFbInitialize(PVOID HwDeviceExtension)
{
    PREPFb_DEVICE_EXTENSION DeviceExtension =
        (PREPFb_DEVICE_EXTENSION)HwDeviceExtension;

    if (!REPFbModeUsable(DeviceExtension))
    {
        return FALSE;
    }

    /* Reopening the adapter must not reset a live mapping lock. */
    if (!DeviceExtension->Initialized)
    {
        KeInitializeMutex(&DeviceExtension->MappingLock, 0);
        DeviceExtension->Initialized = TRUE;
    }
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

    if (!DeviceExtension || !DeviceExtension->Initialized ||
        !REPFbModeUsable(DeviceExtension))
    {
        RequestPacket->StatusBlock->Status = ERROR_DEV_NOT_EXIST;
        return TRUE;
    }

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

            /* framebuf uses kernel mappings. VideoPort interprets a non-NULL
             * address as a process handle, not as a requested virtual address.
             * Check it before clearing the potentially aliased IOCTL buffer. */
            if (VideoMemory->RequestedVirtualAddress != NULL)
            {
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }

            if (KeGetCurrentIrql() > APC_LEVEL)
            {
                RequestPacket->StatusBlock->Status = ERROR_INVALID_FUNCTION;
                return TRUE;
            }
            KeWaitForSingleObject(&DeviceExtension->MappingLock, Executive,
                                  KernelMode, FALSE, NULL);
            if (DeviceExtension->MappingCount == MAXULONG)
            {
                KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
                RequestPacket->StatusBlock->Status = ERROR_BUSY;
                return TRUE;
            }
            VideoPortZeroMemory(MemoryInformation, sizeof(*MemoryInformation));
            if (DeviceExtension->FrameBufferOffset > MAXULONG - DeviceExtension->FrameBufferLength ||
                DeviceExtension->FrameBufferOffset + DeviceExtension->FrameBufferLength >
                    DeviceExtension->VideoRamLength)
            {
                KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }
            MappingLength = DeviceExtension->FrameBufferOffset +
                            DeviceExtension->FrameBufferLength;
            InIoSpace = VIDEO_MEMORY_SPACE_MEMORY;

            Status = VideoPortMapMemory(
                HwDeviceExtension,
                DeviceExtension->VideoRamPhysicalAddress,
                &MappingLength,
                &InIoSpace,
                &MemoryInformation->VideoRamBase);

            if (Status != NO_ERROR)
            {
                KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
                VideoPortZeroMemory(MemoryInformation, sizeof(*MemoryInformation));
                RequestPacket->StatusBlock->Status = Status;
                return TRUE;
            }

            if (!MemoryInformation->VideoRamBase ||
                InIoSpace != VIDEO_MEMORY_SPACE_MEMORY ||
                (ULONG_PTR)MemoryInformation->VideoRamBase >
                    (ULONG_PTR)-1 - (MappingLength ? MappingLength - 1 : 0) ||
                (DeviceExtension->MappedVideoRam &&
                 DeviceExtension->MappedVideoRam != MemoryInformation->VideoRamBase) ||
                DeviceExtension->FrameBufferOffset > MappingLength ||
                DeviceExtension->FrameBufferLength >
                    (MappingLength - DeviceExtension->FrameBufferOffset))
            {
                if (MemoryInformation->VideoRamBase)
                    VideoPortUnmapMemory(HwDeviceExtension,
                                         MemoryInformation->VideoRamBase, NULL);
                KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
                VideoPortZeroMemory(MemoryInformation, sizeof(*MemoryInformation));
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }

            DeviceExtension->MappedVideoRam = MemoryInformation->VideoRamBase;
            ++DeviceExtension->MappingCount;
            MemoryInformation->VideoRamLength = DeviceExtension->FrameBufferOffset +
                                                DeviceExtension->FrameBufferLength;
            MemoryInformation->FrameBufferBase =
                (PUCHAR)MemoryInformation->VideoRamBase +
                DeviceExtension->FrameBufferOffset;
            MemoryInformation->FrameBufferLength =
                DeviceExtension->FrameBufferLength;

            KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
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
            if (KeGetCurrentIrql() > APC_LEVEL)
            {
                RequestPacket->StatusBlock->Status = ERROR_INVALID_FUNCTION;
                return TRUE;
            }
            KeWaitForSingleObject(&DeviceExtension->MappingLock, Executive,
                                  KernelMode, FALSE, NULL);
            if (!VideoMemory->RequestedVirtualAddress ||
                !DeviceExtension->MappingCount ||
                VideoMemory->RequestedVirtualAddress != DeviceExtension->MappedVideoRam)
            {
                KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
                RequestPacket->StatusBlock->Status = ERROR_INVALID_PARAMETER;
                return TRUE;
            }
            Status = VideoPortUnmapMemory(
                HwDeviceExtension,
                VideoMemory->RequestedVirtualAddress,
                NULL);
            if (Status == NO_ERROR && --DeviceExtension->MappingCount == 0)
                DeviceExtension->MappedVideoRam = NULL;
            KeReleaseMutex(&DeviceExtension->MappingLock, FALSE);
            RequestPacket->StatusBlock->Status = Status;
            return TRUE;
        }

        case IOCTL_VIDEO_RESET_DEVICE:
            /* Preserve the firmware-programmed VBE/GOP mode. */
            RequestPacket->StatusBlock->Status = NO_ERROR;
            return TRUE;

        default:
            RequestPacket->StatusBlock->Status = ERROR_INVALID_FUNCTION;
            return TRUE;
    }
}
