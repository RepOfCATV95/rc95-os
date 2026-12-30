#ifndef _RC95LDR_NATIVE_LOADER_BLOCK_H_
#define _RC95LDR_NATIVE_LOADER_BLOCK_H_
#include "rc95ldrntabi.h"
#include "rc95ldrprofile.h"
#include "rc95ldrpe.h"
#include <reactos/rc95ldr/loaderblock.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_MODULE_DEPENDENCY  0x00000000u /* Executable load-order DLL, not a driver. */
#define RC95LDR_MODULE_BOOT_DRIVER 0x00000001u
#define RC95LDR_MODULE_KERNEL      0x00000002u
#define RC95LDR_MODULE_HAL         0x00000004u
#define RC95LDR_MODULE_RESOURCE    0x00000008u /* Load-order module, not a boot driver. */
#define RC95LDR_MEMORY_MAX_RANGES  512u
#define RC95LDR_MODULE_MAX         96u
#define RC95LDR_NATIVE_LOADER_INPUT_VERSION 7u
typedef struct _RC95LDR_LOADED_MODULE {
    uint64_t ImageBase, ImageSize, EntryPoint; /* ImageBase is the loader virtual address. */
    uint64_t PhysicalBase, PhysicalSize; /* Complete contiguous physical backing allocation. */
    uint32_t Flags;
    const char *Path;
    const char *RegistryPath;
    /* Points to validated, immutable PE metadata that outlives page-table construction. */
    const RC95LDR_PE_SECTION_INFO *PeSections;
    uint32_t PeSectionCount, PeSizeOfHeaders;
} RC95LDR_LOADED_MODULE;
typedef struct _RC95LDR_MEMORY_RANGE {
    uint64_t BasePage, PageCount;
    uint32_t Type;
    uint32_t Reserved;
} RC95LDR_MEMORY_RANGE;
typedef struct _RC95LDR_NATIVE_LOADER_INPUT {
    uint32_t StructureSize, Version;
    uint32_t OsMajorVersion, OsMinorVersion, OsBuildNumber;
    RC95LDR_NT_TARGET_VERSION NtVersion;
    RC95LDR_NT_TARGET_ARCH Architecture;
    uint32_t MachineType;
    const RC95LDR_NT_ARCH_LOADER_BLOCK *ArchitectureBlock;
    uint32_t FirmwareIsUefi, FirmwareVersion;
    uint64_t FirmwareSystemTable, VirtualEfiRuntimeServices, FirmwareMapAddress;
    uint32_t FirmwareMapSize, FirmwareMapDescriptorSize;
    uint32_t RegistryLength;
    const void *RegistryBase;
    uint32_t ModuleCount;
    const RC95LDR_LOADED_MODULE *Modules;
    uint32_t MemoryRangeCount;
    const RC95LDR_MEMORY_RANGE *MemoryRanges;
    const char *ArcBootDevice, *ArcHalDevice, *NtBootPath, *NtHalPath, *LoadOptions;
    RC95LDR_NT_PTR ConfigurationRoot, LoaderExtension, NlsData, ArcDiskInformation;
} RC95LDR_NATIVE_LOADER_INPUT;
#define RC95LDR_RC95_LOADER_INPUT_VERSION 5u
typedef struct _RC95LDR_RC95_LOADER_INPUT {
    uint32_t StructureSize, Version;
    uint32_t OsMajorVersion, OsMinorVersion, OsBuildNumber;
    uint32_t Architecture, MachineType;
    uint32_t FirmwareIsUefi, FirmwareVersion;
    uint64_t FirmwareSystemTable, FirmwareServices, FirmwareMap;
    uint32_t FirmwareMapSize, FirmwareMapDescriptorSize;
    uint32_t RegistryLength;
    uint64_t SystemHiveAllocationSize;
    const void *SystemHive;
    uint32_t ModuleCount;
    const RC95LDR_LOADED_MODULE *Modules;
    uint32_t MemoryRangeCount;
    const RC95LDR_MEMORY_RANGE *MemoryRanges;
    const char *BootDevice, *HalDevice, *SystemRoot, *LoadOptions, *NtHalPath;
    uint64_t ConfigurationRoot, ConfigurationRootBase, NlsData, ArcDiskInformation;
    uint64_t ConfigurationRootSize, NlsDataSize, ArcDiskInformationSize;
    uint32_t NlsAnsiDataSize, NlsOemDataSize, NlsUnicodeDataSize;
    RC95LDR_NT_TARGET_VERSION PayloadVersion; /* zero or NT5 retains the legacy bridge */
    const void *AcpiRoot, *SmbiosTable;
    uint32_t AcpiRootSize, SmbiosTableSize;
    uint8_t SmbiosMajor, SmbiosMinor;
    uint8_t BootIdentifier[16];
    const RC95LDR_NT6_PERFORMANCE *Performance;
    const RC95LDR_NT6_HEADLESS *Headless;
    const void *DriverDatabase;
    uint32_t DriverDatabaseSize;
} RC95LDR_RC95_LOADER_INPUT;
RC95LDR_STATUS Rc95LdrBuildNtLegacyLoaderBlock(const RC95LDR_NATIVE_LOADER_INPUT*,void*,size_t,size_t*);
RC95LDR_STATUS Rc95LdrBuildReactOsLoaderBlock(const RC95LDR_NATIVE_LOADER_INPUT*,void*,size_t,size_t*);
RC95LDR_STATUS Rc95LdrBuildWindowsModernLoaderBlock(const RC95LDR_NATIVE_LOADER_INPUT*,void*,size_t,size_t*);
RC95LDR_STATUS Rc95LdrBuildRc95NativeLoaderBlock(const RC95LDR_RC95_LOADER_INPUT*,void*,size_t,size_t*);
#ifdef __cplusplus
}
#endif
#endif
