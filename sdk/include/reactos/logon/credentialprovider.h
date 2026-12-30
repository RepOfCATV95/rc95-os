/*
 * PROJECT:    RC95-OS Logon
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Versioned RC95 credential-provider serialization contract
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stdint.h>

#define RC95_CP_VERSION 3u
#define RC95_CP_PASSWORD 1u
#define RC95_CP_TEXT_MAX 256u

enum RC95_CP_SCENARIO
{
    Rc95CpLogon = 1,
    Rc95CpUnlock,
    Rc95CpSecurity,
    Rc95CpChangePassword,
    Rc95CpExpiredPassword
};

enum RC95_CP_ACTION
{
    Rc95CpCancel = 0,
    Rc95CpSubmit,
    Rc95CpLock,
    Rc95CpLogoff,
    Rc95CpTaskManager,
    Rc95CpShutdown,
    Rc95CpRestart,
    Rc95CpRequestPasswordChange,
    Rc95CpSwitchUser,
    Rc95CpChangeSubmit,
    Rc95CpConnectSession
};

/* Pointer-free, fixed-size, one-shot message. No token or privilege claims. */
typedef struct _RC95_CP_PACKET
{
    uint32_t Size;
    uint32_t Version;
    uint32_t Scenario;
    uint32_t Provider;
    uint32_t Action;
    uint32_t TargetSession;
    uint32_t TargetEndpointLow;
    uint32_t TargetEndpointHigh;
    uint16_t User[RC95_CP_TEXT_MAX];
    uint16_t Domain[RC95_CP_TEXT_MAX];
    uint16_t Password[RC95_CP_TEXT_MAX];
    uint16_t NewPassword[RC95_CP_TEXT_MAX];
    uint16_t ConfirmPassword[RC95_CP_TEXT_MAX];
} RC95_CP_PACKET;
typedef char RC95_CP_PACKET_SIZE_CHECK[(sizeof(RC95_CP_PACKET) == 2592) ? 1 : -1];

typedef struct _RC95_CP_DESCRIPTOR
{
    uint32_t Id;
    uint32_t ScenarioMask;
} RC95_CP_DESCRIPTOR;

/* Built-in provider catalogue, shared by the collector and the verifier.
 * Index enumerates only providers supporting the requested usage scenario. */
static __inline const RC95_CP_DESCRIPTOR *
Rc95CpEnumerateProvider(uint32_t Scenario, unsigned Index)
{
    static const RC95_CP_DESCRIPTOR Providers[] =
    {
        {RC95_CP_PASSWORD, (1u << Rc95CpLogon) | (1u << Rc95CpUnlock) |
                            (1u << Rc95CpChangePassword) | (1u << Rc95CpExpiredPassword)}
    };
    unsigned i;
    if (Scenario >= 32)
        return 0;
    for (i = 0; i < sizeof(Providers) / sizeof(Providers[0]); ++i)
        if ((Providers[i].ScenarioMask & (1u << Scenario)) && Index-- == 0)
            return &Providers[i];
    return 0;
}

static __inline const RC95_CP_DESCRIPTOR *
Rc95CpFindProvider(uint32_t Id, uint32_t Scenario)
{
    const RC95_CP_DESCRIPTOR *Provider;
    unsigned i;
    for (i = 0; (Provider = Rc95CpEnumerateProvider(Scenario, i)) != 0; ++i)
        if (Provider->Id == Id)
            return Provider;
    return 0;
}

static __inline int
Rc95CpTerminated(const uint16_t *Text)
{
    unsigned i;
    for (i = 0; i < RC95_CP_TEXT_MAX; ++i)
        if (Text[i] == 0)
            return 1;
    return 0;
}

static __inline int
Rc95CpEmpty(const uint16_t *Text)
{
    unsigned i;
    for (i = 0; i < RC95_CP_TEXT_MAX; ++i)
        if (Text[i] != 0)
            return 0;
    return 1;
}

static __inline int
Rc95CpEqual(const uint16_t *Left, const uint16_t *Right)
{
    unsigned i;
    for (i = 0; i < RC95_CP_TEXT_MAX; ++i)
    {
        if (Left[i] != Right[i])
            return 0;
        if (!Left[i])
            return 1;
    }
    return 0;
}

static __inline int
Rc95CpPasswordChange(uint32_t Scenario)
{
    return Scenario == Rc95CpChangePassword || Scenario == Rc95CpExpiredPassword;
}

static __inline int
Rc95CpValidate(const RC95_CP_PACKET *Packet, uint32_t Scenario)
{
    if (!Packet || Packet->Size != sizeof(*Packet) ||
        Packet->Version != RC95_CP_VERSION || Packet->Scenario != Scenario ||
        Scenario < Rc95CpLogon || Scenario > Rc95CpExpiredPassword)
        return 0;

    if (Packet->Action != Rc95CpConnectSession &&
        (Packet->TargetSession || Packet->TargetEndpointLow || Packet->TargetEndpointHigh))
        return 0;

    if (Packet->Action == Rc95CpSubmit)
        return (Scenario == Rc95CpLogon || Scenario == Rc95CpUnlock) &&
               Rc95CpFindProvider(Packet->Provider, Scenario) != 0 &&
               Packet->User[0] && Rc95CpTerminated(Packet->User) &&
               Rc95CpTerminated(Packet->Domain) &&
               Rc95CpTerminated(Packet->Password) &&
               Rc95CpEmpty(Packet->NewPassword) && Rc95CpEmpty(Packet->ConfirmPassword);

    if (Packet->Action == Rc95CpChangeSubmit)
        return Rc95CpPasswordChange(Scenario) &&
               Rc95CpFindProvider(Packet->Provider, Scenario) != 0 &&
               Rc95CpEmpty(Packet->User) && Rc95CpEmpty(Packet->Domain) &&
               Rc95CpTerminated(Packet->Password) &&
               Rc95CpTerminated(Packet->NewPassword) &&
               Rc95CpTerminated(Packet->ConfirmPassword) &&
               Rc95CpEqual(Packet->NewPassword, Packet->ConfirmPassword);

    if (Packet->Provider || !Rc95CpEmpty(Packet->User) ||
        !Rc95CpEmpty(Packet->Domain) || !Rc95CpEmpty(Packet->Password) ||
        !Rc95CpEmpty(Packet->NewPassword) || !Rc95CpEmpty(Packet->ConfirmPassword))
        return 0;

    if (Packet->Action == Rc95CpConnectSession)
        return (Scenario == Rc95CpLogon || Scenario == Rc95CpUnlock || Scenario == Rc95CpSecurity) &&
               Packet->TargetSession && Packet->TargetSession != UINT32_MAX &&
               (Packet->TargetEndpointLow || Packet->TargetEndpointHigh);

    if (Packet->Action == Rc95CpCancel)
        return 1;

    return Scenario == Rc95CpSecurity &&
           Packet->Action >= Rc95CpLock && Packet->Action <= Rc95CpSwitchUser;
}
