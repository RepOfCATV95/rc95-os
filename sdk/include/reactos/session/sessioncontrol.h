/*
 * PROJECT:    RC95-OS Session Manager
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Private console session discovery and control protocol
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>
#include <reactos/session/consoleroute.h>

/* RC95 private information classes; not Windows SYSTEM_INFORMATION_CLASS values. */
#define RC95_SYSTEM_SESSION_SNAPSHOT 0x1000
#define RC95_SYSTEM_SESSION_CONTROL  0x1001
#define RC95_SYSTEM_SESSION_PREPARE_WIN32K 0x1002
#define RC95_SESSION_IMAGE_INITIALIZE 1u
#define RC95_SESSION_VERSION 2u
#define RC95_SESSION_LIMIT 64u

#define RC95_SESSION_IDLE          0u
#define RC95_SESSION_ACTIVE        1u
#define RC95_SESSION_TRANSITION    2u

#define RC95_SESSION_CONNECT       1u
#define RC95_SESSION_DISCONNECT    2u
#define RC95_SESSION_CONNECT_SELECTED 3u

typedef struct _RC95_SESSION_ENTRY
{
    uint32_t SessionId;
    uint32_t State;
    uint32_t EndpointLow;
    uint32_t EndpointHigh; /* nonzero incarnation means a registered secure endpoint */
} RC95_SESSION_ENTRY;

typedef struct _RC95_SESSION_SNAPSHOT
{
    uint32_t Size;
    uint32_t Version;
    uint32_t Count;
    uint32_t ActiveSession;
    uint32_t Generation;
    RC95_SESSION_ENTRY Entries[RC95_SESSION_LIMIT];
} RC95_SESSION_SNAPSHOT;

typedef struct _RC95_SESSION_CONTROL
{
    uint32_t Size;
    uint32_t Version;
    uint32_t Operation;
    uint32_t Source;
    uint32_t Target;
    uint32_t Flags; /* zero: synchronous only */
    uint32_t EndpointLow;
    uint32_t EndpointHigh; /* required only for CONNECT_SELECTED */
} RC95_SESSION_CONTROL;

/* Privileged preparation of the current native session leader's Win32k
 * and font images. Flags=0 stages linked backing; INITIALIZE activates
 * the private entry point and publishes GUI dispatch only on success. */
typedef struct _RC95_SESSION_IMAGE_PREPARE
{
    uint32_t Size;
    uint32_t Version;
    uint32_t SessionId;
    uint32_t Flags;
} RC95_SESSION_IMAGE_PREPARE;

/* Pointer-free registry. Registration is performed by trusted kernel callers
 * after a logon process registers. All callers must serialize registry changes
 * with console route updates. */
typedef struct _RC95_SESSION_REGISTRY
{
    uint32_t Count;
    uint32_t Ids[RC95_SESSION_LIMIT];
} RC95_SESSION_REGISTRY;

static __inline int
Rc95SessionFind(const RC95_SESSION_REGISTRY *Registry, uint32_t Id)
{
    uint32_t i;
    for (i = 0; i < Registry->Count; ++i)
        if (Registry->Ids[i] == Id) return (int)i;
    return -1;
}

/* Session zero may remain in the legacy boot catalogue, but it must never
 * be a target of the isolated physical-device endpoint coordinator. */
static __inline int
Rc95SessionCanOwnIsolatedConsole(const RC95_SESSION_REGISTRY *Registry, uint32_t Id)
{
    return Id != 0 && Id != RC95_CONSOLE_NONE && Rc95SessionFind(Registry, Id) >= 0;
}

static __inline int
Rc95SessionRegister(RC95_SESSION_REGISTRY *Registry, uint32_t Id)
{
    if (Id == RC95_CONSOLE_NONE || Registry->Count >= RC95_SESSION_LIMIT ||
        Rc95SessionFind(Registry, Id) >= 0)
        return 0;
    Registry->Ids[Registry->Count++] = Id;
    return 1;
}

static __inline int
Rc95SessionRemove(RC95_SESSION_REGISTRY *Registry, uint32_t Id)
{
    int Index = Rc95SessionFind(Registry, Id);
    if (Index < 0) return 0;
    Registry->Ids[Index] = Registry->Ids[--Registry->Count];
    Registry->Ids[Registry->Count] = RC95_CONSOLE_NONE;
    return 1;
}

static __inline void
Rc95SessionSnapshot(const RC95_SESSION_REGISTRY *Registry, const RC95_CONSOLE_ROUTE *Route,
                    RC95_SESSION_SNAPSHOT *Snapshot)
{
    uint32_t i;
    Snapshot->Size = sizeof(*Snapshot);
    Snapshot->Version = RC95_SESSION_VERSION;
    Snapshot->Count = Registry->Count;
    Snapshot->ActiveSession = Rc95RouteVisible(Route);
    Snapshot->Generation = Route->Generation;
    for (i = 0; i < RC95_SESSION_LIMIT; ++i)
    {
        RC95_SESSION_ENTRY *Entry = &Snapshot->Entries[i];
        Entry->SessionId = i < Registry->Count ? Registry->Ids[i] : RC95_CONSOLE_NONE;
        Entry->State = RC95_SESSION_IDLE;
        Entry->EndpointLow = Entry->EndpointHigh = 0;
        if (i < Registry->Count)
        {
            if (Route->Pending && (Entry->SessionId == Route->Owner || Entry->SessionId == Route->Target))
                Entry->State = RC95_SESSION_TRANSITION;
            else if (Entry->SessionId == Snapshot->ActiveSession)
                Entry->State = RC95_SESSION_ACTIVE;
        }
    }
}

/* Selection never includes session zero, the currently visible session, or
 * an unpublished/transitioning endpoint. The incarnation is rechecked by
 * the kernel when pinning the actual destination. */
static __inline int
Rc95SessionSelectable(const RC95_SESSION_ENTRY *Entry, uint32_t Source)
{
    return Entry->SessionId != 0 && Entry->SessionId != RC95_CONSOLE_NONE &&
           Entry->SessionId != Source && Entry->State == RC95_SESSION_IDLE &&
           (Entry->EndpointLow || Entry->EndpointHigh);
}

static __inline int
Rc95SessionMatchesSelection(const RC95_SESSION_ENTRY *Entry, uint32_t Id,
                            uint32_t Low, uint32_t High, uint32_t Source)
{
    return Rc95SessionSelectable(Entry, Source) && Entry->SessionId == Id &&
           Entry->EndpointLow == Low && Entry->EndpointHigh == High;
}
