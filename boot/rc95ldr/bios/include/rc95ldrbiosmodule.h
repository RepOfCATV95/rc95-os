#ifndef _RC95LDR_BIOS_MODULE_H_
#define _RC95LDR_BIOS_MODULE_H_

#include "rc95ldrmodule.h"
#include "rc95ldr_appsvc.h"
#include "rc95ldrbiosappsvc.h"
#include "rc95ldrbiosdisk.h"
#include "rc95ldrpe.h"
#include "rc95ldrwinload.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Caller-owned inventory and partition workspace, valid for the service lifetime. */
typedef struct _RC95LDR_BIOS_MODULE_DISK_CONTEXT {
    RC95LDR_WINLOAD_PLATFORM Platform;
    const RC95LDR_BIOS_SERVICES *Bios;
    RC95LDR_BIOS_DISK Disks[RC95LDR_BIOS_APP_MAX_DISKS];
    uint32_t DiskCount;
    RC95LDR_PARTITION_INFO Partitions[RC95LDR_BIOS_PARTITION_MAX];
    uint8_t *Scratch;
    size_t ScratchLength;
} RC95LDR_BIOS_MODULE_DISK_CONTEXT;

RC95LDR_STATUS Rc95LdrBiosInitializeModuleDiskServices(
    RC95LDR_BIOS_MODULE_DISK_CONTEXT *, const RC95LDR_BIOS_SERVICES *,
    const RC95LDR_WINLOAD_PLATFORM *, uint32_t,
    void *, size_t, RC95LDR_MODULE_SERVICES_V2 *);

/* Loads a PE32/PE32+ module from the active BIOS file provider, validates and
 * maps it into a platform-owned page allocation, then transfers control via
 * the architecture-specific callback. Imports are rejected unless the image
 * has no import directory; no implicit or guessed import resolver is used.
 * A returning transfer means the child has finished or failed, so its image
 * allocation is released before this routine returns. */
RC95LDR_STATUS RC95LDR_MODULE_ABI Rc95LdrBiosNativeModuleTransfer(
    void *Context, uint64_t EntryPoint,
    const RC95LDR_MODULE_HANDOFF *Handoff);

RC95LDR_STATUS Rc95LdrBiosLoadAndInvokeNativeModule(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const uint16_t *Path,
    uint32_t ModuleKind,
    uint32_t Architecture,
    const RC95LDR_MODULE_HANDOFF *ParentHandoff,
    size_t ParentHandoffSize);

/* Additive application launch path. The original module-services V1
 * table is produced unchanged; Transfer receives a V2 handoff whose V1
 * prefix is byte-for-byte compatible and whose separate extension references
 * the caller-owned application-services table for the duration of the call. */
RC95LDR_STATUS Rc95LdrBiosLoadAndInvokeModuleWithAppServices(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const uint16_t *Path,
    uint32_t ModuleKind,
    uint32_t Architecture,
    const RC95LDR_MODULE_HANDOFF *ParentHandoff,
    size_t ParentHandoffSize,
    const RC95LDR_APP_SERVICES *ApplicationServices,
    RC95LDR_MODULE_TRANSFER Transfer,
    void *TransferContext);

/* Complete BIOS-native application path: constructs the BIOS-backed
 * application-services provider, loads the PE image, and transfers with a
 * V2 handoff. Provider storage remains live until the child returns. */
RC95LDR_STATUS Rc95LdrBiosLoadAndInvokeNativeApplication(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const RC95LDR_BIOS_SERVICES *BiosServices,
    const uint16_t *Path,
    uint32_t ModuleKind,
    uint32_t Architecture,
    const RC95LDR_MODULE_HANDOFF *ParentHandoff,
    size_t ParentHandoffSize);

RC95LDR_STATUS Rc95LdrBiosLoadAndInvokeNativeModuleWithAppServices(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const uint16_t *Path,
    uint32_t ModuleKind,
    uint32_t Architecture,
    const RC95LDR_MODULE_HANDOFF *ParentHandoff,
    size_t ParentHandoffSize,
    const RC95LDR_APP_SERVICES *ApplicationServices);

RC95LDR_STATUS Rc95LdrBiosLoadAndInvokeModule(
    const RC95LDR_WINLOAD_PLATFORM *Platform,
    const uint16_t *Path,
    uint32_t ModuleKind,
    uint32_t Architecture,
    const RC95LDR_MODULE_HANDOFF *ParentHandoff,
    size_t ParentHandoffSize,
    RC95LDR_MODULE_TRANSFER Transfer,
    void *TransferContext);

#ifdef __cplusplus
}
#endif
#endif
