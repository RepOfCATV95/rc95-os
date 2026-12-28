/*
 * PROJECT: CATV 95 Setup
 * LICENSE: GPL-2.0-or-later
 * PURPOSE: Stable setup hardware selection and architecture-specific HAL pairing
 */
#pragma once

/* Fixed-size versioned record: IDs, not translated descriptions or live hardware.
 * Older installs lack it; recover the actual HAL/kernel variant from their
 * version resources. Never choose a new HAL just because PE is booted with one. */
typedef struct _RC95_HARDWARE_SELECTION
{
    DWORD Magic;
    DWORD Version;
    DWORD Machine;
    WCHAR Computer[32];
    WCHAR Keyboard[64];
} RC95_HARDWARE_SELECTION;

#define RC95_HARDWARE_MAGIC 0x48353952UL /* R95H */

typedef struct _RC95_HAL_CHOICE
{
    PCWSTR Id, HalFile, OriginalHal, KernelFile;
    USHORT Machine;
} RC95_HAL_CHOICE;

static const RC95_HAL_CHOICE HalChoices[] =
{
    {L"pci_up",   L"hal.dll",      L"halpic.dll",   L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"pci_mp",   L"halmp.dll",    L"halx86mp.dll", L"ntkrnlmp.exe", IMAGE_FILE_MACHINE_I386},
    {L"acpi_up",  L"halacpi.dll",  L"halacpi.dll",  L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"acpi_mp",  L"halmacpi.dll", L"halmacpi.dll", L"ntkrnlmp.exe", IMAGE_FILE_MACHINE_I386},
    {L"apic_up",  L"halapic.dll",  L"halapic.dll",  L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"aacpi_up", L"halaacpi.dll", L"halaacpi.dll", L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"xbox",     L"halxbox.dll",  L"halxbox.dll",  L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"pc98_up",  L"halpc98.dll",  L"halpc98.dll",  L"ntoskrnl.exe", IMAGE_FILE_MACHINE_I386},
    {L"x64_up",   L"hal.dll",      NULL,           L"ntoskrnl.exe", IMAGE_FILE_MACHINE_AMD64},
    {L"x64_mp",   L"halmp.dll",    NULL,           L"ntkrnlmp.exe", IMAGE_FILE_MACHINE_AMD64}
};

static const RC95_HAL_CHOICE *
FindHalChoice(PCWSTR Id, USHORT Machine)
{
    UINT Index;
    for (Index = 0; Index < ARRAYSIZE(HalChoices); ++Index)
        if (HalChoices[Index].Machine == Machine &&
            !_wcsicmp(HalChoices[Index].Id, Id))
            return &HalChoices[Index];
    return NULL;
}

static BOOL
ValidHardwareRecord(const RC95_HARDWARE_SELECTION *Record, USHORT Machine)
{
    return Record->Magic == RC95_HARDWARE_MAGIC && Record->Version == 1 &&
           Record->Machine == Machine && Record->Computer[0] &&
           Record->Computer[ARRAYSIZE(Record->Computer) - 1] == UNICODE_NULL &&
           Record->Keyboard[0] &&
           Record->Keyboard[ARRAYSIZE(Record->Keyboard) - 1] == UNICODE_NULL &&
           FindHalChoice(Record->Computer, Machine) != NULL;
}

