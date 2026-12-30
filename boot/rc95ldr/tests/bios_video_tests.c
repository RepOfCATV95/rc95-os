/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise BIOS VBE mode and active framebuffer queries
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

#include "rc95ldrbios.h"
#include "rc95ldrwinload.h"
#include "rc95ldrpolicy.h"
#include <assert.h>
#include <string.h>

typedef struct _VBE_TEST_CONTEXT {
    uint8_t Scratch[512];
    uint8_t ModeList[256];
    uint32_t LastMappedAddress;
    uint16_t CurrentMode, CurrentPitch;
    uint16_t ModeAttributes;
    uint16_t LastModeQuery;
    uint32_t PhysicalBase;
    uint32_t GetModeCalls, GetPitchCalls, SetModeCalls;
    int Rgb565, FailModeQuery, AllowSetMode, EdidAvailable, EdidCorrupt;
    unsigned TextModeCalls;
} VBE_TEST_CONTEXT;

static RC95LDR_STATUS
VbeTestMap(void *Context, uint32_t PhysicalAddress, size_t Length,
           void **Mapping)
{
    VBE_TEST_CONTEXT *Test = (VBE_TEST_CONTEXT *)Context;
    if (!Mapping) return Rc95LdrInvalidParameter;
    *Mapping = NULL;
    if (PhysicalAddress == 0x9000u && Length <= sizeof(Test->Scratch)) {
        *Mapping = Test->Scratch;
        return Rc95LdrSuccess;
    }
    if (PhysicalAddress == 0x90020u && Length <= sizeof(Test->ModeList)) {
        Test->LastMappedAddress = PhysicalAddress;
        *Mapping = Test->ModeList;
        return Rc95LdrSuccess;
    }
    return Rc95LdrNotFound;
}

static void
VbeTestUnmap(void *Context, void *Mapping, size_t Length)
{
    (void)Context;
    (void)Mapping;
    (void)Length;
}

static RC95LDR_STATUS
VbeTestInterrupt(void *Context, uint8_t Interrupt,
                 RC95LDR_BIOS_REGISTERS *Registers)
{
    VBE_TEST_CONTEXT *Test = (VBE_TEST_CONTEXT *)Context;
    uint8_t *Info = Test->Scratch;
    if (Interrupt != 0x10u) return Rc95LdrUnsupported;
    if ((uint16_t)Registers->Eax == 0x4F00u) {
        memcpy(Info, "VESA", 4);
        Info[4] = 0;
        Info[5] = 2;
        /* Deliberately use an unnormalised far pointer whose segment base
           and offset overlap: 9001:0010 linearises to 0x90020, not 0x90010. */
        Info[14] = 0x10;
        Info[15] = 0x00;
        Info[16] = 0x01;
        Info[17] = 0x90;
        Test->ModeList[0] = 0x18;
        Test->ModeList[1] = 0x01;
        Test->ModeList[2] = 0xFF;
        Test->ModeList[3] = 0xFF;
        Registers->Eax = 0x004F;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x4F15u) {
        if (!Test->EdidAvailable) return Rc95LdrUnsupported;
        if (Registers->Ebx == 0) Registers->Ebx = 2;
        else {
            assert(Registers->Ebx == 1 && Registers->Ecx == 0 && Registers->Edx == 0);
            assert(Registers->Es == 0x900 && Registers->Edi == 0);
            memset(Info,0,RC95_EDID_BYTES);
            memset(Info+1,0xff,6);
            Info[18]=1; Info[127]=Test->EdidCorrupt ? 4 : 5;
        }
        Registers->Eax = 0x004f;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x4F03u) {
        ++Test->GetModeCalls;
        Registers->Eax = 0x004F;
        Registers->Ebx = Test->CurrentMode;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x4F06u) {
        ++Test->GetPitchCalls;
        assert(Registers->Ebx == 1u);
        if (!Test->CurrentPitch) return Rc95LdrUnsupported;
        Registers->Eax = 0x004F;
        Registers->Ebx = Test->CurrentPitch;
        Registers->Ecx = Test->CurrentPitch / (Test->Rgb565 ? 2 : 4);
        Registers->Edx = 600;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x4F02u) {
        ++Test->SetModeCalls;
        if (!Test->AllowSetMode) return Rc95LdrUnsupported;
        Test->CurrentMode = (uint16_t)Registers->Ebx;
        Test->CurrentPitch = 0;
        Registers->Eax = 0x004F;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x0003u) {
        ++Test->TextModeCalls;
        Test->CurrentMode = 3u;
        return Rc95LdrSuccess;
    }
    if ((uint16_t)Registers->Eax == 0x1112u) return Rc95LdrSuccess;
    if ((uint16_t)Registers->Eax == 0x4F01u) {
        Test->LastModeQuery = (uint16_t)Registers->Ecx;
        if (Test->FailModeQuery) return Rc95LdrIoError;
        memset(Info, 0, 256);
        Info[0] = (uint8_t)Test->ModeAttributes; Info[1] = (uint8_t)(Test->ModeAttributes >> 8);
        Info[16] = 0x00; Info[17] = 0x0A; /* 2560-byte pitch */
        Info[18] = 0x80; Info[19] = 0x02; /* 640 pixels */
        Info[20] = 0x90; Info[21] = 0x01; /* 400 lines */
        Info[24] = 1; /* direct-color plane */
        Info[25] = 32;
        Info[27] = 6;
        Info[31] = 8; Info[32] = 16;
        Info[33] = 8; Info[34] = 8;
        Info[35] = 8; Info[36] = 0;
        Info[37] = 8; Info[38] = 24;
        if (Test->Rgb565) {
            Info[25] = 16;
            Info[31] = 5; Info[32] = 11;
            Info[33] = 6; Info[34] = 5;
            Info[35] = 5; Info[36] = 0;
            Info[37] = Info[38] = 0;
            Info[16] = 0; Info[17] = 5;
        }
        memcpy(Info + 40, &Test->PhysicalBase, sizeof(Test->PhysicalBase));
        Registers->Eax = 0x004F;
        return Rc95LdrSuccess;
    }
    return Rc95LdrUnsupported;
}


/* The real boot-manager/Winload policy must initialize a headless graphics
 * adapter without bootres.dll, reuse its active mode, and not touch it when
 * the selected BCD policy disables presentation. */
typedef struct _DISPLAY_TEST {
    unsigned Queries, Activations, TextRequests, Active;
} DISPLAY_TEST;
static uint32_t DisplayPixels[656u * 400u];
static RC95LDR_STATUS DisplayQuery(void *Context, RC95LDR_BGFX_FRAMEBUFFER *View)
{
    DISPLAY_TEST *Test = Context;
    ++Test->Queries;
    if (!Test->Active) return Rc95LdrNotFound;
    memset(View,0,sizeof(*View));
    View->StructureSize=sizeof(*View);
    View->Version=RC95LDR_BGFX_VERSION;
    View->Base=DisplayPixels;
    View->Size=sizeof(DisplayPixels);
    View->Width=640; View->Height=400; View->PixelsPerScanLine=656;
    View->PixelFormat=RC95LDR_BGFX_PIXEL_BGRX8888;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS DisplayPrepare(void *Context,uint32_t Disabled)
{
    DISPLAY_TEST *Test=Context;
    if (Disabled) { ++Test->TextRequests; Test->Active=0; }
    else { ++Test->Activations; Test->Active=1; }
    return Rc95LdrSuccess;
}
static void TestBootDisplay(void)
{
    DISPLAY_TEST Test={0};
    RC95LDR_WINLOAD_PLATFORM Platform={0};
    RC95LDR_WINLOAD_REQUEST Request={0};
    RC95LDR_BGFX_FRAMEBUFFER View;
    RC95LDR_WINDOWS_INSTALLATION Installation={0};
    unsigned Queries;
    Platform.StructureSize=sizeof(Platform);
    Platform.AcquireBootFramebuffer=DisplayQuery;
    Platform.PrepareBootDisplay=DisplayPrepare;
    Platform.BootFramebufferContext=&Test;
    Request.StructureSize=sizeof(Request);
    Request.OsFamily=Rc95LdrOsRc95;
    memset(DisplayPixels,0xCC,sizeof(DisplayPixels));
    Rc95LdrShowBootManagerProgress(&Platform,NULL,"Loading boot image...",10);
    assert(Test.Activations==1 && Test.Queries==2 && Test.Active);
    assert(DisplayPixels[0]==0 && DisplayPixels[640]==0xCCCCCCCCu);
    assert(DisplayPixels[200u*656u+82u+2u*656u]!=0);
    assert(Rc95LdrWinloadPrepareFramebuffer(&Platform,&Request,&View)==Rc95LdrSuccess);
    assert(Test.Activations==1 && View.Base==DisplayPixels);
    assert(Rc95LdrBgfxShowProgress(&View,"WINLOAD","Loading kernel image...",5)==Rc95LdrSuccess);
    Queries=Test.Queries;
    strcpy(Installation.KernelSwitches,"NOGUIBOOT");
    assert(Rc95LdrApplyInstallationGraphicsPolicy(&Installation,&Request)==Rc95LdrSuccess);
    assert(Request.BootPresentationDisabled==1u);
    assert(Rc95LdrWinloadPrepareFramebuffer(&Platform,&Request,&View)==Rc95LdrUnsupported);
    assert(!View.Base && Test.Activations==1 && Test.Queries==Queries);
    /* Quietboot hides artwork, but not the live framebuffer descriptor. */
    assert(Rc95LdrWinloadAcquireFramebuffer(&Platform,&Request,&View)==Rc95LdrSuccess);
    Queries=Test.Queries;
    Installation.KernelSwitches[0]=0;
    Installation.SosBoot=1;
    assert(Rc95LdrApplyInstallationGraphicsPolicy(&Installation,&Request)==Rc95LdrSuccess);
    assert(!Rc95LdrWinloadBootPresentationEnabled(&Request));
    Installation.SosBoot=0;
    Installation.GraphicsModeDisabled=1;
    assert(Rc95LdrApplyInstallationGraphicsPolicy(&Installation,&Request)==Rc95LdrSuccess);
    assert(Rc95LdrWinloadPrepareFramebuffer(&Platform,&Request,&View)==Rc95LdrUnsupported);
    assert(!View.Base && Test.TextRequests==1 && Test.Queries==Queries && !Test.Active);
    Installation.GraphicsModeDisabled=0;
    assert(Rc95LdrApplyInstallationGraphicsPolicy(&Installation,&Request)==Rc95LdrSuccess);
    assert(Rc95LdrWinloadPrepareFramebuffer(&Platform,&Request,&View)==Rc95LdrSuccess);
    assert(Test.Activations==2 && View.Base==DisplayPixels);
}

int main(void)
{
    RC95LDR_BIOS_VIDEO Video;
    RC95LDR_BGFX_FRAMEBUFFER View;
    uint8_t Pixels[4u * 4u * 4u];
    void *Mapping = (void *)(uintptr_t)1u;

    memset(&Video, 0, sizeof(Video));
    memset(&View, 0, sizeof(View));
    memset(Pixels, 0, sizeof(Pixels));

    /* A valid active BIOS framebuffer can be acquired and identity-mapped. */
    Video.Framebuffer.StructureSize = sizeof(Video.Framebuffer);
    Video.Framebuffer.Version = RC95LDR_BGFX_VERSION;
    Video.Framebuffer.Base = Pixels;
    Video.Framebuffer.Size = sizeof(Pixels);
    Video.Framebuffer.Width = 4u;
    Video.Framebuffer.Height = 4u;
    Video.Framebuffer.PixelsPerScanLine = 4u;
    Video.Framebuffer.PixelFormat = RC95LDR_BGFX_PIXEL_RGBX8888;

    assert(Rc95LdrBiosAcquireFramebuffer(&Video, &View) == Rc95LdrSuccess);
    assert(View.Base == Pixels);
    assert(Rc95LdrBiosMapFirmwareFramebuffer(&Video,
        (uint64_t)(uintptr_t)Pixels, sizeof(Pixels), &Mapping) == Rc95LdrSuccess);
    assert(Mapping == Pixels);

    /* Corrupt a live descriptor: neither API may expose it, and the stale
       descriptor must be invalidated so later calls cannot reuse it. */
    Video.Framebuffer.Size = 1u;
    assert(Rc95LdrBiosAcquireFramebuffer(&Video, &View) == Rc95LdrOutOfBounds);
    assert(Video.Framebuffer.Base == NULL);
    Mapping = (void *)(uintptr_t)1u;
    assert(Rc95LdrBiosMapFirmwareFramebuffer(&Video,
        (uint64_t)(uintptr_t)Pixels, sizeof(Pixels), &Mapping) == Rc95LdrNotFound);
    assert(Mapping == NULL);

    /* Mapping clears its output before reporting a mismatched active range. */
    Video.Framebuffer.StructureSize = sizeof(Video.Framebuffer);
    Video.Framebuffer.Version = RC95LDR_BGFX_VERSION;
    Video.Framebuffer.Base = Pixels;
    Video.Framebuffer.Size = sizeof(Pixels);
    Video.Framebuffer.Width = 4u;
    Video.Framebuffer.Height = 4u;
    Video.Framebuffer.PixelsPerScanLine = 4u;
    Video.Framebuffer.PixelFormat = RC95LDR_BGFX_PIXEL_RGBX8888;
    Mapping = (void *)(uintptr_t)1u;
    assert(Rc95LdrBiosMapFirmwareFramebuffer(&Video,
        (uint64_t)(uintptr_t)Pixels, sizeof(Pixels) - 1u, &Mapping)
        == Rc95LdrNotFound);
    assert(Mapping == NULL);

    /* VBE mode-list pointers are real-mode segment:offset addresses. Exercise
       a non-normalised pointer where addition differs from bitwise OR. */
    {
        VBE_TEST_CONTEXT Firmware;
        RC95LDR_BIOS_SERVICES Services;
        RC95LDR_BIOS_VIDEO BiosVideo;
        RC95LDR_FIRMWARE_VIDEO_MODE Modes[4];
        size_t ModeCount = 0;
        memset(&Firmware, 0, sizeof(Firmware));
        memset(&Services, 0, sizeof(Services));
        memset(&BiosVideo, 0, sizeof(BiosVideo));
        Firmware.ModeAttributes = 0x0091u;
        Firmware.PhysicalBase = 0xE0000000u;
        Services.StructureSize = sizeof(Services);
        Services.Version = RC95LDR_BIOS_ABI_VERSION;
        Services.Context = &Firmware;
        Services.InvokeInterrupt = VbeTestInterrupt;
        Services.MapLowMemory = VbeTestMap;
        Services.UnmapLowMemory = VbeTestUnmap;
        Services.ScratchPhysical = 0x9000u;
        Services.ScratchLength = sizeof(Firmware.Scratch);
        BiosVideo.Text.Services = &Services;
        assert(Rc95LdrBiosEnumerateFirmwareModes(&BiosVideo, Modes, 4,
            &ModeCount) == Rc95LdrSuccess);
        assert(Firmware.LastMappedAddress == 0x90020u);
        assert(ModeCount == 1u);
        assert(Modes[0].ModeId == 0x0118u);
        assert(Modes[0].Width == 640u && Modes[0].Height == 400u);

        /* Query an already-active VBE mode without setting a mode first.
           Current logical pitch can differ from the mode-info default. */
        Firmware.CurrentMode = 0xC118u;
        Firmware.CurrentPitch = 2688u;
        Firmware.EdidAvailable = 1;
        assert(!BiosVideo.Framebuffer.Base);
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrSuccess);
        assert(Firmware.LastModeQuery == 0x118u);
        assert(View.Base == (void *)(uintptr_t)0xE0000000u);
        assert(Rc95EdidValid(View.Edid));
        assert(View.Width == 640 && View.Height == 400 && View.PixelsPerScanLine == 672);
        assert(View.Size == 2688u * 400u && View.PixelFormat == RC95LDR_BGFX_PIXEL_BGRX8888);
        assert(Firmware.GetModeCalls == 1 && Firmware.GetPitchCalls == 1 && !Firmware.SetModeCalls);
        {
            RC95LDR_WINLOAD_PLATFORM Platform;
            RC95LDR_WINLOAD_REQUEST Request;
            memset(&Platform, 0, sizeof(Platform));
            memset(&Request, 0, sizeof(Request));
            Platform.StructureSize = sizeof(Platform);
            Platform.AcquireBootFramebuffer = Rc95LdrBiosQueryFramebuffer;
            Platform.BootFramebufferContext = &BiosVideo;
            Request.StructureSize = sizeof(Request);
            Request.OsFamily = Rc95LdrOsRc95;
            Request.GraphicsModePolicyValid = 1;
            Request.GraphicsModeDisabled = 1;
            assert(Rc95LdrWinloadAcquireFramebuffer(&Platform, &Request, &View) == Rc95LdrUnsupported);
            assert(!View.Base && Firmware.GetModeCalls == 1);
            Request.GraphicsModeDisabled = 0;
            assert(Rc95LdrWinloadAcquireFramebuffer(&Platform, &Request, &View) == Rc95LdrSuccess);
            assert(View.Base && Firmware.GetModeCalls == 2);
        }

        /* Capture RGB565 when firmware supplies only mode-info pitch. */
        Firmware.Rgb565 = 1;
        Firmware.EdidCorrupt = 1;
        Firmware.CurrentPitch = 0;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrSuccess);
        assert(View.PixelFormat == RC95LDR_BGFX_PIXEL_RGB565 && View.Size == 1280u * 400u);
        assert(!Rc95EdidValid(View.Edid));
        /* Mode changes and malformed active data never return stale metadata. */
        Firmware.CurrentMode = 3;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrUnsupported);
        assert(!View.Base);
        Firmware.CurrentMode = 0x0118u; /* banked, not linear */
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrUnsupported);
        Firmware.CurrentMode = 0x4118u;
        Firmware.ModeAttributes = 0x80u;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrUnsupported);
        Firmware.ModeAttributes = 0x91u;
        Firmware.CurrentPitch = 1279u;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrCorruptData);
        Firmware.CurrentPitch = 0;
        Firmware.PhysicalBase = 0xFFFFF000u;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrIntegerOverflow);
        Firmware.PhysicalBase = 0xE0000000u;
        Firmware.FailModeQuery = 1;
        assert(Rc95LdrBiosQueryFramebuffer(&BiosVideo, &View) == Rc95LdrIoError);
        assert(!View.Base && !Firmware.SetModeCalls);

        /* The native unattended path may find no XGA mode, but should
           activate the same supported alternate mode as the boot menu. */
        Firmware.FailModeQuery = 0;
        Firmware.CurrentMode = 3;
        Firmware.AllowSetMode = 1;
        assert(Rc95LdrBiosPrepareBootDisplay(&BiosVideo,0)==Rc95LdrSuccess);
        assert(Firmware.SetModeCalls==1 && Firmware.CurrentMode==0x4118u);
        assert(BiosVideo.Framebuffer.Width==640 && BiosVideo.Framebuffer.Height==400);
        assert(Rc95LdrBiosPrepareBootDisplay(&BiosVideo,1)==Rc95LdrSuccess);
        assert(Firmware.TextModeCalls==1 && !BiosVideo.Framebuffer.Base);
        Firmware.AllowSetMode=0;
        assert(Rc95LdrBiosPrepareBootDisplay(&BiosVideo,0)==Rc95LdrUnsupported);
        assert(Firmware.TextModeCalls==2 && !BiosVideo.Framebuffer.Base);
    }
    TestBootDisplay();
    return 0;
}
