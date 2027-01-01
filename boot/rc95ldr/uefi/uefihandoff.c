/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    UEFI firmware exit and AMD64 kernel handoff
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "include/rc95ldruefihandoff.h"
#include "../winload/include/rc95ldrentry.h"
#include "include/rc95ldruefimemory.h"
#if !defined(_M_IX86) && !defined(__i386__)
#include "include/rc95ldruefiservices.h"
#endif
#if defined(_M_IX86) || defined(__i386__)
#include "rc95ldri386transfer.h"
#define RC95_UEFI_NATIVE_I386 1
#define RC95_UEFI_NATIVE_ARCH Rc95LdrNtArchI386
#define RC95_UEFI_BOOT_LIMIT RC95LDR_RC95_I386_BOOT_LIMIT
#else
#include "rc95ldramd64transfer.h"
#define RC95_UEFI_NATIVE_ARCH Rc95LdrNtArchAmd64
#define RC95_UEFI_BOOT_LIMIT RC95LDR_RC95_AMD64_BOOT_LIMIT
#endif
#if defined(RC95_UEFI_NATIVE_I386) || defined(_M_AMD64) || defined(_M_X64) || defined(_AMD64_) || defined(__x86_64__) || defined(__amd64__)
#define RC95_UEFI_NATIVE_X86 1
#endif
#include "rc95ldrrc95nativeprovider.h"
#include "rc95ldrresume.h"
#include <reactos/rc95ldr/efiruntime.h>
#include <limits.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

RC95LDR_STATUS
Rc95LdrUefiInitializeAmd64HandoffContext(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_NATIVE_ALLOCATION_SET *AllocationSet,
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Context)
{
#if !defined(RC95_UEFI_NATIVE_X86)
    (void)Image; (void)AllocationSet; (void)Context;
    return Rc95LdrUnsupported;
#else
    EFI_PHYSICAL_ADDRESS Address = RC95_UEFI_BOOT_LIMIT - 1u;
    UINTN Pages = (RC95LDR_UEFI_AMD64_MEMORY_MAP_CAPACITY +
                   EFI_PAGE_SIZE - 1u) / EFI_PAGE_SIZE;
    EFI_STATUS Status;
    RC95LDR_STATUS TrackStatus;

    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION ||
        !Image->ImageHandle || !Image->SystemTable ||
        !Image->BootServices ||
        Image->SystemTable->BootServices != Image->BootServices ||
        !Image->BootServices->AllocatePages ||
        !Image->BootServices->FreePages ||
        !AllocationSet || !Context)
        return Rc95LdrInvalidParameter;

    memset(Context, 0, sizeof(*Context));
    Status = Image->BootServices->AllocatePages(
        AllocateMaxAddress, EfiLoaderData, Pages, &Address);
    if (EFI_ERROR(Status))
        return Status == EFI_OUT_OF_RESOURCES ?
            Rc95LdrOutOfMemory : Rc95LdrIoError;

    /* The target AMD64 page tables use 48-bit canonical virtual addresses;
     * the EFI physical allocation is identity-mapped by the provider. */
    if (!Address || (Address & (EFI_PAGE_SIZE - 1u)) ||
        Address >= RC95_UEFI_BOOT_LIMIT ||
        (Pages * EFI_PAGE_SIZE) > RC95_UEFI_BOOT_LIMIT - Address) {
        (void)Image->BootServices->FreePages(Address, Pages);
        return Rc95LdrOutOfBounds;
    }

    TrackStatus = Rc95LdrUefiTrackMemoryMapBuffer(
        AllocationSet, (uint64_t)Address,
        (size_t)(Pages * EFI_PAGE_SIZE));
    if (TrackStatus != Rc95LdrSuccess) {
        (void)Image->BootServices->FreePages(Address, Pages);
        return TrackStatus;
    }

    Context->StructureSize = sizeof(*Context);
    Context->Version = RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION;
    Context->Image = Image;
    Context->MemoryMapBuffer = (VOID *)(UINTN)Address;
    Context->MemoryMapCapacity = Pages * EFI_PAGE_SIZE;
    Context->MemoryMapPages = Pages;
    Context->AllocationSet = AllocationSet;
    return Rc95LdrSuccess;
#endif
}

RC95LDR_STATUS
Rc95LdrUefiAttachAmd64HandoffContext(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_NATIVE_ALLOCATION_SET *AllocationSet,
    RC95LDR_WINLOAD_STARTUP *Startup,
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Context)
{
#if !defined(RC95_UEFI_NATIVE_X86)
    (void)Image; (void)AllocationSet; (void)Startup; (void)Context;
    return Rc95LdrUnsupported;
#else
    RC95LDR_STATUS Status;
    if (!Startup ||
        Startup->StructureSize <
            offsetof(RC95LDR_WINLOAD_STARTUP, FirmwareHandoffContext) +
            sizeof(Startup->FirmwareHandoffContext) ||
        Startup->Version != RC95LDR_STARTUP_ABI_VERSION ||
        Startup->Firmware != Rc95LdrFirmwareUefi)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrUefiInitializeAmd64HandoffContext(
        Image, AllocationSet, Context);
    if (Status != Rc95LdrSuccess)
        return Status;
    Startup->FirmwareHandoffContext = Context;
    return Rc95LdrSuccess;
#endif
}

void
Rc95LdrUefiReleaseAmd64HandoffContext(
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Context)
{
#if defined(RC95_UEFI_NATIVE_X86)
    if (Context && Context->StructureSize >= sizeof(*Context) &&
        Context->Image && Context->Image->BootServices &&
        Context->Image->BootServices->FreePages &&
        Context->MemoryMapBuffer && Context->MemoryMapPages) {
        EFI_PHYSICAL_ADDRESS Address =
            (EFI_PHYSICAL_ADDRESS)(UINTN)Context->MemoryMapBuffer;
        EFI_STATUS Status = Context->Image->BootServices->FreePages(
            Address, Context->MemoryMapPages);
        if (EFI_ERROR(Status))
            return; /* Keep the context and ledger entry for a safe retry. */
        if (Context->AllocationSet) {
            size_t i;
            for (i = 0; i < Context->AllocationSet->Count; ++i) {
                RC95LDR_NATIVE_ALLOCATION *Entry =
                    &Context->AllocationSet->Entries[i];
                if (Entry->Kind == RC95LDR_ALLOC_UEFI_MAP &&
                    Entry->PhysicalBase == (uint64_t)Address &&
                    Entry->Length == Context->MemoryMapCapacity) {
                    size_t remaining = Context->AllocationSet->Count - i - 1u;
                    if (remaining)
                        memmove(Entry, Entry + 1,
                            remaining * sizeof(*Entry));
                    --Context->AllocationSet->Count;
                    break;
                }
            }
        }
    }
#endif
    if (Context)
        memset(Context, 0, sizeof(*Context));
}

RC95LDR_STATUS
Rc95LdrUefiSetAmd64HandoffQuiesce(
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Context,
    RC95LDR_UEFI_HANDOFF_QUIESCE Quiesce,
    void *QuiesceContext)
{
    if (!Context || Context->StructureSize < sizeof(*Context) ||
        Context->Version != RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION ||
        (Quiesce && !QuiesceContext))
        return Rc95LdrInvalidParameter;
    Context->Quiesce = Quiesce;
    Context->QuiesceContext = QuiesceContext;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiBindAmd64Handoff(
    RC95LDR_WINLOAD_PLATFORM *Platform,
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Context)
{
#if !defined(RC95_UEFI_NATIVE_X86)
    (void)Platform; (void)Context;
    return Rc95LdrUnsupported;
#else
    if (!Platform ||
        Platform->StructureSize <
            offsetof(RC95LDR_WINLOAD_PLATFORM, FirmwareRuntimeServices) +
            sizeof(Platform->FirmwareRuntimeServices) ||
        Platform->Version != RC95LDR_WINLOAD_ABI_VERSION ||
        !Context || Context->StructureSize < sizeof(*Context) ||
        Context->Version != RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION ||
        !Context->Image || !Context->Image->SystemTable ||
        !Context->Image->SystemTable->RuntimeServices ||
        !Context->MemoryMapBuffer || !Context->MemoryMapCapacity ||
        !Context->MemoryMapPages || !Context->AllocationSet)
        return Rc95LdrInvalidParameter;

    Platform->ExitFirmwareAndValidatedHandoff =
        Rc95LdrUefiAmd64ValidatedHandoff;
    Platform->ExitFirmwareContext = Context;
    Platform->NativeAllocationSet = Context->AllocationSet;
    Platform->FirmwareSystemTable =
        (uint64_t)(uintptr_t)Context->Image->SystemTable;
    Platform->FirmwareRuntimeServices =
        (uint64_t)(uintptr_t)Context->Image->SystemTable->RuntimeServices;
    return Rc95LdrSuccess;
#endif
}

#if defined(RC95_UEFI_NATIVE_I386)
extern void Rc95LdrI386TransferHalt(void);
#else
extern void Rc95LdrAmd64HaltForever(void);
#endif

static void
UefiHandoffFatal(void)
{
#if defined(RC95_UEFI_NATIVE_I386)
    Rc95LdrI386TransferHalt();
#else
    Rc95LdrAmd64HaltForever();
#endif
}

#if defined(RC95_UEFI_NATIVE_X86)
/* Exactly one physical-mode call after ExitBootServices. The inactive
 * kernel root has the virtual mappings, but the call uses firmware's root. */
static void
Rc95LdrUefiActivateRuntime(RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
                           VOID *Map, UINTN Size, UINTN Stride, UINT32 Version)
{
    RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
        (void *)(uintptr_t)Handoff->LoaderBlockAddress;
    EFI_RUNTIME_SERVICES *Runtime =
        (void *)(uintptr_t)Handoff->FirmwareRuntimeServices;
    EFI_STATUS Status;
#if defined(RC95_UEFI_NATIVE_I386)
    const int Amd64 = 0;
    const unsigned Flag = RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME;
    const unsigned MinSize = RC95_EFI_RUNTIME_MIN_SIZE;
    if (Rc95LdrMapI386EfiRuntime(Handoff, Map, Size, Stride) != Rc95LdrSuccess)
        goto DisableRuntime;
#else
    const int Amd64 = 1;
    const unsigned Flag = RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME;
    const unsigned MinSize = RC95_EFI_AMD64_RUNTIME_MIN_SIZE;
    int Amd64Mapped = 0;
    if (Rc95LdrMapAmd64EfiRuntime(Handoff, Map, Size, Stride) != Rc95LdrSuccess)
        goto DisableRuntime;
    Amd64Mapped = 1;
#endif
    if (!Rc95EfiResolveRuntimeEx(Map, Size, Stride, (uintptr_t)Runtime,
            MinSize, 0, 0, Amd64) ||
        Runtime->Hdr.Signature != RC95_EFI_TABLE_SIGNATURE ||
        Runtime->Hdr.HeaderSize < MinSize ||
        !Rc95EfiResolveRuntimeEx(Map, Size, Stride,
            (uintptr_t)Runtime->SetVirtualAddressMap, 1, 1, 0, Amd64))
        goto DisableRuntime;
#if !defined(RC95_UEFI_NATIVE_I386)
    /* Optional runtime services must not make an otherwise valid kernel
       transfer fatal. Validate the complete graph and the newly populated
       runtime PTEs before the irreversible firmware virtual-mode call. */
    Block->Flags |= Flag;
    if (!Rc95LdrRc95UpdateNt6Firmware(Block, Handoff->LoaderBlockSize) ||
        Rc95LdrAmd64PreflightTransfer(Handoff) != Rc95LdrSuccess) {
        Block->Flags &= ~Flag;
        goto DisableRuntime;
    }
#endif
    Status = Runtime->SetVirtualAddressMap(Size, Stride, Version, Map);
    if (Status == EFI_SUCCESS) {
        Block->Flags |= Flag;
        if (!Rc95LdrRc95UpdateNt6Firmware(Block, Handoff->LoaderBlockSize))
            UefiHandoffFatal();
        return;
    }
DisableRuntime:
    Block->Flags &= ~Flag;
    if (!Rc95LdrRc95UpdateNt6Firmware(Block, Handoff->LoaderBlockSize))
        UefiHandoffFatal();
    /* No retry or boot-service call after exit. The OS can still boot
     * with runtime-variable services explicitly unavailable. */
#if defined(RC95_UEFI_NATIVE_I386)
    Rc95LdrDiscardI386EfiRuntimeTables(Handoff);
#else
    /* An unsuccessful preflight never writes leaves. Do not clear a
       custom provider's slot unless we proved exclusive ownership. */
    if (Amd64Mapped) Rc95LdrDiscardAmd64EfiRuntimeTables(Handoff);
#endif
    if (Rc95EfiMapSizeValid(Size, Stride)) {
        UINTN Offset;
        uint64_t Zero = 0;
        for (Offset = 0; Offset < Size; Offset += Stride)
            memcpy((uint8_t *)Map + Offset + 16, &Zero, 8);
    }
}

#endif /* RC95_UEFI_NATIVE_X86 */

#if defined(RC95_UEFI_NATIVE_X86) && !defined(RC95_UEFI_NATIVE_I386)
/* The native preparation provider adds the firmware display as a direct
 * child of its firmware bus only when graphics are enabled. Do not turn a
 * disabled graphics policy back on in the handoff diagnostics. The native
 * graph has already passed the read-only AMD64 transfer preflight. */
static int
UefiHandoffHasBootDisplay(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
        (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
    const RC95LDR_RC95_CONFIG_NODE *Root, *Bus, *Display;
    Root = (const void *)(uintptr_t)Block->ConfigurationRoot;
    for (Bus = (const void *)(uintptr_t)Root->FirstChild; Bus;
         Bus = (const void *)(uintptr_t)Bus->NextSibling) {
        for (Display = (const void *)(uintptr_t)Bus->FirstChild; Display;
             Display = (const void *)(uintptr_t)Display->NextSibling) {
            if (Display->Class == 4u && Display->Type == 19u &&
                Display->Identifier &&
                Display->IdentifierLength >= sizeof("RC95 Firmware Framebuffer") - 1u &&
                !memcmp((const void *)(uintptr_t)Display->Identifier,
                        "RC95 Firmware Framebuffer",
                        sizeof("RC95 Firmware Framebuffer") - 1u))
                return 1;
        }
    }
    return 0;
}

/* GOP is queried while boot services are live. Subsequent markers draw
 * directly into the saved surface, never call GOP or other EFI protocols,
 * and are emitted only until the native transfer replaces CR3. */
static void
UefiHandoffProgress(const RC95LDR_BGFX_FRAMEBUFFER *Framebuffer,
                    const char *Message, int Failed)
{
    uint32_t X, Y, Scale;
    if (!Framebuffer->Base || Framebuffer->Width < 160u ||
        Framebuffer->Height < 64u)
        return;
    Scale = Framebuffer->Width >= 1024u ? 2u : 1u;
    X = Framebuffer->Width / 8u;
    Y = Framebuffer->Height - 24u * Scale;
    (void)Rc95LdrBgfxRectangle(Framebuffer, X, Y,
        Framebuffer->Width - X, 12u * Scale, 0);
    (void)Rc95LdrBgfxText(Framebuffer, X, Y, Message,
        Failed ? 0xff6060u : 0xaab8c8u, 0, Scale);
}
#endif

EFI_STATUS
Rc95LdrUefiAmd64ExitBootServicesAndTransfer(
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
    VOID *MemoryMapBuffer,
    UINTN MemoryMapCapacity)
{
    UINTN MapSize = 0, DescriptorSize = 0, MapKey = 0;
    UINT32 DescriptorVersion = 0;
    int ExitAttempted = 0;
    EFI_STATUS Status;
    uint64_t SystemTableAddress, RuntimeServicesAddress;
#if defined(RC95_UEFI_NATIVE_X86) && !defined(RC95_UEFI_NATIVE_I386)
    RC95LDR_BGFX_FRAMEBUFFER Framebuffer;
    memset(&Framebuffer, 0, sizeof(Framebuffer));
#endif

#if !defined(RC95_UEFI_NATIVE_X86)
    (void)Image; (void)Handoff; (void)MemoryMapBuffer;
    (void)MemoryMapCapacity;
    return EFI_UNSUPPORTED;
#else
    if (!Image || Image->StructureSize < sizeof(*Image) ||
        Image->Version != RC95LDR_UEFI_ENTRY_VERSION ||
        !Image->ImageHandle || !Image->SystemTable ||
        !Image->SystemTable->RuntimeServices || !Handoff ||
        Handoff->Firmware != Rc95LdrFirmwareUefi ||
        Handoff->Architecture != RC95_UEFI_NATIVE_ARCH ||
        !MemoryMapBuffer || !MemoryMapCapacity ||
        ((uintptr_t)MemoryMapBuffer & 7u))
        return EFI_INVALID_PARAMETER;

    SystemTableAddress = (uint64_t)(uintptr_t)Image->SystemTable;
    RuntimeServicesAddress =
        (uint64_t)(uintptr_t)Image->SystemTable->RuntimeServices;

#if defined(RC95_UEFI_NATIVE_I386)
    if (Rc95LdrI386PreflightTransfer(Handoff) != Rc95LdrSuccess)
        return EFI_INVALID_PARAMETER;
#else
    /* CR4.LA57 cannot be cleared while long-mode paging is active.
       Match active firmware paging depth to the kernel ABI selected at
       configure time so we never interpret a PML5 root as PML4 or vice versa. */
#if defined(_AMD64_LA57_)
    if ((Rc95LdrAmd64ReadCr4() & (UINT64_C(1) << 12)) == 0)
        return EFI_UNSUPPORTED;
#else
    if (Rc95LdrAmd64ReadCr4() & (UINT64_C(1) << 12))
        return EFI_UNSUPPORTED;
#endif

    /* Validate the actual inactive root and frame before the irreversible
       exit, without translating or mutating any loader-block pointers. */
    if (Rc95LdrAmd64PreflightTransfer(Handoff) != Rc95LdrSuccess)
        return EFI_INVALID_PARAMETER;
#endif

#if !defined(RC95_UEFI_NATIVE_I386)
    if (Handoff->OsFamily == Rc95LdrOsRc95 &&
        UefiHandoffHasBootDisplay(Handoff)) {
        const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
            (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
        if (Rc95LdrUefiQueryFramebuffer(Image, &Framebuffer) != Rc95LdrSuccess ||
            !Rc95LdrRc95OwnedPhysicalRange(Block,
                (uintptr_t)Framebuffer.Base, Framebuffer.Size,
                RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT))
            memset(&Framebuffer, 0, sizeof(Framebuffer));
    }
    UefiHandoffProgress(&Framebuffer, "UEFI: exiting boot services", 0);
#endif
    Status = Rc95LdrUefiExitBootServicesEx(Image->SystemTable,
        Image->ImageHandle, MemoryMapBuffer, MemoryMapCapacity,
        &MapSize, &DescriptorSize, &DescriptorVersion, &MapKey, &ExitAttempted);
    if (EFI_ERROR(Status)) {
        if (ExitAttempted) {
#if !defined(RC95_UEFI_NATIVE_I386)
            UefiHandoffProgress(&Framebuffer, "UEFI: ExitBootServices failed", 1);
#endif
            UefiHandoffFatal();
        }
        return Status;
    }

#if !defined(RC95_UEFI_NATIVE_I386)
    /* Boot services and their interrupt handlers are no longer available.
       Do not wait for the eventual CR3 switch to mask interrupts. */
    Rc95LdrAmd64DisableInterrupts();
#endif
    if (MapSize > MemoryMapCapacity || MapSize > UINT32_MAX || DescriptorSize > UINT32_MAX ||
        !DescriptorSize || DescriptorVersion != EFI_MEMORY_DESCRIPTOR_VERSION) {
#if !defined(RC95_UEFI_NATIVE_I386)
        UefiHandoffProgress(&Framebuffer, "UEFI: invalid final memory map", 1);
#endif
        UefiHandoffFatal();
    }

    Handoff->FirmwareSystemTable = SystemTableAddress;
    Handoff->FirmwareRuntimeServices = RuntimeServicesAddress;
    Handoff->FirmwareMemoryMap = (uint64_t)(uintptr_t)MemoryMapBuffer;
    Handoff->FirmwareMemoryMapSize = (UINT32)MapSize;
    Handoff->FirmwareMemoryMapDescriptorSize = (UINT32)DescriptorSize;

    if (Handoff->OsFamily == Rc95LdrOsRc95) {
        RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
            (void *)(uintptr_t)Handoff->LoaderBlockAddress;
        Block->FirmwareMap = (RC95LDR_RC95_PTR)Handoff->FirmwareMemoryMap;
        Block->FirmwareMapSize = Handoff->FirmwareMemoryMapSize;
        Block->FirmwareMapDescriptorSize = Handoff->FirmwareMemoryMapDescriptorSize;
    }
    if (Rc95LdrValidateKernelHandoff(Handoff) != Rc95LdrSuccess) {
#if !defined(RC95_UEFI_NATIVE_I386)
        UefiHandoffProgress(&Framebuffer, "UEFI: final handoff validation failed", 1);
#endif
        UefiHandoffFatal();
    }
#if !defined(RC95_UEFI_NATIVE_I386)
    /* Revalidate against the final map before runtime activation changes
       firmware state. The pre-exit map may no longer have the same size. */
    if (Rc95LdrAmd64PreflightTransfer(Handoff) != Rc95LdrSuccess) {
        UefiHandoffProgress(&Framebuffer, "UEFI: final AMD64 mappings invalid", 1);
        UefiHandoffFatal();
    }
    UefiHandoffProgress(&Framebuffer, "UEFI: activating runtime services", 0);
#endif

    (void)MapKey;
    if (Handoff->OsFamily == Rc95LdrOsRc95)
        Rc95LdrUefiActivateRuntime(Handoff, MemoryMapBuffer, MapSize,
                                  DescriptorSize, DescriptorVersion);
#if defined(RC95_UEFI_NATIVE_I386)
    (void)Rc95LdrI386TransferKernel(Handoff);
#else
    UefiHandoffProgress(&Framebuffer, "UEFI: entering AMD64 kernel", 0);
    (void)Rc95LdrAmd64TransferKernel(Handoff);
    UefiHandoffProgress(&Framebuffer, "UEFI: AMD64 transfer rejected", 1);
#endif
    UefiHandoffFatal();
    return EFI_ABORTED;
#endif
}

RC95LDR_STATUS
Rc95LdrUefiAmd64ValidatedHandoff(
    void *Context, RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *Provider =
        (RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *)Context;
    EFI_STATUS Status;

    if (!Provider || Provider->StructureSize < sizeof(*Provider) ||
        Provider->Version != RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION ||
        !Provider->Image || !Provider->MemoryMapBuffer ||
        !Provider->MemoryMapCapacity || !Handoff)
        return Rc95LdrInvalidParameter;

    /* Close provider-owned files/protocols before entering the strict final
     * GetMemoryMap -> ExitBootServices sequence. A failed quiesce is still
     * recoverable because boot services have not yet been exited. */
    if (Provider->Quiesce) {
        Status = Provider->Quiesce(Provider->QuiesceContext);
        if (Status != Rc95LdrSuccess)
            return Status;
        Provider->Quiesce = NULL;
        Provider->QuiesceContext = NULL;
    }

    Status = Rc95LdrUefiAmd64ExitBootServicesAndTransfer(
        Provider->Image, Handoff,
        Provider->MemoryMapBuffer, Provider->MemoryMapCapacity);
    if (Status == EFI_OUT_OF_RESOURCES) return Rc95LdrOutOfMemory;
    if (Status == EFI_INVALID_PARAMETER) return Rc95LdrInvalidParameter;
    if (Status == EFI_UNSUPPORTED) return Rc95LdrUnsupported;
    if (Status == EFI_BUFFER_TOO_SMALL) return Rc95LdrBufferTooSmall;
    return Rc95LdrIoError;
}

RC95LDR_STATUS Rc95LdrUefiBindHiberHandoff(
    RC95LDR_WINLOAD_PLATFORM *p,RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *c,
    RC95LDR_UEFI_HANDOFF_QUIESCE isolation,void *opaque)
{
    if(!p||p->StructureSize<sizeof(*p)||!c||c->StructureSize<sizeof(*c)||
       c->Version!=RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION||
       !c->Image||!c->MemoryMapBuffer||!c->MemoryMapCapacity||!c->Quiesce||
       !isolation||!p->AllocateHiberArenaAt)return Rc95LdrInvalidParameter;
    c->HiberIsolation=isolation;c->HiberIsolationContext=opaque;
    p->ExitHiberFirmwareAndTransfer=Rc95LdrUefiHiberHandoff;
    p->HiberFirmwareContext=c;
    p->HiberMaxPhysical=RC95_UEFI_BOOT_LIMIT;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrUefiHiberHandoff(void *opaque,uint64_t entry,uint64_t env)
{
#if defined(RC95_UEFI_NATIVE_X86)
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT *c=opaque;
    EFI_STATUS e;
    UINTN bytes=0,desc=0,key=0;
    UINT32 version=0;
    int attempted=0;
    RC95LDR_STATUS s;
    if(!c||c->StructureSize<sizeof(*c)||
       c->Version!=RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT_VERSION||
       !c->Image||c->Image->StructureSize<sizeof(*c->Image)||
       c->Image->Version!=RC95LDR_UEFI_ENTRY_VERSION||
       !c->Image->SystemTable||!c->Image->ImageHandle||
       !c->MemoryMapBuffer||!c->MemoryMapCapacity||
       !c->Quiesce||!c->HiberIsolation||!env||
       env>RC95_UEFI_BOOT_LIMIT-4096u||entry!=env+4096u||
       (env&4095u))return Rc95LdrInvalidParameter;
    s=c->Quiesce(c->QuiesceContext);
    if(s!=Rc95LdrSuccess)return s;
    c->Quiesce=NULL;c->QuiesceContext=NULL;
    e=Rc95LdrUefiExitBootServicesEx(c->Image->SystemTable,c->Image->ImageHandle,
        c->MemoryMapBuffer,c->MemoryMapCapacity,&bytes,&desc,&version,&key,&attempted);
    if(EFI_ERROR(e)) {
        /* Once an exit attempt has been made, EFI permits no general
         * service cleanup. Do not return into the loader allocator. */
        if(attempted)for(;;)UefiHandoffFatal();
        return e==EFI_BUFFER_TOO_SMALL?Rc95LdrBufferTooSmall:Rc95LdrIoError;
    }
#if defined(_MSC_VER)
    _disable();
#elif defined(__i386__) || defined(__x86_64__)
    __asm__ volatile("cli" ::: "memory");
#endif
    if(c->HiberIsolation(c->HiberIsolationContext)!=Rc95LdrSuccess)
        for(;;)UefiHandoffFatal();
    Rc95LdrHiberEnterEnvironment(entry,env);
#else
    (void)opaque;(void)entry;(void)env;
    return Rc95LdrUnsupported;
#endif
}
