/*
 * PROJECT:    RC95-OS UEFI Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    UEFI WINLOAD platform: allocator, memory map, physical memory,
 *             kernel handoff binding and RC95-OS request construction
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_UEFI_WINLOAD_PLATFORM_H_
#define _RC95LDR_UEFI_WINLOAD_PLATFORM_H_

#include "rc95ldruefientry.h"
#include "rc95ldruefihandoff.h"
#include "rc95ldruefiwinloadflow.h"
#include "rc95ldrentry.h"
#include "rc95ldrphysmem.h"
#include "rc95ldrpolicy.h"
#include "rc95ldrrc95nativeprovider.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_UEFI_WINLOAD_PLATFORM_VERSION 3u
#define RC95LDR_UEFI_REQUEST_PATH_CHARS (RC95LDR_MAX_SYSTEM_ROOT_CHARS + 40u)
#define RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS 128u

typedef struct _RC95LDR_UEFI_PLATFORM_ALLOCATION {
    uint64_t Base;          /* aligned, identity-mapped address handed out */
    uint64_t Size;          /* page-rounded usable size */
    uint64_t RequestedSize; /* exactly what the caller asked for */
    uint64_t RawBase;       /* firmware allocation (kept whole for FreePages) */
    uint64_t RawPages;
    uint32_t InUse;
    uint32_t Reserved;
    uint64_t TransactionId;
    uint64_t Generation;
} RC95LDR_UEFI_PLATFORM_ALLOCATION;

/*
 * Everything the final EFI image's WINLOAD startup needs from UEFI, with no
 * dependency on FreeLoader. The state is image-owned (static in the image
 * configuration) and is bound to the running firmware by
 * Rc95LdrUefiWinloadPlatformPrepare, which the image entry calls after the
 * boot-volume services exist and before WINLOAD starts.
 *
 * Provided: the page allocator with its own ledger (independent of the
 * boot-volume services, which the WIM source release destroys before WINLOAD
 * allocates anything), ValidateAllocationExtent, the
 * firmware memory map in RC95LDR_FIRMWARE_MEMORY_KIND terms, UEFI-backed
 * physical-memory operations, the AMD64 ExitBootServices + validated handoff,
 * and RC95-OS WINLOAD request construction.
 *
 * Platform.OpenFile/ReadFileAt/CloseFile exist (WINLOAD's request validation
 * requires them) but grant no ambient access and return Rc95LdrUnsupported:
 * WINLOAD reads through the scoped file provider the UEFI flow installs.
 *
 * NOT provided: native preparation. Building the kernel loader block needs
 * RC95-OS ABI inputs (loader-state, metadata, boot-driver set, hardware
 * inventory) that this layer cannot invent. BuildNativePreparation is
 * therefore bound to a callback that fails closed with Rc95LdrUnsupported
 * after the kernel has been validated and mapped and before any firmware
 * exit. A cold boot cannot complete until that callback is replaced.
 */
typedef struct _RC95LDR_UEFI_WINLOAD_PLATFORM_STATE {
    uint32_t StructureSize;
    uint32_t Version;
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image;
    RC95LDR_WINLOAD_PLATFORM Platform;     /* what Startup.Platform points at */
    RC95LDR_UEFI_PLATFORM_ALLOCATION Allocations[RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS];
    uint64_t ActiveTransactionId;
    uint64_t LastAllocationGeneration;
    RC95LDR_NATIVE_ALLOCATION_SET AllocationSet;
    RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT Handoff;
    RC95LDR_PHYSMEM_OPS PhysicalMemory;
    /* Caller-owned boot metadata must remain valid through WINLOAD. */
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT NativeInput;
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT NativeContext;
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *NativeResult;
    RC95LDR_FIRMWARE_MEMORY_RANGE NativeRanges[RC95LDR_MEMORYMAP_MAX_RAW];
    RC95LDR_ARC_DISK_INPUT ArcDisks[RC95LDR_ARC_DISK_MAX];
    char ArcDiskNames[RC95LDR_ARC_DISK_MAX][48];
    uint32_t ArcDiskCount;
    uint32_t HandoffAttached;
    uint32_t Prepared;
    uint64_t ClockStartTsc, ClockTicksPerMillisecond, ClockLastMilliseconds;
    /* Request path storage; valid from BuildBootRequest to ReleaseBootRequest. */
    uint16_t KernelPath[RC95LDR_UEFI_REQUEST_PATH_CHARS];
    uint16_t HalPath[RC95LDR_UEFI_REQUEST_PATH_CHARS];
    uint16_t BootDriverDirectory[RC95LDR_UEFI_REQUEST_PATH_CHARS];
    uint16_t SystemHivePath[RC95LDR_UEFI_REQUEST_PATH_CHARS];
    RC95LDR_TEXTUI TextUi;
    RC95LDR_TEXTUI_EXT TextUiExtension;
} RC95LDR_UEFI_WINLOAD_PLATFORM_STATE;

/* Binds State to the running firmware and wires it into Startup (Platform,
 * Context, FirmwareHandoffContext). Services is accepted for the image-hook
 * signature and ignored. On error State is left unprepared. */
RC95LDR_STATUS Rc95LdrUefiWinloadPlatformPrepare(
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
    const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
    RC95LDR_MODULE_SERVICES *Services,
    RC95LDR_WINLOAD_STARTUP *Startup);

/* Bind caller-supplied SYSTEM/NLS/disk/inventory inputs to live UEFI state.
 * Result storage must outlive the WINLOAD transaction. */
RC95LDR_STATUS Rc95LdrUefiBindNativePreparation(
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
    const RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result);

/* Call when WINLOAD returned (it never does after a successful handoff). */
void Rc95LdrUefiWinloadPlatformRelease(
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
    RC95LDR_WINLOAD_STARTUP *Startup);

/* RC95LDR_BUILD_BOOT_REQUEST / RC95LDR_RELEASE_BOOT_REQUEST. The context is
 * the RC95LDR_UEFI_WINLOAD_FLOW_CONTEXT the UEFI flow passes; its
 * CallerContext must be the platform state (Startup.Context). */
RC95LDR_STATUS Rc95LdrUefiBuildRc95BootRequest(
    void *FlowContext, RC95LDR_WINLOAD_REQUEST *Request);
void Rc95LdrUefiReleaseRc95BootRequest(
    void *FlowContext, RC95LDR_WINLOAD_REQUEST *Request);

/* EFI memory type -> RC95LDR_FIRMWARE_MEMORY_KIND. Exposed for tests. */
uint32_t Rc95LdrUefiFirmwareMemoryKind(uint32_t EfiMemoryType);

#ifdef __cplusplus
}
#endif
#endif

