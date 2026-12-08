#ifndef _RC95LDR_NTFS_PROVIDER_INTERNAL_H_
#define _RC95LDR_NTFS_PROVIDER_INTERNAL_H_
/* Private contract between ntfs_provider.c and ntfs_write.c. */
#include "rc95ldr_ntfs_provider.h"
#include "rc95ldr_ntfs_index.h"

RC95LDR_STATUS NtfsProviderDecodePath(const char *Path, uint16_t *Wide,
    size_t Capacity, size_t *Characters);
RC95LDR_STATUS NtfsProviderResolvePath(const RC95LDR_NTFS_VOLUME *V,
    const uint16_t *Path, size_t PathCharacters, uint8_t *Scratch,
    size_t ScratchLength, uint64_t *Reference);
RC95LDR_NTFS_FILE_SLOT *NtfsProviderFindSlot(
    RC95LDR_NTFS_PROVIDER_CONTEXT *C, void *Handle);
RC95LDR_STATUS NtfsProviderLoadSlot(RC95LDR_NTFS_PROVIDER_CONTEXT *C,
    RC95LDR_NTFS_FILE_SLOT *Slot, uint64_t Reference, int Writable);
RC95LDR_STATUS NtfsProviderOpenInternal(RC95LDR_NTFS_PROVIDER_CONTEXT *C,
    const char *Path, int Writable, int Create, void **Handle,
    uint64_t *FileSize);
#endif
