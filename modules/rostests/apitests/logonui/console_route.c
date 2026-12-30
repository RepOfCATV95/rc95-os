/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Console handoff transaction rollback and stale-cookie regression
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/session/consoleroute.h>
#ifdef RC95_CONSOLE_HOST_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#define START_TEST(name) int main(void)
#else
#include <apitest.h>
#define CHECK(x) ok((x), "%s failed\n", #x)
#endif

START_TEST(console_route)
{
    RC95_CONSOLE_ROUTE Route;
    uint32_t First = 0, Second = 0;
    Rc95RouteInitialize(&Route);
    CHECK(Rc95RouteVisible(&Route) == RC95_CONSOLE_NONE);
    CHECK(!Rc95RouteBegin(&Route, 0, 1, &First));
    CHECK(Rc95RouteBegin(&Route, RC95_CONSOLE_NONE, 1, &First));
    CHECK(Rc95RouteVisible(&Route) == RC95_CONSOLE_NONE);
    CHECK(!Rc95RouteBegin(&Route, RC95_CONSOLE_NONE, 2, &Second));
    CHECK(Rc95RouteComplete(&Route, First, 1));
    CHECK(Rc95RouteVisible(&Route) == 1);
    CHECK(Rc95RouteBegin(&Route, 1, 2, &Second));
    CHECK(Second != First);
    CHECK(Rc95RouteVisible(&Route) == RC95_CONSOLE_NONE);
    CHECK(!Rc95RouteComplete(&Route, First, 1));
    CHECK(Rc95RouteComplete(&Route, Second, 0));
    CHECK(Rc95RouteVisible(&Route) == 1);
    CHECK(!Rc95RouteRevoke(&Route, 2));
    CHECK(Rc95RouteBegin(&Route, 1, 2, &Second));
    CHECK(Rc95RouteRevoke(&Route, 2));
    CHECK(!Rc95RouteComplete(&Route, Second, 1));
    CHECK(Rc95RouteVisible(&Route) == RC95_CONSOLE_NONE);
    CHECK(Rc95RouteBegin(&Route, RC95_CONSOLE_NONE, 3, &First));
    CHECK(Rc95RouteComplete(&Route, First, 1));
    CHECK(Rc95RouteBegin(&Route, 3, RC95_CONSOLE_NONE, &Second));
    CHECK(Rc95RouteComplete(&Route, Second, 1));
    CHECK(Rc95RouteVisible(&Route) == RC95_CONSOLE_NONE);
#ifdef RC95_CONSOLE_HOST_TEST
    return 0;
#endif
}
