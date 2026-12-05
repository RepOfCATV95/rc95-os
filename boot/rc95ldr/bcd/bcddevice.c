#include "rc95bcddevice.h"
#include <string.h>

static void
BcdWriteU32(uint8_t *Buffer, uint32_t Value)
{
    Buffer[0] = (uint8_t)Value;
    Buffer[1] = (uint8_t)(Value >> 8);
    Buffer[2] = (uint8_t)(Value >> 16);
    Buffer[3] = (uint8_t)(Value >> 24);
}

static void
BcdWriteU64(uint8_t *Buffer, uint64_t Value)
{
    BcdWriteU32(Buffer, (uint32_t)Value);
    BcdWriteU32(Buffer + 4, (uint32_t)(Value >> 32));
}

RC95LDR_STATUS
Rc95BcdEncodePartitionDevice(
    const RC95LDR_PARTITION_IDENTITY *Identity,
    void *Buffer,
    size_t BufferCapacity,
    size_t *PayloadLength)
{
    uint8_t *Data = (uint8_t *)Buffer;
    size_t Required;

    if (PayloadLength != NULL)
        *PayloadLength = 0;
    if (Identity == NULL || Buffer == NULL || PayloadLength == NULL)
        return Rc95LdrInvalidParameter;

    if (Identity->Kind == Rc95LdrPartitionIdMbr)
    {
        if (Identity->MbrDiskSignature == 0 ||
            Identity->MbrPartitionOffsetBytes == 0)
            return Rc95LdrInvalidParameter;
        Required = 8u + 12u;
    }
    else if (Identity->Kind == Rc95LdrPartitionIdGpt)
    {
        static const uint8_t ZeroGuid[16] = {0};
        if (memcmp(Identity->GptDiskGuid, ZeroGuid, sizeof(ZeroGuid)) == 0 ||
            memcmp(Identity->GptUniqueGuid, ZeroGuid, sizeof(ZeroGuid)) == 0)
            return Rc95LdrInvalidParameter;
        Required = 8u + 32u;
    }
    else
    {
        return Rc95LdrUnsupported;
    }

    if (BufferCapacity < Required)
        return Rc95LdrBufferTooSmall;

    memset(Data, 0, Required);
    BcdWriteU32(Data, RC95BCD_DEVICE_TYPE_PARTITION);
    /* AdditionalOptions is deliberately zero for partition identities. */
    if (Identity->Kind == Rc95LdrPartitionIdMbr)
    {
        BcdWriteU32(Data + 8, Identity->MbrDiskSignature);
        BcdWriteU64(Data + 12, Identity->MbrPartitionOffsetBytes);
    }
    else
    {
        memcpy(Data + 8, Identity->GptDiskGuid, 16);
        memcpy(Data + 24, Identity->GptUniqueGuid, 16);
    }

    *PayloadLength = Required;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95BcdDecodePartitionDevice(
    const RC95BCD_ELEMENT_VIEW *Element,
    RC95BCD_PARTITION_DEVICE *Device)
{
    const uint8_t *Data;
    uint32_t Length;

    if (Element == NULL || Device == NULL ||
        Element->Kind != Rc95BcdElementDevice ||
        (Element->DeviceData == NULL && Element->DeviceDataLength != 0))
        return Rc95LdrInvalidParameter;

    if (Element->DeviceType != RC95BCD_DEVICE_TYPE_PARTITION)
        return Rc95LdrUnsupported;

    Data = Element->DeviceData;
    Length = Element->DeviceDataLength;
    memset(Device, 0, sizeof(*Device));

    if (Length == 12)
    {
        Device->Encoding = Rc95BcdPartitionMbr;
        Device->Identity.Kind = Rc95LdrPartitionIdMbr;
        Device->Identity.MbrDiskSignature = Rc95LdrReadU32(Data);
        Device->Identity.MbrPartitionOffsetBytes = Rc95LdrReadU64(Data + 4);
        if (Device->Identity.MbrDiskSignature == 0 ||
            Device->Identity.MbrPartitionOffsetBytes == 0)
            return Rc95LdrCorruptData;
        return Rc95LdrSuccess;
    }

    if (Length == 32)
    {
        Device->Encoding = Rc95BcdPartitionGpt;
        Device->Identity.Kind = Rc95LdrPartitionIdGpt;
        memcpy(Device->GptDiskGuid, Data, 16);
        memcpy(Device->Identity.GptDiskGuid, Data, 16);
        memcpy(Device->Identity.GptUniqueGuid, Data + 16, 16);
        if (memcmp(Device->GptDiskGuid, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16) == 0 ||
            memcmp(Device->Identity.GptUniqueGuid, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16) == 0)
            return Rc95LdrCorruptData;
        return Rc95LdrSuccess;
    }

    return Rc95LdrUnsupported;
}
