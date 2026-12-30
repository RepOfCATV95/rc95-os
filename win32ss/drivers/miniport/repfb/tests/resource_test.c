/*
 * PROJECT:     RC95-OS General Framebuffer miniport tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Test the RC95LDR ARC framebuffer wire format on a host
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Minimal WDK ABI shim: four-byte packing and architecture-specific
 * descriptor size (KAFFINITY in the interrupt union). No firmware calls. */
#define RC95_REPFB_H
#include <reactos/rc95ldr/bootedid.h>
typedef uint8_t UCHAR;
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
#define FALSE 0
#define TRUE 1
#define MAXULONG UINT32_MAX
#define MAXLONG INT32_MAX
#define FIELD_OFFSET(Type, Field) offsetof(Type, Field)
#define CmResourceTypeMemory 3
#define CmResourceTypeDeviceSpecific 5
#define CM_RESOURCE_MEMORY_READ_WRITE 0
#define CM_RESOURCE_MEMORY_WRITEABILITY_MASK 3
typedef union { int64_t QuadPart; } PHYSICAL_ADDRESS;

#pragma pack(push, 4)
typedef struct
{
    uint8_t Type, ShareDisposition;
    uint16_t Flags;
    union
    {
        struct { PHYSICAL_ADDRESS Start; ULONG Length; } Memory;
        struct { ULONG DataSize, Reserved1, Reserved2; } DeviceSpecificData;
#ifdef _M_IX86
        uint8_t Interrupt[12];
#else
        uint8_t Interrupt[16];
#endif
    } u;
} CM_PARTIAL_RESOURCE_DESCRIPTOR, *PCM_PARTIAL_RESOURCE_DESCRIPTOR;
typedef struct
{
    uint16_t Version, Revision;
    ULONG Count;
    CM_PARTIAL_RESOURCE_DESCRIPTOR PartialDescriptors[1];
} CM_PARTIAL_RESOURCE_LIST, *PCM_PARTIAL_RESOURCE_LIST;
typedef struct
{
    uint16_t Version, Revision;
    ULONG VideoClock, FrameBufferOffset, ScreenWidth, ScreenHeight;
    ULONG PixelsPerScanLine, BitsPerPixel;
    struct { ULONG RedMask, GreenMask, BlueMask, ReservedMask; } PixelMasks;
} CM_FRAMEBUF_DEVICE_DATA, *PCM_FRAMEBUF_DEVICE_DATA;
#pragma pack(pop)

typedef struct
{
    PHYSICAL_ADDRESS VideoRamPhysicalAddress;
    ULONG VideoRamLength, FrameBufferOffset, FrameBufferLength;
    ULONG Width, Height, PixelsPerScanLine, BitsPerPixel, BytesPerPixel, ScreenStride;
    ULONG RedMask, GreenMask, BlueMask, ReservedMask;
    UCHAR Edid[RC95_EDID_BYTES];
    BOOLEAN AdapterFound, Initialized;
} REPFb_DEVICE_EXTENSION, *PREPFb_DEVICE_EXTENSION;

#include "../resource.c"

#ifdef _M_IX86
#define DESCRIPTOR_SIZE 16
#else
#define DESCRIPTOR_SIZE 20
#endif
#define PAYLOAD (8 + 2 * DESCRIPTOR_SIZE)
#define TOTAL (PAYLOAD + 44)
static union { uint64_t Alignment; uint8_t Data[TOTAL + RC95_EDID_SUFFIX_BYTES]; } Blob;
static REPFb_DEVICE_EXTENSION Extension;

static void Put32(size_t Offset, ULONG Value)
{
    memcpy(Blob.Data + Offset, &Value, 4);
}
static void Put64(size_t Offset, uint64_t Value)
{
    memcpy(Blob.Data + Offset, &Value, 8);
}

/* Mirror Rc95LdrAppendBootDisplay's explicit byte offsets, not C structs. */
static void Build(ULONG Bpp, ULONG Red, ULONG Green, ULONG Blue)
{
    memset(&Blob, 0, sizeof(Blob));
    Blob.Data[0] = 1;
    Blob.Data[2] = 2;
    Put32(4, 2);
    Blob.Data[8] = 3;
    Put64(12, 0xE0000000ULL);
    Put32(20, 832 * 600 * (Bpp / 8));
    Blob.Data[8 + DESCRIPTOR_SIZE] = 5;
    Put32(12 + DESCRIPTOR_SIZE, 44);
    Blob.Data[PAYLOAD] = 1;
    Blob.Data[PAYLOAD + 2] = 2;
    Put32(PAYLOAD + 12, 800);
    Put32(PAYLOAD + 16, 600);
    Put32(PAYLOAD + 20, 832);
    Put32(PAYLOAD + 24, Bpp);
    Put32(PAYLOAD + 28, Red);
    Put32(PAYLOAD + 32, Green);
    Put32(PAYLOAD + 36, Blue);
}

static void Validate(ULONG Length, BOOLEAN Expected)
{
    REPFb_DEVICE_EXTENSION Before = Extension;
    assert(REPFbValidateConfiguration(&Extension, Blob.Data, Length) == Expected);
    if (!Expected)
        assert(memcmp(&Before, &Extension, sizeof(Extension)) == 0);
}

int main(void)
{
    assert(sizeof(CM_PARTIAL_RESOURCE_DESCRIPTOR) == DESCRIPTOR_SIZE);
    assert(sizeof(CM_FRAMEBUF_DEVICE_DATA) == 44);
    Build(16, 0xF800, 0x07E0, 0x001F);
    Validate(TOTAL, TRUE);
    assert(Extension.Width == 800 && Extension.Height == 600);
    assert(Extension.ScreenStride == 1664 && Extension.FrameBufferLength == 998400);
    assert(Extension.RedMask == 0xF800 && Extension.GreenMask == 0x07E0);
    Build(32, 0xFF, 0xFF00, 0xFF0000);
    Validate(TOTAL, TRUE);
    assert(Extension.ScreenStride == 3328 && Extension.RedMask == 0xFF);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Put32(PAYLOAD + 40, 0xFF000000);
    Validate(TOTAL, TRUE);
    assert(Extension.BlueMask == 0xFF);

    /* Legacy records have no EDID; the optional suffix is bounded and
       validated independently of the geometry. */
    assert(!Rc95EdidValid(Extension.Edid));
    memcpy(Blob.Data+TOTAL,"RCED",4);
    Blob.Data[TOTAL+4]=1;
    memset(Blob.Data+TOTAL+RC95_EDID_SUFFIX_HEADER+1,0xff,6);
    Blob.Data[TOTAL+RC95_EDID_SUFFIX_HEADER+18]=1;
    Blob.Data[TOTAL+RC95_EDID_SUFFIX_BYTES-1]=5;
    Put32(12+DESCRIPTOR_SIZE,44+RC95_EDID_SUFFIX_BYTES);
    Validate(TOTAL+RC95_EDID_SUFFIX_BYTES,TRUE);
    assert(Rc95EdidValid(Extension.Edid));
    Validate(TOTAL+RC95_EDID_SUFFIX_BYTES-1,FALSE);
    Blob.Data[TOTAL+RC95_EDID_SUFFIX_BYTES-1]^=1;
    Validate(TOTAL+RC95_EDID_SUFFIX_BYTES,TRUE);
    assert(!Rc95EdidValid(Extension.Edid));
    Build(32,0xFF0000,0xFF00,0xFF);

    /* Nonzero offset and padded pitch must fit the aperture. */
    Put32(PAYLOAD + 8, 4096);
    Validate(TOTAL, FALSE);
    Put32(20, 832 * 600 * 4 + 4096);
    Validate(TOTAL, TRUE);
    assert(Extension.FrameBufferOffset == 4096);
    Put32(PAYLOAD + 8, 4097);
    Validate(TOTAL, FALSE);

    Build(32, 0xFF0000, 0xFF00, 0xFF);
    for (ULONG Length = 0; Length < TOTAL; ++Length)
        Validate(Length, FALSE);
    Put32(4, UINT32_MAX);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Put32(12 + DESCRIPTOR_SIZE, 43);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Put32(PAYLOAD + 20, 799);
    Validate(TOTAL, FALSE);
    Put32(PAYLOAD + 20, 0x20000000);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Put32(PAYLOAD + 16, 0x10000000);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Put32(PAYLOAD + 8, UINT32_MAX);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Blob.Data[10] = 1;
    Validate(TOTAL, FALSE);
    Blob.Data[10] = 2;
    Validate(TOTAL, FALSE);
    Blob.Data[10] = 0;
    Put64(12, 0);
    Validate(TOTAL, FALSE);
    Put64(12, 0x7FFFFFFFFFFFFFFCULL);
    Validate(TOTAL, FALSE);
    Put64(12, 0xFFFFFFFCULL);
#if defined(_M_IX86) && !defined(_X86PAE_)
    Validate(TOTAL, FALSE);
#else
    Validate(TOTAL, TRUE);
#endif
    Put64(12, 0x120000000ULL);
#if defined(_M_IX86) && !defined(_X86PAE_)
    Validate(TOTAL, FALSE);
#else
    Validate(TOTAL, TRUE);
#endif
#ifdef _X86PAE_
    Put64(12, 1ULL << 38);
    Validate(TOTAL, FALSE);
#endif
    Build(16, 0x7C00, 0x03E0, 0x001F);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF00);
    Validate(TOTAL, FALSE);
    Build(24, 0xFF0000, 0xFF00, 0xFF);
    Validate(TOTAL, FALSE);
    Build(32, 0xFF0000, 0xFF00, 0xFF);
    Blob.Data[PAYLOAD + 2] = 1;
    Validate(TOTAL, FALSE);
    printf("repfb ARC resource tests passed (descriptor size %d)\n", DESCRIPTOR_SIZE);
    return 0;
}
