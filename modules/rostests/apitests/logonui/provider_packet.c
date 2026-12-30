/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Credential-provider serialization and scenario admission tests
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/logon/credentialprovider.h>
#include <string.h>

#ifdef RC95_CP_HOST_TEST
#include <assert.h>
#define CHECK(condition) assert(condition)
#else
#include <apitest.h>
#define CHECK(condition) ok((condition), "%s failed\n", #condition)
#endif

static void
TestProviderPacket(void)
{
    RC95_CP_PACKET Packet;
    unsigned i;

    CHECK(sizeof(Packet) == 2592);
    CHECK(Rc95CpEnumerateProvider(Rc95CpLogon, 0) != NULL);
    CHECK(Rc95CpEnumerateProvider(Rc95CpUnlock, 0) != NULL);
    CHECK(Rc95CpEnumerateProvider(Rc95CpSecurity, 0) == NULL);
    CHECK(Rc95CpEnumerateProvider(Rc95CpLogon, 1) == NULL);
    memset(&Packet, 0, sizeof(Packet));
    Packet.Size = sizeof(Packet);
    Packet.Version = RC95_CP_VERSION;
    Packet.Scenario = Rc95CpLogon;
    Packet.Provider = RC95_CP_PASSWORD;
    Packet.Action = Rc95CpSubmit;
    Packet.User[0] = 'a';
    CHECK(Rc95CpValidate(&Packet, Rc95CpLogon));
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));

    Packet.Scenario = Rc95CpUnlock;
    CHECK(Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.Provider = 999;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.Provider = RC95_CP_PASSWORD;
    Packet.Version++;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.Version--;
    Packet.Size--;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.Size++;
    for (i = 0; i < RC95_CP_TEXT_MAX; i++)
        Packet.Password[i] = 'x';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.Password[RC95_CP_TEXT_MAX - 1] = 0;
    CHECK(Rc95CpValidate(&Packet, Rc95CpUnlock));
    Packet.User[0] = 0;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));

    memset(&Packet, 0, sizeof(Packet));
    Packet.Size = sizeof(Packet);
    Packet.Version = RC95_CP_VERSION;
    Packet.Scenario = Rc95CpSecurity;
    for (i = Rc95CpLock; i <= Rc95CpSwitchUser; i++)
    {
        Packet.Action = i;
        CHECK(Rc95CpValidate(&Packet, Rc95CpSecurity));
        Packet.Scenario = Rc95CpLogon;
        CHECK(!Rc95CpValidate(&Packet, Rc95CpLogon));
        Packet.Scenario = Rc95CpUnlock;
        CHECK(!Rc95CpValidate(&Packet, Rc95CpUnlock));
        Packet.Scenario = Rc95CpSecurity;
    }
    Packet.Action = Rc95CpCancel;
    CHECK(Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.Password[RC95_CP_TEXT_MAX - 1] = 'x';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.Password[RC95_CP_TEXT_MAX - 1] = 0;
    Packet.Action = Rc95CpChangeSubmit;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    /* Expired and ordinary password changes use only parent-bound account
     * identity, with all three secret fields validated. */
    memset(&Packet, 0, sizeof(Packet));
    Packet.Size = sizeof(Packet);
    Packet.Version = RC95_CP_VERSION;
    Packet.Scenario = Rc95CpChangePassword;
    Packet.Provider = RC95_CP_PASSWORD;
    Packet.Action = Rc95CpChangeSubmit;
    Packet.Password[0] = 'o';
    Packet.NewPassword[0] = 'n';
    Packet.ConfirmPassword[0] = 'n';
    CHECK(Rc95CpValidate(&Packet, Rc95CpChangePassword));
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.Scenario = Rc95CpExpiredPassword;
    CHECK(Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.ConfirmPassword[0] = 'x';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.ConfirmPassword[0] = 'n';
    Packet.User[0] = 'a';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.User[0] = 0;
    Packet.Domain[0] = 'd';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.Domain[0] = 0;
    Packet.Version = 1;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.Version = RC95_CP_VERSION;
    for (i = 0; i < RC95_CP_TEXT_MAX; ++i)
        Packet.NewPassword[i] = Packet.ConfirmPassword[i] = 'x';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.NewPassword[RC95_CP_TEXT_MAX - 1] = 0;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.ConfirmPassword[RC95_CP_TEXT_MAX - 1] = 0;
    CHECK(Rc95CpValidate(&Packet, Rc95CpExpiredPassword));
    Packet.Scenario = Rc95CpLogon;
    Packet.Action = Rc95CpSubmit;
    Packet.User[0] = 'a';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpLogon));
    Packet.Scenario = Rc95CpSecurity;
    Packet.Action = Rc95CpSwitchUser;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    memset(&Packet, 0, sizeof(Packet));
    Packet.Size = sizeof(Packet);
    Packet.Version = RC95_CP_VERSION;
    Packet.Action = Rc95CpConnectSession;
    Packet.TargetSession = 2;
    Packet.TargetEndpointLow = 19;
    for (i = Rc95CpLogon; i <= Rc95CpSecurity; ++i)
    {
        Packet.Scenario = i;
        CHECK(Rc95CpValidate(&Packet, i));
    }
    Packet.TargetSession = 0;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.TargetSession = UINT32_MAX;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.TargetSession = 2;
    Packet.TargetEndpointLow = 0;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.TargetEndpointHigh = 1;
    CHECK(Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.Password[0] = 'x';
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.Password[0] = 0;
    Packet.Action = Rc95CpCancel;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpSecurity));
    Packet.Action = Rc95CpConnectSession;
    Packet.Scenario = Rc95CpChangePassword;
    CHECK(!Rc95CpValidate(&Packet, Rc95CpChangePassword));
    CHECK(Rc95CpEnumerateProvider(Rc95CpExpiredPassword, 0) != NULL);
    CHECK(Rc95CpEnumerateProvider(Rc95CpChangePassword, 0) != NULL);
    CHECK(!Rc95CpValidate(NULL, Rc95CpLogon));
    CHECK(!Rc95CpFindProvider(RC95_CP_PASSWORD, 32));
}

#ifdef RC95_CP_HOST_TEST
int main(void)
{
    TestProviderPacket();
    return 0;
}
#else
START_TEST(provider_packet)
{
    TestProviderPacket();
}
#endif
