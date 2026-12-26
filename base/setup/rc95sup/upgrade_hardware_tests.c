/*
 * PROJECT: CATV 95 Setup
 * LICENSE: GPL-2.0-or-later
 * PURPOSE: Host tests for upgrade hardware-selection policy
 *
 * Linux: cc -std=gnu11 -Wall -Wextra -Werror upgrade_hardware_tests.c -o hardware-tests
 * Run ./hardware-tests. No installed OS or setup media is modified.
 */
#include <assert.h>
#include <stdio.h>
#include <wchar.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <stdint.h>
typedef uint32_t DWORD;
typedef uint16_t USHORT;
typedef wchar_t WCHAR;
typedef const WCHAR *PCWSTR;
typedef unsigned UINT;
typedef int BOOL;
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define UNICODE_NULL 0
#define IMAGE_FILE_MACHINE_I386 0x014c
#define IMAGE_FILE_MACHINE_AMD64 0x8664
#define _wcsicmp wcscasecmp
#endif

#include "upgrade_hardware.h"

int main(void)
{
    RC95_HARDWARE_SELECTION Record = {0};
    UINT Index;
    Record.Magic = RC95_HARDWARE_MAGIC;
    Record.Version = 1;
    wcscpy(Record.Keyboard, L"Default");

    /* Every supported setup ID is accepted only on its own architecture. */
    for (Index = 0; Index < ARRAYSIZE(HalChoices); ++Index)
    {
        const RC95_HAL_CHOICE *Choice = &HalChoices[Index];
        wcscpy(Record.Computer, Choice->Id);
        Record.Machine = Choice->Machine;
        assert(ValidHardwareRecord(&Record, Choice->Machine));
        assert(FindHalChoice(Choice->Id, Choice->Machine) == Choice);
        assert(!ValidHardwareRecord(&Record, Choice->Machine == IMAGE_FILE_MACHINE_I386 ?
                                    IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386));
    }

    assert(!_wcsicmp(FindHalChoice(L"acpi_mp", IMAGE_FILE_MACHINE_I386)->HalFile, L"halmacpi.dll"));
    assert(!_wcsicmp(FindHalChoice(L"acpi_mp", IMAGE_FILE_MACHINE_I386)->KernelFile, L"ntkrnlmp.exe"));
    assert(!_wcsicmp(FindHalChoice(L"x64_up", IMAGE_FILE_MACHINE_AMD64)->KernelFile, L"ntoskrnl.exe"));
    assert(!_wcsicmp(FindHalChoice(L"x64_mp", IMAGE_FILE_MACHINE_AMD64)->KernelFile, L"ntkrnlmp.exe"));

    Record.Version = 2;
    assert(!ValidHardwareRecord(&Record, (USHORT)Record.Machine));
    Record.Version = 1;
    Record.Computer[ARRAYSIZE(Record.Computer) - 1] = L'X';
    assert(!ValidHardwareRecord(&Record, (USHORT)Record.Machine));
    Record.Computer[ARRAYSIZE(Record.Computer) - 1] = 0;
    Record.Keyboard[0] = 0;
    assert(!ValidHardwareRecord(&Record, (USHORT)Record.Machine));
    wcscpy(Record.Keyboard, L"Default");
    wcscpy(Record.Computer, L"unknown");
    assert(!ValidHardwareRecord(&Record, (USHORT)Record.Machine));
    puts("38 hardware selection and HAL pairing assertions passed");
    return 0;
}
