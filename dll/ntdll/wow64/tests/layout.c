/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Host regression tests for the private WOW64 thunk layouts
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include <reactos/rc95wow64.h>
#include "../syscall.h"
#include "../imports.h"

_Static_assert(sizeof(RC95_WOW64_MESSAGE32) == 24, "guest header");
_Static_assert(sizeof(RC95_WOW64_MESSAGE64) == 40, "native header");
_Static_assert(offsetof(RC95_WOW64_MESSAGE64, ProcessId) == 8, "native client ID");
_Static_assert(offsetof(RC95_WOW64_MESSAGE64, ViewOrCallback) == 32, "native view");
_Static_assert(sizeof(RC95_WOW64_ATTRIBUTES32) == 28, "attributes");
_Static_assert(sizeof(RC95_WOW64_OBJECT32) == 24, "object");
_Static_assert(sizeof(RC95_WOW64_PORT32) == 44, "port");

int main(void)
{
    RC95_WOW64_MESSAGE32 Guest = {0}, Roundtrip;
    RC95_WOW64_MESSAGE64 Native;
    uint32_t Required;
    unsigned Data, Padding;

    assert(Rc95Wow64Handle(0xffffffffu) == UINT64_MAX);
    assert(Rc95Wow64Handle(0xfffffffeu) == UINT64_MAX - 1);
    assert(Rc95Wow64Handle(0x1234u) == 0x1234u);
    assert(Rc95Wow64GuestRange(1, RC95_WOW64_USER_LIMIT));
    assert(Rc95Wow64GuestRange(RC95_WOW64_USER_LIMIT, 1));
    assert(!Rc95Wow64GuestRange(RC95_WOW64_USER_LIMIT, 2));
    assert(!Rc95Wow64GuestRange(0xffffffffu, 1));
    assert(!Rc95Wow64GuestRange(1, SIZE_MAX));
    assert(!Rc95Wow64GuestRange(0, 1));
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcConnect) == 11);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcSendReceive) == 8);
    assert(!Rc95Wow64ArgumentCount(UINT32_MAX));
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AllocateMemory) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCreateSection) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCreateReserve) == 4);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcDeleteReserve) == 3);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64GetLastError) == 0);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CreateThread) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueueUserApc) == 3);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SleepEx) == 2);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64WinReadFile) == 5);
    assert(WowX86Service(WowX86NtClose) == Rc95Wow64Close);
    assert(WowX86Service(WowX86NtAlpcCreateResourceReserve) == Rc95Wow64AlpcCreateReserve);
    assert(WowX86Service(WowX86NtContinue) == 0);
    assert(WowX86Service(UINT32_MAX) == 0);
    assert(WOW_GATE_SIZE + WOW_IMPORT_COUNT * WOW_IMPORT_STUB_SIZE <= 4096);
    assert(Rc95Wow64LastOperation < 128);
    /* Each descriptor uses a byte-sized signed immediate and a valid slot
     * count; special FS-relative alertable veneers stay inside their slot. */
    {
        uint8_t code[WOW_IMPORT_STUB_SIZE + 1];
        unsigned i;
        for (i = 0; i < WOW_IMPORT_COUNT; ++i)
        {
            code[WOW_IMPORT_STUB_SIZE] = 0xab;
            assert(WowImports[i].Operation <= Rc95Wow64LastOperation);
            assert(Rc95Wow64ArgumentCount(WowImports[i].Operation) <= RC95_WOW64_MAX_ARGS);
            WowImportStubEx(code, 0xc0, WowImports[i].Operation, 1);
            assert(code[WOW_IMPORT_STUB_SIZE] == 0xab);
        }
    }
    assert(Rc95Wow64RoundedRange(0, 4096, 4096));
    assert(Rc95Wow64RoundedRange(RC95_WOW64_USER_LIMIT, 1, 4096));
    assert(!Rc95Wow64RoundedRange(RC95_WOW64_USER_LIMIT, 2, 4096));
    assert(!Rc95Wow64RoundedRange(0, UINT32_MAX, 4096));
    assert(!Rc95Wow64RoundedRange(0, 1, 3));
    assert(Rc95Wow64Disjoint(1, 4, 5, 4));
    assert(!Rc95Wow64Disjoint(1, 4, 4, 4));
    assert(!Rc95Wow64Disjoint(1, SIZE_MAX, 5, 4));

    Guest.Type = 1;
    Guest.ProcessId = 0x11223344;
    Guest.ThreadId = 0x88776655;
    Guest.MessageId = 0x10203040;
    Guest.ViewOrCallback = 0x12345678;
    /* Exercise every supported data length and every allowed padding size. */
    for (Data = 0; Data < RC95_WOW64_ALPC_LIMIT; ++Data)
    {
        for (Padding = 0; Padding <= 8; ++Padding)
        {
            Guest.DataLength = (uint16_t)Data;
            Guest.TotalLength = (uint16_t)(sizeof(Guest) + Data + Padding);
            if (sizeof(Native) + Data + Padding > RC95_WOW64_ALPC_LIMIT || Padding == 8)
            {
                assert(!Rc95Wow64WidenMessage(&Guest, Guest.TotalLength, &Native));
                continue;
            }
            assert(Rc95Wow64WidenMessage(&Guest, Guest.TotalLength, &Native));
            assert(Native.TotalLength == sizeof(Native) + Data + Padding);
            assert(Native.Reserved == 0);
            assert(Native.ProcessId == Guest.ProcessId && Native.ThreadId == Guest.ThreadId);
            assert(Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
            assert(Roundtrip.TotalLength == Guest.TotalLength && Roundtrip.DataLength == Data);
            assert(Roundtrip.MessageId == Guest.MessageId && Roundtrip.Type == Guest.Type);
            assert(Roundtrip.ViewOrCallback == Guest.ViewOrCallback);
            assert(Rc95Wow64GuestRequired(Native.TotalLength, &Required));
            assert(Required == Guest.TotalLength);
            assert(Rc95Wow64NativeCapacity(Required) == Native.TotalLength);
        }
    }

    Guest.DataLength = 1;
    Guest.TotalLength = sizeof(Guest);
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest), &Native));
    Guest.TotalLength = sizeof(Guest) + 1;
    Guest.DataInfoOffset = 1;
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest) + 1, &Native));
    Guest.DataInfoOffset = 0;
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest), &Native));
    assert(Rc95Wow64WidenMessage(&Guest, sizeof(Guest) + 1, &Native));
    Native.ProcessId = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    Native.ProcessId = 1;
    Native.ThreadId = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    Native.ThreadId = 1;
    Native.ViewOrCallback = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    assert(!Rc95Wow64GuestRequired(sizeof(Native) - 1, &Required));
    assert(!Rc95Wow64GuestRequired(RC95_WOW64_ALPC_LIMIT + 1, &Required));
    assert(Rc95Wow64NativeCapacity(0) == 0);
    assert(Rc95Wow64NativeCapacity(sizeof(Guest) - 1) == 0);
    assert(Rc95Wow64NativeCapacity(SIZE_MAX) == RC95_WOW64_ALPC_LIMIT);
    assert(Rc95Wow64ValidAttributes(RC95_WOW64_CONTEXT_ATTRIBUTE, 0));
    assert(Rc95Wow64ValidAttributes(RC95_WOW64_CONTEXT_ATTRIBUTE, RC95_WOW64_CONTEXT_ATTRIBUTE));
    assert(!Rc95Wow64ValidAttributes(0, RC95_WOW64_CONTEXT_ATTRIBUTE));
    assert(!Rc95Wow64ValidAttributes(1, 0));
    puts("WOW64 layout, argument, range and ALPC length tests passed");
    return 0;
}
