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

PLOADER_PARAMETER_BLOCK
NTAPI
KiRc95ConsumeLoaderBlock(PVOID BootBlock)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Rc95Block =
        (const RC95LDR_RC95_NATIVE_LOADER_BLOCK *)BootBlock;
    const void *KernelBlock;
    PLOADER_PARAMETER_BLOCK LoaderBlock;
    uintptr_t KernelImageSize = 0;
    uint32_t i;
    uintptr_t Link;

    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, Extension) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, Extension));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, u) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, I386));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, u.I386.MachineType) ==
             offsetof(RC95LDR_RC95_KERNEL_LOADER_BLOCK, I386.MachineType));

    if (!Rc95LdrValidateRc95NativeLoaderBlock(
            BootBlock, RC95LDR_RC95_LOADER_BLOCK_ALLOCATION_SIZE,
            &KernelBlock))
        return NULL;

    LoaderBlock = (PLOADER_PARAMETER_BLOCK)(uintptr_t)KernelBlock;
    Link = Rc95Block->LoadOrderListHead.Flink;
    for (i = 0; i < Rc95Block->ModuleCount; ++i)
    {
        const RC95LDR_RC95_MODULE_ENTRY *Module =
            CONTAINING_RECORD((PLIST_ENTRY)Link,
                              RC95LDR_RC95_MODULE_ENTRY,
                              LoadOrderLinks);
        if (Module->Attributes & RC95LDR_RC95_MODULE_KERNEL)
        {
            KernelImageSize = Module->ImageSize;
            break;
        }
        Link = Module->LoadOrderLinks.Flink;
    }
    if (!KernelImageSize ||
        KernelImageSize > MAXULONG_PTR - (PAGE_SIZE - 1u))
        return NULL;

    RtlZeroMemory(&KiRc95LoaderExtension, sizeof(KiRc95LoaderExtension));
    KiRc95LoaderExtension.Size = sizeof(KiRc95LoaderExtension);
    KiRc95LoaderExtension.MajorVersion = 5;
    KiRc95LoaderExtension.MinorVersion = 2;
    KiRc95LoaderExtension.LoaderPagesSpanned =
        (KernelImageSize + PAGE_SIZE - 1u) >> PAGE_SHIFT;
    LoaderBlock->Extension = &KiRc95LoaderExtension;
    return LoaderBlock;
}
