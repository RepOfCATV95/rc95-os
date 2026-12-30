/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise boot framebuffer rendering and mapping lifetime
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

#include "ntoskrnl.h"
#include "../include/bgfx_framebuffer.h"
#include "../include/bgfx_bitmap.h"
#include "../include/bgfx_font.h"
#include <assert.h>
#include <stdio.h>

static ULONG AlignedFakeMapping[0x6000 / sizeof(ULONG)];
#define FakeMapping ((PUCHAR)AlignedFakeMapping)
static BOOLEAN FakeRgb565;
BOOLEAN InbvBootDriverInstalled = FALSE;
static ULONG FakeMapCalls, FakeUnmapCalls, FakeMappedSize;
static PHYSICAL_ADDRESS FakeMappedAddress;
static PVOID FakeUnmappedBase;

NTSTATUS
FindBootDisplay(
    PPHYSICAL_ADDRESS VideoRamAddress,
    PULONG VideoRamSize,
    PCM_FRAMEBUF_DEVICE_DATA VideoConfigData,
    PCM_MONITOR_DEVICE_DATA MonitorConfigData,
    PINTERFACE_TYPE Interface,
    PULONG BusNumber, PUCHAR Edid)
{
    (void)MonitorConfigData;
    if (Edid) {
        memset(Edid,0,RC95_EDID_BYTES);
        memset(Edid+1,0xff,6);
        Edid[18]=1; Edid[127]=5;
    }
    VideoRamAddress->QuadPart=FakeRgb565 ? 0x1002 : 0x1004;
    *VideoRamSize=0x4000;
    memset(VideoConfigData,0,sizeof(*VideoConfigData));
    VideoConfigData->FrameBufferOffset=16;
    VideoConfigData->ScreenWidth=2;
    VideoConfigData->ScreenHeight=2;
    VideoConfigData->PixelsPerScanLine=2;
    VideoConfigData->BitsPerPixel=32;
    VideoConfigData->PixelMasks.RedMask=0x00FF0000u;
    VideoConfigData->PixelMasks.GreenMask=0x0000FF00u;
    VideoConfigData->PixelMasks.BlueMask=0x000000FFu;
    VideoConfigData->PixelMasks.ReservedMask=0xFF000000u;
    if (FakeRgb565)
    {
        VideoConfigData->BitsPerPixel=16;
        VideoConfigData->PixelMasks.RedMask=0xF800;
        VideoConfigData->PixelMasks.GreenMask=0x07E0;
        VideoConfigData->PixelMasks.BlueMask=0x001F;
        VideoConfigData->PixelMasks.ReservedMask=0;
    }
    if (Interface) *Interface=0;
    if (BusNumber) *BusNumber=0;
    return STATUS_SUCCESS;
}
BOOLEAN
BootTranslateBusAddress(
    INTERFACE_TYPE InterfaceType,
    ULONG BusNumber,
    PHYSICAL_ADDRESS BusAddress,
    PULONG AddressSpace,
    PPHYSICAL_ADDRESS TranslatedAddress)
{
    (void)InterfaceType; (void)BusNumber;
    *AddressSpace=0;
    *TranslatedAddress=BusAddress;
    return TRUE;
}
PVOID
MmMapIoSpace(PHYSICAL_ADDRESS Address,SIZE_T NumberOfBytes,int CacheType)
{
    (void)CacheType;
    ++FakeMapCalls;
    FakeMappedAddress=Address;
    FakeMappedSize=(ULONG)NumberOfBytes;
    return FakeMapping;
}
VOID
MmUnmapIoSpace(PVOID BaseAddress,SIZE_T NumberOfBytes)
{
    ++FakeUnmapCalls;
    FakeUnmappedBase=BaseAddress;
    assert(NumberOfBytes==FakeMappedSize);
}
static void TestSurfaceDrawingAndBounds(void)
{
    CM_FRAMEBUF_DEVICE_DATA config;
    BGFX_FRAMEBUFFER fb;
    BGFX_BITMAP bitmap;
    ULONG pixels[12];
    ULONG source[2]={0x00112233u,0x00445566u};
    memset(&config,0,sizeof(config));
    config.ScreenWidth=4; config.ScreenHeight=3;
    config.PixelsPerScanLine=4; config.BitsPerPixel=32;
    config.PixelMasks.RedMask=0x00FF0000u;
    config.PixelMasks.GreenMask=0x0000FF00u;
    config.PixelMasks.BlueMask=0x000000FFu;
    config.PixelMasks.ReservedMask=0xFF000000u;
    assert(BgfxValidateFramebuffer(&config,sizeof(pixels),&fb)==STATUS_SUCCESS);
    memset(pixels,0,sizeof(pixels));
    assert(BgfxSetFramebuffer(pixels,&fb)==STATUS_SUCCESS);
    assert(BgfxGetFramebufferWidth()==4 && BgfxGetFramebufferHeight()==3);
    assert(BgfxFillRectangle(1,1,2,1,0x112233u));
    assert(pixels[5]==0xFF112233u && pixels[6]==0xFF112233u);
    assert(!BgfxFillRectangle(3,2,2,1,0xFFFFFFu));
    assert(!BgfxFillRectangle(0,0,0,1,0xFFFFFFu));

    bitmap.Width=2; bitmap.Height=1; bitmap.Pixels=source;
    assert(BgfxDrawBitmapCentered(&bitmap)==STATUS_SUCCESS);
    assert(pixels[5]==0xFF112233u && pixels[6]==0xFF445566u);
    assert(BgfxDrawBitmapAt(&bitmap,0,0)==STATUS_SUCCESS);
    assert(pixels[0]==0xFF112233u && pixels[1]==0xFF445566u);
    assert(BgfxBlitBitmap(0,2,2,1,source));
    assert(pixels[8]==0xFF112233u && pixels[9]==0xFF445566u);
    assert(!BgfxBlitBitmap(3,2,2,1,source));
    assert(!BgfxBlitBitmap(0,0,2,1,NULL));

    BgfxClearAndResetFramebuffer();
    for (unsigned i=0;i<12;i++) assert(pixels[i]==0xFF000000u);
    assert(BgfxGetFramebufferWidth()==0 && BgfxGetFramebufferHeight()==0);
    { UCHAR edid[RC95_EDID_BYTES]; assert(!BgfxGetEdid(edid)); }
    BgfxClearAndResetFramebuffer();
}
static void TestMappedFramebufferOwnership(void)
{
    FakeMapCalls=FakeUnmapCalls=FakeMappedSize=0;
    FakeMappedAddress.QuadPart=0;
    FakeUnmappedBase=NULL;
    memset(FakeMapping,0,sizeof(AlignedFakeMapping));
    assert(BgfxInitializeFramebuffer()==STATUS_SUCCESS);
    { UCHAR edid[RC95_EDID_BYTES]; assert(BgfxGetEdid(edid)); assert(Rc95EdidValid(edid)); }
    assert(FakeMapCalls==1 && FakeUnmapCalls==0);
    assert(FakeMappedAddress.QuadPart==0x1000);
    assert(FakeMappedSize==0x1000);
    assert(BgfxGetFramebufferWidth()==2 && BgfxGetFramebufferHeight()==2);
    assert(BgfxFillRectangle(0,0,1,1,0xABCDEFu));
    {
        ULONG pixel;
        memcpy(&pixel,FakeMapping+4+16,sizeof(pixel));
        assert(pixel==0xFFABCDEFu);
    }

    {
        BGFX_FRAMEBUFFER invalid;
        memset(&invalid,0,sizeof(invalid));
        assert(BgfxSetFramebuffer(FakeMapping,&invalid)==STATUS_INVALID_PARAMETER);
    }
    /* Invalid replacement tears down the old mapping; a second reset is safe. */
    assert(FakeUnmapCalls==1 && FakeUnmappedBase==FakeMapping);
    assert(BgfxGetFramebufferWidth()==0 && BgfxGetFramebufferHeight()==0);
    BgfxResetFramebuffer();
    assert(FakeUnmapCalls==1);

    /* A final clear must occur while the physical mapping is still owned. */
    assert(BgfxInitializeFramebuffer()==STATUS_SUCCESS);
    memset(FakeMapping,0x55,sizeof(AlignedFakeMapping));
    BgfxClearAndResetFramebuffer();
    for (unsigned i=0;i<4;i++) {
        ULONG pixel;
        memcpy(&pixel,FakeMapping+20+i*4,sizeof(pixel));
        assert(pixel==0xFF000000u);
    }
    assert(FakeMapping[19]==0x55 && FakeMapping[36]==0x55);
    assert(FakeUnmapCalls==2);
    BgfxClearAndResetFramebuffer();
    assert(FakeUnmapCalls==2);
}
static void TestValidReplacementReleasesMapping(void)
{
    CM_FRAMEBUF_DEVICE_DATA config;
    BGFX_FRAMEBUFFER fb;
    ULONG pixels[4];
    memset(&config,0,sizeof(config));
    config.ScreenWidth=2; config.ScreenHeight=2;
    config.PixelsPerScanLine=2; config.BitsPerPixel=32;
    config.PixelMasks.RedMask=0xFF0000;
    config.PixelMasks.GreenMask=0xFF00;
    config.PixelMasks.BlueMask=0xFF;
    FakeMapCalls=FakeUnmapCalls=0;
    assert(BgfxInitializeFramebuffer()==STATUS_SUCCESS);
    assert(BgfxValidateFramebuffer(&config,sizeof(pixels),&fb)==STATUS_SUCCESS);
    assert(BgfxSetFramebuffer(pixels,&fb)==STATUS_SUCCESS);
    assert(FakeUnmapCalls==1);
    assert(BgfxFillRectangle(0,0,1,1,0x123456));
    assert(pixels[0]==0x123456);
    BgfxResetFramebuffer();
    assert(FakeUnmapCalls==1);
}

static void TestRgb565Surface(void)
{
    CM_FRAMEBUF_DEVICE_DATA config;
    BGFX_FRAMEBUFFER fb;
    USHORT pixels[12];
    ULONG source[3]={0xFF0000u,0x00FF00u,0x0000FFu};
    memset(&config,0,sizeof(config));
    config.ScreenWidth=3; config.ScreenHeight=2;
    config.PixelsPerScanLine=5; config.BitsPerPixel=16;
    config.FrameBufferOffset=2;
    config.PixelMasks.RedMask=0xF800;
    config.PixelMasks.GreenMask=0x07E0;
    config.PixelMasks.BlueMask=0x001F;
    memset(pixels,0xA5,sizeof(pixels));
    assert(BgfxValidateFramebuffer(&config,sizeof(pixels),&fb)==STATUS_SUCCESS);
    assert(BgfxSetFramebuffer(pixels,&fb)==STATUS_SUCCESS);
    assert(BgfxBlitBitmap(0,0,3,1,source));
    assert(pixels[1]==0xF800 && pixels[2]==0x07E0 && pixels[3]==0x001F);
    assert(BgfxFillRectangle(0,1,3,1,0xABCDEF));
    assert(pixels[6]==0xAE7D && pixels[7]==0xAE7D && pixels[8]==0xAE7D);
    assert(pixels[0]==0xA5A5 && pixels[4]==0xA5A5 && pixels[5]==0xA5A5 &&
           pixels[9]==0xA5A5 && pixels[10]==0xA5A5 && pixels[11]==0xA5A5);
    assert(!BgfxBlitBitmap(1,1,3,1,source));
    fb.Pitch++;
    assert(BgfxSetFramebuffer(pixels,&fb)==STATUS_INVALID_PARAMETER);
    assert(BgfxGetFramebufferWidth()==0);

    FakeRgb565=TRUE;
    assert(BgfxInitializeFramebuffer()==STATUS_SUCCESS);
    assert(BgfxFillRectangle(0,0,1,1,0xFFFFFF));
    assert(FakeMapping[18]==0xFF && FakeMapping[19]==0xFF);
    BgfxResetFramebuffer();
    FakeRgb565=FALSE;
}

static void TestRgb565Text(void)
{
    CM_FRAMEBUF_DEVICE_DATA config;
    BGFX_FRAMEBUFFER fb;
    USHORT pixels[40*16];
    memset(&config,0,sizeof(config));
    config.ScreenWidth=40; config.ScreenHeight=16;
    config.PixelsPerScanLine=40; config.BitsPerPixel=16;
    config.PixelMasks.RedMask=0xF800;
    config.PixelMasks.GreenMask=0x07E0;
    config.PixelMasks.BlueMask=0x001F;
    memset(pixels,0xA5,sizeof(pixels));
    assert(BgfxValidateFramebuffer(&config,sizeof(pixels),&fb)==STATUS_SUCCESS);
    assert(BgfxSetFramebuffer(pixels,&fb)==STATUS_SUCCESS);
    assert(BgfxDrawText(0,0,"A\tA\nA",0xFFFFFF,0,1)==STATUS_SUCCESS);
    assert(pixels[0]==0 && pixels[1]==0xFFFF);
    assert(pixels[6]==0xA5A5 && pixels[30]==0 && pixels[31]==0xFFFF);
    assert(pixels[9*40+1]==0xFFFF);
    BgfxResetFramebuffer();
}

int main(void)
{
    TestSurfaceDrawingAndBounds();
    TestMappedFramebufferOwnership();
    TestValidReplacementReleasesMapping();
    TestRgb565Surface();
    TestRgb565Text();
    puts("BGFX rendering and framebuffer ownership tests passed");
    return 0;
}
