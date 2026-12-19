/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Layout contract of the flat protected-mode rc95ldr.sys payload
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_BIOS_IMAGE_H_
#define _RC95LDR_BIOS_IMAGE_H_

#include "rc95ldrbiosplatformprovider.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * rc95ldr.sys is one flat B95I segment linked at RC95LDR_BIOS_IMAGE_LOAD_ADDRESS
 * (bios/image.ld). The Stage-1 loader enters Rc95LdrBiosStage1Main directly,
 * so the payload has no C runtime start-up: every object below is statically
 * initialized and lives inside the segment, which keeps it covered by the
 * B95I CRC and by the allocator reservation Rc95LdrBiosStageMain makes.
 *
 * Rc95LdrBiosStage1Main requires the startup descriptor, the platform
 * provider and the protected-mode stack to be disjoint, 4-byte aligned (the
 * stack top 16-byte aligned) and inside a loaded segment. The sections below
 * are the only way those objects are placed; image.ld orders them first.
 */
#define RC95LDR_BIOS_IMAGE_LOAD_ADDRESS     0x100000u
#define RC95LDR_BIOS_IMAGE_PAGE_SIZE        0x1000u
/* Equals RC95LDR_BIOS_STAGE1_STACK_SIZE in stage.c; stage.c validates it. */
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
#include "rc95ldrbiosamd64stage1.h"
#define RC95LDR_BIOS_IMAGE_STACK_SIZE RC95LDR_BIOS_AMD64_S1_STACK_SIZE
#else
#define RC95LDR_BIOS_IMAGE_STACK_SIZE 0x80000u
#endif
/* E820 ranges the provider may keep; the BIOS map is rejected above this. */
#define RC95LDR_BIOS_IMAGE_FIRMWARE_RANGES  128u
#define RC95LDR_BIOS_IMAGE_PATH_CHARS       260u

#define RC95LDR_BIOS_IMAGE_STARTUP_SECTION  ".b95st"
#define RC95LDR_BIOS_IMAGE_PROVIDER_SECTION ".b95pv"
#define RC95LDR_BIOS_IMAGE_STACK_SECTION    ".b95sk"

#define RC95LDR_BIOS_IMAGE_STATE_VERSION    1u

/*
 * Provider-owned state. The native provider context must stay first: the
 * allocator callbacks, WINLOAD and the boot-request callbacks all receive a
 * pointer to this object as their context (Rc95LdrBiosBuildPlatform).
 */
typedef struct _RC95LDR_BIOS_IMAGE_STATE {
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT Provider;
    uint32_t StructureSize;
    uint32_t Version;
    RC95LDR_BIOS_NATIVE_STARTUP_CONFIG StartupConfig;
    RC95LDR_FIRMWARE_MEMORY_RANGE FirmwareRanges[RC95LDR_BIOS_IMAGE_FIRMWARE_RANGES];
    uint16_t KernelPath[RC95LDR_BIOS_IMAGE_PATH_CHARS];
    uint16_t HalPath[RC95LDR_BIOS_IMAGE_PATH_CHARS];
    uint16_t BootDriverDirectory[RC95LDR_BIOS_IMAGE_PATH_CHARS];
    uint16_t SystemHivePath[RC95LDR_BIOS_IMAGE_PATH_CHARS];
} RC95LDR_BIOS_IMAGE_STATE;

/* Link-time symbols the packager reads from the linked payload. */
extern RC95LDR_BIOS_STARTUP Rc95LdrBiosImageStartup;
extern RC95LDR_BIOS_PLATFORM_PROVIDER Rc95LdrBiosImageProvider;
extern RC95LDR_BIOS_IMAGE_STATE Rc95LdrBiosImageState;
/* The stack grows down from Rc95LdrBiosImageStack + RC95LDR_BIOS_IMAGE_STACK_SIZE,
 * which is the ProtectedStackTop the packager places in B95C/B95H. */
extern unsigned char Rc95LdrBiosImageStack[RC95LDR_BIOS_IMAGE_STACK_SIZE];

/* Configure callback bound into Rc95LdrBiosImageState.Provider. */
RC95LDR_STATUS Rc95LdrBiosImageConfigure(
    void *Context, RC95LDR_BIOS_STARTUP *Startup);

#ifdef __cplusplus
}
#endif
#endif
