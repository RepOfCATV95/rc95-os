/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Win32k context and private dispatch validation tests
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/session/win32kdispatch.h>
#ifdef RC95_CONSOLE_HOST_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#define START_TEST(name) int main(void)
#else
#include <apitest.h>
#define CHECK(x) ok((x), "%s failed\n", #x)
#endif

START_TEST(win32k_dispatch)
{
    CHECK(Rc95Win32kContext(0, 0, 1) == Rc95Win32kLegacy);
    CHECK(Rc95Win32kContext(RC95_WIN32K_NO_MAPPING, 0, 0) == Rc95Win32kLegacy);
    CHECK(Rc95Win32kContext(2, 0, 1) == Rc95Win32kPrivate); /* SMSS */
    CHECK(Rc95Win32kContext(2, 2, 1) == Rc95Win32kPrivate);
    CHECK(Rc95Win32kContext(RC95_WIN32K_NO_MAPPING, 0, 1) == Rc95Win32kUnavailable);
    CHECK(Rc95Win32kContext(RC95_WIN32K_NO_MAPPING, 2, 0) == Rc95Win32kUnavailable);

    CHECK(!Rc95Win32kDispatchPublished(0, 0));
    CHECK(!Rc95Win32kDispatchPublished(RC95_WIN32K_IMAGE_INITIALIZING, 0));
    CHECK(!Rc95Win32kDispatchPublished(RC95_WIN32K_IMAGE_INITIALIZING, 1));
    CHECK(!Rc95Win32kDispatchPublished(RC95_WIN32K_IMAGE_FAILED, 1));
    CHECK(!Rc95Win32kDispatchPublished(RC95_WIN32K_IMAGE_READY, 0));
    CHECK(Rc95Win32kDispatchPublished(RC95_WIN32K_IMAGE_READY, 1));

    CHECK(!Rc95Win32kValidServiceCount(0));
    CHECK(Rc95Win32kValidServiceCount(1));
    CHECK(Rc95Win32kValidServiceCount(4096));
    CHECK(!Rc95Win32kValidServiceCount(4097));
    CHECK(!Rc95Win32kValidServiceCount(UINT32_MAX));

    CHECK(Rc95Win32kCanDispatch(0x1000, 0x1000, 1));
    CHECK(!Rc95Win32kCanDispatch(0x1000, 0x1000, 0));
    CHECK(!Rc95Win32kCanDispatch(0x1000, 0x2000, 1));
    CHECK(!Rc95Win32kCanDispatch(0x1000, 0, 1));
    CHECK(!Rc95Win32kCanDispatch(0, 0, 1));

    CHECK(Rc95Win32kImageSpan(0x1000, 0x3000, 0x1000, 1));
    CHECK(Rc95Win32kImageSpan(0x1000, 0x3000, 0x2000, 0x2000));
    CHECK(!Rc95Win32kImageSpan(0x1000, 0x3000, 0x2000, 0x2001));
    CHECK(!Rc95Win32kImageSpan(0x1000, 0x3000, 0xfff, 1));
    CHECK(!Rc95Win32kImageSpan(0x1000, 0x3000, 0x4000, 1));
    CHECK(!Rc95Win32kImageSpan(0x1000, 0x3000, 0x1000, 0));
    CHECK(!Rc95Win32kImageSpan(0, 0x3000, 1, 1));
    CHECK(!Rc95Win32kImageSpan(UINTPTR_MAX - 1, 8, UINTPTR_MAX, 1));
    CHECK(Rc95Win32kImageSpan(UINTPTR_MAX - 1, 2, UINTPTR_MAX, 1));

#ifdef RC95_CONSOLE_HOST_TEST
    return 0;
#endif
}
