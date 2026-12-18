/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Flow context the BIOS boot-from-WIM transaction hands to the
 *             boot-request callbacks
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95LDR_BIOS_WIM_H_
#define _RC95LDR_BIOS_WIM_H_

#include "rc95ldrbiosstartup.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * BuildBootRequest/ReleaseBootRequest receive this object as their Context
 * during the ISO 9660 -> sources\boot.wim -> RC95-OS flow. CallerContext is
 * the startup descriptor's Context (the provider-owned object). The first two
 * members deliberately match RC95LDR_BIOS_NTFS_WINLOAD_CONTEXT and
 * RC95LDR_BIOS_BTRFS_WINLOAD_CONTEXT so one request builder can serve every
 * BIOS boot route.
 */
typedef struct _RC95LDR_BIOS_WIM_WINLOAD_CONTEXT {
    void *CallerContext;
    const RC95LDR_WINDOWS_INSTALLATION *SelectedInstallation;
    const RC95LDR_VOLUME *WimVolume;
    RC95LDR_BUILD_BOOT_REQUEST BuildBootRequest;
    RC95LDR_RELEASE_BOOT_REQUEST ReleaseBootRequest;
    RC95LDR_RC95_NATIVE_PROVIDER_INPUT NativeProviderInput;
    RC95LDR_RC95_NATIVE_PLATFORM_CONTEXT *NativeProvider;
    const RC95LDR_RC95_NATIVE_PROVIDER_INPUT *PreviousNativeProviderInput;
    const void *WimBytes;
    size_t WimSize;
    uint32_t WimIndex;
    RC95LDR_PARTITION_IDENTITY SourcePartitionIdentity;
    uint32_t SourcePartitionIdentityValid;
    uint32_t SourceBiosDrive;
    uint32_t SourceWholeMedia;
} RC95LDR_BIOS_WIM_WINLOAD_CONTEXT;

/* Partition-backed callers must supply the exact mounted acquisition partition.
 * Whole-media callers pass NULL; no partition identity is inferred. */
RC95LDR_STATUS Rc95LdrBiosStartRc95WimWithSource(
    const RC95LDR_WINLOAD_STARTUP *, const RC95LDR_VOLUME *,
    const RC95LDR_PARTITION_INFO *, uint8_t, RC95LDR_WINLOAD_RESULT *);

/* Native BCD path: SDI validated from its own exact partition, then WIM
 * acquired from the resolved archive partition. Both mounts are released
 * before the virtual WIM is bound to WINLOAD. */
RC95LDR_STATUS Rc95LdrBiosStartBcdWim(
    const RC95LDR_WINLOAD_STARTUP *, RC95LDR_BIOS_DISK_DISCOVERY *,
    const RC95LDR_WINDOWS_INSTALLATION *, RC95LDR_WINLOAD_RESULT *);

#ifdef __cplusplus
}
#endif
#endif
