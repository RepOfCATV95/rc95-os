/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    AMD64 session ownership and shootdown validation helpers
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>

static __inline uint64_t
Rc95TbRemoteTargets(uint64_t Active, uint64_t Current)
{
    return Active & ~Current;
}

/* A page-table frame has one owning share and one per valid child.
 * A metadata leaf instead has two shares (local and global aliases).
 * External pins, missing shares or a foreign parent forbid reclamation. */
static __inline int
Rc95SessionPfnAccounted(uint32_t References, uint64_t Shares,
                        uint64_t ExpectedShares, uint64_t Parent,
                        uint64_t ExpectedParent)
{
    return References == 1 && ExpectedShares != 0 && Shares == ExpectedShares &&
           (!ExpectedParent || Parent == ExpectedParent);
}
