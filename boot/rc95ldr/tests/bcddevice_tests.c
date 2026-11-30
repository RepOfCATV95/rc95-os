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

int main(void)
{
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
