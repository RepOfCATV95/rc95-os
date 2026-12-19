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

    LoaderBlock = (PLOADER_PARAMETER_BLOCK)(uintptr_t)KernelBlock;
    HighHalf = (Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) != 0;
    BootLimit = (Rc95Block->Architecture == 2u ?
        RC95LDR_RC95_AMD64_BOOT_LIMIT : RC95LDR_RC95_I386_BOOT_LIMIT) >> PAGE_SHIFT;
    Link = Rc95Block->LoadOrderListHead.Flink;
    for (i = 0; i < Rc95Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            CONTAINING_RECORD((PLIST_ENTRY)Link,
                              RC95LDR_RC95_MODULE_ENTRY,
                              LoadOrderLinks);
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



