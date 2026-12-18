/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BCD device descriptor contracts
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95BCDDEVICE_H_
#define _RC95BCDDEVICE_H_
#include "rc95bcd.h"
#include "rc95ldrdiscover.h"
#ifdef __cplusplus
extern "C" {
#endif

#define RC95BCD_DEVICE_TYPE_PARTITION 2u
#define RC95BCD_DEVICE_TYPE_RAMDISK 4u
#define RC95BCD_RAMDISK_MAX_PATH_CHARS 260u
#define RC95BCD_RAMDISK_FORMAT_V1 0x31444d52u /* LE "RMD1" */

/* Partition device payloads used by BCD device descriptors.
 * MBR: DWORD disk signature + QWORD partition byte offset (12 bytes).
 * GPT: 16-byte disk GUID + 16-byte partition unique GUID (32 bytes).
 * The descriptor's DeviceType is validated by the caller against its BCD
 * element semantics; this decoder only accepts these exact partition layouts.
 */
typedef enum _RC95BCD_PARTITION_ENCODING {
    Rc95BcdPartitionMbr = 1,
    Rc95BcdPartitionGpt = 2
} RC95BCD_PARTITION_ENCODING;

typedef struct _RC95BCD_PARTITION_DEVICE {
    RC95BCD_PARTITION_ENCODING Encoding;
    RC95LDR_PARTITION_IDENTITY Identity;
    uint8_t GptDiskGuid[16];
} RC95BCD_PARTITION_DEVICE;

/* Decoded RAMDISK target, independent of its serialized BCD representation.
 * BackingPartition identifies the archive's physical source, not the virtual
 * OS device. OptionsObject identifies the separate ramdiskoptions object.
 * WimPath is root-relative UTF-16, with a terminating zero; count excludes it.
 * A decoder must validate the nested device and path before publishing this
 * record. Unsupported boot-relative or virtual backing devices must not be
 * represented as a physical partition. */
typedef struct _RC95BCD_RAMDISK_DEVICE {
    RC95BCD_PARTITION_DEVICE BackingPartition;
    RC95BCD_GUID OptionsObject;
    uint32_t WimPathCharacters;
    uint16_t WimPath[RC95BCD_RAMDISK_MAX_PATH_CHARS];
} RC95BCD_RAMDISK_DEVICE;

/* Encode a validated partition identity as the complete BCD device element
 * payload: DWORD partition device type, DWORD additional-options (zero),
 * followed by the MBR (12-byte) or GPT (32-byte) identity. */
RC95LDR_STATUS Rc95BcdEncodePartitionDevice(
    const RC95LDR_PARTITION_IDENTITY *Identity,
    void *Buffer, size_t BufferCapacity, size_t *PayloadLength);

RC95LDR_STATUS Rc95BcdDecodePartitionDevice(
    const RC95BCD_ELEMENT_VIEW *Element,
    RC95BCD_PARTITION_DEVICE *Device);

/* RC95 compact RAMDISK v1 (not the Windows serialization):
 * complete device: DWORD type=4, DWORD additional-options=0;
 * tail: DWORD RMD1 tag, 16-byte nonzero options-object GUID (LE fields),
 * DWORD nested descriptor byte length, complete compact partition descriptor,
 * then exactly one NUL-terminated root-relative UTF-16LE WIM path.
 * The nested descriptor must be a physical MBR or GPT partition.
 * On failure the output is zeroed; unrecognized wire formats are unsupported.
 */
RC95LDR_STATUS Rc95BcdDecodeRamdiskDevice(
    const RC95BCD_ELEMENT_VIEW *Element,
    RC95BCD_RAMDISK_DEVICE *Device);

/* Encode a validated RC95 RMD1 target. The output is a complete device
 * element suitable for RC95BcdCreateWindowsLoaderObject or UpsertElement. */
RC95LDR_STATUS Rc95BcdEncodeRamdiskDevice(
    const RC95BCD_RAMDISK_DEVICE *Device,
    void *Buffer, size_t BufferCapacity, size_t *PayloadLength);

#ifdef __cplusplus
}
#endif
#endif
