/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Session image relocation and malformed PE32/PE32+ directory tests
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/session/sessionimage.h>
#include <string.h>
#ifdef RC95_CONSOLE_HOST_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#define START_TEST(name) int main(void)
#else
#include <apitest.h>
#define CHECK(x) ok((x), "%s failed\n", #x)
#endif

static void InitImage(uint8_t *Image)
{
    memset(Image, 0, 0x3000);
    Rc95ImageWrite32(Image + 0x1004, 0x00402000);
    Rc95ImageWrite32(Image + 0x2000, 0x1000);
    Rc95ImageWrite32(Image + 0x2004, 12);
    Image[0x2008] = 4;
    Image[0x2009] = 0x30;
}

START_TEST(session_image)
{
    static uint8_t Image[0x3000];
    uint32_t End = 0x400;
    int EntryExecutable = 0;

    CHECK(Rc95ImageSectionLayout(0x4000, 0x1000, 0x1000, 0x900,
                                RC95_IMAGE_EXECUTE, 0x1100, &End, &EntryExecutable));
    CHECK(End == 0x1900 && EntryExecutable);
    CHECK(!Rc95ImageSectionLayout(0x4000, 0x1000, 0x1000, 0x100,
                                 RC95_IMAGE_WRITE, 0x1100, &End, &EntryExecutable));
    CHECK(!Rc95ImageSectionLayout(0x4000, 0x1000, 0x2000, 0x1000,
                                 RC95_IMAGE_EXECUTE | RC95_IMAGE_WRITE, 0, &End, &EntryExecutable));
    CHECK(Rc95ImageSectionLayout(0x4000, 0x1000, 0x2000, 0x1000,
                                RC95_IMAGE_WRITE, 0x2000, &End, &EntryExecutable));
    CHECK(!Rc95ImageSectionLayout(0x4000, 0x1000, 0x3000, 0x1001,
                                 RC95_IMAGE_WRITE, 0, &End, &EntryExecutable));
    End = 0x400;
    EntryExecutable = 0;
    CHECK(Rc95ImageSectionLayout(0x4000, 0x1000, 0x1000, 0x900,
                                RC95_IMAGE_WRITE, 0x1100, &End, &EntryExecutable));
    CHECK(!EntryExecutable);


    CHECK(Rc95ImageRange(8, 8, 0));
    CHECK(!Rc95ImageRange(8, 9, 0));
    CHECK(!Rc95ImageRange(8, 7, SIZE_MAX));

    InitImage(Image);
    CHECK(Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 0x100000));
    CHECK(Rc95ImageRead32(Image + 0x1004) == 0x00502000);

    InitImage(Image);
    /* An invalid later entry must not modify the earlier valid relocation. */
    Image[0x200b] = 0x40;
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    CHECK(Rc95ImageRead32(Image + 0x1004) == 0x00402000);

    InitImage(Image);
    Rc95ImageWrite32(Image + 0x2004, 0);
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    InitImage(Image);
    Rc95ImageWrite32(Image + 0x2004, 13);
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 13, 1));

    InitImage(Image);
    Rc95ImageWrite32(Image + 0x2000, 0x2000); /* targets relocation directory */
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    InitImage(Image);
    Rc95ImageWrite32(Image + 0x2000, 0); /* targets PE headers */
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    InitImage(Image);
    Rc95ImageWrite32(Image + 0x2000, 0x3000); /* beyond image */
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 12, 1));

    InitImage(Image);
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2000, 11, 1));
    CHECK(!Rc95SessionRelocate32(Image, sizeof(Image), 0x400, 0x2ffc, 12, 1));
    /* Native AMD64 relocation must preserve all 64 bits, including carry. */
    InitImage(Image);
    Image[0x2009] = 0xa0;
    Rc95ImageWrite64(Image + 0x1004, UINT64_C(0x00000001fffffff0));
    CHECK(Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12,
                                UINT64_C(0xfffff80000000020)));
    CHECK(Rc95ImageRead64(Image + 0x1004) == UINT64_C(0xfffff80200000010));
    CHECK(Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12,
                                UINT64_C(0x000007ffffffffe0)));
    CHECK(Rc95ImageRead64(Image + 0x1004) == UINT64_C(0x00000001fffffff0));

    /* Wrong architecture and malformed late entries must not write. */
    InitImage(Image);
    CHECK(!Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    Image[0x2009] = 0xa0;
    Image[0x200b] = 0x30;
    CHECK(!Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    CHECK(Rc95ImageRead64(Image + 0x1004) == UINT64_C(0x00402000));

    InitImage(Image);
    Image[0x2008] = 0xfc;
    Image[0x2009] = 0xaf; /* eight-byte target straddles end of image */
    Rc95ImageWrite32(Image + 0x2000, 0x2000);
    CHECK(!Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
    InitImage(Image);
    Image[0x2008] = 0xfc;
    Image[0x2009] = 0xaf; /* eight-byte target overlaps reloc directory */
    CHECK(!Rc95SessionRelocate64(Image, sizeof(Image), 0x400, 0x2000, 12, 1));
#ifdef RC95_CONSOLE_HOST_TEST
    return 0;
#endif
}
