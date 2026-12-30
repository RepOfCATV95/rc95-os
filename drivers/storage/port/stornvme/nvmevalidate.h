/*
 * PROJECT:    RC95-OS NVMe Miniport
 * LICENSE:    MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:    Host-testable NVMe DMA and transfer validation
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#pragma once

/* The first address is kept separately: PRP2 must point to a page-aligned
 * list of subsequent addresses, never to an offset within that list. */
typedef struct _NVME_PRP_BUILDER
{
    ULONGLONG First;
    ULONGLONG Next;
    ULONG Bytes;
    ULONG Count;
} NVME_PRP_BUILDER;

static __inline BOOLEAN
NvmpAppendPrp(NVME_PRP_BUILDER *Builder, ULONGLONG *List, ULONG Capacity,
              ULONG PageSize, ULONG Total, ULONGLONG Address, ULONG Length)
{
    ULONG Offset, Step;

    if (!Length || Builder->Bytes > Total || Length > Total - Builder->Bytes ||
        Address > ~(ULONGLONG)0 - Length)
        return FALSE;

    while (Length)
    {
        Offset = (ULONG)(Address & (PageSize - 1));
        if (!Builder->Bytes)
        {
            if (Address & 3)
                return FALSE;
            Builder->First = Address;
        }
        else if (Builder->Next & (PageSize - 1))
        {
            /* Mid-page fragments are legal only if physically contiguous. */
            if (Address != Builder->Next)
                return FALSE;
        }
        else
        {
            if (Offset || Builder->Count >= Capacity)
                return FALSE;
            List[Builder->Count++] = Address;
        }

        Step = PageSize - Offset;
        if (Step > Length)
            Step = Length;
        Address += Step;
        Length -= Step;
        Builder->Bytes += Step;
        Builder->Next = Address;
    }
    return TRUE;
}

/* Avoid overflow in both the LBA range and byte-count calculations. */
static __inline BOOLEAN
NvmpValidBlockTransfer(ULONGLONG Lba, ULONG Blocks, ULONGLONG Capacity,
                       ULONG BlockSize, ULONG Bytes, ULONG Maximum)
{
    return Blocks <= 65536 && Lba <= Capacity &&
           (ULONGLONG)Blocks <= Capacity - Lba && Bytes <= Maximum &&
           BlockSize != 0 && (ULONGLONG)Blocks * BlockSize == Bytes;
}
