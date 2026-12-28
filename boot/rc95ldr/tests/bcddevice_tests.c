/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BCD device decoder regression tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95bcddevice.h"
#include <stdio.h>
#include <string.h>

static int TestMbrRoundTrip(void)
{
    RC95LDR_PARTITION_IDENTITY identity, decodedIdentity;
    RC95BCD_PARTITION_DEVICE decoded;
    RC95BCD_ELEMENT_VIEW element;
    RC95BCD_VALUE value;
    uint8_t payload[40];
    size_t length = 0;

    memset(&identity, 0, sizeof(identity));
    identity.Kind = Rc95LdrPartitionIdMbr;
    identity.MbrDiskSignature = 0x78563412u;
    identity.MbrPartitionOffsetBytes = 0x0000000012345000ull;
    if (Rc95BcdEncodePartitionDevice(&identity, payload, sizeof(payload),
                                     &length) != Rc95LdrSuccess ||
        length != 20u)
        return 0;

    memset(&value, 0, sizeof(value));
    value.Data = payload;
    value.Length = (uint32_t)length;
    value.Type = 3u;
    if (Rc95BcdDecodeElement(0x11000001u, &value, &element) != Rc95LdrSuccess ||
        Rc95BcdDecodePartitionDevice(&element, &decoded) != Rc95LdrSuccess)
        return 0;

    decodedIdentity = decoded.Identity;
    return decoded.Encoding == Rc95BcdPartitionMbr &&
           decodedIdentity.Kind == Rc95LdrPartitionIdMbr &&
           decodedIdentity.MbrDiskSignature == identity.MbrDiskSignature &&
           decodedIdentity.MbrPartitionOffsetBytes == identity.MbrPartitionOffsetBytes &&
           element.AdditionalOptions == 0u;
}

static int TestGptRoundTrip(void)
{
    RC95LDR_PARTITION_IDENTITY identity;
    RC95BCD_PARTITION_DEVICE decoded;
    RC95BCD_ELEMENT_VIEW element;
    RC95BCD_VALUE value;
    uint8_t payload[40];
    size_t length = 0;
    unsigned i;

    memset(&identity, 0, sizeof(identity));
    identity.Kind = Rc95LdrPartitionIdGpt;
    for (i = 0; i < 16; ++i)
    {
        identity.GptDiskGuid[i] = (uint8_t)(i + 1u);
        identity.GptUniqueGuid[i] = (uint8_t)(0x80u + i);
    }
    if (Rc95BcdEncodePartitionDevice(&identity, payload, sizeof(payload),
                                     &length) != Rc95LdrSuccess ||
        length != sizeof(payload))
        return 0;

    memset(&value, 0, sizeof(value));
    value.Data = payload;
    value.Length = (uint32_t)length;
    value.Type = 3u;
    if (Rc95BcdDecodeElement(0x21000001u, &value, &element) != Rc95LdrSuccess ||
        Rc95BcdDecodePartitionDevice(&element, &decoded) != Rc95LdrSuccess)
        return 0;

    return decoded.Encoding == Rc95BcdPartitionGpt &&
           memcmp(decoded.Identity.GptDiskGuid, identity.GptDiskGuid, 16) == 0 &&
           memcmp(decoded.Identity.GptUniqueGuid, identity.GptUniqueGuid, 16) == 0;
}

static int TestRejectsInvalidInputs(void)
{
    RC95LDR_PARTITION_IDENTITY identity;
    uint8_t payload[40];
    size_t length = 99;

    memset(&identity, 0, sizeof(identity));
    identity.Kind = Rc95LdrPartitionIdMbr;
    if (Rc95BcdEncodePartitionDevice(&identity, payload, sizeof(payload),
                                     &length) != Rc95LdrInvalidParameter ||
        length != 0)
        return 0;

    identity.Kind = Rc95LdrPartitionIdGpt;
    if (Rc95BcdEncodePartitionDevice(&identity, payload, sizeof(payload),
                                     &length) != Rc95LdrInvalidParameter ||
        length != 0)
        return 0;

    identity.GptDiskGuid[0] = 1;
    identity.GptUniqueGuid[0] = 1;
    if (Rc95BcdEncodePartitionDevice(&identity, payload, 39, &length) !=
            Rc95LdrBufferTooSmall ||
        length != 0)
        return 0;

    return Rc95BcdEncodePartitionDevice(&identity, payload, sizeof(payload),
                                        NULL) == Rc95LdrInvalidParameter;
}


static void Put32(uint8_t *Data, uint32_t Value)
{
    Data[0] = (uint8_t)Value;
    Data[1] = (uint8_t)(Value >> 8);
    Data[2] = (uint8_t)(Value >> 16);
    Data[3] = (uint8_t)(Value >> 24);
}

/* Construct the compact envelope independently of the decoder. */
static int TestRamdiskDecode(RC95LDR_PARTITION_ID_KIND Kind)
{
    static const char Path[] = "\\sources\\boot.wim";
    RC95LDR_PARTITION_IDENTITY Identity;
    RC95BCD_RAMDISK_DEVICE Decoded;
    RC95BCD_ELEMENT_VIEW Element;
    RC95BCD_VALUE Value;
    uint8_t Payload[640], Saved[640];
    size_t BackingBytes, Index, PathOffset, Length;

    memset(&Identity, 0, sizeof(Identity));
    Identity.Kind = Kind;
    if (Kind == Rc95LdrPartitionIdMbr)
    {
        Identity.MbrDiskSignature = 0x78563412u;
        Identity.MbrPartitionOffsetBytes = 0x12345678000ull;
    }
    else
    {
        for (Index = 0; Index < 16u; ++Index)
        {
            Identity.GptDiskGuid[Index] = (uint8_t)(Index + 1u);
            Identity.GptUniqueGuid[Index] = (uint8_t)(0x80u + Index);
        }
    }

    memset(Payload, 0, sizeof(Payload));
    Put32(Payload, 4u);
    Put32(Payload + 8u, 0x31444d52u);
    Payload[12] = 0x78;
    Payload[13] = 0x56;
    Payload[14] = 0x34;
    Payload[15] = 0x12;
    Payload[27] = 0xaa;
    if (Rc95BcdEncodePartitionDevice(&Identity, Payload + 32u,
        sizeof(Payload) - 32u, &BackingBytes) != Rc95LdrSuccess)
        return 0;
    Put32(Payload + 28u, (uint32_t)BackingBytes);
    PathOffset = 32u + BackingBytes;
    for (Index = 0; Index < sizeof(Path); ++Index)
        Payload[PathOffset + Index * 2u] = (uint8_t)Path[Index];
    Length = PathOffset + sizeof(Path) * 2u;
    memcpy(Saved, Payload, sizeof(Payload));

    memset(&Value, 0, sizeof(Value));
    Value.Data = Payload;
    Value.Length = (uint32_t)Length;
    Value.Type = 3u;
    if (Rc95BcdDecodeElement(0x11000001u, &Value, &Element) != Rc95LdrSuccess ||
        Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrSuccess ||
        Decoded.OptionsObject.Data1 != 0x12345678u ||
        Decoded.OptionsObject.Data4[7] != 0xaau ||
        Decoded.BackingPartition.Identity.Kind != Kind ||
        Decoded.WimPathCharacters != sizeof(Path) - 1u)
        return 0;
    if (Kind == Rc95LdrPartitionIdMbr &&
        (Decoded.BackingPartition.Identity.MbrDiskSignature != Identity.MbrDiskSignature ||
         Decoded.BackingPartition.Identity.MbrPartitionOffsetBytes != Identity.MbrPartitionOffsetBytes))
        return 0;
    if (Kind == Rc95LdrPartitionIdGpt &&
        (memcmp(Decoded.BackingPartition.Identity.GptDiskGuid, Identity.GptDiskGuid, 16u) ||
         memcmp(Decoded.BackingPartition.Identity.GptUniqueGuid, Identity.GptUniqueGuid, 16u)))
        return 0;
    for (Index = 0; Index < sizeof(Path); ++Index)
        if (Decoded.WimPath[Index] != (uint8_t)Path[Index])
            return 0;

    /* The encoder must reproduce the independently constructed wire bytes. */
    {
        uint8_t Encoded[640];
        size_t EncodedLength = 99;
        memset(Encoded, 0xcc, sizeof(Encoded));
        if (Rc95BcdEncodeRamdiskDevice(&Decoded, Encoded, Length - 1u,
            &EncodedLength) != Rc95LdrBufferTooSmall || EncodedLength != 0 ||
            Encoded[0] != 0xcc ||
            Rc95BcdEncodeRamdiskDevice(&Decoded, Encoded, sizeof(Encoded),
                &EncodedLength) != Rc95LdrSuccess || EncodedLength != Length ||
            memcmp(Encoded, Saved, Length) != 0)
            return 0;
    }

    /* Every strict truncation, even an apparent path prefix, must fail. */
    for (Index = 0; Index < Element.DeviceDataLength; ++Index)
    {
        RC95BCD_ELEMENT_VIEW Short = Element;
        Short.DeviceDataLength = (uint32_t)Index;
        if (Rc95BcdDecodeRamdiskDevice(&Short, &Decoded) == Rc95LdrSuccess ||
            Decoded.WimPathCharacters != 0)
            return 0;
    }

    /* Unknown layout, enormous nested length, nonpartition backing, zero
     * GUID/signature, missing/embedded terminator or ambiguous paths. */
    Payload[8] ^= 1u;
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrUnsupported)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Put32(Payload + 28u, 0xffffffffu);
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Put32(Payload + 32u, 4u);
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrUnsupported)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    memset(Payload + 12u, 0, 16u);
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    memset(Payload + 40u, 0, Kind == Rc95LdrPartitionIdMbr ? 4u : 16u);
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Payload[PathOffset] = 'C';
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Payload[PathOffset + 2u] = 0;
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Payload[PathOffset + 2u] = '\\';
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Payload[PathOffset + 2u] = '.';
    Payload[PathOffset + 4u] = '.';
    Payload[PathOffset + 6u] = '\\';
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    Payload[PathOffset + 2u] = 0;
    Payload[PathOffset + 3u] = 0xd8; /* unpaired high surrogate */
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    memcpy(Payload, Saved, sizeof(Payload));
    /* Largest permitted path fits exactly, including the terminator. */
    for (Index = 1u; Index < RC95BCD_RAMDISK_MAX_PATH_CHARS - 1u; ++Index)
    {
        Payload[PathOffset + Index * 2u] = 'a';
        Payload[PathOffset + Index * 2u + 1u] = 0;
    }
    Payload[PathOffset + (RC95BCD_RAMDISK_MAX_PATH_CHARS - 1u) * 2u] = 0;
    Payload[PathOffset + (RC95BCD_RAMDISK_MAX_PATH_CHARS - 1u) * 2u + 1u] = 0;
    Element.DeviceDataLength = (uint32_t)(PathOffset - 8u +
        2u * RC95BCD_RAMDISK_MAX_PATH_CHARS);
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrSuccess ||
        Decoded.WimPathCharacters != RC95BCD_RAMDISK_MAX_PATH_CHARS - 1u ||
        Decoded.WimPath[Decoded.WimPathCharacters] != 0)
        return 0;
    Element.DeviceDataLength = (uint32_t)(PathOffset - 8u +
        2u * (RC95BCD_RAMDISK_MAX_PATH_CHARS + 1u));
    if (Rc95BcdDecodeRamdiskDevice(&Element, &Decoded) != Rc95LdrCorruptData)
        return 0;
    return 1;
}

int main(void)
{
    if (!TestRamdiskDecode(Rc95LdrPartitionIdMbr) ||
        !TestRamdiskDecode(Rc95LdrPartitionIdGpt))
    {
        fprintf(stderr, "BCD RAMDISK device decoding failed\n");
        return 1;
    }
    if (!TestMbrRoundTrip())
    {
        fprintf(stderr, "BCD MBR partition-device round trip failed\n");
        return 1;
    }
    if (!TestGptRoundTrip())
    {
        fprintf(stderr, "BCD GPT partition-device round trip failed\n");
        return 1;
    }
    if (!TestRejectsInvalidInputs())
    {
        fprintf(stderr, "BCD partition-device input validation failed\n");
        return 1;
    }
    puts("RC95LDR BCD device tests passed");
    return 0;
}
