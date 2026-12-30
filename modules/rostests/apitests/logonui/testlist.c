/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    LogonUI test registration
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#define STANDALONE
#include <apitest.h>
extern void func_provider_packet(void);
extern void func_provider_com(void);
extern void func_provider_vista(void);
extern void func_console_route(void);
extern void func_session_handoff(void);
extern void func_session_image(void);
extern void func_session_rundown(void);
extern void func_win32k_dispatch(void);
extern void func_session_transport(void);
const struct test winetest_testlist[] =
{
    {"provider_packet", func_provider_packet},
    {"provider_com", func_provider_com},
    {"provider_vista", func_provider_vista},
    {"console_route", func_console_route},
    {"session_handoff", func_session_handoff},
    {"session_image", func_session_image},
    {"session_rundown", func_session_rundown},
    {"win32k_dispatch", func_win32k_dispatch},
    {"session_transport", func_session_transport},
    {0, 0}
};
