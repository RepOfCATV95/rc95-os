#ifndef _RC95LDR_APPSVC_H_
#define _RC95LDR_APPSVC_H_
#include "rc95ldrmodule.h"
#ifdef __cplusplus
extern "C" {
#endif
#define RC95LDR_APP_SERVICES_SIGNATURE 0x41533952u /* R95A */
#define RC95LDR_APP_SERVICES_VERSION 1u
#define RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION 1u
#define RC95LDR_APP_CAP_BLOCK_WRITE 0x00000001u
#define RC95LDR_APP_CAP_BLOCK_FLUSH 0x00000002u
#define RC95LDR_APP_CAPABILITIES (RC95LDR_APP_CAP_BLOCK_WRITE | RC95LDR_APP_CAP_BLOCK_FLUSH)
#define RC95LDR_APP_DEVICE_WRITABLE 0x00000001u
#define RC95LDR_APP_DEVICE_REMOVABLE 0x00000002u
#define RC95LDR_APP_DEVICE_VALID_FLAGS (RC95LDR_APP_DEVICE_WRITABLE | RC95LDR_APP_DEVICE_REMOVABLE)

typedef struct _RC95LDR_APP_BLOCK_DEVICE_INFO {
    uint32_t StructureSize, Version;
    uint64_t BlockCount;
    uint32_t BlockSize, Flags;
    uint64_t DeviceId;
} RC95LDR_APP_BLOCK_DEVICE_INFO;

/* Synchronous application ABI. The table remains owned by RC95LDR and valid
 * only until the application entry returns. Block transfers are exact:
 * BufferLength must equal BlockCount * the selected device's BlockSize.
 * Writes require both the table capability and device WRITABLE flag. */
typedef struct _RC95LDR_APP_SERVICES {
    uint32_t Signature, StructureSize, Version, Firmware;
    uint32_t Architecture, Capabilities;
    void *Context;
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *WriteConsole)(void *, const char *);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *ReadKey)(void *, uint32_t *);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *GetBlockDeviceCount)(void *, uint32_t *);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *GetBlockDeviceInfo)(
        void *, uint32_t, RC95LDR_APP_BLOCK_DEVICE_INFO *);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *ReadBlocks)(
        void *, uint32_t, uint64_t, uint32_t, void *, size_t);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *WriteBlocks)(
        void *, uint32_t, uint64_t, uint32_t, const void *, size_t);
    RC95LDR_STATUS (RC95LDR_MODULE_ABI *FlushBlocks)(void *, uint32_t);
} RC95LDR_APP_SERVICES;

typedef char RC95LDR_APP_SERVICES_LAYOUT_CHECK[
#if UINTPTR_MAX == UINT64_MAX
    (sizeof(RC95LDR_APP_SERVICES) == 88u &&
     offsetof(RC95LDR_APP_SERVICES, Context) == 24u &&
     offsetof(RC95LDR_APP_SERVICES, WriteConsole) == 32u) ? 1 : -1
#else
    (sizeof(RC95LDR_APP_SERVICES) == 56u &&
     offsetof(RC95LDR_APP_SERVICES, Context) == 24u &&
     offsetof(RC95LDR_APP_SERVICES, WriteConsole) == 28u) ? 1 : -1
#endif
];
typedef char RC95LDR_APP_BLOCK_DEVICE_INFO_SIZE_CHECK[
    (sizeof(RC95LDR_APP_BLOCK_DEVICE_INFO) == 32u) ? 1 : -1];

RC95LDR_STATUS Rc95LdrValidateAppServices(
    const RC95LDR_APP_SERVICES *, size_t, uint32_t, uint32_t);
RC95LDR_STATUS Rc95LdrValidateAppBlockDeviceInfo(
    const RC95LDR_APP_BLOCK_DEVICE_INFO *, size_t);
RC95LDR_STATUS Rc95LdrAppGetBlockDeviceInfo(
    const RC95LDR_APP_SERVICES *, uint32_t, RC95LDR_APP_BLOCK_DEVICE_INFO *);
RC95LDR_STATUS Rc95LdrAppReadBlocks(
    const RC95LDR_APP_SERVICES *, uint32_t, uint64_t, uint32_t, void *, size_t);
RC95LDR_STATUS Rc95LdrAppWriteBlocks(
    const RC95LDR_APP_SERVICES *, uint32_t, uint64_t, uint32_t, const void *, size_t);
RC95LDR_STATUS Rc95LdrAppFlushBlocks(const RC95LDR_APP_SERVICES *, uint32_t);
/* Caller-owned UEFI adapter. Devices and console callbacks must remain
 * valid until the application returns, before ExitBootServices. */
typedef struct _RC95LDR_UEFI_APP_DEVICE {
    const RC95LDR_BLOCK_DEVICE *Device;
    uint64_t DeviceId;
    uint32_t Removable;
} RC95LDR_UEFI_APP_DEVICE;
typedef struct _RC95LDR_UEFI_APP_CONTEXT {
    void *ConsoleContext;
    RC95LDR_STATUS (*WriteConsole)(void *, const char *);
    RC95LDR_STATUS (*ReadKey)(void *, uint32_t *);
    const RC95LDR_UEFI_APP_DEVICE *Devices;
    uint32_t DeviceCount;
} RC95LDR_UEFI_APP_CONTEXT;
RC95LDR_STATUS Rc95LdrInitializeUefiAppServices(
    RC95LDR_UEFI_APP_CONTEXT *, uint32_t, RC95LDR_APP_SERVICES *);
#ifdef __cplusplus
}
#endif
#endif
