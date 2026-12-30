/*
 * PROJECT:    RC95-OS
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Versioned optional EDID suffix of the ARC framebuffer record
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#pragma once

/* Following the unchanged 44-byte CM_FRAMEBUF_DEVICE_DATA: "RCED", version
 * 1, three reserved zero bytes, then one raw 128-byte EDID base block.
 * No firmware pointers, no packing or alignment dependencies. */
#define RC95_EDID_BYTES 128u
#define RC95_EDID_SUFFIX_HEADER 8u
#define RC95_EDID_SUFFIX_BYTES (RC95_EDID_SUFFIX_HEADER + RC95_EDID_BYTES)

static __inline int
Rc95EdidValid(const unsigned char *Data)
{
    unsigned int i, sum = 0;
    if (!Data || Data[0] != 0 || Data[7] != 0 || Data[18] != 1)
        return 0;
    for (i = 1; i < 7; ++i)
        if (Data[i] != 0xff) return 0;
    for (i = 0; i < RC95_EDID_BYTES; ++i) sum += Data[i];
    return (sum & 255u) == 0;
}

static __inline const unsigned char *
Rc95EdidSuffix(const unsigned char *Data, unsigned int Length)
{
    if (!Data || Length < RC95_EDID_SUFFIX_BYTES ||
        Data[0] != 'R' || Data[1] != 'C' || Data[2] != 'E' || Data[3] != 'D' ||
        Data[4] != 1 || Data[5] || Data[6] || Data[7] ||
        !Rc95EdidValid(Data + RC95_EDID_SUFFIX_HEADER))
        return 0;
    return Data + RC95_EDID_SUFFIX_HEADER;
}
