/*
 * PROJECT:    RC95-OS shared loader ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Define the bounded RC95 loader-block v2 wire format
 * COPYRIGHT:  Copyright 2027 CATV 95 Republic <dev@rc95-os.org>
 */
#ifndef _REACTOS_RC95LDR_LOADERBLOCK_H_
#define _REACTOS_RC95LDR_LOADERBLOCK_H_

#include <stddef.h>
#include <stdint.h>

#define RC95LDR_RC95_LOADER_BLOCK_SIGNATURE 0x4c393552u
#define RC95LDR_RC95_LOADER_BLOCK_VERSION 2u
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

typedef struct _RC95LDR_RC95_CONFIG_NODE
{
    uint32_t Class;
    uint32_t Type;
    uint32_t Flags;
    uint32_t Key;
    uint32_t AffinityMask;
    uint16_t Version;
    uint16_t Revision;
    uint32_t IdentifierLength;
    uint32_t DataLength;
    uint64_t Parent;
    uint64_t FirstChild;
    uint64_t NextSibling;
    uint64_t Identifier;
    uint64_t ConfigurationData;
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
} RC95LDR_RC95_NATIVE_LOADER_BLOCK;

int Rc95LdrValidateRc95NativeLoaderBlock(const void *Buffer,
                                        size_t AvailableSize,
                                        const void **KernelLoaderBlock);

#endif
