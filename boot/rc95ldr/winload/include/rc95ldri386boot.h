/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    IA-32 protected-mode bootstrap descriptor storage
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#ifndef _RC95LDR_I386_BOOT_H_
#define _RC95LDR_I386_BOOT_H_

#include "rc95ldr.h"

#define RC95LDR_I386_BOOT_TABLES_BYTES 32768u
#define RC95LDR_I386_BOOT_GDT_OFFSET   16u
#define RC95LDR_I386_BOOT_IDT_OFFSET   128u
#define RC95LDR_I386_BOOT_PCR_OFFSET   4096u
#define RC95LDR_I386_BOOT_PCR_BYTES    16384u
#define RC95LDR_I386_BOOT_TSS_OFFSET   20480u
#define RC95LDR_I386_BOOT_TSS_BYTES    12288u

/* GDTR and IDTR occupy the first two six-byte wire records. Descriptor
 * bases are final virtual addresses; Workspace is its identity mapping. */
RC95LDR_STATUS Rc95LdrBuildI386BootTables(void *Workspace,
    size_t WorkspaceSize, uint32_t VirtualBase, uint32_t StackTop,
    uint32_t PageTableRoot, uint32_t TrapEntry);

#endif
