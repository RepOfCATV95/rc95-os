/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Republic of CATV 95 OS Loader support
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntoskrnl.h>
#include "internal/ke.h"
#include <reactos/rc95ldr/loaderblock.h>
#include <reactos/rc95ldr/bootcontract.h>

/* Export data rather than executing untrusted kernel code during preflight.
 * The UP/MP targets compile this same record with their real paging ABI. */
C_ASSERT(sizeof(RC95LDR_KERNEL_BOOT_CONTRACT) == RC95LDR_KERNEL_CONTRACT_SIZE);
C_ASSERT(NTDDI_VERSION == RC95_KERNEL_ABI_NTDDI);
const RC95LDR_KERNEL_BOOT_CONTRACT Rc95LdrKernelBootContract =
{
    RC95LDR_KERNEL_CONTRACT_SIGNATURE,
    RC95LDR_KERNEL_CONTRACT_SIZE,
    RC95LDR_KERNEL_CONTRACT_VERSION,
    RC95LDR_RC95_LOADER_BLOCK_VERSION,
#ifdef _M_IX86
    RC95LDR_KERNEL_MACHINE_I386,
#ifdef _X86PAE_
    RC95LDR_KERNEL_PAGING_PAE,
#else
    RC95LDR_KERNEL_PAGING_I386,
#endif
#else
    RC95LDR_KERNEL_MACHINE_AMD64,
    RC95LDR_KERNEL_PAGING_AMD64,
#endif
    REACTOS_TARGET_NTDDI,
    NTDDI_VERSION
};

#if RC95_ARC_LOADER_NTDDI < NTDDI_LONGHORN
static LOADER_PARAMETER_EXTENSION KiRc95LoaderExtension;
#endif
ULONG KiRc95LoaderValidationDetail;
static PLOADER_PARAMETER_BLOCK KiRc95ConsumedBlock;
static ULONG KiRc95NlsSizes[3];
static BOOLEAN KiRc95ConsumedHighHalf;
static BOOLEAN KiRc95ConsumedUefi;
static GUID KiRc95BootIdentifier;

BOOLEAN NTAPI
KiRc95QueryBootFirmware(IN PLOADER_PARAMETER_BLOCK LoaderBlock,
                        OUT PBOOLEAN IsUefi)
{
    if (!IsUefi || !KiRc95ConsumedBlock || LoaderBlock != KiRc95ConsumedBlock)
        return FALSE;
    *IsUefi = KiRc95ConsumedUefi;
    return TRUE;
}

BOOLEAN NTAPI
KiRc95QueryBootIdentifier(OUT PGUID Identifier)
{
    if (!Identifier || !KiRc95ConsumedBlock)
        return FALSE;
    *Identifier = KiRc95BootIdentifier;
    return TRUE;
}

BOOLEAN NTAPI
KiRc95QueryCurrentBootFirmware(PBOOLEAN IsUefi)
{
    if (!IsUefi || !KiRc95ConsumedBlock)
        return FALSE;
    *IsUefi = KiRc95ConsumedUefi;
    return TRUE;
}

BOOLEAN NTAPI
KiRc95IsNativeUefiBoot(VOID)
{
    return KiRc95ConsumedBlock != NULL && KiRc95ConsumedUefi;
}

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
/* The native transfer guarantees identity mappings of the consumed paging
 * arena until ARM3 has initialized. Verify the actual CR3 root, not a
 * shadow copy or an already-converted loader metadata pointer. */
static ULONG
KiRc95ValidateI386LiveRoot(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                         ULONG_PTR Root)
{
#ifdef _X86PAE_
    const volatile ULONGLONG *Pdpt = (const volatile ULONGLONG *)Root;
    const ULONGLONG AddressMask = 0x0000003ffffff000ULL;
    ULONG_PTR Directories[4];
    const volatile ULONGLONG *SystemDirectory;
    ULONG Index, Prior;

    for (Index = 0; Index < RTL_NUMBER_OF(Directories); ++Index)
    {
        ULONGLONG Entry = Pdpt[Index];
        ULONGLONG Address = Entry & AddressMask;
        if (!(Entry & 1) || (Entry & ~(AddressMask | 1ULL)) ||
            !Address || Address == Root ||
            Address >= RC95LDR_RC95_I386_BOOT_LIMIT)
            return RC95LDR_RC95_VALIDATION_I386_STATE;
        if (!Rc95LdrRc95OwnedPhysicalRange(Block, Address, PAGE_SIZE,
                                           RC95LDR_RC95_MEMORY_DATA))
            return RC95LDR_RC95_VALIDATION_I386_OWNERSHIP;
        Directories[Index] = (ULONG_PTR)Address;
        for (Prior = 0; Prior < Index; ++Prior)
            if (Directories[Prior] == Directories[Index])
                return RC95LDR_RC95_VALIDATION_I386_STATE;
    }

    /* PD3[0..3] must expose all four directory pages via C0600000.
       Ignore hardware accessed/dirty bits, but require supervisor RW,
       non-large and executable (no inherited NX in the recursive PDE). */
    SystemDirectory = (const volatile ULONGLONG *)Directories[3];
    for (Index = 0; Index < RTL_NUMBER_OF(Directories); ++Index)
        if ((SystemDirectory[Index] &
             (AddressMask | 0x8000000000000087ULL)) !=
            ((ULONGLONG)Directories[Index] | 3ULL))
            return RC95LDR_RC95_VALIDATION_I386_STATE;
#else
    const volatile ULONG *Directory = (const volatile ULONG *)Root;
    UNREFERENCED_PARAMETER(Block);
    if ((Directory[768] & 0xfffff087UL) != (Root | 3UL))
        return RC95LDR_RC95_VALIDATION_I386_STATE;
#endif
    return 0;
}

/* Only the native BSP reaches this path. APs receive the already-consumed
 * NT loader block, their own PCR and the HAL's processor startup context. */
static ULONG
KiRc95ValidateI386BootState(const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block)
{
    KDESCRIPTOR Gdtr, Idtr;
    ULONG_PTR Workspace, StackAddress, Root;
    PKGDTENTRY Gdt;
    ULONG_PTR Pcr, Tss;
    const KTSS *BootTss;
    ULONG Detail;

    C_ASSERT(sizeof(KIPCR) <= RC95LDR_I386_BOOT_PCR_BYTES);
    C_ASSERT(sizeof(KTSS) <= RC95LDR_I386_BOOT_TSS_BYTES);
    C_ASSERT(LoaderMemoryData == RC95LDR_RC95_MEMORY_DATA);
    C_ASSERT(LoaderOsloaderStack == RC95LDR_RC95_MEMORY_LOADER_STACK);

    if (!(Block->Flags & RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF) ||
        ((__readcr0() & 0x80010001UL) != 0x80010001UL) ||
        (__readcr4() & 0x90UL) || /* PGE/PSE are enabled later by the kernel */
        (__readeflags() & 0x600UL) || /* IF/DF must be clear */
        Ke386GetSs() != KGDT_R0_DATA)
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

    Detail = KiRc95ValidateI386LiveRoot(Block, Root);
    if (Detail)
        return Detail;

    Gdt = (PKGDTENTRY)Gdtr.Base;
    Pcr = Gdt[KGDT_R0_PCR / 8].BaseLow |
          ((ULONG_PTR)Gdt[KGDT_R0_PCR / 8].HighWord.Bytes.BaseMid << 16) |
          ((ULONG_PTR)Gdt[KGDT_R0_PCR / 8].HighWord.Bytes.BaseHi << 24);
    Tss = Gdt[KGDT_TSS / 8].BaseLow |
          ((ULONG_PTR)Gdt[KGDT_TSS / 8].HighWord.Bytes.BaseMid << 16) |
          ((ULONG_PTR)Gdt[KGDT_TSS / 8].HighWord.Bytes.BaseHi << 24);
    if (Pcr != Workspace + RC95LDR_I386_BOOT_PCR_OFFSET ||
        Tss != Workspace + RC95LDR_I386_BOOT_TSS_OFFSET ||
        Gdt[KGDT_TSS / 8].HighWord.Bits.Type != 0xBu)
        return RC95LDR_RC95_VALIDATION_I386_STATE;

    BootTss = (const KTSS *)Tss;
    if (BootTss->CR3 != Root || BootTss->Ss0 != KGDT_R0_DATA ||
        BootTss->IoMapBase != RC95LDR_I386_BOOT_TSS_BYTES ||
        BootTss->Esp0 <= StackAddress || (BootTss->Esp0 & 15u) ||
        BootTss->Esp0 - RC95LDR_RC95_I386_BOOT_BASE >
            RC95LDR_RC95_I386_BOOT_LIMIT)
        return RC95LDR_RC95_VALIDATION_I386_STATE;
    if (!Rc95LdrRc95OwnedPhysicalRange(Block,
        BootTss->Esp0 - RC95LDR_RC95_I386_BOOT_BASE - 1u, 1,
        RC95LDR_RC95_MEMORY_LOADER_STACK))
        return RC95LDR_RC95_VALIDATION_I386_OWNERSHIP;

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
#if OSVER(RC95_ARC_LOADER_NTDDI) == NTDDI_LONGHORN
    if (!(Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD))
    {
        KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_KERNEL_BLOCK;
        return NULL;
    }
#else
    if (Rc95Block->Flags & RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD)
    {
        KiRc95LoaderValidationDetail = RC95LDR_RC95_VALIDATION_KERNEL_BLOCK;
        return NULL;
    }
#endif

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

#if OSVER(RC95_ARC_LOADER_NTDDI) == NTDDI_LONGHORN
    C_ASSERT(sizeof(LOADER_PARAMETER_BLOCK) == sizeof(RC95LDR_RC95_NT6_LOADER_BLOCK));
    C_ASSERT(sizeof(LOADER_PARAMETER_EXTENSION) == sizeof(RC95LDR_RC95_NT6_LOADER_EXTENSION));
    C_ASSERT(sizeof(HEADLESS_LOADER_BLOCK) == sizeof(RC95LDR_NT6_HEADLESS));
    C_ASSERT(FIELD_OFFSET(HEADLESS_LOADER_BLOCK, PortAddress) ==
             offsetof(RC95LDR_NT6_HEADLESS, PortAddress));
    C_ASSERT(sizeof(LOADER_PERFORMANCE_DATA) == sizeof(RC95LDR_NT6_PERFORMANCE));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_BLOCK, FirmwareInformation) ==
             offsetof(RC95LDR_RC95_NT6_LOADER_BLOCK, FirmwareInformation));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_EXTENSION, AcpiTable) ==
             offsetof(RC95LDR_RC95_NT6_LOADER_EXTENSION, AcpiTable));
    C_ASSERT(FIELD_OFFSET(LOADER_PARAMETER_EXTENSION, SMBiosEPSHeader) ==
             offsetof(RC95LDR_RC95_NT6_LOADER_EXTENSION, SMBiosEPSHeader));

    /* The shared validator established ownership, extent, and layout. */
    LoaderBlock->Extension->LoaderPagesSpanned = (ULONG_PTR)BootPages;
    /* The extension is loader-owned; retain the boot-session identity
       before MmFreeLoaderBlock releases its pages. */
    RtlCopyMemory(&KiRc95BootIdentifier, &LoaderBlock->Extension->BootIdentifier,
                  sizeof(KiRc95BootIdentifier));
#else
    RtlZeroMemory(&KiRc95LoaderExtension, sizeof(KiRc95LoaderExtension));
    KiRc95LoaderExtension.Size = sizeof(KiRc95LoaderExtension);
    KiRc95LoaderExtension.MajorVersion = 5;
    KiRc95LoaderExtension.MinorVersion = 2;
    InitializeListHead(&KiRc95LoaderExtension.FirmwareDescriptorListHead);
    InitializeListHead(&KiRc95LoaderExtension.BootApplicationPersistentData);
    KiRc95LoaderExtension.LoaderPagesSpanned = (ULONG_PTR)BootPages;
#if defined(__REACTOS__) && (NTDDI_VERSION < NTDDI_LONGHORN)
    /* The NT 5.x HAL also consumes this existing loader-extension flag. */
    KiRc95LoaderExtension.BootViaEFI = (Rc95Block->FirmwareIsUefi != 0);
#endif
    LoaderBlock->Extension = &KiRc95LoaderExtension;
#endif

    /* The native graph validator has checked these exact file extents.
     * The executive needs them when moving NLS out of loader ownership. */
    KiRc95NlsSizes[0] = Rc95Block->NlsAnsiDataSize;
    KiRc95NlsSizes[1] = Rc95Block->NlsOemDataSize;
    KiRc95NlsSizes[2] = Rc95Block->NlsUnicodeDataSize;
    KiRc95ConsumedBlock = LoaderBlock;
    KiRc95ConsumedHighHalf = HighHalf;
    KiRc95ConsumedUefi = (Rc95Block->FirmwareIsUefi != 0);
#if defined(_M_IX86) || defined(_M_AMD64)
    KiRc95CaptureEfiRuntime(Rc95Block);
#endif
    return LoaderBlock;
}



