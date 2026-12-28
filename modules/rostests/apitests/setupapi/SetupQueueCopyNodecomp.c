/*
 * PROJECT:     RC95-OS API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Verify raw SetupAPI file queue copies used by WIM Setup
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <setupapi.h>
#include <strsafe.h>
#include <string.h>

static UINT CALLBACK
QueueCallback(PVOID Context, UINT Notification, UINT_PTR Param1, UINT_PTR Param2)
{
    ULONG *Errors = Context;
    UNREFERENCED_PARAMETER(Param1);
    UNREFERENCED_PARAMETER(Param2);

    if (Notification == SPFILENOTIFY_COPYERROR ||
        Notification == SPFILENOTIFY_NEEDMEDIA)
    {
        ++*Errors;
        return FILEOP_ABORT;
    }
    return FILEOP_DOIT;
}

START_TEST(SetupQueueCopyNodecomp)
{
    /* A compressed-looking source must be copied byte for byte, not opened
     * through the legacy decompressor. The queue must also honor the target
     * filename for a loose HAL/kernel override. */
    static const BYTE Payload[] = {
        'S','Z','D','D',0x88,0xf0,0x27,0x33,'A','_',0x04,0,0,0,0x12,0x34
    };
    BYTE Actual[sizeof(Payload)];
    WCHAR Temp[MAX_PATH], Root[MAX_PATH], Source[MAX_PATH], Target[MAX_PATH];
    HANDLE File = INVALID_HANDLE_VALUE;
    HSPFILEQ Queue = INVALID_HANDLE_VALUE;
    DWORD Count, Length;
    ULONG Errors = 0;
    BOOL Success;

    Length = GetTempPathW(ARRAYSIZE(Temp), Temp);
    if (!Length || Length >= ARRAYSIZE(Temp) ||
        !GetTempFileNameW(Temp, L"rc9", 0, Root))
    {
        skip("Cannot create a temporary test path\n");
        return;
    }

    DeleteFileW(Root);
    if (!CreateDirectoryW(Root, NULL))
    {
        skip("Cannot create temporary test directory\n");
        return;
    }

    Source[0] = Target[0] = L'\0';
    if (FAILED(StringCchPrintfW(Source, ARRAYSIZE(Source), L"%ls\\source.bin", Root)) ||
        FAILED(StringCchPrintfW(Target, ARRAYSIZE(Target), L"%ls\\target.bin", Root)))
        goto Cleanup;

    File = CreateFileW(Source, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "Cannot create source: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        goto Cleanup;

    Success = WriteFile(File, Payload, sizeof(Payload), &Count, NULL);
    ok(Success && Count == sizeof(Payload), "Cannot write test bytes\n");
    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;
    if (!Success || Count != sizeof(Payload))
        goto Cleanup;

    Queue = SetupOpenFileQueue();
    ok(Queue != INVALID_HANDLE_VALUE, "SetupOpenFileQueue failed: %lu\n", GetLastError());
    if (Queue == INVALID_HANDLE_VALUE)
        goto Cleanup;

    Success = SetupQueueCopyW(Queue, Root, NULL, L"source.bin", L"Loose files",
                              L"unused.cab", Root, L"target.bin", SP_COPY_NODECOMP);
    ok(Success, "SetupQueueCopyW failed: %lu\n", GetLastError());
    if (!Success)
        goto Cleanup;

    Success = SetupCommitFileQueueW(NULL, Queue, QueueCallback, &Errors);
    ok(Success && !Errors, "Raw copy failed, callback errors %lu\n", Errors);
    if (!Success)
        goto Cleanup;

    File = CreateFileW(Target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "The renamed target is missing: %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        ok(GetFileSize(File, NULL) == sizeof(Payload), "Wrong raw target size\n");
        Success = ReadFile(File, Actual, sizeof(Actual), &Count, NULL);
        ok(Success && Count == sizeof(Actual) &&
           !memcmp(Actual, Payload, sizeof(Payload)), "Loose-file bytes changed\n");
    }

Cleanup:
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    if (Queue != INVALID_HANDLE_VALUE)
        SetupCloseFileQueue(Queue);
    if (*Source)
        DeleteFileW(Source);
    if (*Target)
        DeleteFileW(Target);
    RemoveDirectoryW(Root);
}
