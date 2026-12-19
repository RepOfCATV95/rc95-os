#ifndef _RC95LDR_BIOS_APPSVC_H_
#define _RC95LDR_BIOS_APPSVC_H_

#include "rc95ldrbios.h"
#include "rc95ldr_appsvc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_BIOS_APP_MAX_DISKS 16u
#define RC95LDR_BIOS_APP_FIRST_DRIVE 0x80u

/* Caller-owned provider storage. It must remain alive until the application
 * entry returns; the application-services table itself is likewise borrowed. */
typedef struct _RC95LDR_BIOS_APP_CONTEXT {
    const RC95LDR_BIOS_SERVICES *BiosServices;
    RC95LDR_BIOS_TEXT Text;
    RC95LDR_BIOS_DISK Disks[RC95LDR_BIOS_APP_MAX_DISKS];
    uint32_t DiskCount;
} RC95LDR_BIOS_APP_CONTEXT;

RC95LDR_STATUS Rc95LdrBiosInitializeAppServices(
    const RC95LDR_BIOS_SERVICES *BiosServices,
    uint32_t Architecture,
    RC95LDR_BIOS_APP_CONTEXT *Context,
    RC95LDR_APP_SERVICES *ApplicationServices);

#ifdef __cplusplus
}
#endif
#endif
