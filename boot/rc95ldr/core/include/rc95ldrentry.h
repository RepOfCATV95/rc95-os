#ifndef _RC95LDR_ENTRY_H_
#define _RC95LDR_ENTRY_H_

#include "rc95ldr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _RC95LDR_ARCHITECTURE
{
    Rc95LdrArchitectureUnknown = 0,
    Rc95LdrArchitectureI386 = 1,
    Rc95LdrArchitectureAmd64 = 2
} RC95LDR_ARCHITECTURE;

#define RC95LDR_PLATFORM_DISPATCH_VERSION 1u
#define RC95LDR_PLATFORM_ARCH_I386  (1u << Rc95LdrArchitectureI386)
#define RC95LDR_PLATFORM_ARCH_AMD64 (1u << Rc95LdrArchitectureAmd64)

typedef enum _RC95LDR_PLATFORM_KIND
{
    Rc95LdrPlatformUnknown = 0,
    Rc95LdrPlatformBios = 1,
    Rc95LdrPlatformUefi = 2
} RC95LDR_PLATFORM_KIND;

typedef RC95LDR_STATUS (*RC95LDR_PLATFORM_INITIALIZE)(
    void *PlatformContext,
    RC95LDR_BOOT_CONTEXT *BootContext);
typedef RC95LDR_STATUS (*RC95LDR_PLATFORM_BOOT)(
    void *PlatformContext,
    RC95LDR_BOOT_CONTEXT *BootContext);
typedef RC95LDR_STATUS (*RC95LDR_PLATFORM_SHUTDOWN)(
    void *PlatformContext,
    RC95LDR_BOOT_CONTEXT *BootContext);

/*
 * Firmware adapter contract. The adapter owns its firmware-specific state;
 * the common core owns dispatch ordering and error propagation.
 *
 * Initialize must leave the adapter safe to shut down on success. If it
 * fails, it must release any resources it acquired before returning.
 * Boot performs the platform-specific discovery and enters the shared
 * boot/WINLOAD pipeline. Shutdown is called after every successful
 * Initialize when Boot returns (including on Boot failure).
 *
 * The structure is size-versioned so future fields can be appended without
 * changing the current ABI. ArchitectureMask uses RC95LDR_PLATFORM_ARCH_*.
 */
typedef struct _RC95LDR_PLATFORM_DISPATCH
{
    uint32_t StructureSize;
    uint32_t Version;
    RC95LDR_PLATFORM_KIND Platform;
    uint32_t ArchitectureMask;
    void *PlatformContext;
    RC95LDR_PLATFORM_INITIALIZE Initialize;
    RC95LDR_PLATFORM_BOOT Boot;
    RC95LDR_PLATFORM_SHUTDOWN Shutdown;
} RC95LDR_PLATFORM_DISPATCH;

RC95LDR_ARCHITECTURE Rc95LdrGetBuildArchitecture(void);
RC95LDR_STATUS Rc95LdrValidatePlatformDispatch(
    const RC95LDR_PLATFORM_DISPATCH *Dispatch);
RC95LDR_STATUS Rc95LdrDispatchPlatform(
    RC95LDR_BOOT_CONTEXT *Context,
    const RC95LDR_PLATFORM_DISPATCH *Dispatch,
    RC95LDR_ARCHITECTURE Architecture);

/*
 * Canonical normal-boot entry. PlatformContext must point to a
 * RC95LDR_PLATFORM_DISPATCH. NULL or invalid adapters fail closed, allowing
 * callers to select an explicit compatibility path.
 */
RC95LDR_STATUS Rc95LdrNormalBootEntry(
    RC95LDR_BOOT_CONTEXT *Context,
    void *PlatformContext);

#ifdef __cplusplus
}
#endif
#endif
