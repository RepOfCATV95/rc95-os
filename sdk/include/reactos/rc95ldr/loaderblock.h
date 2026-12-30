/*
 * PROJECT:    RC95-OS shared loader ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Define the bounded RC95 native loader-block wire format
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _REACTOS_RC95LDR_LOADERBLOCK_H_
#define _REACTOS_RC95LDR_LOADERBLOCK_H_

#include <stddef.h>
#include <stdint.h>

#define RC95LDR_RC95_LOADER_BLOCK_SIGNATURE 0x4c393552u
#define RC95LDR_RC95_LOADER_BLOCK_VERSION 6u
/* BIOS AMD64 uses the kernel boot-loaded KSEG0 aperture, not user VA. */
/* IA-32 BIOS cold boot uses the kernel system range below the PTE window. */
#define RC95LDR_RC95_I386_BOOT_BASE UINT64_C(0x80000000)
/* Both IA-32 paging modes reserve B0000000 for the shadow PFN
 * database. Leave at least 16 MiB of system PTEs before that region. */
#define RC95LDR_RC95_I386_PFN_DATABASE UINT64_C(0xb0000000)
#define RC95LDR_RC95_I386_SYSTEM_PTE_RESERVE UINT64_C(0x01000000)
#define RC95LDR_RC95_I386_BOOT_LIMIT \
    (RC95LDR_RC95_I386_PFN_DATABASE - RC95LDR_RC95_I386_BOOT_BASE - \
     RC95LDR_RC95_I386_SYSTEM_PTE_RESERVE)
/* Compatibility names for the existing loader-side paging mode tests. */
#define RC95LDR_RC95_I386_LEGACY_BOOT_LIMIT RC95LDR_RC95_I386_BOOT_LIMIT
#define RC95LDR_RC95_I386_PAE_PFN_DATABASE RC95LDR_RC95_I386_PFN_DATABASE
#define RC95LDR_RC95_I386_PAE_SYSTEM_PTE_RESERVE RC95LDR_RC95_I386_SYSTEM_PTE_RESERVE
#define RC95LDR_RC95_I386_PAE_BOOT_LIMIT RC95LDR_RC95_I386_BOOT_LIMIT
/* Live BSP descriptor storage shared by the IA-32 loader and kernel. */
#define RC95LDR_I386_BOOT_TABLES_BYTES 32768u
#define RC95LDR_I386_BOOT_GDT_OFFSET   16u
#define RC95LDR_I386_BOOT_IDT_OFFSET   128u
/* Identity descriptors and the retained register frame occupy the gap
 * between the IDT and PCR; the kernel's descriptor bases do not change. */
#define RC95LDR_I386_BOOT_PHYSICAL_GDTR_OFFSET 0x880u
#define RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET 0x886u
#define RC95LDR_I386_BOOT_FRAME_OFFSET         0x890u
/* Position-independent UEFI transition code, after the saved register frame. */
#define RC95LDR_I386_BOOT_TRANSFER_OFFSET      0x900u
#define RC95LDR_I386_BOOT_PCR_OFFSET   4096u
#define RC95LDR_I386_BOOT_PCR_BYTES    16384u
#define RC95LDR_I386_BOOT_TSS_OFFSET   20480u
#define RC95LDR_I386_BOOT_TSS_BYTES    12288u

#define RC95LDR_I386_BOOT_GDT_LIMIT    (12u * 8u - 1u)
#define RC95LDR_I386_BOOT_IDT_LIMIT    (256u * 8u - 1u)
#define RC95LDR_RC95_AMD64_BOOT_BASE UINT64_C(0xfffff80000000000)
#define RC95LDR_RC95_AMD64_BOOT_LIMIT UINT64_C(0x100000000)
#define RC95LDR_RC95_LOADER_BLOCK_HIGH_HALF 1u
/* Native AMD64 BIOS text-mode handoff only. A matching kernel may write
 * boot progress to the temporary supervisor-only VGA alias. */
#define RC95LDR_RC95_LOADER_BLOCK_BIOS_TEXT_TRACE 2u
/* IA-32 native kernel entry uses the four-directory PAE layout. */
#define RC95LDR_RC95_LOADER_BLOCK_I386_PAE 4u
/* EFI runtime services have entered virtual mode. Architecture-specific
 * flags retain the IA-32 ABI; firmware fields remain physical addresses. */
#define RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME 8u
#define RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME 16u
/* Vista-shaped inner payload, translated into the current NT5 kernel ABI. */
#define RC95LDR_RC95_LOADER_BLOCK_NT6_PAYLOAD 32u
/* Last 1 GiB of the boot-loaded 512 GiB KSEG0 PML4 slot. The native
 * boot allocations occupy only its first 4 GiB; system PTEs start above it. */
#define RC95LDR_AMD64_EFI_RUNTIME_BASE UINT64_C(0xfffff87fc0000000)
#define RC95LDR_AMD64_EFI_RUNTIME_END  UINT64_C(0xfffff88000000000)
/* PDE-aligned permanent runtime aperture at the top of the system-PTE gap.
 * At least 8 MiB of system PTEs remain even at the existing boot limit. */
#define RC95LDR_I386_EFI_RUNTIME_BASE UINT64_C(0xaf800000)
#define RC95LDR_I386_EFI_RUNTIME_END  RC95LDR_RC95_I386_PFN_DATABASE
#define RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT 6u
#define RC95LDR_RC95_I386_PAE_MEMORY_LIMIT UINT64_C(0x200000000)
#define RC95LDR_RC95_AMD64_BOOT_VGA_PHYSICAL UINT64_C(0xb8000)
#define RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL \
    (RC95LDR_RC95_AMD64_BOOT_BASE + RC95LDR_RC95_AMD64_BOOT_VGA_PHYSICAL)
#define RC95LDR_RC95_LOADER_BLOCK_ALLOCATION_SIZE (256u * 1024u)
#define RC95LDR_RC95_LOADER_BLOCK_MAX_SIZE \
    RC95LDR_RC95_LOADER_BLOCK_ALLOCATION_SIZE
#define RC95LDR_RC95_CONFIG_COMPONENT_MAX 160u
#define RC95LDR_RC95_MODULE_MAX 96u
#define RC95LDR_RC95_MEMORY_MAX_RANGES 512u
#define RC95LDR_RC95_BOOT_DRIVER_MAX 96u
#define RC95LDR_RC95_ARC_DISK_MAX 32u

#define RC95LDR_RC95_MODULE_BOOT_DRIVER 0x00000001u
#define RC95LDR_RC95_MODULE_KERNEL      0x00000002u
#define RC95LDR_RC95_MODULE_HAL         0x00000004u
#define RC95LDR_RC95_MODULE_RESOURCE    0x00000008u

#define RC95LDR_RC95_MEMORY_FREE 2u
#define RC95LDR_RC95_MEMORY_BAD 3u
#define RC95LDR_RC95_MEMORY_LOADED_PROGRAM 4u
#define RC95LDR_RC95_MEMORY_LOADER_STACK 8u
#define RC95LDR_RC95_MEMORY_REGISTRY_DATA 19u
#define RC95LDR_RC95_MEMORY_DATA 20u
#define RC95LDR_RC95_MEMORY_NLS_DATA 21u
#define RC95LDR_RC95_MEMORY_MAX_TYPE 29u

typedef uintptr_t RC95LDR_RC95_PTR;

typedef struct _RC95LDR_RC95_LIST_ENTRY
{
    RC95LDR_RC95_PTR Flink;
    RC95LDR_RC95_PTR Blink;
} RC95LDR_RC95_LIST_ENTRY;

typedef struct _RC95LDR_RC95_UNICODE_STRING
{
    uint16_t Length;
    uint16_t MaximumLength;
    RC95LDR_RC95_PTR Buffer;
} RC95LDR_RC95_UNICODE_STRING;

typedef struct _RC95LDR_RC95_MODULE_ENTRY
{
    RC95LDR_RC95_LIST_ENTRY LoadOrderLinks;
    RC95LDR_RC95_PTR ImageBase;
    RC95LDR_RC95_PTR EntryPoint;
    RC95LDR_RC95_PTR PhysicalBase;
    RC95LDR_RC95_PTR PhysicalSize;
    uint32_t ImageSize;
    uint32_t Attributes;
    RC95LDR_RC95_UNICODE_STRING FullImagePath;
    RC95LDR_RC95_UNICODE_STRING BaseImageName;
} RC95LDR_RC95_MODULE_ENTRY;

typedef struct _RC95LDR_RC95_MEMORY_DESCRIPTOR
{
    RC95LDR_RC95_LIST_ENTRY ListEntry;
    uint32_t MemoryType;
    RC95LDR_RC95_PTR BasePage;
    RC95LDR_RC95_PTR PageCount;
} RC95LDR_RC95_MEMORY_DESCRIPTOR;

typedef struct _RC95LDR_RC95_BOOT_DRIVER_ENTRY
{
    RC95LDR_RC95_LIST_ENTRY Link;
    RC95LDR_RC95_UNICODE_STRING FilePath;
    RC95LDR_RC95_UNICODE_STRING RegistryPath;
    RC95LDR_RC95_PTR ModuleEntry;
} RC95LDR_RC95_BOOT_DRIVER_ENTRY;

/* The kernel LPB directly exposes this tree as CONFIGURATION_COMPONENT_DATA.
 * Keep native pointer width and the ARC component field order; this is not
 * a separate wire-only record. */
typedef struct _RC95LDR_RC95_CONFIG_NODE
{
    RC95LDR_RC95_PTR Parent;
    RC95LDR_RC95_PTR FirstChild;
    RC95LDR_RC95_PTR NextSibling;
    uint32_t Class;
    uint32_t Type;
    uint32_t Flags;
    uint16_t Version;
    uint16_t Revision;
    uint32_t Key;
    uint32_t AffinityMask;
    uint32_t DataLength;
    uint32_t IdentifierLength;
    RC95LDR_RC95_PTR Identifier;
    RC95LDR_RC95_PTR ConfigurationData;
} RC95LDR_RC95_CONFIG_NODE;

typedef struct _RC95LDR_RC95_KERNEL_LDR_ENTRY
{
    RC95LDR_RC95_LIST_ENTRY InLoadOrderLinks;
    RC95LDR_RC95_LIST_ENTRY InMemoryOrderLinks;
    RC95LDR_RC95_LIST_ENTRY InInitializationOrderLinks;
    RC95LDR_RC95_PTR DllBase;
    RC95LDR_RC95_PTR EntryPoint;
    uint32_t SizeOfImage;
    RC95LDR_RC95_UNICODE_STRING FullDllName;
    RC95LDR_RC95_UNICODE_STRING BaseDllName;
    uint32_t Flags;
    uint16_t LoadCount;
    uint16_t TlsIndex;
    union
    {
        RC95LDR_RC95_LIST_ENTRY HashLinks;
        struct
        {
            RC95LDR_RC95_PTR SectionPointer;
            uint32_t CheckSum;
        } Section;
    } u1;
    union
    {
        uint32_t TimeDateStamp;
        RC95LDR_RC95_PTR LoadedImports;
    } u2;
    RC95LDR_RC95_PTR EntryPointActivationContext;
    RC95LDR_RC95_PTR PatchInformation;
} RC95LDR_RC95_KERNEL_LDR_ENTRY;

typedef struct _RC95LDR_RC95_KERNEL_LOADER_BLOCK
{
    RC95LDR_RC95_LIST_ENTRY LoadOrderListHead;
    RC95LDR_RC95_LIST_ENTRY MemoryDescriptorListHead;
    RC95LDR_RC95_LIST_ENTRY BootDriverListHead;
    RC95LDR_RC95_PTR KernelStack;
    RC95LDR_RC95_PTR Prcb;
    RC95LDR_RC95_PTR Process;
    RC95LDR_RC95_PTR Thread;
    uint32_t RegistryLength;
    RC95LDR_RC95_PTR RegistryBase;
    RC95LDR_RC95_PTR ConfigurationRoot;
    RC95LDR_RC95_PTR ArcBootDeviceName;
    RC95LDR_RC95_PTR ArcHalDeviceName;
    RC95LDR_RC95_PTR NtBootPathName;
    RC95LDR_RC95_PTR NtHalPathName;
    RC95LDR_RC95_PTR LoadOptions;
    RC95LDR_RC95_PTR NlsData;
    RC95LDR_RC95_PTR ArcDiskInformation;
    RC95LDR_RC95_PTR OemFontFile;
    RC95LDR_RC95_PTR SetupLdrBlock;
    RC95LDR_RC95_PTR Extension;
    struct
    {
        RC95LDR_RC95_PTR CommonDataArea;
        uint32_t MachineType;
        uint32_t VirtualBias;
    } I386;
} RC95LDR_RC95_KERNEL_LOADER_BLOCK;

/* Native RC95 Vista-format payload. The prefix remains compatible with the
 * legacy kernel graph; the firmware tail mirrors this project's NT6 SDK.
 * This is not a claim of compatibility with an independently built Windows
 * kernel or an undocumented Microsoft extension layout. */
typedef struct _RC95LDR_RC95_NT6_FIRMWARE_INFORMATION
{
    uint32_t FirmwareFlags;
    struct
    {
        uint32_t FirmwareVersion;
        RC95LDR_RC95_PTR VirtualEfiRuntimeServices;
        uint32_t SetVirtualAddressMapStatus;
        uint32_t MissedMappingsCount;
    } Efi;
} RC95LDR_RC95_NT6_FIRMWARE_INFORMATION;

typedef struct _RC95LDR_RC95_NT6_LOADER_BLOCK
{
    RC95LDR_RC95_KERNEL_LOADER_BLOCK Prefix;
    RC95LDR_RC95_NT6_FIRMWARE_INFORMATION FirmwareInformation;
} RC95LDR_RC95_NT6_LOADER_BLOCK;

#define RC95LDR_RC95_NT6_BOOT_VIA_WINLOAD 1u
#define RC95LDR_RC95_NT6_RUNTIME_UNAVAILABLE UINT32_MAX
#define RC95LDR_NT6_ACPI_MAX 65536u
#define RC95LDR_NT6_SMBIOS_MAX 65535u
#define RC95LDR_NT6_SMBIOS_EPS_SIZE 31u
#define RC95LDR_NT6_SMBIOS_TABLE_OFFSET 32u
#define RC95LDR_NT6_DRIVER_DB_MAX (16u * 1024u)
#define RC95LDR_NT6_AUX_PERFORMANCE 1u
#define RC95LDR_NT6_AUX_HEADLESS 2u

typedef struct _RC95LDR_NT6_PERFORMANCE
{
    uint64_t StartTime, EndTime; /* monotonic 100 ns units in RC95 */
} RC95LDR_NT6_PERFORMANCE;

typedef struct _RC95LDR_NT6_HEADLESS
{
    uint8_t UsedBiosSettings, DataBits, StopBits, Parity;
    uint32_t BaudRate, PortNumber;
    RC95LDR_RC95_PTR PortAddress; /* I/O port, not a virtual pointer */
    uint16_t PciDeviceId, PciVendorId;
    uint8_t PciBusNumber, PciSlotNumber, PciFunctionNumber;
    uint32_t PciFlags;
    uint32_t SystemGUID[4];
    uint8_t IsMMIODevice, TerminalType;
} RC95LDR_NT6_HEADLESS;

/* RC95 SDK's Vista extension shape; unavailable optional resources remain
 * zero. Vista kernels consume this extension directly.
 * LoaderPagesSpanned is computed by the kernel from the final ownership map. */
typedef struct _RC95LDR_RC95_NT6_LOADER_EXTENSION
{
    uint32_t Size;
    struct
    {
        uint16_t Status, Reserved, DockingState, Capabilities;
        uint32_t DockID, SerialNumber;
    } Profile;
    uint32_t MajorVersion, MinorVersion;
    RC95LDR_RC95_PTR EmInfFileImage;
    uint32_t EmInfFileSize;
    RC95LDR_RC95_PTR TriageDumpBlock;
    RC95LDR_RC95_PTR LoaderPagesSpanned;
    RC95LDR_RC95_PTR HeadlessLoaderBlock, SMBiosEPSHeader, DrvDBImage;
    uint32_t DrvDBSize;
    RC95LDR_RC95_PTR NetworkLoaderBlock;
#if UINTPTR_MAX == UINT32_MAX
    RC95LDR_RC95_PTR HalpIRQLToTPR, HalpVectorToIRQL;
#endif
    RC95LDR_RC95_LIST_ENTRY FirmwareDescriptorListHead;
    RC95LDR_RC95_PTR AcpiTable;
    uint32_t AcpiTableSize, BootFlags;
    RC95LDR_RC95_PTR LoaderPerformanceData;
    RC95LDR_RC95_LIST_ENTRY BootApplicationPersistentData;
    RC95LDR_RC95_PTR WmdTestResult;
    uint32_t BootIdentifier[4];
} RC95LDR_RC95_NT6_LOADER_EXTENSION;

typedef struct _RC95LDR_RC95_NLS_DATA_BLOCK
{
    RC95LDR_RC95_PTR AnsiCodePageData;
    RC95LDR_RC95_PTR OemCodePageData;
    RC95LDR_RC95_PTR UnicodeCodePageData;
} RC95LDR_RC95_NLS_DATA_BLOCK;

typedef struct _RC95LDR_RC95_ARC_DISK_SIGNATURE
{
    RC95LDR_RC95_LIST_ENTRY ListEntry;
    uint32_t Signature;
    RC95LDR_RC95_PTR ArcName;
    uint32_t Checksum;
    uint8_t ValidPartitionTable;
    uint8_t ExtendedInt13;
    uint8_t IsGpt;
    uint8_t Reserved;
    uint8_t GptSignature[16];
} RC95LDR_RC95_ARC_DISK_SIGNATURE;

typedef struct _RC95LDR_RC95_ARC_DISK_INFORMATION
{
    RC95LDR_RC95_LIST_ENTRY DiskSignatureListHead;
} RC95LDR_RC95_ARC_DISK_INFORMATION;

typedef struct _RC95LDR_RC95_NATIVE_LOADER_BLOCK
{
    uint32_t Signature;
    uint32_t Size;
    uint32_t AbiVersion;
    uint32_t Flags;
    uint32_t OsMajorVersion;
    uint32_t OsMinorVersion;
    uint32_t OsBuildNumber;
    uint32_t Architecture;
    uint32_t MachineType;
    uint32_t FirmwareIsUefi;
    uint32_t FirmwareVersion;
    uint32_t RegistryLength;
    RC95LDR_RC95_PTR FirmwareSystemTable;
    RC95LDR_RC95_PTR FirmwareServices;
    RC95LDR_RC95_PTR FirmwareMap;
    uint32_t FirmwareMapSize;
    uint32_t FirmwareMapDescriptorSize;
    RC95LDR_RC95_LIST_ENTRY LoadOrderListHead;
    RC95LDR_RC95_LIST_ENTRY MemoryDescriptorListHead;
    RC95LDR_RC95_LIST_ENTRY BootDriverListHead;
    RC95LDR_RC95_PTR KernelEntry;
    RC95LDR_RC95_PTR KernelBase;
    RC95LDR_RC95_PTR HalBase;
    RC95LDR_RC95_PTR SystemHive;
    RC95LDR_RC95_PTR ConfigurationRoot;
    RC95LDR_RC95_PTR NlsData;
    RC95LDR_RC95_PTR ArcDiskInformation;
    uint32_t ModuleCount;
    uint32_t MemoryRangeCount;
    uint32_t BootDriverCount;
    uint32_t Reserved;
    RC95LDR_RC95_PTR BootDevice;
    RC95LDR_RC95_PTR HalDevice;
    RC95LDR_RC95_PTR SystemRoot;
    RC95LDR_RC95_PTR LoadOptions;
    RC95LDR_RC95_PTR NtHalPath;
    RC95LDR_RC95_PTR ConfigurationRootBase;
    uint64_t SystemHiveAllocationSize;
    uint64_t ConfigurationRootSize;
    uint64_t NlsDataSize;
    uint64_t ArcDiskInformationSize;
    uint32_t NlsAnsiDataSize;
    uint32_t NlsOemDataSize;
    uint32_t NlsUnicodeDataSize;
    uint32_t Reserved3;
    RC95LDR_RC95_PTR KernelLoaderBlock;
    uint32_t KernelLoaderBlockSize;
    uint32_t Reserved2;
    uint32_t Nt6AcpiTableSize, Nt6SmbiosTableSize;
    uint32_t Nt6DriverDbSize, Nt6AuxFlags;
    uint8_t Nt6BootIdentifier[16];
} RC95LDR_RC95_NATIVE_LOADER_BLOCK;

/* Stable native-dispatch diagnostics. Zero means valid; for indexed
 * records the upper 16 bits hold the one-based list index. */
#define RC95LDR_RC95_VALIDATION_INPUT          0x211u
#define RC95LDR_RC95_VALIDATION_HEADER         0x212u
#define RC95LDR_RC95_VALIDATION_MACHINE        0x213u
#define RC95LDR_RC95_VALIDATION_ALIAS          0x214u
#define RC95LDR_RC95_VALIDATION_FIRMWARE       0x215u
#define RC95LDR_RC95_VALIDATION_EXTENTS        0x216u
#define RC95LDR_RC95_VALIDATION_MODULE_LIST    0x217u
#define RC95LDR_RC95_VALIDATION_MEMORY_LIST    0x218u
#define RC95LDR_RC95_VALIDATION_DRIVER_LIST    0x219u
#define RC95LDR_RC95_VALIDATION_PATHS          0x21au
#define RC95LDR_RC95_VALIDATION_MODULE         0x21bu
#define RC95LDR_RC95_VALIDATION_KERNEL_HAL     0x21cu
#define RC95LDR_RC95_VALIDATION_MEMORY        0x21du
#define RC95LDR_RC95_VALIDATION_REGISTRY       0x21eu
#define RC95LDR_RC95_VALIDATION_CONFIG_MEMORY  0x21fu
#define RC95LDR_RC95_VALIDATION_NLS_MEMORY     0x220u
#define RC95LDR_RC95_VALIDATION_ARC_MEMORY     0x221u
#define RC95LDR_RC95_VALIDATION_EFI_MEMORY     0x222u
#define RC95LDR_RC95_VALIDATION_MODULE_MEMORY  0x223u
#define RC95LDR_RC95_VALIDATION_CONFIG_TREE    0x224u
#define RC95LDR_RC95_VALIDATION_NLS            0x225u
#define RC95LDR_RC95_VALIDATION_ARC            0x226u
#define RC95LDR_RC95_VALIDATION_DRIVER         0x227u
#define RC95LDR_RC95_VALIDATION_KERNEL_BLOCK   0x228u
#define RC95LDR_RC95_VALIDATION_I386_STATE     0x229u
#define RC95LDR_RC95_VALIDATION_I386_OWNERSHIP 0x22au

uint32_t Rc95LdrValidateRc95NativeLoaderBlockDetail(const void *Buffer,
                                        size_t AvailableSize,
                                        const void **KernelLoaderBlock);

int Rc95LdrValidateRc95NativeLoaderBlock(const void *Buffer,
                                        size_t AvailableSize,
                                        const void **KernelLoaderBlock);


/* Refresh the Vista firmware tail after a prevalidated native UEFI map
 * transition. Only callable on the low, loader-owned graph. */
int Rc95LdrRc95UpdateNt6Firmware(RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
                                size_t AvailableSize);

/* Only call after validating the native graph. The address is physical
 * even when the list links have already been translated to kernel VA. */
int Rc95LdrRc95OwnedPhysicalRange(
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block,
    uint64_t Base, uint64_t Size, uint32_t MemoryType);

/* Validate a low BIOS block and rewrite the complete retained pointer graph
 * to its kernel alias. This is a one-way, pre-CR3 transfer operation. */
int Rc95LdrTranslateRc95I386LoaderBlock(void *Buffer, size_t AvailableSize,
                                        uint64_t *KernelAlias);
/* Check all AMD64 translation preconditions without mutating the graph. */
int Rc95LdrCanTranslateRc95I386LoaderBlock(void *Buffer, size_t AvailableSize);
int Rc95LdrCanTranslateRc95Amd64LoaderBlock(void *Buffer, size_t AvailableSize);
int Rc95LdrTranslateRc95Amd64LoaderBlock(void *Buffer, size_t AvailableSize,
                                        uint64_t *KernelAlias);

#endif



