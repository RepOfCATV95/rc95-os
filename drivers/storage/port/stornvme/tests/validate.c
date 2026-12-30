/*
 * PROJECT:    RC95-OS NVMe tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate PRP construction and block transfer bounds
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t ULONGLONG;
typedef uint32_t ULONG;
typedef int BOOLEAN;
#define TRUE 1
#define FALSE 0
#include "../nvmevalidate.h"

#define P 4096u
#define CAP 512u

int main(void)
{
    NVME_PRP_BUILDER b;
    ULONGLONG list[CAP];

    memset(&b, 0, sizeof(b));
    /* First unaligned page followed by two physically noncontiguous pages. */
    assert(NvmpAppendPrp(&b, list, CAP, P, 3*P-512, 0x1200, P-512));
    assert(NvmpAppendPrp(&b, list, CAP, P, 3*P-512, 0x9000, P));
    assert(NvmpAppendPrp(&b, list, CAP, P, 3*P-512, 0x5000, P));
    assert(b.First == 0x1200 && b.Count == 2 && b.Bytes == 3*P-512);
    assert(list[0] == 0x9000 && list[1] == 0x5000);

    memset(&b, 0, sizeof(b));
    /* Fragments within the same page must be physically adjacent. */
    assert(NvmpAppendPrp(&b, list, CAP, P, P, 0x1000, 512));
    assert(!NvmpAppendPrp(&b, list, CAP, P, P, 0x2000, 512));
    assert(NvmpAppendPrp(&b, list, CAP, P, P, 0x1200, P-512));
    assert(b.Count == 0 && b.Bytes == P);
    assert(!NvmpAppendPrp(&b, list, CAP, P, P, 0x3000, 4));

    memset(&b, 0, sizeof(b));
    assert(!NvmpAppendPrp(&b, list, CAP, P, P, 0x1001, P));
    assert(!NvmpAppendPrp(&b, list, CAP, P, P, UINT64_MAX-3, 4));
    assert(NvmpAppendPrp(&b, list, CAP, P, 2*P, 0x1000, P));
    assert(!NvmpAppendPrp(&b, list, CAP, P, 2*P, 0x3200, P));
    assert(!NvmpAppendPrp(&b, list, 0, P, 2*P, 0x3000, P));

    memset(&b, 0, sizeof(b));
    assert(NvmpAppendPrp(&b, list, CAP, P, 1024*1024, 0x1ffc, 1024*1024));
    assert(b.Count == 256 && b.Bytes == 1024*1024);

    assert(NvmpValidBlockTransfer(100, 2, 102, 4096, 8192, 1024*1024));
    assert(NvmpValidBlockTransfer(102, 0, 102, 4096, 0, 1024*1024));
    assert(!NvmpValidBlockTransfer(101, 2, 102, 4096, 8192, 1024*1024));
    assert(!NvmpValidBlockTransfer(UINT64_MAX, 2, UINT64_MAX, 512, 1024, 1024*1024));
    assert(!NvmpValidBlockTransfer(0, 2, 102, 4096, 4096, 1024*1024));
    assert(!NvmpValidBlockTransfer(0, 65537, 65537, 512, 33554944, UINT32_MAX));
    assert(!NvmpValidBlockTransfer(0, 256, 1024, 4096, 1048576, 512));
    puts("STORNVME transfer validation tests passed");
    return 0;
}
