/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    PAE physical width and large-page helpers
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#pragma once

/* The current kernel's PAE hardware PTE contains a 26-bit PFN. */
#define MI_PAE_MAX_PHYSICAL_BITS 38

static __inline ULONGLONG
MiPaeLimitFromBits(ULONG Bits)
{
    if (Bits < 32) Bits = 32;
    if (Bits > MI_PAE_MAX_PHYSICAL_BITS) Bits = MI_PAE_MAX_PHYSICAL_BITS;
    return 1ULL << Bits;
}

static __inline BOOLEAN
MiPaePhysicalRangeFits(ULONGLONG Address, ULONGLONG Length, ULONGLONG Limit)
{
    return Length && Address < Limit && Length <= Limit - Address;
}

static __inline ULONGLONG
MiPaeLargePagePhysical(ULONGLONG Pfn, ULONG VirtualAddress)
{
    /* A PAE large page spans 2 MiB; PTE bit 12 is PAT for this mapping. */
    return ((Pfn << 12) & ~0x1fffffULL) + (VirtualAddress & 0x1fffffUL);
}
