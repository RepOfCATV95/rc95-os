/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Session catalogue and transactional device handoff tests
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/session/sessioncontrol.h>
#include <reactos/session/handoff.h>
#ifdef RC95_CONSOLE_HOST_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#define START_TEST(name) int main(void)
#else
#include <apitest.h>
#define CHECK(x) ok((x), "%s failed\n", #x)
#endif

typedef struct
{
    RC95_CONSOLE_ROUTE Route;
    unsigned Fail, Calls;
} TEST_CONTEXT;

#define PREPARE 1u
#define QUIESCE 2u
#define ACTIVATE 4u
#define DISCARD 8u
#define RESTORE 16u

static int Step(void *Context, unsigned Flag)
{
    TEST_CONTEXT *Test = Context;
    Test->Calls |= Flag;
    if (Flag != PREPARE)
        CHECK(Rc95RouteVisible(&Test->Route) == RC95_CONSOLE_NONE);
    return !(Test->Fail & Flag);
}
static int Prepare(void *C, uint32_t Id) { CHECK(Id == 2); return Step(C, PREPARE); }
static int Quiesce(void *C, uint32_t Id) { CHECK(Id == 1); return Step(C, QUIESCE); }
static int Activate(void *C, uint32_t Id) { CHECK(Id == 2); return Step(C, ACTIVATE); }
static int Discard(void *C, uint32_t Id) { CHECK(Id == 2); return Step(C, DISCARD); }
static int Restore(void *C, uint32_t Id) { CHECK(Id == 1); return Step(C, RESTORE); }
static int Begin(void *C, uint32_t S, uint32_t T, uint32_t *Cookie)
{ return Rc95RouteBegin(&((TEST_CONTEXT *)C)->Route, S, T, Cookie); }
static int Complete(void *C, uint32_t Cookie, int Commit)
{ return Rc95RouteComplete(&((TEST_CONTEXT *)C)->Route, Cookie, Commit); }
static void Abandon(void *C, uint32_t Cookie)
{ CHECK(Rc95RouteAbandon(&((TEST_CONTEXT *)C)->Route, Cookie)); }

static const RC95_HANDOFF_OPERATIONS Operations =
{
    Prepare, Quiesce, Activate, Discard, Restore, Begin, Complete, Abandon
};

static void TestHandoff(unsigned Fail, unsigned Calls, enum RC95_HANDOFF_RESULT Result, uint32_t Owner)
{
    TEST_CONTEXT Test;
    uint32_t Cookie;
    Rc95RouteInitialize(&Test.Route);
    CHECK(Rc95RouteBegin(&Test.Route, RC95_CONSOLE_NONE, 1, &Cookie));
    CHECK(Rc95RouteComplete(&Test.Route, Cookie, 1));
    Test.Fail = Fail;
    Test.Calls = 0;
    CHECK(Rc95ExecuteHandoff(&Operations, &Test, 1, 2) == Result);
    CHECK(Test.Calls == Calls);
    CHECK(Rc95RouteVisible(&Test.Route) == Owner);
    CHECK(!Rc95RouteAbandon(&Test.Route, Cookie));
    CHECK(Rc95RouteVisible(&Test.Route) == Owner);
}

static void TestInitialAttachment(unsigned Fail, unsigned Calls,
                                  enum RC95_HANDOFF_RESULT Result, uint32_t Owner)
{
    TEST_CONTEXT Test;
    Rc95RouteInitialize(&Test.Route);
    Test.Fail = Fail;
    Test.Calls = 0;
    CHECK(Rc95ExecuteHandoff(&Operations, &Test, RC95_CONSOLE_NONE, 2) == Result);
    CHECK(Test.Calls == Calls);
    CHECK(Rc95RouteVisible(&Test.Route) == Owner);
}

START_TEST(session_handoff)
{
    RC95_SESSION_REGISTRY Registry = {0};
    RC95_SESSION_SNAPSHOT Snapshot;
    RC95_CONSOLE_ROUTE Route;
    uint32_t Cookie, Old, i;
    CHECK(!Rc95SessionRegister(&Registry, RC95_CONSOLE_NONE));
    CHECK(Rc95SessionRegister(&Registry, 0));
    CHECK(!Rc95SessionCanOwnIsolatedConsole(&Registry, 0));
    CHECK(!Rc95SessionCanOwnIsolatedConsole(&Registry, RC95_CONSOLE_NONE));
    CHECK(!Rc95SessionCanOwnIsolatedConsole(&Registry, 1));
    CHECK(Rc95SessionRemove(&Registry, 0));
    CHECK(Rc95SessionRegister(&Registry, 1));
    CHECK(Rc95SessionCanOwnIsolatedConsole(&Registry, 1));
    CHECK(Rc95SessionRegister(&Registry, 2));
    CHECK(!Rc95SessionRegister(&Registry, 1));
    Rc95RouteInitialize(&Route);
    CHECK(Rc95RouteBegin(&Route, RC95_CONSOLE_NONE, 1, &Old));
    CHECK(Rc95RouteComplete(&Route, Old, 1));
    Rc95SessionSnapshot(&Registry, &Route, &Snapshot);
    CHECK(Snapshot.Count == 2 && Snapshot.ActiveSession == 1);
    CHECK(Snapshot.Entries[0].State == RC95_SESSION_ACTIVE);
    CHECK(Snapshot.Entries[1].State == RC95_SESSION_IDLE);
    CHECK(!Rc95SessionSelectable(&Snapshot.Entries[1], 1));
    Snapshot.Entries[1].EndpointLow = 17;
    CHECK(Rc95SessionSelectable(&Snapshot.Entries[1], 1));
    CHECK(!Rc95SessionSelectable(&Snapshot.Entries[1], 2));
    CHECK(Rc95SessionMatchesSelection(&Snapshot.Entries[1], 2, 17, 0, 1));
    CHECK(!Rc95SessionMatchesSelection(&Snapshot.Entries[1], 2, 18, 0, 1));
    CHECK(!Rc95SessionMatchesSelection(&Snapshot.Entries[1], 2, 17, 1, 1));
    CHECK(Rc95RouteBegin(&Route, 1, 2, &Cookie));
    CHECK(!Rc95RouteAbandon(&Route, Old));
    Rc95SessionSnapshot(&Registry, &Route, &Snapshot);
    CHECK(Snapshot.ActiveSession == RC95_CONSOLE_NONE);
    CHECK(Snapshot.Entries[0].State == RC95_SESSION_TRANSITION);
    CHECK(Snapshot.Entries[1].State == RC95_SESSION_TRANSITION);
    CHECK(!Snapshot.Entries[1].EndpointLow);
    Snapshot.Entries[1].EndpointLow = 17;
    CHECK(!Rc95SessionSelectable(&Snapshot.Entries[1], 1));
    CHECK(Rc95RouteAbandon(&Route, Cookie));
    CHECK(Rc95SessionRemove(&Registry, 1));
    CHECK(!Rc95SessionRemove(&Registry, 1));
    CHECK(!Rc95SessionCanOwnIsolatedConsole(&Registry, 1));
    CHECK(Registry.Count == 1 && Registry.Ids[0] == 2);
    for (i = 3; i <= RC95_SESSION_LIMIT + 1; ++i)
        CHECK(Rc95SessionRegister(&Registry, i));
    CHECK(!Rc95SessionRegister(&Registry, 1000));
    TestInitialAttachment(0, PREPARE|ACTIVATE, Rc95HandoffSuccess, 2);
    TestInitialAttachment(PREPARE, PREPARE, Rc95HandoffRejected, RC95_CONSOLE_NONE);
    TestInitialAttachment(ACTIVATE, PREPARE|ACTIVATE|DISCARD,
                          Rc95HandoffRolledBack, RC95_CONSOLE_NONE);
    TestInitialAttachment(ACTIVATE|DISCARD, PREPARE|ACTIVATE|DISCARD,
                          Rc95HandoffDetached, RC95_CONSOLE_NONE);
    TestHandoff(0, PREPARE|QUIESCE|ACTIVATE, Rc95HandoffSuccess, 2);
    TestHandoff(PREPARE, PREPARE, Rc95HandoffRejected, 1);
    TestHandoff(QUIESCE, PREPARE|QUIESCE|RESTORE, Rc95HandoffRolledBack, 1);
    TestHandoff(ACTIVATE, PREPARE|QUIESCE|ACTIVATE|DISCARD|RESTORE, Rc95HandoffRolledBack, 1);
    TestHandoff(ACTIVATE|DISCARD, PREPARE|QUIESCE|ACTIVATE|DISCARD, Rc95HandoffDetached, RC95_CONSOLE_NONE);
    TestHandoff(QUIESCE|RESTORE, PREPARE|QUIESCE|RESTORE, Rc95HandoffDetached, RC95_CONSOLE_NONE);
#ifdef RC95_CONSOLE_HOST_TEST
    return 0;
#endif
}
