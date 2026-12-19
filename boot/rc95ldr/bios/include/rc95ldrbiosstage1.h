#ifndef _RC95LDR_BIOS_STAGE1_H_
#define _RC95LDR_BIOS_STAGE1_H_

#include <stddef.h>
#include "rc95ldrbiosstage.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * B95C is the link/packager-time configuration embedded in the real-mode
 * Stage-1 image. The Stage-1 disk loader must validate this block before
 * using any pointer. All pointer fields are 32-bit physical addresses.
 */
#define RC95LDR_BIOS_STAGE1_CONFIG_SIGNATURE 0x43353942u /* B95C */
#define RC95LDR_BIOS_STAGE1_CONFIG_VERSION 2u
#define RC95LDR_BIOS_STAGE1_CONFIG_SIZE 32u

#pragma pack(push, 1)
typedef struct _RC95LDR_BIOS_STAGE1_CONFIG {
    uint32_t Signature;
    uint16_t Version;
    uint16_t HeaderSize;
    uint32_t StartupDescriptor;
    uint32_t PlatformProvider;
    uint32_t ProtectedStackTop;
    uint32_t Stage1MainEntry; /* Rc95LdrBiosStage1Main in the B95I payload */
    uint32_t ManifestLba;
    uint32_t SectorShift;
} RC95LDR_BIOS_STAGE1_CONFIG;

/*
 * B95H is the runtime handoff built by the Stage-1 disk loader after all
 * B95I payload extents have been loaded. Stage1Main verifies their CRCs
 * before invoking StageMain. It is distinct from
 * both the on-disk B95S bootstrap header and B95I payload manifest.
 */
#define RC95LDR_BIOS_STAGE1_HANDOFF_PHYSICAL 0x6f00u
#define RC95LDR_BIOS_STAGE1_HANDOFF_SIGNATURE 0x48353942u /* B95H */
#define RC95LDR_BIOS_STAGE1_HANDOFF_VERSION 2u
#define RC95LDR_BIOS_STAGE1_HANDOFF_SIZE 32u

/*
 * B95H.ExecutionMode records the CPU mode the Stage-1 loader enters the
 * payload in. An i386 Stage 1 writes 0 (the value this byte always held while
 * it was reserved); the AMD64 Stage 1 writes 1 after switching to IA-32e mode
 * (see rc95ldrbiosamd64stage1.h). Stage1Main refuses a handoff whose mode does
 * not match the architecture the payload was built for, so a payload can never
 * be entered by the wrong Stage 1.
 */
#define RC95LDR_BIOS_STAGE1_MODE_PROTECTED32 0u
#define RC95LDR_BIOS_STAGE1_MODE_LONG64 1u
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#define RC95LDR_BIOS_STAGE1_EXPECTED_MODE RC95LDR_BIOS_STAGE1_MODE_LONG64
#else
#define RC95LDR_BIOS_STAGE1_EXPECTED_MODE RC95LDR_BIOS_STAGE1_MODE_PROTECTED32
#endif

typedef struct _RC95LDR_BIOS_STAGE1_HANDOFF {
    uint32_t Signature;
    uint16_t Version;
    uint16_t HeaderSize;
    uint8_t BootDrive;
    uint8_t SectorShift;
    uint8_t ExecutionMode; /* RC95LDR_BIOS_STAGE1_MODE_*; Reserved0 follows */
    uint8_t Reserved0;
    uint32_t StartupDescriptor;
    uint32_t PlatformProvider;
    uint32_t ProtectedStackTop;
    uint64_t ManifestLba;
} RC95LDR_BIOS_STAGE1_HANDOFF;
#pragma pack(pop)

#if defined(__cplusplus)
static_assert(sizeof(RC95LDR_BIOS_STAGE1_CONFIG) == RC95LDR_BIOS_STAGE1_CONFIG_SIZE, "B95C ABI");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, StartupDescriptor) == 8, "B95C startup offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, PlatformProvider) == 12, "B95C provider offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, ProtectedStackTop) == 16, "B95C stack offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, Stage1MainEntry) == 20, "B95C entry offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, ManifestLba) == 24, "B95C LBA offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_CONFIG, SectorShift) == 28, "B95C sector shift offset");
static_assert(sizeof(RC95LDR_BIOS_STAGE1_HANDOFF) == RC95LDR_BIOS_STAGE1_HANDOFF_SIZE, "B95H ABI");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, BootDrive) == 8, "B95H drive offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, SectorShift) == 9, "B95H sector shift offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ExecutionMode) == 10, "B95H execution mode offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, StartupDescriptor) == 12, "B95H startup offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, PlatformProvider) == 16, "B95H provider offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ProtectedStackTop) == 20, "B95H stack offset");
static_assert(offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ManifestLba) == 24, "B95H LBA offset");
#else
typedef char RC95LDR_BIOS_STAGE1_CONFIG_SIZE_CHECK[
    sizeof(RC95LDR_BIOS_STAGE1_CONFIG) == RC95LDR_BIOS_STAGE1_CONFIG_SIZE ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_STARTUP_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, StartupDescriptor) == 8 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_PROVIDER_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, PlatformProvider) == 12 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_STACK_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, ProtectedStackTop) == 16 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_ENTRY_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, Stage1MainEntry) == 20 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_LBA_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, ManifestLba) == 24 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_CONFIG_SECTOR_SHIFT_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_CONFIG, SectorShift) == 28 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_SIZE_CHECK[
    sizeof(RC95LDR_BIOS_STAGE1_HANDOFF) == RC95LDR_BIOS_STAGE1_HANDOFF_SIZE ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_DRIVE_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, BootDrive) == 8 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_SECTOR_SHIFT_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, SectorShift) == 9 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_MODE_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ExecutionMode) == 10 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_STARTUP_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, StartupDescriptor) == 12 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_PROVIDER_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, PlatformProvider) == 16 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_STACK_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ProtectedStackTop) == 20 ? 1 : -1];
typedef char RC95LDR_BIOS_STAGE1_HANDOFF_LBA_OFFSET_CHECK[
    offsetof(RC95LDR_BIOS_STAGE1_HANDOFF, ManifestLba) == 24 ? 1 : -1];
#endif

/*
 * Called by the protected-mode Stage-1 loader with a pointer to its
 * low-memory B95H handoff. The wrapper validates the ABI and loaded B95I
 * manifest/CRCs before dispatching to the existing provider coordinator. The handoff, startup/provider objects,
 * and stack must remain reserved and identity mapped for the whole call.
 */
RC95LDR_STATUS Rc95LdrBiosStage1Main(
    const RC95LDR_BIOS_STAGE1_HANDOFF *Handoff);

#ifdef __cplusplus
}
#endif
#endif
