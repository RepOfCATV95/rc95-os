/*
 * PROJECT:    RC95-OS WIM filesystem tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Read-only volume, directory and sharing smoke test
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

/* Fixture: a mounted WIM with \probe\Alpha.txt, \probe\beta.TXT,
 * \probe\ignore.bin and \probe\Subdir. Pass the root, e.g. X:\ . */
int wmain(int argc, wchar_t **argv)
{
    WCHAR Pattern[MAX_PATH], FilePath[MAX_PATH], FsName[32], Label[32];
    WIN32_FIND_DATAW Data;
    ULARGE_INTEGER Available, Total, Free;
    DWORD Serial, Maximum, Flags, Error;
    HANDLE Find, First, Second;
    unsigned Matches = 0;
    int Alpha = 0, Beta = 0;
    BY_HANDLE_FILE_INFORMATION Info1, Info2;
    if (argc != 2 || wcslen(argv[1]) + 32 >= MAX_PATH) {
        fwprintf(stderr, L"usage: fsquery X:\\\n");
        return 2;
    }
    if (!GetVolumeInformationW(argv[1], Label, ARRAYSIZE(Label), &Serial,
                               &Maximum, &Flags, FsName, ARRAYSIZE(FsName)) ||
        wcscmp(FsName, L"WIMFS") || !(Flags & FILE_READ_ONLY_VOLUME) ||
        !GetDiskFreeSpaceExW(argv[1], &Available, &Total, &Free) ||
        !Total.QuadPart || Available.QuadPart || Free.QuadPart) {
        fprintf(stderr, "volume metadata failure: %lu\n", GetLastError());
        return 1;
    }
    wcscpy(Pattern, argv[1]); wcscat(Pattern, L"probe\\*.txt");
    Find = FindFirstFileW(Pattern, &Data);
    if (Find == INVALID_HANDLE_VALUE) return 1;
    do {
        ++Matches;
        if (!_wcsicmp(Data.cFileName, L"Alpha.txt")) Alpha = 1;
        else if (!_wcsicmp(Data.cFileName, L"beta.TXT")) Beta = 1;
    } while (FindNextFileW(Find, &Data));
    Error = GetLastError();
    FindClose(Find);
    if (Error != ERROR_NO_MORE_FILES || Matches != 2 || !Alpha || !Beta) {
        fprintf(stderr, "wildcard enumeration failure\n");
        return 1;
    }
    wcscpy(FilePath, argv[1]); wcscat(FilePath, L"probe\\Alpha.txt");
    First = CreateFileW(FilePath, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (First == INVALID_HANDLE_VALUE) return 1;
    if (!GetFileInformationByHandle(First, &Info1)) { CloseHandle(First); return 1; }
    Second = CreateFileW(FilePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    Error = GetLastError();
    CloseHandle(First);
    if (Second != INVALID_HANDLE_VALUE) { CloseHandle(Second); return 1; }
    if (Error != ERROR_SHARING_VIOLATION) return 1;
    Second = CreateFileW(FilePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (Second == INVALID_HANDLE_VALUE) return 1;
    if (!GetFileInformationByHandle(Second, &Info2) ||
        Info1.nFileIndexHigh != Info2.nFileIndexHigh ||
        Info1.nFileIndexLow != Info2.nFileIndexLow) { CloseHandle(Second); return 1; }
    CloseHandle(Second);
    puts("WIMFS volume, wildcard enumeration and sharing smoke test passed");
    return 0;
}
