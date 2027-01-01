/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PE32 relocation table validation and traversal
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../reloc.h"

static int patch(void *opaque, uint32_t rva)
{
    uint32_t *seen = opaque;
    assert(rva == 0x1010);
    ++*seen;
    return 1;
}
int main(void)
{
    uint8_t image[0x3000] = {0};
    uint8_t block[] = {0,0x10,0,0,12,0,0,0,0x10,0x30,0,0};
    uint32_t seen = 0;
    memcpy(image + 0x2000, block, sizeof(block));
    assert(WowRelocWalk(image,sizeof(image),0x200,0x2000,sizeof(block),NULL,NULL));
    assert(WowRelocWalk(image,sizeof(image),0x200,0x2000,sizeof(block),patch,&seen));
    assert(seen == 1);
    assert(!WowRelocWalk(image,sizeof(image),0x200,0x2000,11,NULL,NULL));
    image[0x2009] = 0xa0; /* DIR64 in PE32 */
    assert(!WowRelocWalk(image,sizeof(image),0x200,0x2000,12,NULL,NULL));
    image[0x2009] = 0x3f; image[0x2008] = 0xff; /* page-crossing DWORD */
    assert(!WowRelocWalk(image,sizeof(image),0x200,0x2000,12,NULL,NULL));
    image[0x2009] = 0x30; image[0x2008] = 0; image[0x2001] = 0x20;
    assert(!WowRelocWalk(image,sizeof(image),0x200,0x2000,12,NULL,NULL)); /* self modification */
    puts("PE32 HIGHLOW relocation traversal passed");
    return 0;
}
