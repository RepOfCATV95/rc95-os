#ifndef _RC95LDR_UEFI_IMAGE_BOOT_H_
#define _RC95LDR_UEFI_IMAGE_BOOT_H_

#include "rc95ldruefinativeboot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_UEFI_IMAGE_BOOT_CONFIG_SIGNATURE 0x42353952u /* R95B */
#define RC95LDR_UEFI_IMAGE_BOOT_CONFIG_VERSION 2u

/* The selected image boot flow is explicit; zero/unknown values are rejected. */
typedef enum _RC95LDR_UEFI_IMAGE_BOOT_MODE {
    Rc95LdrUefiBootRc95Wim = 1,
    Rc95LdrUefiBootWindowsBcd = 2
} RC95LDR_UEFI_IMAGE_BOOT_MODE;

/*
 * Minimal image-owned input/output contract for the PE/COFF entry shim.
 *
 * The final EFI executable defines exactly one writable instance named
 * Rc95LdrUefiImageBootConfiguration. It supplies the WINLOAD startup
 * contract. Startup.Platform and the request/release callbacks carry the
 * image's memory-management, memory-map and architecture-specific
 * kernel-handoff operations.
 *
 * BCD discovery scratch fields are retained for ABI compatibility but are
 * unused by the production RC95-OS WIM boot path. The image entry opens the
 * loaded-image device's Simple File System and selects RC95-OS from
 * sources/boot.wim.
 */
typedef struct _RC95LDR_UEFI_IMAGE_BOOT_CONFIG {
    uint32_t Signature;
    uint32_t StructureSize;
    uint32_t Version;
    uint32_t Architecture;

    /* Windows BCD discovery scratch; required only in WindowsBcd mode. */
    RC95LDR_PARTITION_INFO *Partitions;
    size_t PartitionCapacity;
    RC95LDR_BCD_BOOT_CANDIDATE *Candidates;
    size_t CandidateCapacity;
    size_t CandidateCount;
    void *HiveBuffer;
    size_t HiveCapacity;

    /* Platform memory/handoff policy and WINLOAD transaction result. */
    RC95LDR_WINLOAD_STARTUP Startup;
    RC95LDR_WINLOAD_RESULT Result;

    /* WIM boot output and optional presentation. */
    RC95LDR_WINDOWS_INSTALLATION SelectedInstallation;
    size_t SelectedEspIndex;
    const RC95LDR_TEXTUI *TextUi;

    /* Version 2: select one of the two independently validated OS flows.
     * WindowsBcd requires the bounded partition/candidate/hive workspaces
     * above; RC95Wim uses the loaded image's sources/boot.wim. */
    uint32_t BootMode;
    uint32_t Reserved;

    /* Optional platform binding (RC95Wim mode only). Startup.Platform is
     * image-owned and cannot know the running firmware's handles at link
     * time, so when PreparePlatform is set the image entry calls it once the
     * boot-volume services exist and before WINLOAD starts. It may fill
     * Startup (Platform operations, FirmwareHandoffContext, Context). On
     * failure the boot stops and ReleasePlatform is not called. After WINLOAD
     * returns, ReleasePlatform runs whatever the status. NULL keeps
     * Startup exactly as the image supplied it. */
    RC95LDR_STATUS (*PreparePlatform)(
        void *PlatformContext, const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
        RC95LDR_MODULE_SERVICES *Services, RC95LDR_WINLOAD_STARTUP *Startup);
    void (*ReleasePlatform)(
        void *PlatformContext, RC95LDR_WINLOAD_STARTUP *Startup);
    void *PlatformContext;
} RC95LDR_UEFI_IMAGE_BOOT_CONFIG;

/* Defined by the final EFI application, not by the shared static library. */
extern RC95LDR_UEFI_IMAGE_BOOT_CONFIG Rc95LdrUefiImageBootConfiguration;

RC95LDR_STATUS Rc95LdrUefiValidateImageBootConfig(
    const RC95LDR_UEFI_IMAGE_BOOT_CONFIG *Configuration,
    uint32_t NativeArchitecture);

#ifdef __cplusplus
}
#endif
#endif
