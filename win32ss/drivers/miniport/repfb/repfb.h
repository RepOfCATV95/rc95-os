/*
 * PROJECT:     Republic of CATV 95 General Framebuffer miniport
 * LICENSE:     GPL-2.0-or-later
 * FILE:        win32ss/drivers/miniport/repfb/repfb.h
 * PURPOSE:     UEFI GOP handoff framebuffer miniport definitions
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include <ntddk.h>
#include <ndk/cmtypes.h>
#include <winioctl.h>
#include <dderror.h>
#include <miniport.h>
#include <video.h>
#include <drivers/bootvid/framebuf.h>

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
