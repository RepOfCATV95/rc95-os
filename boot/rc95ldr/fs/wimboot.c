#include "rc95ldr_wimboot.h"
#include <string.h>

RC95LDR_STATUS
Rc95LdrWimbootParseReparse(const void *Value, size_t ValueLength,
                           RC95LDR_WIMBOOT_POINTER *Pointer)
{
    const uint8_t *B = (const uint8_t *)Value;
    uint32_t Tag, Version, Provider;
    uint16_t DataLength;

    if (!Value || !Pointer)
        return Rc95LdrInvalidParameter;
    memset(Pointer, 0, sizeof(*Pointer));
    if (ValueLength < 4u)
        return Rc95LdrCorruptData;
    Tag = Rc95LdrReadU32(B);
    if (Tag != RC95LDR_WOF_REPARSE_TAG)
        return Rc95LdrNotFound;

    /* Microsoft-tagged reparse data has no GUID: header then payload. */
    if (ValueLength < RC95LDR_WIMBOOT_REPARSE_HEADER_SIZE)
        return Rc95LdrCorruptData;
    DataLength = Rc95LdrReadU16(B + 4);
    if ((size_t)DataLength != ValueLength - RC95LDR_WIMBOOT_REPARSE_HEADER_SIZE)
        return Rc95LdrCorruptData;
    if (DataLength < 8u)
        return Rc95LdrCorruptData;

    Version  = Rc95LdrReadU32(B + 8);
    Provider = Rc95LdrReadU32(B + 12);
    if (Version != RC95LDR_WOF_CURRENT_VERSION)
        return Rc95LdrUnsupported;
    if (Provider != RC95LDR_WOF_PROVIDER_WIM)
        return Rc95LdrUnsupported;

    if (DataLength != RC95LDR_WIMBOOT_REPARSE_DATA_SIZE)
        return Rc95LdrCorruptData;
    if (Rc95LdrReadU32(B + 16) != RC95LDR_WIM_PROVIDER_CURRENT_VERSION ||
        Rc95LdrReadU32(B + 20) != 0u)
        return Rc95LdrUnsupported;

    Pointer->DataSourceId = Rc95LdrReadU64(B + 24);
    memcpy(Pointer->Hash, B + 32, RC95LDR_WIMBOOT_HASH_SIZE);
    return Rc95LdrSuccess;
}
