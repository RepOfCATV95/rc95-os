/*
 * PROJECT:     RC95-OS Btrfs Disk Utility
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Native Btrfs formatting command-line frontend
 *
 * All on-disk metadata creation, sector-size validation, volume locking,
 * dismounting and device probing are delegated to btrfslib.
 */

#include <stdio.h>
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <winioctl.h>
#undef WIN32_NO_STATUS
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <fslib/btrfslib.h>

#define BTRFS_LABEL_MAX_UTF8 255

static void
Usage(void)
{
    wprintf(L"RC95-OS mkbtrfs - Btrfs Disk Utility\n"
            L"Usage: mkbtrfs <volume> [--label <name>] [--quick] [--yes]\n"
            L"       mkbtrfs --help\n\n"
            L"  <volume>       Drive letter (e.g. X:), or a volume GUID path.\n"
            L"  --label NAME   Btrfs volume label (up to 255 UTF-8 bytes).\n"
            L"  --quick        Skip the full-volume TRIM request.\n"
            L"  --yes          Confirm destructive formatting without a prompt.\n\n"
            L"Formatting erases the existing filesystem. Disk changes cannot\n"
            L"automatically be rolled back. The system volume is protected.\n");
}

static BOOL
IsDriveLetter(const WCHAR *Path)
{
    return Path[0] && iswalpha(Path[0]) && Path[1] == L':' &&
           (Path[2] == 0 || (Path[2] == L'\\' && Path[3] == 0));
}

static BOOL
NormalizeVolumePath(const WCHAR *Input, WCHAR *Win32Path, WCHAR *NtPath)
{
    size_t Length = wcslen(Input);

    if (IsDriveLetter(Input))
    {
        WCHAR Letter = towupper(Input[0]);
        swprintf(Win32Path, MAX_PATH, L"\\\\.\\%c:", Letter);
        swprintf(NtPath, MAX_PATH, L"\\??\\%c:", Letter);
        return TRUE;
    }

    /* Only allow volume GUID devices, never a whole PhysicalDrive or file. */
    if (Length >= 12 && Length < MAX_PATH - 4 &&
        _wcsnicmp(Input, L"\\\\.\\Volume{", 11) == 0)
    {
        size_t i, End = Length;
        if (Input[End - 1] == L'\\')
            --End;

        if (End != 49 || Input[End - 1] != L'}')
            return FALSE;

        for (i = 11; i < End - 1; ++i)
        {
            WCHAR c = Input[i];
            if (i == 19 || i == 24 || i == 29 || i == 34)
            {
                if (c != L'-') return FALSE;
            }
            else if (!iswxdigit(c))
                return FALSE;
        }

        wcsncpy(Win32Path, Input, End);
        Win32Path[End] = 0;
        swprintf(NtPath, MAX_PATH, L"\\??\\%ls", Win32Path + 4);
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN NTAPI
FormatCallback(CALLBACKCOMMAND Command, ULONG SubAction, PVOID ActionInfo)
{
    UNREFERENCED_PARAMETER(SubAction);
    if (Command == PROGRESS && ActionInfo)
    {
        ULONG Percent = *(PULONG)ActionInfo;
        if (Percent <= 100)
            wprintf(L"\rFormatting: %lu%%", Percent);
    }
    else if (Command == OUTPUT && ActionInfo)
    {
        PTEXTOUTPUT Message = (PTEXTOUTPUT)ActionInfo;
        if (Message->Output)
            printf("\n%s\n", Message->Output);
    }
    else if (Command == DONE && ActionInfo)
    {
        if (*(PBOOLEAN)ActionInfo)
            wprintf(L"\rFormatting: 100%%\n");
    }
    return TRUE;
}

static BOOL
ValidLabel(const WCHAR *Label)
{
    size_t i, Length = wcslen(Label);
    int Bytes;
    if (Length > BTRFS_LABEL_MAX_UTF8)
        return FALSE;

    for (i = 0; i < Length; ++i)
    {
        if (Label[i] == L'/' || Label[i] == L'\\' || Label[i] < 0x20)
            return FALSE;
    }

    if (!Length)
        return TRUE;

    Bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Label,
                                (int)Length, NULL, 0, NULL, NULL);
    return Bytes > 0 && Bytes <= BTRFS_LABEL_MAX_UTF8;
}

static BOOL
ConfirmFormat(const WCHAR *Path)
{
    WCHAR Response[32];
    wprintf(L"WARNING: All existing data on %ls will be lost.\n"
            L"Type FORMAT to continue: ", Path);
    if (!fgetws(Response, ARRAYSIZE(Response), stdin))
        return FALSE;
    Response[wcscspn(Response, L"\r\n")] = 0;
    return wcscmp(Response, L"FORMAT") == 0;
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR Win32Path[MAX_PATH], NtPath[MAX_PATH];
    WCHAR SystemPath[MAX_PATH], SystemVolume[MAX_PATH];
    WCHAR SystemRoot[MAX_PATH], TargetRoot[MAX_PATH], TargetVolume[MAX_PATH];
    const WCHAR *Volume = NULL, *Label = L"";
    UNICODE_STRING NtVolume, NtLabel;
    BOOL Quick = FALSE, Yes = FALSE, Success;
    int i;

    if (argc == 2 &&
        (!wcscmp(argv[1], L"--help") || !wcscmp(argv[1], L"/?")))
    {
        Usage();
        return 0;
    }

    for (i = 1; i < argc; ++i)
    {
        if (!wcscmp(argv[i], L"--quick") || !wcscmp(argv[i], L"-q"))
            Quick = TRUE;
        else if (!wcscmp(argv[i], L"--yes") || !wcscmp(argv[i], L"-y"))
            Yes = TRUE;
        else if (!wcscmp(argv[i], L"--label") || !wcscmp(argv[i], L"-L"))
        {
            if (++i == argc) { Usage(); return 2; }
            Label = argv[i];
        }
        else if (argv[i][0] == L'-' || Volume)
        {
            Usage();
            return 2;
        }
        else
            Volume = argv[i];
    }

    if (!Volume || !NormalizeVolumePath(Volume, Win32Path, NtPath) ||
        !ValidLabel(Label))
    {
        fwprintf(stderr, L"mkbtrfs: invalid volume path or label.\n");
        Usage();
        return 2;
    }

    /* Compare canonical volume IDs to protect the running system volume. */
    if (!GetSystemDirectoryW(SystemPath, ARRAYSIZE(SystemPath)) ||
        !GetVolumePathNameW(SystemPath, SystemRoot, ARRAYSIZE(SystemRoot)) ||
        !GetVolumeNameForVolumeMountPointW(SystemRoot, SystemVolume, ARRAYSIZE(SystemVolume)))
    {
        fwprintf(stderr, L"mkbtrfs: cannot identify the system volume.\n");
        return 1;
    }

    if (IsDriveLetter(Volume))
    {
        swprintf(TargetRoot, ARRAYSIZE(TargetRoot), L"%c:\\",
                 towupper(Volume[0]));
        if (!GetVolumeNameForVolumeMountPointW(TargetRoot, TargetVolume,
                                               ARRAYSIZE(TargetVolume)))
        {
            fwprintf(stderr, L"mkbtrfs: volume not found.\n");
            return 1;
        }
    }
    else
        swprintf(TargetVolume, ARRAYSIZE(TargetVolume), L"%ls\\", Win32Path);

    if (_wcsicmp(TargetVolume, SystemVolume) == 0)
    {
        fwprintf(stderr, L"mkbtrfs: refusing to format the system volume.\n");
        return 1;
    }

    if (!Yes && !ConfirmFormat(Volume))
    {
        fwprintf(stderr, L"mkbtrfs: cancelled; no format was attempted.\n");
        return 1;
    }

    RtlInitUnicodeString(&NtVolume, NtPath);
    RtlInitUnicodeString(&NtLabel, Label);
    wprintf(L"Formatting %ls as Btrfs (%ls)...\n",
            Volume, Quick ? L"quick" : L"full");

    Success = BtrfsFormat(&NtVolume, FormatCallback, Quick, FALSE,
                          FixedMedia, &NtLabel, 0);
    if (!Success)
    {
        fwprintf(stderr, L"mkbtrfs: format failed; on-disk data may have changed.\n");
        return 1;
    }

    wprintf(L"mkbtrfs: format completed successfully.\n");
    return 0;
}
