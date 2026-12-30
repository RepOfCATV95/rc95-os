/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise window-scoped power notification registration
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "precomp.h"
#include <string.h>

typedef HPOWERNOTIFY (WINAPI *REGISTER_POWER)(HANDLE, LPCGUID, DWORD);
typedef BOOL (WINAPI *UNREGISTER_POWER)(HPOWERNOTIFY);

static const GUID AcDc = {0x5d3e9a59,0xe9d5,0x4b00,{0xa6,0xbd,0xff,0x34,0xff,0x51,0x65,0x48}};
static unsigned Notifications;

static LRESULT CALLBACK
PowerTestProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    if (Message == WM_POWERBROADCAST && WParam == PBT_POWERSETTINGCHANGE)
    {
        PPOWERBROADCAST_SETTING Setting = (PPOWERBROADCAST_SETTING)LParam;
        DWORD Value;
        ok(Setting != NULL, "Missing power notification payload\n");
        if (Setting)
        {
            ok(!memcmp(&Setting->PowerSetting, &AcDc, sizeof(GUID)), "Wrong GUID\n");
            ok(Setting->DataLength == sizeof(Value), "Invalid data length %lu\n", Setting->DataLength);
            if (Setting->DataLength == sizeof(Value))
            {
                memcpy(&Value, Setting->Data, sizeof(Value));
                ok(Value <= 2, "Invalid power source %lu\n", Value);
            }
        }
        ++Notifications;
        return TRUE;
    }
    return DefWindowProcW(Window, Message, WParam, LParam);
}

START_TEST(PowerSettingNotification)
{
    REGISTER_POWER Register;
    UNREGISTER_POWER Unregister;
    WNDCLASSW Class = {0};
    HWND Window;
    HPOWERNOTIFY Handle;
    DWORD Started;
    MSG Msg;

    Register = (REGISTER_POWER)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                              "RegisterPowerSettingNotification");
    Unregister = (UNREGISTER_POWER)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                  "UnregisterPowerSettingNotification");
    if (!Register || !Unregister)
    {
        skip("Power-setting APIs unavailable\n");
        return;
    }
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpfnWndProc = PowerTestProc;
    Class.lpszClassName = L"RC95PowerSettingTest";
    if (!RegisterClassW(&Class))
    {
        skip("Cannot register test window\n");
        return;
    }
    Window = CreateWindowW(Class.lpszClassName, L"", WS_OVERLAPPED,
                           0,0,0,0,NULL,NULL,Class.hInstance,NULL);
    if (!Window)
    {
        skip("Cannot create test window\n");
        UnregisterClassW(Class.lpszClassName, Class.hInstance);
        return;
    }

    Handle = Register(Window, &AcDc, DEVICE_NOTIFY_WINDOW_HANDLE);
    ok(Handle != NULL, "Registration failed: %lu\n", GetLastError());
    if (Handle)
    {
        Started = GetTickCount();
        while (!Notifications && GetTickCount() - Started < 10000)
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
        ok(Notifications != 0, "No initial notification within ten seconds\n");
        ok(Unregister(Handle), "Unregister failed: %lu\n", GetLastError());
        ok(!Unregister(Handle), "Already removed registration accepted\n");
    }

    Handle = Register(Window, &AcDc, DEVICE_NOTIFY_WINDOW_HANDLE);
    ok(Handle != NULL, "Second registration failed: %lu\n", GetLastError());
    DestroyWindow(Window);
    if (Handle)
        ok(!Unregister(Handle), "Window destruction did not retire registration\n");
    UnregisterClassW(Class.lpszClassName, Class.hInstance);
}
