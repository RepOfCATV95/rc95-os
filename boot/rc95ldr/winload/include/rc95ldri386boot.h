/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    IA-32 protected-mode bootstrap descriptor storage
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#ifndef _RC95LDR_I386_BOOT_H_
#define _RC95LDR_I386_BOOT_H_

#include "rc95ldr.h"

#include <reactos/rc95ldr/loaderblock.h>

/* GDTR and IDTR occupy the first two six-byte wire records. The second
 * pair in the reserved gap addresses the very same tables physically,
 * allowing the emergency gates to work before CR0.PG is set. Workspace
 * is its writable identity mapping; VirtualBase is the final boot alias. */
RC95LDR_STATUS Rc95LdrBuildI386BootTables(void *Workspace,
    size_t WorkspaceSize, uint32_t VirtualBase, uint32_t StackTop,
    uint32_t PageTableRoot, uint32_t TrapEntry);


/* Validate the complete recursive root layout before switching CR3. */
RC95LDR_STATUS Rc95LdrValidateI386BootRoot(const void *Arena,
    uint64_t ArenaBase, size_t ArenaBytes, uint64_t Root, int Pae);

/* Validate a supervisor mapping before loading CR3. Page-table pointers
 * must resolve inside the consumed, identity-mapped arena. */
RC95LDR_STATUS Rc95LdrValidateI386PageSpan(const void *Arena,
    uint64_t ArenaBase, size_t ArenaBytes, uint64_t Root,
    uint64_t VirtualBase, uint64_t PhysicalBase, uint64_t Length,
    int Writable);
RC95LDR_STATUS Rc95LdrValidateI386PaePageSpan(const void *Arena,
    uint64_t ArenaBase, size_t ArenaBytes, uint64_t Root,
    uint64_t VirtualBase, uint64_t PhysicalBase, uint64_t Length,
    int Writable);

RC95LDR_STATUS Rc95LdrValidateI386PaeExecutableSpan(const void *Arena,
    uint64_t ArenaBase, size_t ArenaBytes, uint64_t Root,
    uint64_t VirtualBase, uint64_t PhysicalBase, uint64_t Length);

#endif
