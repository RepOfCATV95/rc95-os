/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Fail-closed handling of invalid terminal session requests
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#include <apitest.h>
#include <wtsapi32.h>

START_TEST(session_transport)
{
    PWTS_SESSION_INFOW Sessions = NULL;
    DWORD Count = 0;
    LPWSTR Data = NULL;
    DWORD Bytes = 0;
    BOOL Result;
    HANDLE Token = (HANDLE)1;

    Result = WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &Sessions, &Count);
    ok(Result, "Local console enumeration failed: %lu\n", GetLastError());
    if (Result)
    {
        DWORD i, j, Active = 0;
        for (i = 0; Sessions && i < Count; ++i)
        {
            ok(Sessions[i].SessionId != ~0u, "Invalid session ID\n");
            for (j = 0; j < i; ++j)
                ok(Sessions[j].SessionId != Sessions[i].SessionId, "Duplicate session\n");
            if (Sessions[i].State == WTSActive)
            {
                ++Active;
                ok(!lstrcmpW(Sessions[i].pWinStationName, L"Console"), "Incorrect name\n");
            }
            else
                ok(Sessions[i].State == WTSDisconnected ||
                   Sessions[i].State == WTSConnectQuery, "Incorrect state\n");
        }
        ok(Active <= 1, "More than one active physical console\n");
    }
    if (Sessions) WTSFreeMemory(Sessions);
    Sessions = NULL;
    Count = 0;
    Result = WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 1, 1, &Sessions, &Count);
    ok(!Result && !Count && !Sessions, "Invalid enumeration succeeded\n");

    /* These identifiers cannot name the current session; never disconnect
     * or connect an actual active user as part of a test. */
    SetLastError(ERROR_SUCCESS);
    Result = WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, 0xfffffffeu, FALSE);
    ok(!Result && GetLastError() != ERROR_SUCCESS, "Invalid disconnect succeeded\n");
    SetLastError(ERROR_SUCCESS);
    Result = WTSConnectSessionW(0xfffffffeu, 0xfffffffeu, NULL, FALSE);
    ok(!Result && GetLastError() != ERROR_SUCCESS, "Invalid connect succeeded\n");
    Result = WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, 0xfffffffeu,
                                        WTSSessionId, &Data, &Bytes);
    ok(!Result && !Data && !Bytes, "Cross-session query returned current session data\n");
    if (Data) WTSFreeMemory(Data);
    Result = WTSQueryUserToken(0xfffffffeu, &Token);
    ok(!Result && !Token, "Invalid session returned a token\n");
    if (Result && Token) CloseHandle(Token);
}
