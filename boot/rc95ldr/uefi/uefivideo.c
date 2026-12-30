/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    UEFI GOP mode selection and live framebuffer acquisition
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */

#include "include/rc95ldruefiservices.h"
#include <stddef.h>
#include <string.h>

static EFI_GUID GraphicsOutputGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;

static RC95LDR_STATUS
MapVideoStatus(EFI_STATUS Status)
{
    if (!EFI_ERROR(Status)) return Rc95LdrSuccess;
    if (Status == EFI_UNSUPPORTED) return Rc95LdrUnsupported;
    if (Status == EFI_NOT_FOUND) return Rc95LdrNotFound;
    if (Status == EFI_OUT_OF_RESOURCES) return Rc95LdrOutOfMemory;
    return Rc95LdrIoError;
}

/* Prefer the graphics protocol behind the firmware's console output handle.
 * The fallback is required for virtual/text-only console handles. Use the
 * same discovery policy for menu rendering and the WINLOAD snapshot. */
static EFI_STATUS
UefiLocateGop(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    EFI_GRAPHICS_OUTPUT_PROTOCOL **Gop)
{
    EFI_BOOT_SERVICES *Services = Image->BootServices;
    EFI_STATUS Status;
    *Gop = NULL;
    if (!Services || !Services->LocateProtocol) return EFI_UNSUPPORTED;
    if (Image->SystemTable && Image->SystemTable->Hdr.HeaderSize >=
            offsetof(EFI_SYSTEM_TABLE, ConsoleOutHandle) + sizeof(EFI_HANDLE) &&
        Image->SystemTable->ConsoleOutHandle && Services->Hdr.HeaderSize >=
            offsetof(EFI_BOOT_SERVICES, HandleProtocol) + sizeof(Services->HandleProtocol) &&
        Services->HandleProtocol) {
        Status = Services->HandleProtocol(Image->SystemTable->ConsoleOutHandle,
            &GraphicsOutputGuid, (VOID **)Gop);
        if (!EFI_ERROR(Status) && *Gop) return EFI_SUCCESS;
        *Gop = NULL;
    }
    Status = Services->LocateProtocol(&GraphicsOutputGuid, NULL, (VOID **)Gop);
    if (!EFI_ERROR(Status) && !*Gop) return EFI_NOT_FOUND;
    if (EFI_ERROR(Status)) *Gop = NULL;
    return Status;
}

/* EFI_EDID_ACTIVE_PROTOCOL and EFI_EDID_DISCOVERED_PROTOCOL have the
 * same layout. Use only the handle that owns the selected GOP, never an
 * unrelated monitor returned by LocateProtocol on a multi-head machine. */
typedef struct { UINT32 SizeOfEdid; UINT8 *Edid; } RC95_EFI_EDID;
static EFI_GUID EdidActiveGuid =
    {0xbd8c1056,0x9f36,0x44ec,{0x92,0xa8,0xa6,0x33,0x7f,0x81,0x79,0x86}};
static EFI_GUID EdidDiscoveredGuid =
    {0x1c0c34f6,0xd380,0x41fa,{0xa0,0x49,0x8a,0xd0,0x6c,0x1a,0x66,0xaa}};

static void UefiQueryEdid(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    const EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop, uint8_t *Edid)
{
    EFI_BOOT_SERVICES *Services = Image ? Image->BootServices : NULL;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *HandleGop = NULL;
    RC95_EFI_EDID *Protocol = NULL;
    EFI_HANDLE Handle, *Handles = NULL;
    UINTN Count = 0, I;
    memset(Edid, 0, RC95_EDID_BYTES);
    if (!Services || !Image->SystemTable ||
        Image->SystemTable->Hdr.HeaderSize <
            offsetof(EFI_SYSTEM_TABLE, ConsoleOutHandle) + sizeof(EFI_HANDLE) ||
        Services->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, HandleProtocol) + sizeof(Services->HandleProtocol) ||
        !Services->HandleProtocol) return;
    Handle = Image->SystemTable->ConsoleOutHandle;
    if (!Handle || EFI_ERROR(Services->HandleProtocol(Handle, &GraphicsOutputGuid,
        (VOID **)&HandleGop)) || HandleGop != Gop) {
        Handle = NULL;
        if (Services->Hdr.HeaderSize >= offsetof(EFI_BOOT_SERVICES, LocateHandleBuffer) +
                sizeof(Services->LocateHandleBuffer) && Services->LocateHandleBuffer &&
            Services->FreePool) {
            EFI_STATUS Status = Services->LocateHandleBuffer(ByProtocol,
                &GraphicsOutputGuid, NULL, &Count, &Handles);
            if (!EFI_ERROR(Status) && Handles && Count <= 4096) {
                for (I = 0; I < Count; ++I) {
                    HandleGop = NULL;
                    if (!EFI_ERROR(Services->HandleProtocol(Handles[I], &GraphicsOutputGuid,
                        (VOID **)&HandleGop)) && HandleGop == Gop) {
                        Handle = Handles[I];
                        break;
                    }
                }
            }
            if (Handles) Services->FreePool(Handles);
        }
        if (!Handle) return;
    }
    if (!EFI_ERROR(Services->HandleProtocol(Handle, &EdidActiveGuid, (VOID **)&Protocol)) &&
        Protocol && Protocol->SizeOfEdid >= RC95_EDID_BYTES && Rc95EdidValid(Protocol->Edid)) {
        memcpy(Edid, Protocol->Edid, RC95_EDID_BYTES);
        return;
    }
    Protocol = NULL;
    if (!EFI_ERROR(Services->HandleProtocol(Handle, &EdidDiscoveredGuid, (VOID **)&Protocol)) &&
        Protocol && Protocol->SizeOfEdid >= RC95_EDID_BYTES && Rc95EdidValid(Protocol->Edid))
        memcpy(Edid, Protocol->Edid, RC95_EDID_BYTES);
}

/* Translate only layouts whose memory representation is understood by BGFX.
   Arbitrary GOP bitmasks must never be mislabeled as RGB565. */
static RC95LDR_STATUS
UefiValidateFramebuffer(RC95LDR_UEFI_VIDEO *Video)
{
    RC95LDR_STATUS Status =
        Rc95LdrBgfxValidateFramebuffer(&Video->Framebuffer);
    if (Status != Rc95LdrSuccess)
        memset(&Video->Framebuffer, 0, sizeof(Video->Framebuffer));
    return Status;
}

static UINT32
UefiGopPixelFormat(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info)
{
    if (!Info) return 0;
    if (Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor)
        return RC95LDR_BGFX_PIXEL_RGBX8888;
    if (Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor)
        return RC95LDR_BGFX_PIXEL_BGRX8888;
    if (Info->PixelFormat == PixelBitMask &&
        Info->PixelInformation.RedMask == 0xF800u &&
        Info->PixelInformation.GreenMask == 0x07E0u &&
        Info->PixelInformation.BlueMask == 0x001Fu &&
        Info->PixelInformation.ReservedMask == 0u)
        return RC95LDR_BGFX_PIXEL_RGB565;
    /* Explicit 32-bit bitmasks are also losslessly representable. Do not
       infer 32-bit storage when the reserved high byte is not specified. */
    if (Info->PixelFormat == PixelBitMask &&
        Info->PixelInformation.GreenMask == 0x0000FF00u &&
        Info->PixelInformation.ReservedMask == 0xFF000000u) {
        if (Info->PixelInformation.RedMask == 0x000000FFu &&
            Info->PixelInformation.BlueMask == 0x00FF0000u)
            return RC95LDR_BGFX_PIXEL_RGBX8888;
        if (Info->PixelInformation.RedMask == 0x00FF0000u &&
            Info->PixelInformation.BlueMask == 0x000000FFu)
            return RC95LDR_BGFX_PIXEL_BGRX8888;
    }
    return 0;
}

/* Read GOP's active protocol mode: QueryMode reports information about
 * an arbitrary mode, not the current physical framebuffer address. No
 * SetMode, allocation, console write or framebuffer access occurs here. */
RC95LDR_STATUS
Rc95LdrUefiQueryGopFramebuffer(const EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop,
    RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    const EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
    const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    RC95LDR_BGFX_FRAMEBUFFER Candidate;
    RC95LDR_STATUS Status;
    UINT32 BytesPerPixel;

    if (!Framebuffer) return Rc95LdrInvalidParameter;
    memset(Framebuffer, 0, sizeof(*Framebuffer));
    if (!Gop || !Gop->Mode) return Rc95LdrNotFound;
    Mode = Gop->Mode;
    Info = Mode->Info;
    if (!Info || Mode->SizeOfInfo < sizeof(*Info) ||
        Mode->Mode >= Mode->MaxMode)
        return Rc95LdrCorruptData;
    if (!Info->HorizontalResolution || !Info->VerticalResolution)
        return Rc95LdrCorruptData;
    memset(&Candidate, 0, sizeof(Candidate));
    Candidate.PixelFormat = UefiGopPixelFormat(Info);
    if (!Candidate.PixelFormat || Info->PixelsPerScanLine < Info->HorizontalResolution)
        return Rc95LdrUnsupported;
    if (!Mode->FrameBufferBase || !Mode->FrameBufferSize ||
        Mode->FrameBufferBase > (UINT64)UINTPTR_MAX)
        return Rc95LdrCorruptData;
    BytesPerPixel = Candidate.PixelFormat == RC95LDR_BGFX_PIXEL_RGB565 ? 2u : 4u;
    if ((Mode->FrameBufferBase & (BytesPerPixel - 1u)) ||
        Mode->FrameBufferSize > (UINT64)UINTPTR_MAX - Mode->FrameBufferBase)
        return Rc95LdrCorruptData;
    Candidate.StructureSize = sizeof(Candidate);
    Candidate.Version = RC95LDR_BGFX_VERSION;
    Candidate.Base = (void *)(uintptr_t)Mode->FrameBufferBase;
    Candidate.Size = Mode->FrameBufferSize;
    Candidate.Width = Info->HorizontalResolution;
    Candidate.Height = Info->VerticalResolution;
    Candidate.PixelsPerScanLine = Info->PixelsPerScanLine;
    Status = Rc95LdrBgfxValidateFramebuffer(&Candidate);
    if (Status == Rc95LdrSuccess) *Framebuffer = Candidate;
    return Status;
}

/* Resolve GOP while boot services are available and snapshot its active mode. */
RC95LDR_STATUS
Rc95LdrUefiQueryFramebuffer(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;
    EFI_STATUS Status;
    if (!Framebuffer) return Rc95LdrInvalidParameter;
    memset(Framebuffer, 0, sizeof(*Framebuffer));
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION)
        return Rc95LdrInvalidParameter;
    if (!Image->BootServices || !Image->BootServices->LocateProtocol)
        return Rc95LdrUnsupported;
    Status = UefiLocateGop(Image, &Gop);
    if (EFI_ERROR(Status)) return MapVideoStatus(Status);
    {
        RC95LDR_STATUS Result = Rc95LdrUefiQueryGopFramebuffer(Gop, Framebuffer);
        if (Result == Rc95LdrSuccess) UefiQueryEdid(Image, Gop, Framebuffer->Edid);
        return Result;
    }
}

RC95LDR_STATUS
Rc95LdrUefiSetGraphicsMode(void *Context, UINT32 Width, UINT32 Height)
{
    RC95LDR_UEFI_VIDEO *Video = (RC95LDR_UEFI_VIDEO *)Context;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    EFI_STATUS EfiStatus;
    UINTN InfoSize;
    UINT32 Mode;
    UINT32 Selected = 0;
    int Found = 0;

    if (!Video || Video->StructureSize < sizeof(*Video) ||
        Video->Version != RC95LDR_BGFX_VERSION)
        return Rc95LdrInvalidParameter;

    /* A failed request must not leave a descriptor for a previous GOP mode
       available to a later AcquireFramebuffer call. */
    memset(&Video->Framebuffer, 0, sizeof(Video->Framebuffer));
    if (!Video->Image || !Video->Image->BootServices ||
        !Video->Image->BootServices->FreePool ||
        Width != 1024u || Height != 768u)
        return Rc95LdrInvalidParameter;
    Gop = Video->Gop;
    if (!Gop || !Gop->Mode || !Gop->QueryMode || !Gop->SetMode)
        return Rc95LdrUnsupported;

    for (Mode = 0; Mode < Gop->Mode->MaxMode; ++Mode) {
        Info = NULL;
        InfoSize = 0;
        EfiStatus = Gop->QueryMode(Gop, Mode, &InfoSize, &Info);
        if (EFI_ERROR(EfiStatus) || !Info) {
            if (Info)
                Video->Image->BootServices->FreePool(Info);
            continue;
        }
        /* QueryMode returns firmware-allocated information. Never inspect a
           truncated record, and release every returned buffer on all paths. */
        if (InfoSize >= sizeof(*Info) &&
            Info->HorizontalResolution == Width &&
            Info->VerticalResolution == Height &&
            UefiGopPixelFormat(Info) != 0) {
            Selected = Mode;
            Found = 1;
        }
        Video->Image->BootServices->FreePool(Info);
        if (Found) break;
    }
    if (!Found) return Rc95LdrUnsupported;

    /* The previous mode's framebuffer is no longer trustworthy once
       firmware begins a mode transition. */
    memset(&Video->Framebuffer, 0, sizeof(Video->Framebuffer));
    EfiStatus = Gop->SetMode(Gop, Selected);
    if (EFI_ERROR(EfiStatus)) return MapVideoStatus(EfiStatus);
    if (!Gop->Mode || Gop->Mode->Mode != Selected)
        return Rc95LdrCorruptData;
    {
        RC95LDR_STATUS Status = Rc95LdrUefiQueryGopFramebuffer(Gop, &Video->Framebuffer);
        if (Status != Rc95LdrSuccess) return Status;
        if (Video->Framebuffer.Width != Width || Video->Framebuffer.Height != Height) {
            memset(&Video->Framebuffer, 0, sizeof(Video->Framebuffer));
            return Rc95LdrCorruptData;
        }
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiAcquireFramebuffer(void *Context,
    RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    RC95LDR_UEFI_VIDEO *Video = (RC95LDR_UEFI_VIDEO *)Context;
    RC95LDR_STATUS Status;
    if (!Video || Video->StructureSize < sizeof(*Video) ||
        Video->Version != RC95LDR_BGFX_VERSION || !Framebuffer)
        return Rc95LdrInvalidParameter;
    if (!Video->Framebuffer.Base)
        return Rc95LdrNotFound;
    Status = UefiValidateFramebuffer(Video);
    if (Status != Rc95LdrSuccess)
        return Status;
    *Framebuffer = Video->Framebuffer;
    UefiQueryEdid(Video->Image, Video->Gop, Framebuffer->Edid);
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiReadConsoleKey(void *Context, UINT32 *Key)
{
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image = Context;
    EFI_INPUT_KEY Input;
    EFI_STATUS Status;
    EFI_EVENT WaitEvent;
    UINTN EventIndex;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL *InputProtocol;
    EFI_BOOT_SERVICES *BootServices;
    if (Key) *Key=0;
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION || !Image->SystemTable ||
        !Image->SystemTable->ConIn || !Image->SystemTable->ConIn->ReadKeyStroke || !Key)
        return Rc95LdrInvalidParameter;
    InputProtocol = Image->SystemTable->ConIn;
    BootServices = Image->BootServices;
    Status = InputProtocol->ReadKeyStroke(InputProtocol, &Input);
    if (Status == EFI_NOT_READY) {
        if (!BootServices || !BootServices->WaitForEvent ||
            !InputProtocol->WaitForKey)
            return Rc95LdrUnsupported;
        WaitEvent = InputProtocol->WaitForKey;
        Status = BootServices->WaitForEvent(1, &WaitEvent, &EventIndex);
        if (EFI_ERROR(Status)) return MapVideoStatus(Status);
        Status = InputProtocol->ReadKeyStroke(InputProtocol, &Input);
    }
    if (EFI_ERROR(Status)) return MapVideoStatus(Status);
    if (Input.UnicodeChar == CHAR_CARRIAGE_RETURN)
        *Key = RC95LDR_TEXTUI_KEY_ENTER;
    else if (Input.UnicodeChar == 0x001Bu || Input.ScanCode == SCAN_ESC)
        *Key = RC95LDR_TEXTUI_KEY_ESCAPE;
    else if (Input.ScanCode == SCAN_UP)
        *Key = RC95LDR_TEXTUI_KEY_UP;
    else if (Input.ScanCode == SCAN_DOWN)
        *Key = RC95LDR_TEXTUI_KEY_DOWN;
    else if (Input.ScanCode == SCAN_F8)
        *Key = RC95LDR_TEXTUI_KEY_F8;
    else
        *Key = Input.UnicodeChar;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
UefiVideoReadKey(void *Context, UINT32 *Key)
{
    RC95LDR_UEFI_VIDEO *Video=Context;
    if(!Video||Video->StructureSize<sizeof(*Video)||Video->Version!=RC95LDR_BGFX_VERSION)
        return Rc95LdrInvalidParameter;
    return Rc95LdrUefiReadConsoleKey((void*)Video->Image,Key);
}

RC95LDR_STATUS
Rc95LdrUefiInitializeVideo(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_UEFI_VIDEO *Video, RC95LDR_BGFX_PLATFORM *Platform)
{
    EFI_STATUS Status;
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION ||
        !Image->BootServices || !Image->SystemTable ||
        Image->SystemTable->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE ||
        Image->SystemTable->Hdr.HeaderSize <
            offsetof(EFI_SYSTEM_TABLE, ConIn) +
            sizeof(Image->SystemTable->ConIn) ||
        Image->SystemTable->Hdr.HeaderSize <
            offsetof(EFI_SYSTEM_TABLE, BootServices) +
            sizeof(Image->SystemTable->BootServices) ||
        Image->SystemTable->BootServices != Image->BootServices ||
        Image->BootServices->Hdr.Signature != EFI_BOOT_SERVICES_SIGNATURE ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, LocateProtocol) +
            sizeof(Image->BootServices->LocateProtocol) ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, FreePool) +
            sizeof(Image->BootServices->FreePool) ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, WaitForEvent) +
            sizeof(Image->BootServices->WaitForEvent) ||
        !Image->BootServices->WaitForEvent ||
        !Image->BootServices->LocateProtocol ||
        !Image->BootServices->FreePool ||
        !Image->SystemTable->ConIn || !Image->SystemTable->ConIn->ReadKeyStroke ||
        !Image->SystemTable->ConIn->WaitForKey || !Image->BootServices->WaitForEvent ||
        !Video || !Platform)
        return Rc95LdrInvalidParameter;
    memset(Video, 0, sizeof(*Video));
    memset(Platform, 0, sizeof(*Platform));
    Video->StructureSize = sizeof(*Video);
    Video->Version = RC95LDR_BGFX_VERSION;
    Video->Image = Image;
    Status = UefiLocateGop(Image, &Video->Gop);
    if (EFI_ERROR(Status) || !Video->Gop)
        return MapVideoStatus(EFI_ERROR(Status) ? Status : EFI_NOT_FOUND);

    Platform->StructureSize = sizeof(*Platform);
    Platform->Version = RC95LDR_BGFX_VERSION;
    Platform->Firmware = RC95LDR_BGFX_FIRMWARE_UEFI;
    Platform->Context = Video;
    Platform->AcquireFramebuffer = Rc95LdrUefiAcquireFramebuffer;
    Platform->SetGraphicsMode = Rc95LdrUefiSetGraphicsMode;
    Platform->ReadKey = UefiVideoReadKey;
    return Rc95LdrSuccess;
}


/* Firmware-menu GOP adapter. QueryMode owns each returned Info buffer; the
   adapter copies only validated scalar fields and always frees that buffer. */
static uint32_t UefiMenuPixelFormat(
    const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info)
{
    return (uint32_t)UefiGopPixelFormat(Info);
}

static RC95LDR_STATUS UefiMenuEnumerateModes(
    void *Context, RC95LDR_FIRMWARE_VIDEO_MODE *Modes,
    size_t Capacity, size_t *ModeCount)
{
    RC95LDR_UEFI_VIDEO *Video = (RC95LDR_UEFI_VIDEO *)Context;
    UINT32 Mode;
    size_t Count = 0;
    if (ModeCount) *ModeCount = 0;
    if (!Video || !Modes || !ModeCount)
        return Rc95LdrInvalidParameter;
    if (!Video->Gop || !Video->Gop->Mode ||
        !Video->Gop->QueryMode)
        return Rc95LdrUnsupported;
    /* QueryMode buffers are firmware-owned and must be released even when
       QueryMode reports an error after returning a partial allocation. */
    if (!Video->Image || !Video->Image->BootServices ||
        !Video->Image->BootServices->FreePool)
        return Rc95LdrInvalidParameter;
    for (Mode = 0; Mode < Video->Gop->Mode->MaxMode; ++Mode)
    {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info = NULL;
        UINTN InfoSize = 0;
        EFI_STATUS EfiStatus = Video->Gop->QueryMode(
            Video->Gop, Mode, &InfoSize, &Info);
        uint32_t PixelFormat;
        if (EFI_ERROR(EfiStatus) || !Info)
        {
            if (Info) Video->Image->BootServices->FreePool(Info);
            continue;
        }
        if (InfoSize < sizeof(*Info))
        {
            Video->Image->BootServices->FreePool(Info);
            continue;
        }
        PixelFormat = UefiMenuPixelFormat(Info);
        if (PixelFormat && Info->HorizontalResolution != 0 &&
            Info->VerticalResolution != 0 &&
            Info->PixelsPerScanLine >= Info->HorizontalResolution)
        {
            if (Count >= Capacity)
            {
                Video->Image->BootServices->FreePool(Info);
                *ModeCount = Count + 1u;
                return Rc95LdrBufferTooSmall;
            }
            memset(&Modes[Count], 0, sizeof(Modes[Count]));
            Modes[Count].ModeId = Mode;
            Modes[Count].Width = Info->HorizontalResolution;
            Modes[Count].Height = Info->VerticalResolution;
            Modes[Count].PixelsPerScanLine = Info->PixelsPerScanLine;
            Modes[Count].PixelFormat = PixelFormat;
            if (Video->Gop->Mode->Mode == Mode &&
                Video->Gop->Mode->Info &&
                Video->Gop->Mode->SizeOfInfo >= sizeof(*Video->Gop->Mode->Info) &&
                Video->Gop->Mode->FrameBufferBase &&
                Video->Gop->Mode->FrameBufferSize)
            {
                Modes[Count].FramebufferBase =
                    Video->Gop->Mode->FrameBufferBase;
                Modes[Count].FramebufferSize =
                    Video->Gop->Mode->FrameBufferSize;
            }
            ++Count;
        }
        Video->Image->BootServices->FreePool(Info);
    }
    *ModeCount = Count;
    return Count ? Rc95LdrSuccess : Rc95LdrNotFound;
}

static RC95LDR_STATUS UefiMenuSetMode(void *Context, uint32_t ModeId)
{
    RC95LDR_UEFI_VIDEO *Video = (RC95LDR_UEFI_VIDEO *)Context;
    EFI_STATUS Status;
    if (!Video || !Video->Gop || !Video->Gop->Mode ||
        !Video->Gop->SetMode || ModeId >= Video->Gop->Mode->MaxMode)
        return Rc95LdrUnsupported;
    /* A mode switch can invalidate the old physical framebuffer even when
       the requested mode later proves unsupported or malformed. Never leave
       a stale descriptor available to MapFramebuffer/AcquireFramebuffer. */
    memset(&Video->Framebuffer, 0, sizeof(Video->Framebuffer));
    Status = Video->Gop->SetMode(Video->Gop, ModeId);
    if (EFI_ERROR(Status)) return MapVideoStatus(Status);
    if (!Video->Gop->Mode || Video->Gop->Mode->Mode != ModeId)
        return Rc95LdrCorruptData;
    return Rc95LdrUefiQueryGopFramebuffer(Video->Gop, &Video->Framebuffer);
}

/* Only the explicit activation path calls SetMode. WINLOAD's subsequent
 * acquire operation remains a non-destructive snapshot. */
RC95LDR_STATUS
Rc95LdrUefiPrepareBootDisplay(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    uint32_t Disabled)
{
    RC95LDR_UEFI_VIDEO Video;
    RC95LDR_FIRMWARE_VIDEO_MODE Modes[RC95LDR_FIRMWARE_MAX_VIDEO_MODES], Selected;
    size_t Count = 0;
    RC95LDR_STATUS Status;
    EFI_STATUS EfiStatus;

    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION || Disabled > 1u)
        return Rc95LdrInvalidParameter;
    if (Disabled) return Rc95LdrSuccess; /* firmware console, no GOP calls */
    memset(&Video, 0, sizeof(Video));
    Video.StructureSize = sizeof(Video);
    Video.Version = RC95LDR_BGFX_VERSION;
    Video.Image = Image;
    EfiStatus = UefiLocateGop(Image, &Video.Gop);
    if (EFI_ERROR(EfiStatus)) return MapVideoStatus(EfiStatus);
    Status = UefiMenuEnumerateModes(&Video, Modes,
        RC95LDR_ARRAY_COUNT(Modes), &Count);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrSelectFirmwareVideoMode(Modes, Count, &Selected);
    if (Status == Rc95LdrSuccess)
        Status = UefiMenuSetMode(&Video, Selected.ModeId);
    return Status;
}

static RC95LDR_STATUS UefiMenuMapFramebuffer(
    void *Context, uint64_t Base, uint64_t Size, void **Mapping)
{
    RC95LDR_UEFI_VIDEO *Video = (RC95LDR_UEFI_VIDEO *)Context;
    if (Mapping) *Mapping = NULL;
    RC95LDR_STATUS Status;
    if (!Video || !Mapping)
        return Rc95LdrInvalidParameter;
    if (!Video->Framebuffer.Base)
        return Rc95LdrNotFound;
    /* The descriptor is mutable loader state. Revalidate its complete
       extent immediately before exposing the GOP address to the renderer;
       AcquireFramebuffer's earlier validation is not sufficient here. */
    Status = UefiValidateFramebuffer(Video);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Base != (uint64_t)(uintptr_t)Video->Framebuffer.Base ||
        Size != Video->Framebuffer.Size)
        return Rc95LdrNotFound;
    /* UEFI GOP exposes the framebuffer in the current address space. No
       speculative page mapping is performed by this adapter. */
    *Mapping = Video->Framebuffer.Base;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS UefiClearTextConsole(void *Context)
{
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image = Context;
    if (!Image || !Image->SystemTable || !Image->SystemTable->ConOut ||
        !Image->SystemTable->ConOut->ClearScreen)
        return Rc95LdrUnsupported;
    return MapVideoStatus(Image->SystemTable->ConOut->ClearScreen(
        Image->SystemTable->ConOut));
}

RC95LDR_STATUS Rc95LdrUefiInitializeTextConsole(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image, RC95LDR_TEXTUI *Ui,
    RC95LDR_TEXTUI_EXT *Extension)
{
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION ||
        !Ui || !Extension || !Image->SystemTable ||
        !Image->SystemTable->ConOut || !Image->SystemTable->ConOut->OutputString)
        return Rc95LdrUnsupported;
    memset(Ui, 0, sizeof(*Ui));
    memset(Extension, 0, sizeof(*Extension));
    Ui->StructureSize = sizeof(*Ui);
    Ui->Version = RC95LDR_TEXTUI_VERSION;
    Ui->Context = (void *)Image;
    Ui->Write = Rc95LdrUefiWriteConsole;
    if (Image->SystemTable->ConOut->ClearScreen)
        Ui->Clear = UefiClearTextConsole;
    Extension->StructureSize = sizeof(*Extension);
    Extension->Version = RC95LDR_TEXTUI_EXT_VERSION;
    Extension->Context = (void *)Image;
    if (Image->SystemTable->ConIn && Image->SystemTable->ConIn->ReadKeyStroke &&
        Image->SystemTable->ConIn->WaitForKey && Image->BootServices &&
        Image->BootServices->WaitForEvent)
        Extension->ReadKey = Rc95LdrUefiReadConsoleKey;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrUefiInitializeFirmwareMenuOps(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image, const RC95LDR_TEXTUI *TextUi,
    RC95LDR_UEFI_VIDEO *Video, RC95LDR_FIRMWARE_MENU_OPS *MenuOps,
    RC95LDR_TEXTUI_EXT *TextUiExtension)
{
    EFI_STATUS EfiStatus;
    RC95LDR_STATUS Status;
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION ||
        !Image->SystemTable || !Image->BootServices ||
        Image->SystemTable->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE ||
        Image->SystemTable->Hdr.HeaderSize <
            offsetof(EFI_SYSTEM_TABLE, ConIn) + sizeof(Image->SystemTable->ConIn) ||
        Image->SystemTable->Hdr.HeaderSize <
            offsetof(EFI_SYSTEM_TABLE, BootServices) +
            sizeof(Image->SystemTable->BootServices) ||
        Image->SystemTable->BootServices != Image->BootServices ||
        Image->BootServices->Hdr.Signature != EFI_BOOT_SERVICES_SIGNATURE ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, LocateProtocol) +
            sizeof(Image->BootServices->LocateProtocol) ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, FreePool) +
            sizeof(Image->BootServices->FreePool) ||
        Image->BootServices->Hdr.HeaderSize <
            offsetof(EFI_BOOT_SERVICES, WaitForEvent) +
            sizeof(Image->BootServices->WaitForEvent) ||
        !TextUi || TextUi->StructureSize < sizeof(*TextUi) ||
        TextUi->Version != RC95LDR_TEXTUI_VERSION || !TextUi->Write ||
        !Video || !MenuOps || !TextUiExtension ||
        !Image->SystemTable->ConIn ||
        !Image->SystemTable->ConIn->ReadKeyStroke ||
        !Image->SystemTable->ConIn->WaitForKey ||
        !Image->BootServices->WaitForEvent ||
        !Image->BootServices->LocateProtocol ||
        !Image->BootServices->FreePool)
        return Rc95LdrInvalidParameter;

    memset(Video, 0, sizeof(*Video));
    memset(MenuOps, 0, sizeof(*MenuOps));
    memset(TextUiExtension, 0, sizeof(*TextUiExtension));
    Video->StructureSize = sizeof(*Video);
    Video->Version = RC95LDR_BGFX_VERSION;
    Video->Image = Image;
    EfiStatus = UefiLocateGop(Image, &Video->Gop);
    if (EFI_ERROR(EfiStatus)) Video->Gop = NULL;

    MenuOps->StructureSize = sizeof(*MenuOps);
    MenuOps->Version = RC95LDR_FIRMWARE_MENU_VERSION;
    MenuOps->Context = Video;
    MenuOps->EnumerateModes = UefiMenuEnumerateModes;
    MenuOps->SetMode = UefiMenuSetMode;
    MenuOps->MapFramebuffer = UefiMenuMapFramebuffer;
    MenuOps->ReadKey = UefiVideoReadKey;
    MenuOps->TextUi = TextUi;
    MenuOps->TextUiExtension = TextUiExtension;

    TextUiExtension->StructureSize = sizeof(*TextUiExtension);
    TextUiExtension->Version = RC95LDR_TEXTUI_EXT_VERSION;
    TextUiExtension->Context = Video;
    TextUiExtension->ReadKey = UefiVideoReadKey;

    Status = Rc95LdrUefiBindFirmwareMenuOps(Image, MenuOps);
    /* Restart is an optional menu action. A firmware lacking ResetSystem
       still gets interactive boot selection, simply without that row. */
    return Status == Rc95LdrUnsupported ? Rc95LdrSuccess : Status;
}

/* Lazy graphics activation avoids changing the display for silent modules.
 * The existing BGFX renderer owns all pixel-format and extent validation. */
RC95LDR_STATUS Rc95LdrUefiInitializeAppConsole(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image, RC95LDR_UEFI_APP_CONSOLE *C)
{
    if(!C)return Rc95LdrInvalidParameter;
    memset(C,0,sizeof(*C));
    if(!Image||Image->StructureSize<sizeof(*Image)||
       Image->Version!=RC95LDR_UEFI_ENTRY_VERSION||!Image->SystemTable||
       !Image->BootServices)return Rc95LdrInvalidParameter;
    C->Image=Image;
    return Rc95LdrSuccess;
}
RC95LDR_STATUS Rc95LdrUefiSetAppConsoleGraphicsPolicy(
    RC95LDR_UEFI_APP_CONSOLE *C,uint32_t Disabled)
{
    if(!C||!C->Image||C->Active||Disabled>1u)
        return Rc95LdrInvalidParameter;
    C->GraphicsModeDisabled=Disabled;
    return Rc95LdrSuccess;
}
RC95LDR_STATUS Rc95LdrUefiAppConsoleWrite(void *Opaque,const char *Text)
{
    RC95LDR_UEFI_APP_CONSOLE *C=Opaque;
    RC95LDR_STATUS Status;
    uint32_t Columns,Rows;
    if(!C||!C->Image||!Text)return Rc95LdrInvalidParameter;
    if(!*Text)return Rc95LdrSuccess;
    if(C->GraphicsModeDisabled){
        C->Active=2u;
        return Rc95LdrUefiWriteConsole((void*)C->Image,Text);
    }
    if(!C->Active){
        RC95LDR_BGFX_CONFIG Config;
        memset(&Config,0,sizeof(Config));
        Config.StructureSize=sizeof(Config);Config.Version=RC95LDR_BGFX_VERSION;
        Status=Rc95LdrUefiInitializeVideo(C->Image,&C->Video,&C->Platform);
        if(Status==Rc95LdrSuccess)
            Status=Rc95LdrBgfxInitialize(&C->Platform,&Config,
                RC95LDR_BGFX_FIRMWARE_UEFI,&C->Framebuffer);
        if(Status==Rc95LdrSuccess)
            Status=Rc95LdrBgfxFill(&C->Framebuffer,0);
        C->Active=Status==Rc95LdrSuccess?1u:2u;
    }
    if(C->Active!=1u)return Rc95LdrUefiWriteConsole((void*)C->Image,Text);
    /* Never render through a descriptor invalidated by a child mode switch. */
    if(!C->Video.Gop||!C->Video.Gop->Mode||!C->Video.Gop->Mode->Info||
       C->Video.Gop->Mode->SizeOfInfo<sizeof(*C->Video.Gop->Mode->Info)||
       C->Video.Gop->Mode->FrameBufferBase!=(uint64_t)(uintptr_t)C->Framebuffer.Base||
       C->Video.Gop->Mode->FrameBufferSize!=C->Framebuffer.Size||
       C->Video.Gop->Mode->Info->HorizontalResolution!=C->Framebuffer.Width||
       C->Video.Gop->Mode->Info->VerticalResolution!=C->Framebuffer.Height||
       C->Video.Gop->Mode->Info->PixelsPerScanLine!=C->Framebuffer.PixelsPerScanLine||
       UefiGopPixelFormat(C->Video.Gop->Mode->Info)!=C->Framebuffer.PixelFormat){
        C->Active=2u;
        return Rc95LdrUefiWriteConsole((void*)C->Image,Text);
    }
    Columns=C->Framebuffer.Width/12u;Rows=C->Framebuffer.Height/16u;
    if(!Columns||!Rows)return Rc95LdrUnsupported;
    while(*Text){
        char Glyph[2]={*Text++,0};
        if(Glyph[0]=='\r'){C->Column=0;continue;}
        if(Glyph[0]=='\n'){C->Column=0;if(C->Row<Rows)++C->Row;continue;}
        if(C->Column>=Columns){C->Column=0;++C->Row;}
        if(C->Row>=Rows){
            Status=Rc95LdrBgfxFill(&C->Framebuffer,0);
            if(Status!=Rc95LdrSuccess)return Status;
            C->Row=0;
        }
        Status=Rc95LdrBgfxRectangle(&C->Framebuffer,C->Column*12u,C->Row*16u,12u,16u,0);
        if(Status!=Rc95LdrSuccess)return Status;
        Status=Rc95LdrBgfxText(&C->Framebuffer,C->Column*12u,C->Row*16u,
            Glyph,0xffffffu,0,2u);
        if(Status!=Rc95LdrSuccess)return Status;
        ++C->Column;
    }
    return Rc95LdrSuccess;
}
RC95LDR_STATUS Rc95LdrUefiAppConsoleReadKey(void *Opaque,uint32_t *Key)
{
    RC95LDR_UEFI_APP_CONSOLE *C=Opaque;
    if(!C||!C->Image)return Rc95LdrInvalidParameter;
    if(C->Active==1u)return C->Platform.ReadKey(C->Platform.Context,Key);
    return Rc95LdrUefiReadConsoleKey((void*)C->Image,Key);
}

