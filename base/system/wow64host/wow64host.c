/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Native controlled PE32 application startup
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#define WIN32_NO_STATUS
#include <windows.h>
#include <wchar.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <reactos/rc95wow64.h>

NTSTATUS NTAPI Rc95Wow64RunPe32Ex(HANDLE, ULONG, const UNICODE_STRING *, RC95_WOW64_RUN_RESULT *);

static HMODULE LoadNativeGui(PCWSTR Name)
{
    WCHAR Path[MAX_PATH];
    UINT Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path) || wcslen(Name) + 2 > ARRAYSIZE(Path) - Length)
        return NULL;
    Path[Length++] = L'\\';
    wcscpy(Path + Length, Name);
    return LoadLibraryW(Path);
}

/* The process creator duplicates the already policy-checked file into this
 * suspended native process and patches a fixed-width handle field before
 * allowing it to run. No guest path is looked up again. Explicit invocation
 * with --file also allows running an RC95 controlled PE32 program by path. */
int wmain(int argc, WCHAR **argv)
{
    HANDLE File = INVALID_HANDLE_VALUE;
    RC95_WOW64_RUN_RESULT Result;
    UNICODE_STRING Command;
    PCWSTR Raw = GetCommandLineW(), Guest = NULL;
    ULONG_PTR Value = 0;
    unsigned i;
    NTSTATUS Status;
    HMODULE User, Gdi;

    if (argc >= 3 && !wcscmp(argv[1], L"--handle"))
    {
        if (wcslen(argv[2]) != 16) return ERROR_INVALID_PARAMETER;
        for (i = 0; i < 16; ++i)
        {
            WCHAR c = argv[2][i];
            unsigned Digit;
            if (c >= L'0' && c <= L'9') Digit = c - L'0';
            else if (c >= L'a' && c <= L'f') Digit = c - L'a' + 10;
            else return ERROR_INVALID_PARAMETER;
            Value = (Value << 4) | Digit;
        }
        if (!Value || Value == (ULONG_PTR)INVALID_HANDLE_VALUE) return ERROR_INVALID_HANDLE;
        File = (HANDLE)Value;
        /* The creator always quotes the native executable path. Preserve
         * the original guest command line verbatim, including its quotes. */
        if (*Raw++ != L'"') return ERROR_INVALID_PARAMETER;
        while (*Raw && *Raw != L'"') ++Raw;
        if (*Raw++ != L'"' || wcsncmp(Raw, L" --handle ", 10)) return ERROR_INVALID_PARAMETER;
        Raw += 10 + 16;
        if (*Raw++ != L' ') return ERROR_INVALID_PARAMETER;
        Guest = Raw;
    }
    else if (argc == 3 && !wcscmp(argv[1], L"--file"))
    {
        File = CreateFileW(argv[2], GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        Guest = argv[2];
    }
    else return ERROR_INVALID_PARAMETER;

    if (File == INVALID_HANDLE_VALUE) return GetLastError();
    if (wcslen(Guest) > 32766) { CloseHandle(File); return ERROR_FILENAME_EXCED_RANGE; }
    RtlInitUnicodeString(&Command, Guest);
    ZeroMemory(&Result, sizeof(Result));
    User = LoadNativeGui(L"user32.dll");
    Gdi = LoadNativeGui(L"gdi32.dll");
    Status = Rc95Wow64RunPe32Ex(File, 0, &Command, &Result);
    if (Gdi) FreeLibrary(Gdi);
    if (User) FreeLibrary(User);
    CloseHandle(File);
    return NT_SUCCESS(Status) ? (int)Result.Value : (int)Status;
}
