/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Clip Command
 * FILE:            base/applications/cmdutils/clip/clip.c
 * PURPOSE:         Provides clipboard management for command-line programs.
 * PROGRAMMERS:     Ricardo Hanke
 */

#include <stdio.h>
#include <limits.h>

#include <windef.h>
#include <winbase.h>
#include <winuser.h>

#include <conutils.h>

#include "resource.h"

VOID PrintError(DWORD dwError)
{
    if (dwError == ERROR_SUCCESS)
        return;

    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM,
               NULL, dwError, LANG_USER_DEFAULT);
}

static BOOL IsDataUnicode(HGLOBAL hGlobal, SIZE_T Length)
{
    BOOL bReturn;
    LPVOID lpBuffer;

    lpBuffer = GlobalLock(hGlobal);
    if (!lpBuffer)
        return FALSE;
    bReturn = IsTextUnicode(lpBuffer, (int)Length, NULL);
    GlobalUnlock(hGlobal);

    return bReturn;
}

int wmain(int argc, wchar_t** argv)
{
    HANDLE hInput;
    DWORD dwBytesRead, Error = ERROR_SUCCESS;
    BOOL bStatus;
    HGLOBAL hBuffer = NULL;
    HGLOBAL hTemp;
    LPBYTE lpBuffer;
    SIZE_T dwSize = 0;
    HWND Owner = NULL;

    /* Initialize the Console Standard Streams */
    hInput = GetStdHandle(STD_INPUT_HANDLE);
    ConInitStdStreams();

    /* Check for usage */
    if (argc > 1 && wcsncmp(argv[1], L"/?", 2) == 0)
    {
        ConResPuts(StdOut, IDS_HELP);
        return 0;
    }

    if (GetFileType(hInput) == FILE_TYPE_CHAR)
    {
        ConResPuts(StdOut, IDS_USAGE);
        return 0;
    }

    /* Initialize a growable buffer for holding clipboard data */
    hBuffer = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4096);
    if (!hBuffer)
        goto Failure;

    /*
     * Read data from the input stream by chunks of 4096 bytes
     * and resize the buffer each time when needed.
     */
    do
    {
        lpBuffer = GlobalLock(hBuffer);
        if (!lpBuffer)
            goto Failure;

        dwBytesRead = 0;
        bStatus = ReadFile(hInput, lpBuffer + dwSize, 4096, &dwBytesRead, NULL);
        Error = bStatus ? ERROR_SUCCESS : GetLastError();
        GlobalUnlock(hBuffer);
        if (!bStatus && Error != ERROR_BROKEN_PIPE && Error != ERROR_HANDLE_EOF)
            goto Failure;
        if (!bStatus || !dwBytesRead)
        {
            Error = ERROR_SUCCESS;
            break;
        }
        dwSize += dwBytesRead;
        if (dwSize > INT_MAX - 4096 - sizeof(WCHAR))
        {
            Error = ERROR_BUFFER_OVERFLOW;
            goto Failure;
        }

        hTemp = GlobalReAlloc(hBuffer, dwSize + 4096 + sizeof(WCHAR), GMEM_ZEROINIT);
        if (!hTemp)
            goto Failure;

        hBuffer = hTemp;
    }
    while (bStatus && dwBytesRead > 0);

    /*
     * Resize the buffer to the total size of data read.
     * Note that, if the call fails, we still have the old buffer valid.
     * The old buffer would be larger than the actual size of data it contains,
     * but this is not a problem for us.
     */
    hTemp = GlobalReAlloc(hBuffer, dwSize + sizeof(WCHAR), GMEM_ZEROINIT);
    if (hTemp)
        hBuffer = hTemp;

    /* Attempt to open the clipboard */
    Owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
                            HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    if (!Owner || !OpenClipboard(Owner))
        goto Failure;

    /* Empty it, copy our data, then close it */

    if (!EmptyClipboard() ||
        !SetClipboardData(IsDataUnicode(hBuffer, dwSize) ? CF_UNICODETEXT : CF_OEMTEXT, hBuffer))
    {
        Error = GetLastError();
        CloseClipboard();
        goto Failure;
    }

    CloseClipboard();
    DestroyWindow(Owner);
    return 0;

Failure:
    if (!Error) Error = GetLastError();
    if (Owner) DestroyWindow(Owner);
    if (hBuffer) GlobalFree(hBuffer);
    PrintError(Error);
    return -1;
}
