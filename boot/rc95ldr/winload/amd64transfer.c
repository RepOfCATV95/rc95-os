/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate and perform the AMD64 kernel transition
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/rc95ldr/efiruntime.h>
#include "rc95ldramd64transfer.h"
#include "rc95ldrrc95nativeprovider.h"
#include <stdint.h>
#include <stddef.h>

#if !defined(_M_AMD64) && !defined(_M_X64) && !defined(_AMD64_) && !defined(__x86_64__) && !defined(__amd64__)
#error This source is only valid for native AMD64 builds.
#endif

static int
Rc95LdrAmd64IsCanonical(uint64_t Address)
{
    uint64_t Upper = Address >> 48;
    return ((Address & (UINT64_C(1) << 47)) != 0)
        ? Upper == UINT64_C(0xffff) : Upper == 0;
}

static int
Rc95LdrAmd64IsCanonicalRange(uint64_t Base, uint64_t Size)
{
    if (!Size || Base > UINT64_MAX - (Size - 1u))
        return 0;
    return Rc95LdrAmd64IsCanonical(Base) &&
        Rc95LdrAmd64IsCanonical(Base + Size - 1u) &&
        ((Base ^ (Base + Size - 1u)) & (UINT64_C(1) << 47)) == 0;
}

typedef char RC95LDR_AMD64_FRAME_RSP_OFFSET_CHECK[
    (offsetof(RC95LDR_AMD64_REGISTER_FRAME, Rsp) == 56u) ? 1 : -1];
typedef char RC95LDR_AMD64_FRAME_RIP_OFFSET_CHECK[
    (offsetof(RC95LDR_AMD64_REGISTER_FRAME, Rip) == 128u) ? 1 : -1];
typedef char RC95LDR_AMD64_FRAME_SIZE_CHECK[
    (sizeof(RC95LDR_AMD64_REGISTER_FRAME) >= 144u) ? 1 : -1];

/* Implemented by transfer.S; it changes CR3 and abandons the caller forever. */
extern void Rc95LdrAmd64TransferValidated(
    const RC95LDR_AMD64_REGISTER_FRAME *Frame,
    uint64_t PageTableRoot, uint32_t EnableNx, uint32_t TextTrace);
extern void Rc95LdrAmd64HaltForever(void);
extern const unsigned char Rc95LdrAmd64TransferEnd;

/* The native baseline builder keeps all paging structures in one contiguous
 * LoaderMemoryData allocation. Check the actual inactive root before
 * abandoning the current address space, not merely address canonicality. */
#define AMD64_PT_ADDRESS UINT64_C(0x000ffffffffff000)
#define AMD64_PT_NX      (UINT64_C(1) << 63)

static int
Rc95Amd64RangeMapped(uint64_t Root, uint64_t ArenaBase, uint64_t ArenaEnd,
    uint64_t Va, uint64_t Pa, uint64_t Size, int Writable, int Executable)
{
    uint64_t End;
    if (!Size || Va > UINT64_MAX - (Size - 1u) ||
        Pa > UINT64_MAX - (Size - 1u) || (Va & 0xfffu) != (Pa & 0xfffu))
        return 0;
    End = Va + Size - 1u;
    Va &= ~UINT64_C(0xfff);
    Pa &= ~UINT64_C(0xfff);
    for (;;) {
        uint64_t Table = Root, Entry, Mapped = 0;
        unsigned Shift;
        for (Shift = 39; ; Shift -= 9) {
            if (Table < ArenaBase || Table >= ArenaEnd ||
                (Table & 0xfffu) || ArenaEnd - Table < 4096u)
                return 0;
            Entry = ((const uint64_t *)(uintptr_t)Table)[(Va >> Shift) & 511u];
            if (!(Entry & 1u) || (Entry & 4u) ||
                (Writable && !(Entry & 2u)) ||
                (Executable && (Entry & AMD64_PT_NX)))
                return 0;
            if (Shift == 12) {
                Mapped = Entry & AMD64_PT_ADDRESS;
                break;
            }
            if (Entry & 0x80u) {
                if (Shift != 21) return 0;
                Mapped = (Entry & UINT64_C(0x000fffffffe00000)) |
                    (Va & UINT64_C(0x1ff000));
                break;
            }
            Table = Entry & AMD64_PT_ADDRESS;
        }
        if (Mapped != Pa) return 0;
        if (End - Va < 4096u) return 1;
        Va += 4096u;
        Pa += 4096u;
    }
}

static int
Rc95Amd64ValidateNativeMappings(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
    const RC95LDR_AMD64_REGISTER_FRAME *Frame, uint64_t StackEnd)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
        (const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)(uintptr_t)Handoff->LoaderBlockAddress;
    const void *KernelBlock;
    uintptr_t Link;
    uintptr_t TransferStart = (uintptr_t)Rc95LdrAmd64TransferValidated;
    uintptr_t TransferEnd = (uintptr_t)&Rc95LdrAmd64TransferEnd;
    uint64_t Root = Handoff->PageTableRoot, Base = 0, End = 0;
    uint64_t Bias = RC95LDR_RC95_AMD64_BOOT_BASE;
    uint32_t i;

    if (!Rc95LdrValidateRc95NativeLoaderBlock(Block, Handoff->LoaderBlockSize,
                                             &KernelBlock))
        return 0;
    if (Block->KernelEntry != Handoff->KernelEntry ||
        !Rc95LdrRc95OwnedPhysicalRange(Block, Handoff->LoaderBlockAddress,
            Handoff->LoaderBlockSize, RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(Block, Handoff->StackBase,
            Handoff->StackSize, RC95LDR_RC95_MEMORY_LOADER_STACK) ||
        (!Rc95LdrRc95OwnedPhysicalRange(Block, Handoff->RegisterFrameAddress,
             sizeof(*Frame), LoaderOsloaderHeap) &&
         !Rc95LdrRc95OwnedPhysicalRange(Block, Handoff->RegisterFrameAddress,
             sizeof(*Frame), RC95LDR_RC95_MEMORY_DATA)))
        return 0;
    Link = Block->MemoryDescriptorListHead.Flink;
    for (i = 0; i < Block->MemoryRangeCount; ++i) {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
            (const RC95LDR_RC95_MEMORY_DESCRIPTOR *)(Link -
                offsetof(RC95LDR_RC95_MEMORY_DESCRIPTOR, ListEntry));
        if (Range->MemoryType == RC95LDR_RC95_MEMORY_DATA &&
            Range->BasePage <= Root / 4096u &&
            Root / 4096u - Range->BasePage < Range->PageCount &&
            Range->BasePage < RC95LDR_RC95_AMD64_BOOT_LIMIT / 4096u &&
            Range->PageCount <= RC95LDR_RC95_AMD64_BOOT_LIMIT / 4096u - Range->BasePage) {
            Base = (uint64_t)Range->BasePage * 4096u;
            End = Base + (uint64_t)Range->PageCount * 4096u;
            break;
        }
        Link = Range->ListEntry.Flink;
    }
    if (!End || (((const uint64_t *)(uintptr_t)Root)[0x1ed] &
                 (AMD64_PT_ADDRESS | 0x87u)) != (Root | 3u) ||
        Frame->Rip < Bias || Frame->Rip - Bias >= RC95LDR_RC95_AMD64_BOOT_LIMIT ||
        StackEnd > RC95LDR_RC95_AMD64_BOOT_LIMIT ||
        Handoff->LoaderBlockAddress >= RC95LDR_RC95_AMD64_BOOT_LIMIT ||
        Handoff->LoaderBlockSize > RC95LDR_RC95_AMD64_BOOT_LIMIT - Handoff->LoaderBlockAddress)
        return 0;
#define CHECK(Va, Pa, Size, Write, Exec) \
    Rc95Amd64RangeMapped(Root, Base, End, (Va), (Pa), (Size), (Write), (Exec))
    if (Block->Flags & RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME) {
        const uint8_t *Map = (const void *)(uintptr_t)Block->FirmwareMap;
        size_t Offset;
        if (!CHECK(Bias + Block->FirmwareMap, Block->FirmwareMap,
                   Block->FirmwareMapSize, 0, 0))
            return 0;
        for (Offset = 0; Offset < Block->FirmwareMapSize;
             Offset += Block->FirmwareMapDescriptorSize) {
            RC95_EFI_DESCRIPTOR D;
            uint64_t Bytes;
            Rc95EfiReadDescriptor(Map + Offset, &D);
            if (!(D.Attribute & RC95_EFI_RUNTIME)) continue;
            if (!Rc95EfiRuntimeExtentEx(&D, &Bytes, 1) ||
                !CHECK(D.Virtual, D.Physical, Bytes,
                    !(D.Attribute & (RC95_EFI_RO | RC95_EFI_WP)),
                    D.Type == RC95_EFI_CODE))
                return 0;
        }
    }
    /* CR3 can change on any instruction boundary, including a page split.
       Validate every byte of the transition and fatal return code. */
    return TransferEnd > TransferStart &&
           CHECK(TransferStart, TransferStart, TransferEnd - TransferStart, 0, 1) &&
           CHECK((uintptr_t)Frame, (uintptr_t)Frame, sizeof(*Frame), 1, 0) &&
           CHECK(Bias + Handoff->StackBase, Handoff->StackBase,
                 Handoff->StackSize, 1, 0) &&
           CHECK(Bias + Handoff->LoaderBlockAddress, Handoff->LoaderBlockAddress,
                 Handoff->LoaderBlockSize, 1, 0) &&
           CHECK(Bias + Block->SystemHive, Block->SystemHive,
                 Block->SystemHiveAllocationSize, 1, 0) &&
           CHECK(Bias + Block->ConfigurationRootBase, Block->ConfigurationRootBase,
                 Block->ConfigurationRootSize, 1, 0) &&
           CHECK(Bias + Block->NlsData, Block->NlsData, Block->NlsDataSize, 1, 0) &&
           CHECK(Bias + Block->ArcDiskInformation, Block->ArcDiskInformation,
                 Block->ArcDiskInformationSize, 1, 0) &&
           CHECK(Frame->Rip, Frame->Rip - Bias, 1, 0, 1) &&
           (Handoff->Firmware != Rc95LdrFirmwareBios ||
            CHECK(RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL,
                  RC95LDR_RC95_AMD64_BOOT_VGA_PHYSICAL, 4096u, 1, 0));
#undef CHECK
}

static RC95LDR_STATUS
Rc95LdrAmd64TransferInternal(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff, int Transfer)
{
    const RC95LDR_AMD64_REGISTER_FRAME *Frame;
    const RC95LDR_RC95_CPU_STATE *CpuState = NULL;
    const RC95LDR_RC95_ARCH_STATE *ArchState = NULL;
    uint64_t StackEnd;
    uint64_t ProcessorStateBase, ProcessorStateSize;
    uint64_t SchedulerStateBase, SchedulerStateSize;
    uint32_t EnableNx = 0, TextTrace = 0;

    if (!Handoff ||
        Handoff->Architecture != Rc95LdrNtArchAmd64 ||
        (Handoff->Firmware != Rc95LdrFirmwareBios &&
         Handoff->Firmware != Rc95LdrFirmwareUefi))
        return Rc95LdrInvalidParameter;

    /* Never allow the transfer stub to become an alternate validation path. */
    {
        RC95LDR_STATUS Status = Rc95LdrValidateKernelHandoff(Handoff);
        if (Status != Rc95LdrSuccess)
            return Status;
    }

    /* RC95-OS's typed CPU record is the source of truth for NX capability.
     * The page-table builder emits NX PTEs only for this AMD64 path, and the
     * transfer stub enables EFER.NXE before installing that CR3. */
    if (Handoff->OsFamily == Rc95LdrOsRc95) {
        if (!Handoff->CpuState || !Handoff->ArchitectureState ||
            Handoff->CpuState > UINTPTR_MAX - sizeof(*CpuState) ||
            Handoff->ArchitectureState > UINTPTR_MAX - sizeof(*ArchState))
            return Rc95LdrInvalidParameter;
        CpuState = (const RC95LDR_RC95_CPU_STATE *)(uintptr_t)Handoff->CpuState;
        ArchState = (const RC95LDR_RC95_ARCH_STATE *)(uintptr_t)
            Handoff->ArchitectureState;
        if (CpuState->Signature != RC95LDR_RC95_CPU_SIGNATURE ||
            CpuState->Size < sizeof(*CpuState) ||
            CpuState->Version != RC95LDR_RC95_CPU_INFO_VERSION ||
            CpuState->PagingMode != RC95LDR_CPU_PAGING_AMD64 ||
            CpuState->VirtualAddressBits != 48u ||
            CpuState->PhysicalAddressBits < 32u ||
            CpuState->PhysicalAddressBits > 52u ||
            CpuState->InitialInstructionPointer != Handoff->KernelEntry ||
            ArchState->Signature != RC95LDR_RC95_ARCH_SIGNATURE ||
            ArchState->Size < sizeof(*ArchState) || ArchState->Version != 2u ||
            ArchState->Architecture != Rc95LdrNtArchAmd64 ||
            ArchState->PagingMode != CpuState->PagingMode ||
            ArchState->VirtualAddressBits != CpuState->VirtualAddressBits ||
            ArchState->PhysicalAddressBits != CpuState->PhysicalAddressBits ||
            ArchState->FeatureFlags != CpuState->FeatureFlags ||
            ArchState->PageTableRoot != Handoff->PageTableRoot ||
            ArchState->KernelEntry != Handoff->KernelEntry ||
            ArchState->LoaderBlock != Handoff->LoaderBlockAddress ||
            ArchState->StackBase != Handoff->StackBase ||
            ArchState->StackSize != Handoff->StackSize ||
            ArchState->I386BootTables || ArchState->I386BootTablesVirtual ||
            ArchState->I386BootTablesSize || ArchState->ReservedI386 ||
            ArchState->I386PageTableBase || ArchState->I386PageTableBytes)
            return Rc95LdrInvalidImage;
        EnableNx = ((CpuState->FeatureFlags & RC95LDR_CPU_FEATURE_NX) &&
            (CpuState->FeatureFlags & RC95LDR_CPU_FEATURE_MSR)) ? 1u : 0u;
    }
    /* RC95-OS does not use the Windows KPCR/KPRCB ABI. Its two
     * independently allocated kernel-owned records occupy the same typed
     * processor-control union storage but have distinct RC95 field names. */
    if (Handoff->OsFamily == Rc95LdrOsRc95) {
        ProcessorStateBase =
            Handoff->ProcessorControl.Rc95Amd64.PerCpuDataAddress;
        ProcessorStateSize =
            Handoff->ProcessorControl.Rc95Amd64.PerCpuDataSize;
        SchedulerStateBase =
            Handoff->ProcessorControl.Rc95Amd64.SchedulerStateAddress;
        SchedulerStateSize =
            Handoff->ProcessorControl.Rc95Amd64.SchedulerStateSize;
    } else {
        ProcessorStateBase = Handoff->ProcessorControl.Amd64.PcrAddress;
        ProcessorStateSize = Handoff->ProcessorControl.Amd64.PcrSize;
        SchedulerStateBase = Handoff->ProcessorControl.Amd64.PrcbAddress;
        SchedulerStateSize = Handoff->ProcessorControl.Amd64.PrcbSize;
    }

    if (!(Handoff->CompletedRequirements & RC95LDR_HANDOFF_REGISTER_FRAME) ||
        Handoff->RegisterFrameSize < sizeof(*Frame) ||
        Handoff->RegisterFrameAddress > UINTPTR_MAX ||
        Handoff->PageTableRoot > UINTPTR_MAX ||
        (Handoff->PageTableRoot & UINT64_C(0xfff)) != 0 ||
        (Handoff->RegisterFrameAddress & 0xfu) != 0 ||
        Handoff->RegisterFrameSize > UINTPTR_MAX -
            Handoff->RegisterFrameAddress ||
        !Rc95LdrAmd64IsCanonicalRange(Handoff->RegisterFrameAddress,
            Handoff->RegisterFrameSize) ||
        !Rc95LdrAmd64IsCanonicalRange(Handoff->KernelBase,
            Handoff->KernelSize) ||
        !Rc95LdrAmd64IsCanonical(Handoff->KernelEntry) ||
        !Rc95LdrAmd64IsCanonical(Handoff->HalBase) ||
        !Rc95LdrAmd64IsCanonicalRange(Handoff->LoaderBlockAddress,
            Handoff->LoaderBlockSize) ||
        !Rc95LdrAmd64IsCanonicalRange(Handoff->StackBase,
            Handoff->StackSize) ||
        !Rc95LdrAmd64IsCanonicalRange(ProcessorStateBase,
            ProcessorStateSize) ||
        !Rc95LdrAmd64IsCanonicalRange(SchedulerStateBase,
            SchedulerStateSize))
        return Rc95LdrOutOfBounds;

    if (Handoff->StackSize < 48u ||
        Handoff->StackBase > UINT64_MAX - Handoff->StackSize)
        return Rc95LdrOutOfBounds;
    StackEnd = Handoff->StackBase + Handoff->StackSize;
    if (!Rc95LdrAmd64IsCanonical(StackEnd - 1u) ||
        Handoff->StackBase > UINT64_MAX - 48u)
        return Rc95LdrOutOfBounds;

    Frame = (const RC95LDR_AMD64_REGISTER_FRAME *)(uintptr_t)
        Handoff->RegisterFrameAddress;

    if (Frame->Rip != Handoff->KernelEntry ||
        Frame->Rcx != Handoff->LoaderBlockAddress ||
        (CpuState && (Frame->Rsp != CpuState->InitialStackPointer ||
                      Frame->Rsp != ArchState->StackPointer)) ||
        Frame->Cs != 0x10u || Frame->Ss != 0x18u ||
        Frame->Rsp < Handoff->StackBase + 48u ||
        Frame->Rsp > StackEnd ||
        (Frame->Rsp & 0xfu) != 0 ||
        !Rc95LdrAmd64IsCanonical(Frame->Rsp) ||
        (Frame->RFlags & UINT64_C(2)) == 0)
        return Rc95LdrInvalidParameter;

    /*
     * The frame and all target objects must remain mapped after CR3 changes.
     * Native RC95 also checks the actual inactive page tables below before
     * translating any loader pointers or switching CR3.
     */
    if (Handoff->OsFamily == Rc95LdrOsRc95) {
        uint64_t Alias;
        /* Like IA-32, the RC95 AMD64 kernel removes low mappings during
           startup. An identity-only native transfer is not supported. */
        if (Handoff->KernelBase < RC95LDR_RC95_AMD64_BOOT_BASE ||
            Handoff->KernelBase - RC95LDR_RC95_AMD64_BOOT_BASE >=
                RC95LDR_RC95_AMD64_BOOT_LIMIT)
            return Rc95LdrInvalidImage;
        /* The reserved register frame, not a copy on a transient firmware
           stack, must remain accessible across the CR3 switch. */
        if (!Rc95Amd64ValidateNativeMappings(Handoff, Frame, StackEnd))
            return Rc95LdrOutOfBounds;
        if (!Transfer)
            return Rc95LdrCanTranslateRc95Amd64LoaderBlock(
                (void *)(uintptr_t)Handoff->LoaderBlockAddress,
                Handoff->LoaderBlockSize) ? Rc95LdrSuccess : Rc95LdrInvalidImage;
        if (!Rc95LdrTranslateRc95Amd64LoaderBlock(
                (void *)(uintptr_t)Handoff->LoaderBlockAddress,
                Handoff->LoaderBlockSize, &Alias))
            return Rc95LdrInvalidImage;
        TextTrace = Handoff->Firmware == Rc95LdrFirmwareBios &&
            (((const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)(uintptr_t)
            Handoff->LoaderBlockAddress)->Flags &
            RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE) != 0;
        /* No failure or return is permitted after committing the graph.
           The provider owns writable, aligned register-frame storage. */
        {
            RC95LDR_AMD64_REGISTER_FRAME *CommittedFrame =
                (RC95LDR_AMD64_REGISTER_FRAME *)(uintptr_t)Handoff->RegisterFrameAddress;
            CommittedFrame->Rcx = Alias;
            CommittedFrame->Rsp += RC95LDR_RC95_AMD64_BOOT_BASE;
            Frame = CommittedFrame;
        }
    }
    if (!Transfer)
        return Rc95LdrSuccess;
    Rc95LdrAmd64TransferValidated(Frame, Handoff->PageTableRoot, EnableNx, TextTrace);

    /* Returning from the target kernel entry violates the native handoff
     * contract. Do not let callers release memory or resume firmware work. */
    Rc95LdrAmd64HaltForever();
    return Rc95LdrUnsupported;
}

RC95LDR_STATUS
Rc95LdrAmd64PreflightTransfer(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    return Rc95LdrAmd64TransferInternal(Handoff, 0);
}

RC95LDR_STATUS
Rc95LdrAmd64TransferKernel(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    return Rc95LdrAmd64TransferInternal(Handoff, 1);
}
