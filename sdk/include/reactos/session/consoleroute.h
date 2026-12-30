/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Console ownership transaction state
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>

#define RC95_CONSOLE_NONE UINT32_C(0xffffffff)

typedef struct _RC95_CONSOLE_ROUTE
{
    uint32_t Owner;
    uint32_t Target;
    uint32_t Generation;
    int Pending;
} RC95_CONSOLE_ROUTE;

/* Callers serialize these operations. During a transition no session receives
 * physical input. The owner is committed only after display and input setup
 * succeeds; the caller must quiesce/drain existing device I/O before handoff.
 * These helpers do not themselves attach/detach a graphics or input device. */
static __inline void
Rc95RouteInitialize(RC95_CONSOLE_ROUTE *Route)
{
    Route->Owner = Route->Target = RC95_CONSOLE_NONE;
    Route->Generation = 0;
    Route->Pending = 0;
}

static __inline uint32_t
Rc95RouteVisible(const RC95_CONSOLE_ROUTE *Route)
{
    return Route->Pending ? RC95_CONSOLE_NONE : Route->Owner;
}

static __inline int
Rc95RouteBegin(RC95_CONSOLE_ROUTE *Route, uint32_t Source, uint32_t Target, uint32_t *Cookie)
{
    if (!Cookie || Route->Pending || Route->Owner != Source || Source == Target ||
        Route->Generation == RC95_CONSOLE_NONE)
        return 0;
    Route->Generation++;
    Route->Target = Target;
    Route->Pending = 1;
    *Cookie = Route->Generation;
    return 1;
}

static __inline int
Rc95RouteComplete(RC95_CONSOLE_ROUTE *Route, uint32_t Cookie, int Commit)
{
    if (!Route->Pending || Route->Generation != Cookie)
        return 0;
    if (Commit)
        Route->Owner = Route->Target;
    Route->Target = RC95_CONSOLE_NONE;
    Route->Pending = 0;
    return 1;
}

static __inline int
Rc95RouteRevoke(RC95_CONSOLE_ROUTE *Route, uint32_t Session)
{
    if (Session == RC95_CONSOLE_NONE)
        return 0;
    if (Route->Owner == Session)
    {
        Route->Owner = Route->Target = RC95_CONSOLE_NONE;
        Route->Pending = 0;
        return 1;
    }
    if (Route->Pending && Route->Target == Session)
    {
        /* Target died mid-transfer. Do not restore a possibly quiesced
         * source implicitly: the device backend must reattach it first. */
        Route->Owner = Route->Target = RC95_CONSOLE_NONE;
        Route->Pending = 0;
        return 1;
    }
    return 0;
}


/* An obsolete transaction must never detach a newer console owner. */
static __inline int
Rc95RouteAbandon(RC95_CONSOLE_ROUTE *Route, uint32_t Cookie)
{
    if (!Route->Pending || Route->Generation != Cookie)
        return 0;
    Route->Owner = Route->Target = RC95_CONSOLE_NONE;
    Route->Pending = 0;
    return 1;
}
