/*
 * PROJECT:     CATV 95 1st Stage GUI Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Supporting RC95-OS to RC95-OS upgrades
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95sup_header.h"
#include "rc95sup_upgrade.h"
#include "upgrade_hardware.h"

#define NDEBUG
#include <debug.h>

#include <winver.h>
#include <string.h>

/* Match the product identity emitted by common.ver and version.rc.
 * Do not treat the inherited NT version or ReactOS vendor as product identity. */
static BOOL
IsRc95VersionResource(PVOID Buffer)
{
    static const PCWSTR Tables[] =
    {
        L"000004B0", L"000004E4", L"040904B0"
    };
    WCHAR Query[96];
    PWSTR Company, Product;
    UINT CompanyLength, ProductLength, Index;

    for (Index = 0; Index < ARRAYSIZE(Tables); ++Index)
    {
        if (FAILED(StringCchPrintfW(Query, ARRAYSIZE(Query),
                                    L"\\StringFileInfo\\%s\\CompanyName", Tables[Index])) ||
            !VerQueryValueW(Buffer, Query, (LPVOID *)&Company, &CompanyLength) ||
            CompanyLength != ARRAYSIZE(L"Republic of CATV 95") ||
            memcmp(Company, L"Republic of CATV 95", sizeof(L"Republic of CATV 95")) != 0)
            continue;
        if (FAILED(StringCchPrintfW(Query, ARRAYSIZE(Query),
                                    L"\\StringFileInfo\\%s\\ProductName", Tables[Index])) ||
            !VerQueryValueW(Buffer, Query, (LPVOID *)&Product, &ProductLength) ||
            ProductLength != ARRAYSIZE(L"CATV 95 Operating System"))
            continue;
        if (memcmp(Product, L"CATV 95 Operating System",
                   sizeof(L"CATV 95 Operating System")) == 0)
            return TRUE;
    }
    return FALSE;
}

/* Read the actual PE machine, rather than trusting the wizard or filename. */
static DWORD
CheckKernelMachine(PCWSTR Path, USHORT ExpectedMachine)
{
    HANDLE File;
    IMAGE_DOS_HEADER Dos;
    IMAGE_FILE_HEADER Header;
    DWORD Signature, Count, Error = ERROR_BAD_EXE_FORMAT;
    LARGE_INTEGER Offset, Size;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (GetFileSizeEx(File, &Size) &&
        ReadFile(File, &Dos, sizeof(Dos), &Count, NULL) &&
        Count == sizeof(Dos) && Dos.e_magic == IMAGE_DOS_SIGNATURE &&
        Dos.e_lfanew >= (LONG)sizeof(Dos) &&
        (LONGLONG)Dos.e_lfanew + sizeof(Signature) + sizeof(Header) <= Size.QuadPart)
    {
        Offset.QuadPart = Dos.e_lfanew;
        if (SetFilePointerEx(File, Offset, NULL, FILE_BEGIN) &&
            ReadFile(File, &Signature, sizeof(Signature), &Count, NULL) &&
            Count == sizeof(Signature) && Signature == IMAGE_NT_SIGNATURE &&
            ReadFile(File, &Header, sizeof(Header), &Count, NULL) &&
            Count == sizeof(Header))
            Error = Header.Machine == ExpectedMachine ?
                    ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
    }
    CloseHandle(File);
    return Error;
}

/* Read fixed file version information without executing the target image. */
static DWORD
ReadKernelVersion(PCWSTR Path, DWORD *VersionMS, DWORD *VersionLS)
{
    DWORD Size, Ignored, Error = ERROR_BAD_FORMAT;
    PVOID Buffer;
    VS_FIXEDFILEINFO *Info;
    UINT Length;

    Size = GetFileVersionInfoSizeW(Path, &Ignored);
    if (!Size)
    {
        Error = GetLastError();
        if (Error == ERROR_RESOURCE_DATA_NOT_FOUND ||
            Error == ERROR_RESOURCE_TYPE_NOT_FOUND ||
            Error == ERROR_RESOURCE_NAME_NOT_FOUND ||
            Error == ERROR_RESOURCE_LANG_NOT_FOUND || !Error)
            return ERROR_BAD_FORMAT;
        return Error;
    }
    Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Buffer)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (GetFileVersionInfoW(Path, 0, Size, Buffer) &&
        VerQueryValueW(Buffer, L"\\", (LPVOID *)&Info, &Length) &&
        Length >= sizeof(*Info) && Info->dwSignature == VS_FFI_SIGNATURE)
    {
        if (IsRc95VersionResource(Buffer))
        {
            *VersionMS = Info->dwProductVersionMS;
            *VersionLS = Info->dwProductVersionLS;
            Error = ERROR_SUCCESS;
        }
        else
            Error = ERROR_NOT_SUPPORTED;
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Error;
}

static DWORD
CheckRegularFile(PCWSTR Path)
{
    DWORD Attributes = GetFileAttributesW(Path);
    if (Attributes == INVALID_FILE_ATTRIBUTES)
        return GetLastError();
    if (Attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        return ERROR_BAD_FORMAT;
    return ERROR_SUCCESS;
}

static PGENERIC_LIST_ENTRY
FindHardwareEntry(PGENERIC_LIST List, PCWSTR Id)
{
    PGENERIC_LIST_ENTRY Entry;
    if (!List || !Id || !*Id) return NULL;
    for (Entry = GetFirstListEntry(List); Entry; Entry = GetNextListEntry(Entry))
    {
        PGENENTRY Setting = GetListEntryData(Entry);
        if (Setting && Setting->Id && !_wcsicmp(Setting->Id, Id))
            return Entry;
    }
    return NULL;
}

static DWORD
HardwarePath(PCUNICODE_STRING Root, PCWSTR Relative, PWSTR Path, SIZE_T Length)
{
    if (!Root || !Root->Buffer || !Root->Length)
        return ERROR_INVALID_PARAMETER;
    return SUCCEEDED(StringCchPrintfW(Path, Length, L"\\\\?\\GLOBALROOT%.*s\\%s",
                (int)(Root->Length / sizeof(WCHAR)), Root->Buffer, Relative))
           ? ERROR_SUCCESS : ERROR_INSUFFICIENT_BUFFER;
}

static DWORD
ReadOriginalFilename(PCWSTR Path, PWSTR Filename, SIZE_T Capacity)
{
    static const PCWSTR Tables[] = {L"000004B0", L"000004E4", L"040904B0", L"040904E4"};
    DWORD Size, Ignored, Error = ERROR_BAD_FORMAT;
    PVOID Buffer;
    PWSTR Original;
    UINT Index, Length;
    WCHAR Query[96];

    Size = GetFileVersionInfoSizeW(Path, &Ignored);
    if (!Size) return ERROR_BAD_FORMAT;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Buffer) return ERROR_NOT_ENOUGH_MEMORY;
    if (GetFileVersionInfoW(Path, 0, Size, Buffer))
    {
        for (Index = 0; Index < ARRAYSIZE(Tables); ++Index)
        {
            if (SUCCEEDED(StringCchPrintfW(Query, ARRAYSIZE(Query),
                                           L"\\StringFileInfo\\%s\\OriginalFilename", Tables[Index])) &&
                VerQueryValueW(Buffer, Query, (LPVOID *)&Original, &Length) &&
                Length > 1 && Length <= Capacity && Original[Length - 1] == UNICODE_NULL &&
                SUCCEEDED(StringCchCopyW(Filename, Capacity, Original)))
            {
                Error = ERROR_SUCCESS;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Error;
}

static DWORD
DetectInstalledHal(PNTOS_INSTALLATION Installation, const RC95_HAL_CHOICE **Choice)
{
    WCHAR Path[1100], Original[64];
    DWORD Error;
    UINT Index;
    BOOLEAN Amd64 = Installation->Machine == IMAGE_FILE_MACHINE_AMD64;

    *Choice = NULL;
    Error = HardwarePath(&Installation->SystemNtPath, L"system32\\hal.dll", Path, ARRAYSIZE(Path));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Path);
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckKernelMachine(Path, Installation->Machine);
    if (Error != ERROR_SUCCESS) return Error;

    /* AMD64's older HAL images have no resource. The paired kernel's
     * OriginalFilename distinguishes the supported x64 UP and MP builds. */
    if (Amd64)
    {
        Error = HardwarePath(&Installation->SystemNtPath, L"system32\\ntoskrnl.exe", Path, ARRAYSIZE(Path));
        if (Error != ERROR_SUCCESS) return Error;
        Error = CheckRegularFile(Path);
        if (Error != ERROR_SUCCESS) return Error;
    }
    Error = ReadOriginalFilename(Path, Original, ARRAYSIZE(Original));
    if (Error != ERROR_SUCCESS) return Error;
    for (Index = 0; Index < ARRAYSIZE(HalChoices); ++Index)
    {
        const RC95_HAL_CHOICE *Candidate = &HalChoices[Index];
        if (Candidate->Machine == Installation->Machine &&
            !_wcsicmp(Original, Amd64 ? Candidate->KernelFile : Candidate->OriginalHal))
        {
            *Choice = Candidate;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_NOT_SUPPORTED;
}

DWORD
Rc95QueryUpgradeHardware(PSETUPDATA Data,
                         PGENERIC_LIST_ENTRY *Computer,
                         PGENERIC_LIST_ENTRY *Keyboard)
{
    PNTOS_INSTALLATION Installation = Data->CurrentInstallation;
    const RC95_HAL_CHOICE *Choice;
    RC95_HARDWARE_SELECTION Record;
    WCHAR Path[1100];
    HANDLE File;
    LARGE_INTEGER Size;
    DWORD Error, Count;

    *Computer = *Keyboard = NULL;
    if (!Installation) return ERROR_INVALID_PARAMETER;
    Error = HardwarePath(&Installation->SystemNtPath, RC95_HARDWARE_RECORD, Path, ARRAYSIZE(Path));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Path);
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        Error = DetectInstalledHal(Installation, &Choice);
        if (Error != ERROR_SUCCESS) return Error;
        *Computer = FindHardwareEntry(Data->USetupData.ComputerList, Choice->Id);
        /* Old Setup exposed only the default physical keyboard. Its actual
         * keyboard layouts and device settings are kept in the old hives. */
        *Keyboard = FindHardwareEntry(Data->USetupData.KeyboardList, L"Default");
    }
    else
    {
        if (Error != ERROR_SUCCESS) return Error;
        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (File == INVALID_HANDLE_VALUE) return GetLastError();
        Error = ERROR_BAD_FORMAT;
        if (GetFileSizeEx(File, &Size) && Size.QuadPart == sizeof(Record) &&
            ReadFile(File, &Record, sizeof(Record), &Count, NULL) && Count == sizeof(Record) &&
            ValidHardwareRecord(&Record, Installation->Machine))
        {
            *Computer = FindHardwareEntry(Data->USetupData.ComputerList, Record.Computer);
            *Keyboard = FindHardwareEntry(Data->USetupData.KeyboardList, Record.Keyboard);
            Error = ERROR_SUCCESS;
        }
        CloseHandle(File);
        if (Error != ERROR_SUCCESS) return Error;
    }
    return (*Computer && *Keyboard) ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
}

DWORD
Rc95SaveHardwareSelection(PSETUPDATA Data)
{
    PGENERIC_LIST_ENTRY Computer, Keyboard;
    RC95_HARDWARE_SELECTION Record = {0};
    WCHAR Path[1100];
    HANDLE File;
    DWORD Error, Count;

#if defined(_M_IX86) || defined(__i386__)
    Record.Machine = IMAGE_FILE_MACHINE_I386;
#elif defined(_M_AMD64) || defined(__x86_64__)
    Record.Machine = IMAGE_FILE_MACHINE_AMD64;
#else
    return ERROR_NOT_SUPPORTED;
#endif
    if (!Data->USetupData.ComputerList || !Data->USetupData.KeyboardList)
        return ERROR_INVALID_DATA;
    Computer = GetCurrentListEntry(Data->USetupData.ComputerList);
    Keyboard = GetCurrentListEntry(Data->USetupData.KeyboardList);
    if (!Computer || !Keyboard) return ERROR_INVALID_DATA;
    if (FAILED(StringCchCopyW(Record.Computer, ARRAYSIZE(Record.Computer),
                              ((PGENENTRY)GetListEntryData(Computer))->Id)) ||
        FAILED(StringCchCopyW(Record.Keyboard, ARRAYSIZE(Record.Keyboard),
                              ((PGENENTRY)GetListEntryData(Keyboard))->Id)) ||
        !FindHalChoice(Record.Computer, (USHORT)Record.Machine))
        return ERROR_INVALID_DATA;
    Record.Magic = RC95_HARDWARE_MAGIC;
    Record.Version = 1;
    Error = HardwarePath(&Data->USetupData.DestinationPath, RC95_HARDWARE_RECORD, Path, ARRAYSIZE(Path));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Path);
    if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
        return Error;
    /* The caller has already snapshotted this path in the deployment undo. */
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, NULL);
    if (File == INVALID_HANDLE_VALUE) return GetLastError();
    Error = ERROR_SUCCESS;
    if (!WriteFile(File, &Record, sizeof(Record), &Count, NULL))
        Error = GetLastError();
    else if (Count != sizeof(Record))
        Error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(File))
        Error = GetLastError();
    CloseHandle(File);
    return Error;
}

DWORD
Rc95UpgradePrepare(PSETUPDATA Data, PPARTENTRY Partition,
                   RC95_UPGRADE_CONTEXT *Context)
{
    PNTOS_INSTALLATION Installation = Data->CurrentInstallation;
    WCHAR Root[1024], Path[1100];
    DWORD Error;
    static const PCWSTR RequiredHives[] =
    {
        L"SYSTEM", L"SOFTWARE", L"SAM", L"SECURITY", L"DEFAULT"
    };
    UINT Index;
    const RC95_HAL_CHOICE *Choice;

    ZeroMemory(Context, sizeof(*Context));
    Context->Phase = Rc95UpgradeFailed;
    if (!Data->RepairUpdateFlag || !Installation || !Partition ||
        !Installation->Volume || Installation->Volume->PartEntry != Partition ||
        !Installation->SystemNtPath.Buffer || !Installation->PathComponent ||
        !*Installation->PathComponent)
        return ERROR_INVALID_PARAMETER;

    /* Product identity is checked on both kernels below. */
#if defined(_M_IX86) || defined(__i386__)
    if (Installation->Machine != IMAGE_FILE_MACHINE_I386)
        return ERROR_NOT_SUPPORTED;
#elif defined(_M_AMD64) || defined(__x86_64__)
    if (Installation->Machine != IMAGE_FILE_MACHINE_AMD64)
        return ERROR_NOT_SUPPORTED;
#else
    return ERROR_NOT_SUPPORTED;
#endif

    if (FAILED(StringCchPrintfW(Root, ARRAYSIZE(Root),
                                L"\\\\?\\GLOBALROOT%.*s",
                                (int)(Installation->SystemNtPath.Length / sizeof(WCHAR)),
                                Installation->SystemNtPath.Buffer)) ||
        FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\system32\\ntoskrnl.exe", Root)))
        return ERROR_INSUFFICIENT_BUFFER;
    Error = CheckRegularFile(Path);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = CheckKernelMachine(Path, Installation->Machine);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = ReadKernelVersion(Path, &Context->OldVersionMS, &Context->OldVersionLS);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = Rc95QueryUpgradeHardware(Data, &Context->Computer, &Context->Keyboard);
    if (Error != ERROR_SUCCESS) return Error;
    Choice = FindHalChoice(((PGENENTRY)GetListEntryData(Context->Computer))->Id,
                          Installation->Machine);
    if (!Choice) return ERROR_NOT_SUPPORTED;

    /* The selected HAL and paired kernel are the loose overrides for WIM. */
    Error = HardwarePath(&Data->USetupData.SourcePath, Choice->HalFile, Path, ARRAYSIZE(Path));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Path);
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckKernelMachine(Path, Installation->Machine);
    if (Error != ERROR_SUCCESS) return Error;

    /* Validate the actual selected kernel, not always the UP image. */
    Error = HardwarePath(&Data->USetupData.SourcePath, Choice->KernelFile, Path, ARRAYSIZE(Path));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Path);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = CheckKernelMachine(Path, Installation->Machine);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = ReadKernelVersion(Path, &Context->NewVersionMS, &Context->NewVersionLS);
    if (Error != ERROR_SUCCESS)
        return Error;
    /* A different major product generation requires an explicit migration path. */
    if (HIWORD(Context->NewVersionMS) != HIWORD(Context->OldVersionMS))
        return ERROR_NOT_SUPPORTED;
    if (Context->NewVersionMS < Context->OldVersionMS ||
        (Context->NewVersionMS == Context->OldVersionMS &&
         Context->NewVersionLS <= Context->OldVersionLS))
        return ERROR_NOT_SUPPORTED;

    for (Index = 0; Index < ARRAYSIZE(RequiredHives); ++Index)
    {
        if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\system32\\config\\%s",
                                    Root, RequiredHives[Index])))
            return ERROR_INSUFFICIENT_BUFFER;
        Error = CheckRegularFile(Path);
        if (Error != ERROR_SUCCESS)
            return Error;
    }

    SetCurrentListEntry(Data->USetupData.ComputerList, Context->Computer);
    SetCurrentListEntry(Data->USetupData.KeyboardList, Context->Keyboard);
    Context->Installation = Installation;
    Context->Partition = Partition;
    Context->Phase = Rc95UpgradeValidated;
    return ERROR_SUCCESS;
}

/* Verify the loose HAL/kernel overrides really won over the generic WIM
 * payload. This avoids committing metadata for a different boot variant. */
static DWORD
VerifyDeployedHardwareFile(PSETUPDATA Data, PCWSTR SourceName, PCWSTR TargetName)
{
    WCHAR Source[1100], Target[1100];
    HANDLE From, To;
    BYTE SourceBytes[8192], TargetBytes[8192];
    DWORD Error, FromCount, ToCount;

    Error = HardwarePath(&Data->USetupData.SourcePath, SourceName, Source, ARRAYSIZE(Source));
    if (Error != ERROR_SUCCESS) return Error;
    Error = HardwarePath(&Data->USetupData.DestinationPath, TargetName, Target, ARRAYSIZE(Target));
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Source);
    if (Error != ERROR_SUCCESS) return Error;
    Error = CheckRegularFile(Target);
    if (Error != ERROR_SUCCESS) return Error;

    From = CreateFileW(Source, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (From == INVALID_HANDLE_VALUE) return GetLastError();
    To = CreateFileW(Target, GENERIC_READ, FILE_SHARE_READ, NULL,
                     OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (To == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        CloseHandle(From);
        return Error;
    }
    Error = ERROR_SUCCESS;
    for (;;)
    {
        if (!ReadFile(From, SourceBytes, sizeof(SourceBytes), &FromCount, NULL) ||
            !ReadFile(To, TargetBytes, sizeof(TargetBytes), &ToCount, NULL))
        {
            Error = GetLastError();
            break;
        }
        if (FromCount != ToCount || memcmp(SourceBytes, TargetBytes, FromCount))
        {
            Error = ERROR_BAD_FORMAT;
            break;
        }
        if (!FromCount) break;
    }
    CloseHandle(To);
    CloseHandle(From);
    return Error;
}

DWORD
Rc95UpgradeMarkFilesDeployed(PSETUPDATA Data, RC95_UPGRADE_CONTEXT *Context)
{
    const RC95_HAL_CHOICE *Choice;
    DWORD Error;

    if (Context->Phase != Rc95UpgradeValidated ||
        Data->CurrentInstallation != Context->Installation ||
        InstallPartition != Context->Partition ||
        GetCurrentListEntry(Data->USetupData.ComputerList) != Context->Computer ||
        GetCurrentListEntry(Data->USetupData.KeyboardList) != Context->Keyboard)
        return ERROR_INVALID_DATA;
    Choice = FindHalChoice(((PGENENTRY)GetListEntryData(Context->Computer))->Id,
                          Context->Installation->Machine);
    if (!Choice) return ERROR_NOT_SUPPORTED;
    Error = VerifyDeployedHardwareFile(Data, Choice->HalFile, L"system32\\hal.dll");
    if (Error != ERROR_SUCCESS) return Error;
    Error = VerifyDeployedHardwareFile(Data, Choice->KernelFile, L"system32\\ntoskrnl.exe");
    if (Error != ERROR_SUCCESS) return Error;
    Context->Phase = Rc95UpgradeFilesDeployed;
    return ERROR_SUCCESS;
}

ERROR_NUMBER
Rc95UpgradeMigrateRegistry(PSETUPDATA Data, RC95_UPGRADE_CONTEXT *Context,
                           WCHAR DriveLetter, PREGISTRY_STATUS_ROUTINE StatusRoutine, PNTSTATUS FailureStatus)
{
    ERROR_NUMBER Error;
    if (Context->Phase != Rc95UpgradeFilesDeployed)
    {
        *FailureStatus = STATUS_INVALID_PARAMETER;
        return ERROR_INITIALIZE_REGISTRY;
    }
    Error = UpdateRegistryEx(&Data->USetupData, TRUE, Data->PartitionList,
                             DriveLetter, Data->SelectedLanguageId, StatusRoutine, NULL,
                             FailureStatus);
    Context->Phase = (Error == NOT_AN_ERROR) ?
                     Rc95UpgradeRegistryMigrated : Rc95UpgradeFailed;
    return Error;
}

VOID
Rc95UpgradeFinish(RC95_UPGRADE_CONTEXT *Context, BOOL Success)
{
    Context->Phase = (Success && Context->Phase == Rc95UpgradeRegistryMigrated) ?
                     Rc95UpgradeComplete : Rc95UpgradeFailed;
}
