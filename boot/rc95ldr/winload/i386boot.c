/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Construct IA-32 GDT, IDT, boot PCR and hardware TSS
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include "rc95ldri386boot.h"
#include <string.h>
#include <stdint.h>

static void Put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void Put32(uint8_t *p, uint32_t v)
{
    Put16(p, (uint16_t)v);
    Put16(p + 2, (uint16_t)(v >> 16));
}

/* Intel legacy descriptor format (limit, base, access, flags). */
static void Segment(uint8_t *p, uint32_t base, uint32_t limit,
                    uint8_t access, uint8_t flags)
{
    Put16(p, (uint16_t)limit);
    Put16(p + 2, (uint16_t)base);
    p[4] = (uint8_t)(base >> 16);
    p[5] = access;
    p[6] = (uint8_t)((limit >> 16) & 15u) | flags;
    p[7] = (uint8_t)(base >> 24);
}

RC95LDR_STATUS
Rc95LdrBuildI386BootTables(void *Workspace, size_t WorkspaceSize,
    uint32_t VirtualBase, uint32_t StackTop, uint32_t PageTableRoot,
    uint32_t TrapEntry)
{
    uint8_t *buffer = Workspace, *gdt, *idt, *tss;
    uint32_t PhysicalBase;
    unsigned i;
    if (!Workspace || WorkspaceSize < RC95LDR_I386_BOOT_TABLES_BYTES ||
        VirtualBase <= RC95LDR_RC95_I386_BOOT_BASE || (VirtualBase & 4095u) ||
        VirtualBase - RC95LDR_RC95_I386_BOOT_BASE >
            RC95LDR_RC95_I386_BOOT_LIMIT - RC95LDR_I386_BOOT_TABLES_BYTES ||
        StackTop <= RC95LDR_RC95_I386_BOOT_BASE ||
        StackTop - RC95LDR_RC95_I386_BOOT_BASE > RC95LDR_RC95_I386_BOOT_LIMIT ||
        (StackTop & 15u) ||
        !PageTableRoot || (PageTableRoot & 4095u) ||
        PageTableRoot >= RC95LDR_RC95_I386_BOOT_LIMIT ||
        !TrapEntry || TrapEntry >= RC95LDR_RC95_I386_BOOT_BASE)
        return Rc95LdrInvalidParameter;

    PhysicalBase = VirtualBase - (uint32_t)RC95LDR_RC95_I386_BOOT_BASE;
    memset(buffer, 0, RC95LDR_I386_BOOT_TABLES_BYTES);
    gdt = buffer + RC95LDR_I386_BOOT_GDT_OFFSET;
    idt = buffer + RC95LDR_I386_BOOT_IDT_OFFSET;
    tss = buffer + RC95LDR_I386_BOOT_TSS_OFFSET;
    Put16(buffer, RC95LDR_I386_BOOT_GDT_LIMIT);
    Put32(buffer + 2, VirtualBase + RC95LDR_I386_BOOT_GDT_OFFSET);
    Put16(buffer + 6, RC95LDR_I386_BOOT_IDT_LIMIT);
    Put32(buffer + 8, VirtualBase + RC95LDR_I386_BOOT_IDT_OFFSET);
    Put16(buffer + RC95LDR_I386_BOOT_PHYSICAL_GDTR_OFFSET,
        RC95LDR_I386_BOOT_GDT_LIMIT);
    Put32(buffer + RC95LDR_I386_BOOT_PHYSICAL_GDTR_OFFSET + 2,
        PhysicalBase + RC95LDR_I386_BOOT_GDT_OFFSET);
    Put16(buffer + RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET,
        RC95LDR_I386_BOOT_IDT_LIMIT);
    Put32(buffer + RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET + 2,
        PhysicalBase + RC95LDR_I386_BOOT_IDT_OFFSET);

    /* Selector assignments follow RC95's public i386 KGDT definitions.
       Null, kernel/user code/data, bootstrap TSS, PCR and TEB, with
       reserved LDT/VDM/DF/NMI entries for early kernel initialization. */
    Segment(gdt + 0x08, 0, 0xfffffu, 0x9au, 0xc0u);
    Segment(gdt + 0x10, 0, 0xfffffu, 0x92u, 0xc0u);
    Segment(gdt + 0x18, 0, 0xfffffu, 0xfau, 0xc0u);
    Segment(gdt + 0x20, 0, 0xfffffu, 0xf2u, 0xc0u);
    Segment(gdt + 0x28, VirtualBase + RC95LDR_I386_BOOT_TSS_OFFSET,
            RC95LDR_I386_BOOT_TSS_BYTES - 1u, 0x89u, 0);
    Segment(gdt + 0x30, VirtualBase + RC95LDR_I386_BOOT_PCR_OFFSET,
            RC95LDR_I386_BOOT_PCR_BYTES - 1u, 0x92u, 0x40u);
    Segment(gdt + 0x38, 0, 0xfffu, 0xf2u, 0x40u);

    /* Architectural 32-bit TSS offsets: ESP0, SS0, CR3 and I/O-map base.
       The kernel supplies its own I/O permissions and task gates later. */
    Put32(tss + 4, StackTop);
    Put16(tss + 8, 0x10u);
    Put32(tss + 28, PageTableRoot);
    Put16(tss + 102, RC95LDR_I386_BOOT_TSS_BYTES);
    memset(tss + 104, 0xff, RC95LDR_I386_BOOT_TSS_BYTES - 104u);

    /* Emergency interrupt gates never return or attempt BIOS interrupts. */
    for (i = 0; i < 256u; ++i) {
        uint8_t *gate = idt + i * 8u;
        Put16(gate, (uint16_t)TrapEntry);
        Put16(gate + 2, 0x08u);
        gate[5] = 0x8eu;
        Put16(gate + 6, (uint16_t)(TrapEntry >> 16));
    }
    return Rc95LdrSuccess;
}


/* Walk only the inactive, two-level 4-KiB tables. No arbitrary physical
 * read is permitted even if a corrupt PDE points outside the arena. */
RC95LDR_STATUS
Rc95LdrValidateI386PageSpan(const void *Arena, uint64_t ArenaBase,
    size_t ArenaBytes, uint64_t Root, uint64_t VirtualBase,
    uint64_t PhysicalBase, uint64_t Length, int Writable)
{
    const uint8_t *bytes = Arena;
    const uint32_t *directory;
    const uint64_t limit = UINT64_C(0x100000000);
    uint64_t offset, chunk, table;
    uint32_t pde, pte;
    uint32_t required = Writable ? 3u : 1u;

    if (!Arena || ((uintptr_t)Arena & 3u) || !ArenaBase ||
        (ArenaBase & 4095u) || ArenaBytes < 4096u ||
        (ArenaBytes & 4095u) || ArenaBase >= limit ||
        ArenaBytes > limit - ArenaBase || Root < ArenaBase ||
        (Root & 4095u) || Root - ArenaBase > ArenaBytes - 4096u ||
        !Length || VirtualBase >= limit || PhysicalBase >= limit ||
        Length > limit - VirtualBase || Length > limit - PhysicalBase ||
        ((VirtualBase ^ PhysicalBase) & 4095u))
        return Rc95LdrInvalidParameter;

    directory = (const uint32_t *)(bytes + (size_t)(Root - ArenaBase));
    while (Length) {
        pde = directory[(uint32_t)VirtualBase >> 22];
        /* Supervisor only; no large leaves in the production non-PAE root. */
        if ((pde & required) != required || (pde & (4u | 128u)))
            return Rc95LdrInvalidImage;
        table = pde & 0xfffff000u;
        if (table < ArenaBase || table - ArenaBase > ArenaBytes - 4096u)
            return Rc95LdrInvalidImage;
        offset = table - ArenaBase + ((VirtualBase >> 12) & 1023u) * 4u;
        pte = *(const uint32_t *)(bytes + (size_t)offset);
        if ((pte & required) != required || (pte & 4u) ||
            (pte & 0xfffff000u) != (PhysicalBase & UINT64_C(0xfffff000)))
            return Rc95LdrInvalidImage;
        chunk = 4096u - (VirtualBase & 4095u);
        if (chunk > Length) chunk = Length;
        VirtualBase += chunk;
        PhysicalBase += chunk;
        Length -= chunk;
    }
    return Rc95LdrSuccess;
}


/* Validate a native PAE translation using only the consumed table arena.
 * The PDPT is below 4 GiB; PTE physical addresses need not be. */
static RC95LDR_STATUS
Rc95LdrValidateI386PaeSpan(const void *Arena, uint64_t ArenaBase,
    size_t ArenaBytes, uint64_t Root, uint64_t VirtualBase,
    uint64_t PhysicalBase, uint64_t Length, int Writable, int Executable)
{
    const uint8_t *bytes = Arena;
    const uint64_t vaLimit = UINT64_C(0x100000000);
    /* The native NTOSKRNL PAE PTE format carries a 26-bit PFN.
       Reject any entry that needs a physical bit outside this format. */
    const uint64_t paLimit = UINT64_C(0x4000000000);
    const uint64_t addressMask = UINT64_C(0x0000003ffffff000);
    const uint64_t allowedEntryBits = addressMask | UINT64_C(0x8000000000000fff);
    const uint64_t required = Writable ? 3u : 1u;
    uint64_t entry, table, chunk;
    if (!Arena || ((uintptr_t)Arena & 7u) || !ArenaBase ||
        (ArenaBase & 4095u) || ArenaBytes < 4096u ||
        (ArenaBytes & 4095u) || ArenaBase >= vaLimit ||
        ArenaBytes > vaLimit - ArenaBase || Root < ArenaBase ||
        (Root & 4095u) || Root - ArenaBase > ArenaBytes - 4096u ||
        !Length || VirtualBase >= vaLimit || PhysicalBase >= paLimit ||
        Length > vaLimit - VirtualBase || Length > paLimit - PhysicalBase ||
        ((VirtualBase ^ PhysicalBase) & 4095u))
        return Rc95LdrInvalidParameter;
    while (Length) {
        entry = ((const uint64_t *)(bytes + (size_t)(Root - ArenaBase)))[VirtualBase >> 30];
        if (!(entry & 1u) || (entry & ~(addressMask | 1u)))
            return Rc95LdrInvalidImage;
        table = entry & addressMask;
        if (table < ArenaBase || table - ArenaBase > ArenaBytes - 4096u)
            return Rc95LdrInvalidImage;
        entry = ((const uint64_t *)(bytes + (size_t)(table - ArenaBase)))[(VirtualBase >> 21) & 511u];
        if ((entry & required) != required || (entry & (4u | 128u)) ||
            (entry & ~allowedEntryBits) ||
            (Executable && (entry & (UINT64_C(1) << 63))))
            return Rc95LdrInvalidImage;
        table = entry & addressMask;
        if (table < ArenaBase || table - ArenaBase > ArenaBytes - 4096u)
            return Rc95LdrInvalidImage;
        entry = ((const uint64_t *)(bytes + (size_t)(table - ArenaBase)))[(VirtualBase >> 12) & 511u];
        if ((entry & required) != required || (entry & 4u) ||
            (entry & ~allowedEntryBits) ||
            (Executable && (entry & (UINT64_C(1) << 63))) ||
            (entry & addressMask) != (PhysicalBase & addressMask))
            return Rc95LdrInvalidImage;
        chunk = 4096u - (VirtualBase & 4095u);
        if (chunk > Length) chunk = Length;
        VirtualBase += chunk;
        PhysicalBase += chunk;
        Length -= chunk;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrValidateI386PaePageSpan(const void *Arena, uint64_t ArenaBase,
    size_t ArenaBytes, uint64_t Root, uint64_t VirtualBase,
    uint64_t PhysicalBase, uint64_t Length, int Writable)
{
    return Rc95LdrValidateI386PaeSpan(Arena, ArenaBase, ArenaBytes, Root,
        VirtualBase, PhysicalBase, Length, Writable, 0);
}

RC95LDR_STATUS
Rc95LdrValidateI386PaeExecutableSpan(const void *Arena, uint64_t ArenaBase,
    size_t ArenaBytes, uint64_t Root, uint64_t VirtualBase,
    uint64_t PhysicalBase, uint64_t Length)
{
    return Rc95LdrValidateI386PaeSpan(Arena, ArenaBase, ArenaBytes, Root,
        VirtualBase, PhysicalBase, Length, 0, 1);
}

RC95LDR_STATUS
Rc95LdrValidateI386BootRoot(const void *Arena, uint64_t ArenaBase,
    size_t ArenaBytes, uint64_t Root, int Pae)
{
    const uint64_t *Pdpt;
    uint64_t Directories[4];
    unsigned i, j;
    RC95LDR_STATUS Status;

    if (!Pae)
        return Rc95LdrValidateI386PageSpan(Arena, ArenaBase, ArenaBytes,
            Root, UINT64_C(0xc0300000), Root, 4096u, 1);

    /* This validates the arena and root before dereferencing the PDPT. */
    Status = Rc95LdrValidateI386PaePageSpan(Arena, ArenaBase, ArenaBytes,
        Root, UINT64_C(0xc09ff000), Root, 4096u, 1);
    if (Status != Rc95LdrSuccess)
        return Status;
    Pdpt = (const uint64_t *)((const uint8_t *)Arena + (size_t)(Root - ArenaBase));
    for (i = 0; i < 4; ++i)
    {
        if (!(Pdpt[i] & 1u) || (Pdpt[i] & ~UINT64_C(0x0000003ffffff001)))
            return Rc95LdrInvalidImage;
        Directories[i] = Pdpt[i] & UINT64_C(0x0000003ffffff000);
        if (Directories[i] == Root)
            return Rc95LdrInvalidImage;
        for (j = 0; j < i; ++j)
            if (Directories[j] == Directories[i])
                return Rc95LdrInvalidImage;
        Status = Rc95LdrValidateI386PaePageSpan(Arena, ArenaBase, ArenaBytes,
            Root, UINT64_C(0xc0600000) + i * 4096u, Directories[i], 4096u, 1);
        if (Status != Rc95LdrSuccess)
            return Status;
    }
    return Rc95LdrSuccess;
}
