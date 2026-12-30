/*
 * PROJECT:     Republic of CATV 95 General Framebuffer miniport
 * LICENSE:     GPL-2.0-or-later
 * FILE:        win32ss/drivers/miniport/repfb/repfb.h
 * PURPOSE:     VBE/GOP handoff framebuffer miniport definitions
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef RC95_REPFB_H
#define RC95_REPFB_H

#include <ntddk.h>
/* Use WDK resource and IOCTL definitions, not the user-mode SDK. */
#include <dderror.h>
/* ntddk.h already declares the bus and resource types in miniport.h. */
#define __BROKEN__
#include <miniport.h>
#undef __BROKEN__
#include <video.h>
#include <drivers/bootvid/framebuf.h>
#include <reactos/rc95ldr/bootedid.h>

typedef struct _REPFb_DEVICE_EXTENSION
{
    PHYSICAL_ADDRESS VideoRamPhysicalAddress;
    ULONG VideoRamLength;
    ULONG FrameBufferOffset;
    ULONG FrameBufferLength;

    ULONG Width;
    ULONG Height;
    ULONG PixelsPerScanLine;
    ULONG BitsPerPixel;
    ULONG BytesPerPixel;
    ULONG ScreenStride;

    ULONG RedMask;
    ULONG GreenMask;
    ULONG BlueMask;
    ULONG ReservedMask;
    UCHAR Edid[RC95_EDID_BYTES];

    KMUTEX MappingLock;
    PVOID MappedVideoRam;
    ULONG MappingCount;

    BOOLEAN AdapterFound;
    BOOLEAN Initialized;
} REPFb_DEVICE_EXTENSION, *PREPFb_DEVICE_EXTENSION;

VP_STATUS NTAPI
REPFbFindAdapter(
    PVOID HwDeviceExtension,
    PVOID HwContext,
    PWSTR ArgumentString,
    PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    PUCHAR Again);

BOOLEAN NTAPI
REPFbInitialize(PVOID HwDeviceExtension);

BOOLEAN NTAPI
REPFbStartIO(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket);

VP_STATUS NTAPI
REPFbGetControllerData(
    PVOID HwDeviceExtension,
    PVOID Context,
    VIDEO_DEVICE_DATA_TYPE DeviceDataType,
    PVOID Identifier,
    ULONG IdentifierLength,
    PVOID ConfigurationData,
    ULONG ConfigurationDataLength,
    PVOID ComponentInformation,
    ULONG ComponentInformationLength);

BOOLEAN
REPFbValidateConfiguration(
    PREPFb_DEVICE_EXTENSION DeviceExtension,
    PVOID ConfigurationData,
    ULONG ConfigurationDataLength);

VOID
REPFbFillModeInformation(
    PREPFb_DEVICE_EXTENSION DeviceExtension,
    PVIDEO_MODE_INFORMATION ModeInformation);

#endif /* RC95_REPFB_H */
