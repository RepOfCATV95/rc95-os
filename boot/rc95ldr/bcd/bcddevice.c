/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Physical partition and RAMDISK device decoding
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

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


/* The compact RAMDISK envelope belongs to RC95LDR's BCD dialect;
 * it is not a claim about the undocumented Windows wire layout. */
static RC95LDR_STATUS
BcdValidateWimPath(const uint8_t *Path, uint32_t Bytes)
{
    uint32_t Count, Index, Component;

    if ((Bytes & 1u) != 0 || Bytes < 6u ||
        Bytes / 2u > RC95BCD_RAMDISK_MAX_PATH_CHARS)
        return Rc95LdrCorruptData;
    Count = Bytes / 2u - 1u;
    if (Rc95LdrReadU16(Path) != '\\' ||
        Rc95LdrReadU16(Path + Count * 2u) != 0)
        return Rc95LdrCorruptData;

    Component = 1u;
    for (Index = 1u; Index <= Count; ++Index)
    {
        uint16_t Ch = Rc95LdrReadU16(Path + Index * 2u);
        if (Index == Count || Ch == '\\')
        {
            uint16_t Last;
            if (Index == Component)
                return Rc95LdrCorruptData;
            /* No empty, dot, dot-dot or filesystem-normalized components. */
            Last = Rc95LdrReadU16(Path + (Index - 1u) * 2u);
            if (Last == '.' || Last == ' ')
                return Rc95LdrCorruptData;
            Component = Index + 1u;
            continue;
        }
        if (Ch < 0x20u || Ch == '/' || Ch == ':' || Ch == '*' ||
            Ch == '?' || Ch == '"' || Ch == '<' || Ch == '>' || Ch == '|')
            return Rc95LdrCorruptData;
        if (Ch >= 0xd800u && Ch <= 0xdbffu)
        {
            uint16_t Low;
            if (Index + 1u >= Count)
                return Rc95LdrCorruptData;
            Low = Rc95LdrReadU16(Path + (Index + 1u) * 2u);
            if (Low < 0xdc00u || Low > 0xdfffu)
                return Rc95LdrCorruptData;
            ++Index;
        }
        else if (Ch >= 0xdc00u && Ch <= 0xdfffu)
            return Rc95LdrCorruptData;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95BcdDecodeRamdiskDevice(
    const RC95BCD_ELEMENT_VIEW *Element,
    RC95BCD_RAMDISK_DEVICE *Device)
{
    static const uint8_t ZeroGuid[16] = {0};
    RC95BCD_ELEMENT_VIEW Backing;
    RC95BCD_VALUE Value;
    RC95BCD_RAMDISK_DEVICE Result;
    const uint8_t *Data, *Path;
    uint32_t Length, BackingBytes, PathBytes, Index;
    RC95LDR_STATUS Status;

    if (Device == NULL)
        return Rc95LdrInvalidParameter;
    memset(Device, 0, sizeof(*Device));
    if (Element == NULL || Element->Kind != Rc95BcdElementDevice ||
        (Element->DeviceData == NULL && Element->DeviceDataLength != 0))
        return Rc95LdrInvalidParameter;
    if (Element->DeviceType != RC95BCD_DEVICE_TYPE_RAMDISK)
        return Rc95LdrUnsupported;

    Data = Element->DeviceData;
    Length = Element->DeviceDataLength;
    if (Length < 4u)
        return Rc95LdrCorruptData;
    if (Rc95LdrReadU32(Data) != RC95BCD_RAMDISK_FORMAT_V1 ||
        Element->AdditionalOptions != 0)
        return Rc95LdrUnsupported;
    if (Length < 24u || memcmp(Data + 4u, ZeroGuid, sizeof(ZeroGuid)) == 0)
        return Rc95LdrCorruptData;

    BackingBytes = Rc95LdrReadU32(Data + 20u);
    if (BackingBytes < 8u || BackingBytes > Length - 24u)
        return Rc95LdrCorruptData;
    memset(&Value, 0, sizeof(Value));
    Value.Data = Data + 24u;
    Value.Length = BackingBytes;
    Value.Type = 3u; /* REG_BINARY */
    Status = Rc95BcdDecodeElement(0x11000001u, &Value, &Backing);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Backing.DeviceType != RC95BCD_DEVICE_TYPE_PARTITION ||
        Backing.AdditionalOptions != 0)
        return Rc95LdrUnsupported;
    if (Backing.DeviceDataLength != 12u && Backing.DeviceDataLength != 32u)
        return Rc95LdrCorruptData;

    memset(&Result, 0, sizeof(Result));
    Status = Rc95BcdDecodePartitionDevice(&Backing, &Result.BackingPartition);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95BcdReadGuid(Data + 4u, 16u, &Result.OptionsObject);
    if (Status != Rc95LdrSuccess)
        return Status;

    Path = Data + 24u + BackingBytes;
    PathBytes = Length - 24u - BackingBytes;
    Status = BcdValidateWimPath(Path, PathBytes);
    if (Status != Rc95LdrSuccess)
        return Status;
    Result.WimPathCharacters = PathBytes / 2u - 1u;
    for (Index = 0; Index < Result.WimPathCharacters; ++Index)
        Result.WimPath[Index] = Rc95LdrReadU16(Path + Index * 2u);
    *Device = Result;
    return Rc95LdrSuccess;
}


RC95LDR_STATUS
Rc95BcdEncodeRamdiskDevice(const RC95BCD_RAMDISK_DEVICE *Device,
                          void *Buffer, size_t BufferCapacity,
                          size_t *PayloadLength)
{
    uint8_t Bytes[32u + 40u + 2u*RC95BCD_RAMDISK_MAX_PATH_CHARS];
    RC95BCD_ELEMENT_VIEW View;
    RC95BCD_VALUE Value;
    RC95BCD_RAMDISK_DEVICE Verified;
    size_t BackingBytes, Required;
    uint32_t Index;
    RC95LDR_STATUS Status;

    if (PayloadLength) *PayloadLength = 0;
    if (!Device || !Buffer || !PayloadLength ||
        Device->WimPathCharacters >= RC95BCD_RAMDISK_MAX_PATH_CHARS ||
        Device->WimPath[Device->WimPathCharacters] != 0)
        return Rc95LdrInvalidParameter;
    memset(Bytes, 0, sizeof(Bytes));
    Status = Rc95BcdEncodePartitionDevice(&Device->BackingPartition.Identity,
        Bytes + 32u, sizeof(Bytes)-32u, &BackingBytes);
    if (Status != Rc95LdrSuccess) return Status;

    BcdWriteU32(Bytes, RC95BCD_DEVICE_TYPE_RAMDISK);
    BcdWriteU32(Bytes+8u, RC95BCD_RAMDISK_FORMAT_V1);
    BcdWriteU32(Bytes+12u, Device->OptionsObject.Data1);
    Bytes[16]=(uint8_t)Device->OptionsObject.Data2;
    Bytes[17]=(uint8_t)(Device->OptionsObject.Data2>>8);
    Bytes[18]=(uint8_t)Device->OptionsObject.Data3;
    Bytes[19]=(uint8_t)(Device->OptionsObject.Data3>>8);
    memcpy(Bytes+20u, Device->OptionsObject.Data4, 8u);
    BcdWriteU32(Bytes+28u, (uint32_t)BackingBytes);
    for (Index=0; Index<Device->WimPathCharacters; ++Index) {
        uint16_t Ch=Device->WimPath[Index];
        Bytes[32u+BackingBytes+Index*2u]=(uint8_t)Ch;
        Bytes[33u+BackingBytes+Index*2u]=(uint8_t)(Ch>>8);
    }
    Required=32u+BackingBytes+2u*(Device->WimPathCharacters+1u);
    memset(&Value,0,sizeof(Value));
    Value.Data=Bytes; Value.Length=(uint32_t)Required; Value.Type=3u;
    Status=Rc95BcdDecodeElement(0x11000001u,&Value,&View);
    if (Status==Rc95LdrSuccess)
        Status=Rc95BcdDecodeRamdiskDevice(&View,&Verified);
    if (Status!=Rc95LdrSuccess) return Status;
    if (BufferCapacity<Required) return Rc95LdrBufferTooSmall;
    memcpy(Buffer,Bytes,Required);
    *PayloadLength=Required;
    return Rc95LdrSuccess;
}
