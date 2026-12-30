/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    AMD64 shootdown target and session PFN ownership validation
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/session/sessionrundown.h>
#ifdef RC95_CONSOLE_HOST_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#define START_TEST(name) int main(void)
#else
#include <apitest.h>
#define CHECK(x) ok((x), "%s failed\n", #x)
#endif

START_TEST(session_rundown)
{
    CHECK(Rc95TbRemoteTargets(1, 1) == 0);
    CHECK(Rc95TbRemoteTargets(0xf, 2) == 0xd);
    CHECK(Rc95TbRemoteTargets(UINT64_C(0x8000000000000001), 1) ==
          UINT64_C(0x8000000000000000));
    CHECK(Rc95TbRemoteTargets(UINT64_MAX, UINT64_C(0x8000000000000000)) ==
          UINT64_C(0x7fffffffffffffff));

    /* Root PDPT (one owner plus its PD), PD with three child tables,
     * PT with a full set of leaves, two aliases on session metadata. */
    CHECK(Rc95SessionPfnAccounted(1, 2, 2, 0, 0));
    CHECK(Rc95SessionPfnAccounted(1, 4, 4, 100, 100));
    CHECK(Rc95SessionPfnAccounted(1, 513, 513, 101, 101));
    CHECK(Rc95SessionPfnAccounted(1, 2, 2, 102, 102));
    CHECK(Rc95SessionPfnAccounted(1, 1, 1, 102, 102));

    /* Pinned, stale, extra-share, wrong-parent and impossible frames. */
    CHECK(!Rc95SessionPfnAccounted(2, 1, 1, 101, 101));
    CHECK(!Rc95SessionPfnAccounted(0, 1, 1, 101, 101));
    CHECK(!Rc95SessionPfnAccounted(1, 3, 2, 101, 101));
    CHECK(!Rc95SessionPfnAccounted(1, 1, 2, 101, 101));
    CHECK(!Rc95SessionPfnAccounted(1, UINT64_C(0x100000002), 2, 101, 101));
    CHECK(!Rc95SessionPfnAccounted(1, 2, 2, 103, 101));
    CHECK(!Rc95SessionPfnAccounted(1, 0, 0, 0, 0));
#ifdef RC95_CONSOLE_HOST_TEST
    return 0;
#endif
}
