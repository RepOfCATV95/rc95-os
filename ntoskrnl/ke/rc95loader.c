/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ke/rc95loader.c
 * PURPOSE:         Republic of CATV 95 OS Loader support
 * PROGRAMMERS:     Republic of CATV 95 (catv95republic@proton.me)
 */

#include <ntoskrnl.h>
#include "internal/ke.h"
#include <reactos/rc95ldr/loaderblock.h>

static LOADER_PARAMETER_EXTENSION KiRc95LoaderExtension;
ULONG KiRc95LoaderValidationDetail;
static PLOADER_PARAMETER_BLOCK KiRc95ConsumedBlock;
static ULONG KiRc95NlsSizes[3];
static BOOLEAN KiRc95ConsumedHighHalf;

BOOLEAN NTAPI
KiRc95QueryNlsSizes(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                   OUT ULONG Sizes[3])
{
    if (!KiRc95ConsumedBlock || LoaderBlock != KiRc95ConsumedBlock)
        return FALSE;
    RtlCopyMemory(Sizes, KiRc95NlsSizes, sizeof(KiRc95NlsSizes));
    return TRUE;
}

BOOLEAN NTAPI
KiRc95HasHighHalfBlock(IN PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    return KiRc95ConsumedBlock && LoaderBlock == KiRc95ConsumedBlock &&
           KiRc95ConsumedHighHalf;
}

#ifdef _M_IX86
/* Only the native BSP reaches this path. APs receive the already-consumed
 * NT loader block, their own PCR and the HAL's processor startup context. */
static ULONG
KiRc95ValidateI386BootState(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    KDESCRIPTOR Gdtr, Idtr;
    ULONG_PTR Workspace, StackAddress, Root;
    PKGDTENTRY Gdt;
    ULONG_PTR Pcr, Tss;

    C_ASSERT(LoaderMemoryData == RC95LDR_RC95_MEMORY_DATA);
    C_ASSERT(LoaderOsloaderStack == RC95LDR_RC95_MEMORY_LOADER_STACK);

    if (!(Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) ||
        ((__readcr0() & 0x80010001UL) != 0x80010001UL))
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    Root = __readcr3();
    if (!Root || Root >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        (Root & (PAGE_SIZE - 1u)))
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    Ke386GetGlobalDescriptorTable(&Gdtr.Limit);
    __sidt(&Idtr.Limit);
    if (Gdtr.Limit != RC95LDR_I386_BOOT_GDT_LIMIT ||
        Idtr.Limit != RC95LDR_I386_BOOT_IDT_LIMIT ||
        Gdtr.Base < RC95LDR_RC95_I386_BOOT_BASE + RC95LDR_I386_BOOT_GDT_OFFSET ||
        Ke386GetTr() != KGDT_TSS || Ke386GetFs() != KGDT_R0_PCR)
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    Workspace = Gdtr.Base - RC95LDR_I386_BOOT_GDT_OFFSET;
    if ((Workspace & (PAGE_SIZE - 1u)) ||
        Workspace - RC95LDR_RC95_I386_BOOT_BASE >
            RC95LDR_RC95_I386_BOOT_LIMIT - RC95LDR_I386_BOOT_TABLES_BYTES ||
        Idtr.Base != Workspace + RC95LDR_I386_BOOT_IDT_OFFSET)
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    /* The address of this local is on the active stack, before the BSP
       switches to P0BootStack. Both live allocations must be retained. */
    StackAddress = (ULONG_PTR)&Gdtr;
    if (StackAddress < RC95LDR_RC95_I386_BOOT_BASE ||
        StackAddress - RC95LDR_RC95_I386_BOOT_BASE >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        !Rc95LdrRc95OwnedPhysicalRange(Block,
            Workspace - RC95LDR_RC95_I386_BOOT_BASE,
            RC95LDR_I386_BOOT_TABLES_BYTES, RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(Block, Root, PAGE_SIZE,
            RC95LDR_RC95_MEMORY_DATA) ||
        !Rc95LdrRc95OwnedPhysicalRange(Block,
            StackAddress - RC95LDR_RC95_I386_BOOT_BASE,
            sizeof(Gdtr), RC95LDR_RC95_MEMORY_LOADER_STACK))
        return RC95LDR_RC95_VALIDATION_I386_OWNERSHIP;

    Gdt = (PKGDTENTRY)Gdtr.Base;
    Pcr = Gdt[KGDT_R0_PCR / 8].BaseLow |
          ((ULONG_PTR)Gdt[KGDT_R0_PCR / 8].HighWord.Bytes.BaseMid << 16) |
          ((ULONG_PTR)Gdt[KGDT_R0_PCR / 8].HighWord.Bytes.BaseHi << 24);
    Tss = Gdt[KGDT_TSS / 8].BaseLow |
          ((ULONG_PTR)Gdt[KGDT_TSS / 8].HighWord.Bytes.BaseMid << 16) |
          ((ULONG_PTR)Gdt[KGDT_TSS / 8].HighWord.Bytes.BaseHi << 24);
    if (Pcr != Workspace + RC95LDR_I386_BOOT_PCR_OFFSET ||
        Tss != Workspace + RC95LDR_I386_BOOT_TSS_OFFSET)
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    return 0;
}
#endif

PLOADER_PARAMETER_BLOCK
NTAPI
KiRc95ConsumeLoaderBlock(PVOID BootBlock)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Rc95Block =
        (const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)BootBlock;
    const void *KernelBlock;
    PLOADER_PARAMETER_BLOCK LoaderBlock;
    uintptr_t KernelImageSize = 0;
    uint64_t BootPages = 0, BootLimit;
    BOOLEAN HighHalf;
    uint32_t i;
    uintptr_t Link;
    PLIST_ENTRY KernelLink;

    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, Extension) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, Extension));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, u) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, I386));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, u.I386.MachineType) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, I386.MachineType));

    /* ConfigurationRoot is passed directly to the NT hardware tree walkers. */
    C_ASSERT(sizeof(CONFIGURATION_COMPONENT_DATA) ==
             sizeof(RC95LDR_RC95_CONFIG_NODE));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, Parent) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, Parent));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, Child) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, FirstChild));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, Sibling) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, NextSibling));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ComponentEntry.Class) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, Class));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ComponentEntry.Version) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, Version));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ComponentEntry.Key) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, Key));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ComponentEntry.ConfigurationDataLength) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, DataLength));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ComponentEntry.Identifier) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, Identifier));
    C_ASSERT(FIELD_OFFSET(CONFIGURATION_COMPONENT_DATA, ConfigurationData) ==
             offsetof(RC95LDR_RC95_CONFIG_NODE, ConfigurationData));

    KiRc95LoaderValidationDetail = Rc95LdrValidateRc95NativeLoaderBlockDetail(
        BootBlock, RC95LDR_RC95_LOADER_BLOCK_ALLOCATION_SIZE, &KernelBlock);
    if (KiRc95LoaderValidationDetail)
        return NULL;

#ifdef _M_IX86
#ifdef _X86PAE_
    if (!(Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_I386_PAE) ||
        !(Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) ||
        !(__readcr4() & 0x20) || !(__readmsr(0xC0000080) & 0x800))
#else
    if ((Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_I386_PAE) ||
        (__readcr4() & 0x20))
#endif
    {
        KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_HEADER;
        return NULL;
    }
    KiRc95LoaderValidationDetail = KiRc95ValidateI386BootState(Rc95Block);
    if (KiRc95LoaderValidationDetail)
        return NULL;
#endif
    LoaderBlock = (PLOADER_PARAMETER_BLOCK)(uintptr_t)KernelBlock;
    HighHalf = (Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) != 0;
    BootLimit = (Rc95Block->Architecture == 2u ?
        RC95LDR_RC95_AMD64_BOOT_LIMIT : RC95LDR_RC95_I386_BOOT_LIMIT) >> PAGE_SHIFT;
    Link = Rc95Block->LoadOrderListHead.Flink;
    KernelLink = LoaderBlock->LoadOrderListHead.Flink;
    for (i = 0; i < Rc95Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            CONTAINING_RECORD((PLIST_ENTRY)Link,
                              RC95LDR_RC95_MODULE_ENTRY,
                              LoadOrderLinks);
        PLDR_DATA_TABLE_ENTRY KernelModule =
            CONTAINING_RECORD(KernelLink, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

        /* The validator matched the two module lists entry for entry.
         * Older RC95LDR images left all NT loader flags zero. Dependencies
         * (including entrypoint-less WdfLdr.sys) still need DllInitialize
         * before the I/O manager calls any boot driver's DriverEntry. */
        if (Module->Attributes == 0)
            KernelModule->Flags |= LDRP_DRIVER_DEPENDENT_DLL;

        KernelLink = KernelLink->Flink;
        if (Module->Attributes & RC95LDR_RC95_MODULE_KERNEL)
            KernelImageSize = Module->ImageSize;
        if (HighHalf)
        {
            uint64_t End = (Module->PhysicalBase + (uint64_t)Module->PhysicalSize +
                            PAGE_SIZE - 1u) >> PAGE_SHIFT;
            if (End > BootPages) BootPages = End;
        }
        Link = Module->LoadOrderLinks.Flink;
    }
    if (!KernelImageSize ||
        KernelImageSize > MAXULONG_PTR - (PAGE_SIZE - 1u))
    {
        KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_KERNEL_BLOCK;
        return NULL;
    }

    if (HighHalf)
    {
        /* LoaderPagesSpanned is the end relative to KSEG0, not the size
         * of ntoskrnl alone. Every retained loader allocation may occupy
         * a different physical offset. Conservatively reserve the extent
         * of owned data; RAM-disk and firmware ranges are not aliases. */
        Link = Rc95Block->MemoryDescriptorListHead.Flink;
        for (i = 0; i < Rc95Block->MemoryRangeCount; ++i)
        {
            const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
                CONTAINING_RECORD((PLIST_ENTRY)Link,
                                  RC95LDR_RC95_MEMORY_DESCRIPTOR, ListEntry);
            switch (Range->MemoryType)
            {
                case LoaderRegistryData:
                case LoaderNlsData:
                case LoaderMemoryData:
                case LoaderOsloaderHeap:
                case LoaderOsloaderStack:
                    if (Range->BasePage < BootLimit &&
                        Range->PageCount <= BootLimit - Range->BasePage)
                    {
                        uint64_t End = Range->BasePage + (uint64_t)Range->PageCount;
                        if (End > BootPages) BootPages = End;
                    }
#ifdef _M_IX86
                    else
                    {
                        /* The loader must not place retained objects in the
                           system-PTE reserve, PFN database or session space. */
                        KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_ALIAS;
                        return NULL;
                    }
#endif
                    break;
                default:
                    break;
            }
            Link = Range->ListEntry.Flink;
        }
        if (!BootPages || BootPages > BootLimit)
        {
            KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_ALIAS;
            return NULL;
        }
    }
    else
        BootPages = (KernelImageSize + PAGE_SIZE - 1u) >> PAGE_SHIFT;

    RtlZeroMemory(&KiRc95LoaderExtension, sizeof(KiRc95LoaderExtension));
    KiRc95LoaderExtension.Size = sizeof(KiRc95LoaderExtension);
    KiRc95LoaderExtension.MajorVersion = 5;
    KiRc95LoaderExtension.MinorVersion = 2;
    KiRc95LoaderExtension.LoaderPagesSpanned = (ULONG_PTR)BootPages;
    LoaderBlock->Extension = &KiRc95LoaderExtension;

    /* The native graph validator has checked these exact file extents.
     * The executive needs them when moving NLS out of loader ownership. */
    KiRc95NlsSizes[0] = Rc95Block->NlsAnsiDataSize;
    KiRc95NlsSizes[1] = Rc95Block->NlsOemDataSize;
    KiRc95NlsSizes[2] = Rc95Block->NlsUnicodeDataSize;
    KiRc95ConsumedBlock = LoaderBlock;
    KiRc95ConsumedHighHalf = HighHalf;
    return LoaderBlock;
}



