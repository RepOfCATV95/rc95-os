/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Read ISO9660 from the optical device containing the EFI image
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldruefioptical.h"
#include <string.h>

#define ISO_BLOCK RC95LDR_ISO9660_LOGICAL_BLOCK_SIZE
#define OPTICAL_MAX_PATH 65536u
#define OPTICAL_MAX_HANDLES 256u
#define OPTICAL_BUFFER_BYTES 65536u
#define OPTICAL_MAX_ALIGN 65536u
#define OPTICAL_PAGE_BYTES 4096u

static EFI_GUID OpticalBlockGuid =
    {0x964e5b21,0x6459,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static EFI_GUID OpticalPathGuid =
    {0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};

/* Return the byte count before the final End Entire node and, if present,
 * the offset of the terminal CD-ROM media node (UEFI device-path type 4,
 * subtype 2, length 24). Reject multi-instance and malformed paths. */
static RC95LDR_STATUS
OpticalPath(EFI_BOOT_SERVICES *BS, EFI_HANDLE Handle,
    const uint8_t **Path, size_t *Length, size_t *CdOffset)
{
    EFI_DEVICE_PATH_PROTOCOL *Raw = NULL;
    const uint8_t *Bytes;
    size_t At = 0, Cd = SIZE_MAX;
    EFI_STATUS Efi = BS->HandleProtocol(Handle, &OpticalPathGuid, (VOID **)&Raw);
    if (EFI_ERROR(Efi) || !Raw) return Rc95LdrNotFound;
    Bytes = (const uint8_t *)Raw;
    while (At <= OPTICAL_MAX_PATH - 4u) {
        size_t Node = (size_t)Bytes[At+2] | ((size_t)Bytes[At+3] << 8);
        if (Node < 4u || Node > OPTICAL_MAX_PATH - At)
            return Rc95LdrCorruptData;
        if (Bytes[At] == 0x7fu) {
            if (Bytes[At+1] != 0xffu || Node != 4u ||
                (Cd != SIZE_MAX && Cd + 24u != At))
                return Rc95LdrCorruptData;
            *Path = Bytes; *Length = At; *CdOffset = Cd;
            return Rc95LdrSuccess;
        }
        if (Bytes[At] == 4u && Bytes[At+1] == 2u) {
            if (Node != 24u || Cd != SIZE_MAX)
                return Rc95LdrCorruptData;
            Cd = At;
        }
        At += Node;
    }
    return Rc95LdrCorruptData;
}

static RC95LDR_STATUS
OpticalRead(void *Context, uint64_t Lba, uint32_t Count,
    void *Buffer, size_t BufferBytes)
{
    RC95LDR_UEFI_OPTICAL_VOLUME *V = Context;
    uint8_t *Output = Buffer;
    EFI_BLOCK_IO_MEDIA *Media;
    uint64_t Bytes, NativeLba;
    uint32_t Scale;
    if (!V || !V->Block || !V->Scratch || !Buffer || !Count)
        return Rc95LdrInvalidParameter;
    Media = V->Block->Media;
    if (!Media || !Media->MediaPresent || Media->MediaId != V->MediaId ||
        Media->BlockSize != V->BlockSize || Media->IoAlign != V->IoAlign)
        return Rc95LdrIoError;
    Bytes = (uint64_t)Count * ISO_BLOCK;
    if (Bytes > BufferBytes || Lba >= V->Device.BlockCount ||
        Count > V->Device.BlockCount - Lba)
        return Rc95LdrOutOfBounds;
    Scale = ISO_BLOCK / V->BlockSize;
    NativeLba = Lba * Scale;
    if (NativeLba > Media->LastBlock ||
        Bytes / V->BlockSize - 1u > Media->LastBlock - NativeLba)
        return Rc95LdrOutOfBounds;
    while (Bytes) {
        size_t Chunk = Bytes > OPTICAL_BUFFER_BYTES ?
            OPTICAL_BUFFER_BYTES : (size_t)Bytes;
        /* ISO directory/header reads may use unaligned stack buffers. */
        void *Target = !V->IoAlign || !((uintptr_t)Output & (V->IoAlign-1u)) ?
            Output : V->Scratch;
        EFI_STATUS Efi = V->Block->ReadBlocks(V->Block, V->MediaId,
            NativeLba, (UINTN)Chunk, Target);
        if (EFI_ERROR(Efi)) return Rc95LdrIoError;
        if (Target != Output) memcpy(Output, Target, Chunk);
        Output += Chunk;
        Bytes -= Chunk;
        NativeLba += Chunk / V->BlockSize;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiUnmountBootOpticalVolume(RC95LDR_UEFI_OPTICAL_VOLUME *V)
{
    if (!V) return Rc95LdrInvalidParameter;
    Rc95LdrIso9660Unmount(&V->Iso);
    if (V->ScratchPages) {
        if (EFI_ERROR(V->BootServices->FreePages(V->ScratchBase,V->ScratchPages)))
            return Rc95LdrIoError;
    }
    memset(V,0,sizeof(*V));
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiMountBootOpticalVolume(const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_UEFI_OPTICAL_VOLUME *V, RC95LDR_VOLUME *Volume)
{
    EFI_BOOT_SERVICES *BS;
    EFI_HANDLE Source, *Handles = NULL;
    EFI_BLOCK_IO_PROTOCOL *Match = NULL;
    const uint8_t *SourcePath;
    size_t SourceLength, SourceCd, Prefix;
    UINTN Count = 0, I;
    UINT64 NativeCount;
    EFI_STATUS Efi;
    RC95LDR_STATUS Status;
    if (!Image || !V || !Volume || !Image->LoadedImage ||
        !Image->LoadedImage->DeviceHandle || !Image->BootServices)
        return Rc95LdrInvalidParameter;
    memset(V,0,sizeof(*V)); memset(Volume,0,sizeof(*Volume));
    BS = Image->BootServices;
    Source = Image->LoadedImage->DeviceHandle;
    if (!BS->HandleProtocol || !BS->LocateHandleBuffer || !BS->FreePool ||
        !BS->AllocatePages || !BS->FreePages)
        return Rc95LdrUnsupported;
    Status = OpticalPath(BS,Source,&SourcePath,&SourceLength,&SourceCd);
    if (Status != Rc95LdrSuccess) return Status;
    Prefix = SourceCd == SIZE_MAX ? SourceLength : SourceCd;
    if (!Prefix) return Rc95LdrNotFound;
    Efi = BS->LocateHandleBuffer(ByProtocol,&OpticalBlockGuid,NULL,&Count,&Handles);
    if (EFI_ERROR(Efi)) return Efi == EFI_NOT_FOUND ? Rc95LdrNotFound : Rc95LdrIoError;
    Status = Rc95LdrNotFound;
    if (!Handles || Count > OPTICAL_MAX_HANDLES) {
        Status = Count ? Rc95LdrOutOfBounds : Rc95LdrNotFound;
        goto Done;
    }
    for (I=0; I<Count; ++I) {
        EFI_BLOCK_IO_PROTOCOL *Block = NULL;
        const uint8_t *Path;
        size_t Length, Cd;
        EFI_BLOCK_IO_MEDIA *Media;
        if (SourceCd == SIZE_MAX && Handles[I] != Source) continue;
        if (OpticalPath(BS,Handles[I],&Path,&Length,&Cd)!=Rc95LdrSuccess ||
            Cd != SIZE_MAX || Length != Prefix || memcmp(Path,SourcePath,Prefix))
            continue;
        Efi = BS->HandleProtocol(Handles[I],&OpticalBlockGuid,(VOID **)&Block);
        if (EFI_ERROR(Efi) || !Block || !Block->ReadBlocks || !Block->Media)
            continue;
        Media = Block->Media;
        if (!Media->MediaPresent || Media->LogicalPartition ||
            (Media->BlockSize != 512u && Media->BlockSize != 1024u &&
             Media->BlockSize != ISO_BLOCK) ||
            (SourceCd == SIZE_MAX && (!Media->ReadOnly || Media->BlockSize != ISO_BLOCK)))
            continue;
        if (Match) { Status = Rc95LdrCorruptData; goto Done; }
        Match = Block;
        Status = Rc95LdrSuccess;
    }
Done:
    if (Handles && EFI_ERROR(BS->FreePool(Handles)))
        return Rc95LdrIoError;
    if (Status != Rc95LdrSuccess) return Status;
    if (Match->Media->LastBlock == UINT64_MAX ||
        (Match->Media->IoAlign && ((Match->Media->IoAlign & (Match->Media->IoAlign-1u)) ||
         Match->Media->IoAlign > OPTICAL_MAX_ALIGN)))
        return Rc95LdrUnsupported;
    NativeCount = Match->Media->LastBlock+1u;
    V->BootServices = BS; V->Block = Match;
    V->MediaId = Match->Media->MediaId;
    V->BlockSize = Match->Media->BlockSize;
    V->IoAlign = Match->Media->IoAlign;
    V->Device.DeviceContext = V;
    V->Device.BlockSize = ISO_BLOCK;
    V->Device.BlockCount = NativeCount / (ISO_BLOCK / V->BlockSize);
    V->Device.Read = OpticalRead;
    V->ScratchPages = (OPTICAL_BUFFER_BYTES+OPTICAL_MAX_ALIGN)/OPTICAL_PAGE_BYTES;
    Efi = BS->AllocatePages(AllocateAnyPages,EfiLoaderData,V->ScratchPages,&V->ScratchBase);
    if (EFI_ERROR(Efi)) {
        memset(V,0,sizeof(*V));
        return Efi == EFI_OUT_OF_RESOURCES ? Rc95LdrOutOfMemory : Rc95LdrIoError;
    }
    if (!V->ScratchBase || V->ScratchBase > UINTPTR_MAX -
        (OPTICAL_BUFFER_BYTES+OPTICAL_MAX_ALIGN-1u)) {
        Status = Rc95LdrOutOfBounds;
        goto Failed;
    }
    V->Scratch = (void *)(uintptr_t)((V->ScratchBase+OPTICAL_MAX_ALIGN-1u) &
        ~(uint64_t)(OPTICAL_MAX_ALIGN-1u));
    Status = Rc95LdrIso9660Mount(&V->Iso,&V->Device);
    if (Status == Rc95LdrSuccess)
        Status = Rc95LdrIso9660BindVolume(&V->Iso,Volume);
    if (Status == Rc95LdrSuccess) return Status;
Failed:
    (void)Rc95LdrUefiUnmountBootOpticalVolume(V);
    return Status;
}
