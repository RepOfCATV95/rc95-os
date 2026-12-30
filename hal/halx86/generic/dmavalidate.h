/*
 * PROJECT:    RC95-OS HAL
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Overflow-safe DMA range and scatter/gather calculations
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#pragma once

static __inline BOOLEAN
HalpDmaRangeFits(ULONGLONG Address, ULONG Length, ULONGLONG Maximum)
{
    return Length != 0 && Address <= Maximum &&
           (ULONGLONG)Length - 1 <= Maximum - Address;
}

static __inline ULONG
HalpDmaSpanPages(ULONG Offset, ULONG Length)
{
    return Length ? (ULONG)(((ULONGLONG)Offset + Length + PAGE_SIZE - 1) >> PAGE_SHIFT) : 0;
}

static __inline BOOLEAN
HalpDmaSubrangeFits(ULONGLONG Offset, ULONG Length, ULONG BufferLength)
{
    return Length && Offset <= BufferLength &&
           Length <= BufferLength - Offset;
}
