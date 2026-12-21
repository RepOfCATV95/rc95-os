/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate and transfer the i386 RC95 kernel handoff
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldri386transfer.h"
#include "rc95ldri386boot.h"
#include <reactos/rc95ldr/loaderblock.h>
#include "rc95ldrrc95nativeprovider.h"
#include <stddef.h>
#include <stdint.h>

#if !defined(_M_IX86) && !defined(__i386__)
#error This source is only valid for native i386 builds.
#endif

typedef char RC95LDR_I386_FRAME_EAX_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Eax) == 0u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_EIP_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Eip) == 28u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_ESP_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Esp) == 32u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_EFLAGS_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, EFlags) == 36u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_SIZE_CHECK[
    (sizeof(RC95LDR_I386_REGISTER_FRAME) == 52u) ? 1 : -1];

extern void Rc95LdrI386TransferValidated(
    const RC95LDR_I386_REGISTER_FRAME *Frame,
    uint32_t PageTableRoot,
    uint32_t PagingMode,
    const void *Tables);
extern void Rc95LdrI386TransferHalt(void);
extern const unsigned char Rc95LdrI386TransferEnd;

static RC95LDR_STATUS
ValidateNativeMappings(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
    const RC95LDR_RC95_ARCH_STATE *Arch, const RC95LDR_I386_REGISTER_FRAME *Frame)
{
    uint64_t bias = Arch->I386BootTablesVirtual - Arch->I386BootTables;
    uint64_t base = Arch->I386PageTableBase, bytes = Arch->I386PageTableBytes;
    const void *arena = (const void *)(uintptr_t)base;
    uint64_t entry = Handoff->KernelEntry;
    uintptr_t transfer = (uintptr_t)Rc95LdrI386TransferValidated;
    uintptr_t transferEnd = (uintptr_t)&Rc95LdrI386TransferEnd;
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *block =
        (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
    const void *kernelBlock;
    RC95LDR_STATUS st;
    uintptr_t link;
    uint32_t i;
    if (!base || base >= RC95LDR_RC95_I386_BOOT_LIMIT || !bytes || bytes > SIZE_MAX ||
        bytes > RC95LDR_RC95_I386_BOOT_LIMIT - base || entry < bias ||
        (base < Arch->I386BootTables + Arch->I386BootTablesSize &&
         Arch->I386BootTables < base + bytes) ||
        transferEnd <= transfer ||
        (uintptr_t)Rc95LdrI386TransferHalt < transfer ||
        (uintptr_t)Rc95LdrI386TransferHalt >= transferEnd ||
        Arch->StackBase != Handoff->StackBase ||
        Arch->StackSize != Handoff->StackSize ||
        Arch->StackPointer != Frame->Esp)
        return Rc95LdrInvalidImage;
#define CHECK_MAPPING(Va, Pa, Length, Write) do { \
    st = (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE ? \
        Rc95LdrValidateI386PaePageSpan : Rc95LdrValidateI386PageSpan)(arena, base, (size_t)bytes, \
        Handoff->PageTableRoot, (Va), (Pa), (Length), (Write)); \
    if (st != Rc95LdrSuccess) return st; \
} while (0)
    st = Rc95LdrValidateI386BootRoot(arena, base, (size_t)bytes,
        Handoff->PageTableRoot, Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE);
    if (st != Rc95LdrSuccess) return st;
    CHECK_MAPPING(entry, entry - bias, 1, 0);
    CHECK_MAPPING(Handoff->LoaderBlockAddress + bias,
        Handoff->LoaderBlockAddress, Handoff->LoaderBlockSize, 1);
    if ((block->Flags & (RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF |
                         RC95LDR_RC95_LOADER_BLOCK_I386_PAE)) ||
        !Rc95LdrValidateRc95NativeLoaderBlock(block,
            Handoff->LoaderBlockSize, &kernelBlock))
        return Rc95LdrInvalidImage;
    /* Do not transfer a live table or stack that the kernel may reclaim
       as free or temporary firmware memory. The validated lists use
       physical page numbers in both paging modes. */
    if (block->KernelEntry != entry ||
        !Rc95LdrRc95OwnedPhysicalRange(block, Handoff->LoaderBlockAddress,
            Handoff->LoaderBlockSize, RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(block, base, bytes,
            RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(block, Arch->I386BootTables,
            Arch->I386BootTablesSize, RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(block, Handoff->StackBase,
            Handoff->StackSize, RC95LDR_RC95_MEMORY_LOADER_STACK))
        return Rc95LdrInvalidImage;
    link = block->LoadOrderListHead.Flink;
    for (i = 0; i < block->ModuleCount; ++i) {
        const RC95LDR_RC95_MODULE_ENTRY *module = (const void *)link;
        if (module->PhysicalBase >= RC95LDR_RC95_I386_BOOT_LIMIT ||
            module->PhysicalSize > RC95LDR_RC95_I386_BOOT_LIMIT - module->PhysicalBase ||
            module->ImageBase != module->PhysicalBase + bias)
            return Rc95LdrInvalidImage;
        /* Images may have unmapped PE section gaps. Check their mapped
           headers and every supplied entry point, not those gaps. */
        CHECK_MAPPING(module->ImageBase, module->PhysicalBase, 1, 0);
        if (module->EntryPoint) {
            uint64_t physical = module->EntryPoint - bias;
            CHECK_MAPPING(module->EntryPoint, physical, 1, 0);
            if (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
                st = Rc95LdrValidateI386PaeExecutableSpan(arena, base,
                    (size_t)bytes, Handoff->PageTableRoot,
                    module->EntryPoint, physical, 1);
                if (st != Rc95LdrSuccess) return st;
            }
        }
        link = module->LoadOrderLinks.Flink;
    }
    CHECK_MAPPING(block->SystemHive + bias, block->SystemHive,
        block->SystemHiveAllocationSize, 1);
    CHECK_MAPPING(block->ConfigurationRootBase + bias, block->ConfigurationRootBase,
        block->ConfigurationRootSize, 1);
    CHECK_MAPPING(block->NlsData + bias, block->NlsData, block->NlsDataSize, 1);
    CHECK_MAPPING(block->ArcDiskInformation + bias, block->ArcDiskInformation,
        block->ArcDiskInformationSize, 1);
    CHECK_MAPPING(Handoff->StackBase + bias, Handoff->StackBase,
        Handoff->StackSize, 1);
    CHECK_MAPPING(Arch->I386BootTables, Arch->I386BootTables,
        Arch->I386BootTablesSize, 1);
    CHECK_MAPPING(Arch->I386BootTablesVirtual, Arch->I386BootTables,
        Arch->I386BootTablesSize, 1);
    /* CR3 changes in the middle of this routine; every instruction must
       remain executable and identity-mapped, even across a page boundary. */
    CHECK_MAPPING(transfer, transfer, transferEnd - transfer, 0);
    if (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
        st = Rc95LdrValidateI386PaeExecutableSpan(arena, base,
            (size_t)bytes, Handoff->PageTableRoot, entry, entry - bias, 1);
        if (st != Rc95LdrSuccess) return st;
        st = Rc95LdrValidateI386PaeExecutableSpan(arena, base,
            (size_t)bytes, Handoff->PageTableRoot, transfer, transfer,
            transferEnd - transfer);
        if (st != Rc95LdrSuccess) return st;
    }
    /* Frame lives on the currently active identity-mapped loader stack. */
    CHECK_MAPPING((uintptr_t)Frame, (uintptr_t)Frame, sizeof(*Frame), 1);
#undef CHECK_MAPPING
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrValidateI386Transfer(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    const RC95LDR_RC95_CPU_STATE *CpuState;
    const RC95LDR_RC95_ARCH_STATE *ArchState;
    const RC95LDR_I386_REGISTER_FRAME *Frame;
    uint64_t StackEnd;
    RC95LDR_STATUS Status;

    if (!Handoff ||
        Handoff->OsFamily != Rc95LdrOsRc95 ||
        Handoff->Firmware != Rc95LdrFirmwareBios ||
        Handoff->Architecture != Rc95LdrNtArchI386 ||
        Handoff->MachineType != 0x014cu ||
        !Handoff->CpuState || Handoff->CpuState > UINT32_MAX - sizeof(*CpuState) ||
        !Handoff->ArchitectureState ||
        Handoff->ArchitectureState > UINT32_MAX - sizeof(*ArchState) ||
        !Handoff->RegisterFrameAddress ||
        Handoff->RegisterFrameAddress > UINT32_MAX - sizeof(*Frame) ||
        Handoff->PageTableRoot > UINT32_MAX ||
        (Handoff->PageTableRoot & 0xfffu) != 0u ||
        Handoff->RegisterFrameSize < sizeof(*Frame) ||
        (Handoff->RegisterFrameAddress & 3u) != 0u)
        return Rc95LdrInvalidParameter;

    Status = Rc95LdrValidateKernelHandoff(Handoff);
    if (Status != Rc95LdrSuccess)
        return Status;

    StackEnd = Handoff->StackBase + Handoff->StackSize;
    if (Handoff->StackBase >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        Handoff->StackSize > RC95LDR_RC95_I386_BOOT_LIMIT - Handoff->StackBase ||
        StackEnd > RC95LDR_RC95_I386_BOOT_LIMIT ||
        Handoff->LoaderBlockAddress >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        Handoff->LoaderBlockSize > RC95LDR_RC95_I386_BOOT_LIMIT - Handoff->LoaderBlockAddress ||
        Handoff->KernelEntry < RC95LDR_RC95_I386_BOOT_BASE ||
        Handoff->KernelEntry >= RC95LDR_RC95_I386_BOOT_BASE + RC95LDR_RC95_I386_BOOT_LIMIT)
        return Rc95LdrOutOfBounds;

    CpuState = (const RC95LDR_RC95_CPU_STATE *)(uintptr_t)
        Handoff->CpuState;
    if (CpuState->Signature != RC95LDR_RC95_CPU_SIGNATURE ||
        CpuState->Size < sizeof(*CpuState) ||
        CpuState->Version != RC95LDR_RC95_CPU_INFO_VERSION ||
        CpuState->VirtualAddressBits != 32u ||
        CpuState->InitialInstructionPointer != Handoff->KernelEntry ||
        (CpuState->FeatureFlags & (RC95LDR_CPU_FEATURE_CPUID |
             RC95LDR_CPU_FEATURE_CX8 | RC95LDR_CPU_FEATURE_TSC)) !=
            (RC95LDR_CPU_FEATURE_CPUID | RC95LDR_CPU_FEATURE_CX8 |
             RC95LDR_CPU_FEATURE_TSC) ||
        (CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE &&
         CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_PAE))
        return Rc95LdrInvalidImage;

#ifdef _X86PAE_
    if (CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_PAE ||
        CpuState->PhysicalAddressBits < 32u || CpuState->PhysicalAddressBits > 52u ||
        (CpuState->FeatureFlags & (RC95LDR_CPU_FEATURE_PAE |
            RC95LDR_CPU_FEATURE_MSR | RC95LDR_CPU_FEATURE_NX)) !=
            (RC95LDR_CPU_FEATURE_PAE | RC95LDR_CPU_FEATURE_MSR |
             RC95LDR_CPU_FEATURE_NX))
        return Rc95LdrUnsupported;
#else
    if (CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE ||
        CpuState->PhysicalAddressBits != 32u)
        return Rc95LdrUnsupported;
#endif
    ArchState = (const RC95LDR_RC95_ARCH_STATE *)(uintptr_t)Handoff->ArchitectureState;
    if (ArchState->Signature != RC95LDR_RC95_ARCH_SIGNATURE ||
        ArchState->Size < sizeof(*ArchState) || ArchState->Version != 2u ||
        ArchState->Architecture != Rc95LdrNtArchI386 ||
        ArchState->PagingMode != CpuState->PagingMode ||
        ArchState->VirtualAddressBits != CpuState->VirtualAddressBits ||
        ArchState->PhysicalAddressBits != CpuState->PhysicalAddressBits ||
        ArchState->PageTableRoot != Handoff->PageTableRoot ||
        ArchState->KernelEntry != Handoff->KernelEntry ||
        ArchState->LoaderBlock != Handoff->LoaderBlockAddress ||
        !ArchState->I386BootTables ||
        ArchState->I386BootTablesSize != RC95LDR_I386_BOOT_TABLES_BYTES ||
        ArchState->I386BootTables >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        ArchState->I386BootTablesSize > RC95LDR_RC95_I386_BOOT_LIMIT - ArchState->I386BootTables ||
        (ArchState->I386BootTables & 4095u) ||
        ArchState->I386BootTablesVirtual != ArchState->I386BootTables +
              RC95LDR_RC95_I386_BOOT_BASE)
        return Rc95LdrInvalidImage;
    Frame = (const RC95LDR_I386_REGISTER_FRAME *)(uintptr_t)
        Handoff->RegisterFrameAddress;
    if (Frame->Eax != (uint32_t)Handoff->LoaderBlockAddress ||
        Frame->Eip != (uint32_t)Handoff->KernelEntry ||
        Frame->Esp != CpuState->InitialStackPointer ||
        Frame->Cs != 0x08u || Frame->Ss != 0x10u ||
        Frame->Ds != 0x10u || Frame->Es != 0x10u ||
        Frame->Fs != 0x30u || Frame->Gs != 0x10u ||
        Frame->Esp < Handoff->StackBase + 16u ||
        Frame->Esp > Handoff->StackBase + Handoff->StackSize ||
        (Frame->Esp & 3u) != 0u ||
        Frame->EFlags != 2u)
        return Rc95LdrInvalidParameter;

    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrI386TransferKernel(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    RC95LDR_STATUS Status;
    const RC95LDR_RC95_CPU_STATE *CpuState;
    const RC95LDR_RC95_ARCH_STATE *ArchState;
    RC95LDR_I386_REGISTER_FRAME Frame;
    uint64_t Alias = 0;
    uint32_t StackTop;
    void *Tables;

    Status = Rc95LdrValidateI386Transfer(Handoff);
    if (Status != Rc95LdrSuccess)
        return Status;

    CpuState = (const RC95LDR_RC95_CPU_STATE *)(uintptr_t)Handoff->CpuState;
    ArchState = (const RC95LDR_RC95_ARCH_STATE *)(uintptr_t)Handoff->ArchitectureState;
    Frame = *(const RC95LDR_I386_REGISTER_FRAME *)(uintptr_t)Handoff->RegisterFrameAddress;
    Status = ValidateNativeMappings(Handoff, ArchState, &Frame);
    if (Status != Rc95LdrSuccess) return Status;
    Tables = (void *)(uintptr_t)ArchState->I386BootTables;
    StackTop = Frame.Esp + (uint32_t)RC95LDR_RC95_I386_BOOT_BASE;

    Status = Rc95LdrBuildI386BootTables(Tables, ArchState->I386BootTablesSize,
        (uint32_t)ArchState->I386BootTablesVirtual, StackTop,
        (uint32_t)Handoff->PageTableRoot, (uint32_t)(uintptr_t)Rc95LdrI386TransferHalt);
    if (Status != Rc95LdrSuccess)
        return Status;

    /* The final BIOS step is one-way: validate and translate all retained
       pointers while the original identity mapping still exists. */
    {
        RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block =
            (void *)(uintptr_t)Handoff->LoaderBlockAddress;
        uint32_t OriginalFlags = Block->Flags;
        if (CpuState->PagingMode == RC95LDR_CPU_PAGING_I386_PAE)
            Block->Flags |= RC95LDR_RC95_LOADER_BLOCK_I386_PAE;
        if (!Rc95LdrTranslateRc95I386LoaderBlock(Block,
                (size_t)Handoff->LoaderBlockSize, &Alias)) {
            Block->Flags = OriginalFlags;
            return Rc95LdrInvalidImage;
        }
        Frame.Eax = (uint32_t)Alias;
        Frame.Esp = StackTop;
    }
    Rc95LdrI386TransferValidated(&Frame,
        (uint32_t)Handoff->PageTableRoot, CpuState->PagingMode, Tables);
    return Rc95LdrUnsupported;
}
