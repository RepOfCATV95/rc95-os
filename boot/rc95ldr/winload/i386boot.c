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
    unsigned i;
    if (!Workspace || WorkspaceSize < RC95LDR_I386_BOOT_TABLES_BYTES ||
        !VirtualBase || (VirtualBase & 4095u) ||
        VirtualBase > UINT32_MAX - (RC95LDR_I386_BOOT_TABLES_BYTES - 1u) ||
        !StackTop || (StackTop & 3u) ||
        !PageTableRoot || (PageTableRoot & 4095u) || !TrapEntry)
        return Rc95LdrInvalidParameter;

    memset(buffer, 0, RC95LDR_I386_BOOT_TABLES_BYTES);
    gdt = buffer + RC95LDR_I386_BOOT_GDT_OFFSET;
    idt = buffer + RC95LDR_I386_BOOT_IDT_OFFSET;
    tss = buffer + RC95LDR_I386_BOOT_TSS_OFFSET;
    Put16(buffer, 12u * 8u - 1u);
    Put32(buffer + 2, VirtualBase + RC95LDR_I386_BOOT_GDT_OFFSET);
    Put16(buffer + 6, 256u * 8u - 1u);
    Put32(buffer + 8, VirtualBase + RC95LDR_I386_BOOT_IDT_OFFSET);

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
