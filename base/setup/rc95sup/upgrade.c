/*
 * PROJECT:     CATV 95 1st Stage GUI Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Supporting RC95-OS to RC95-OS upgrades
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95sup_header.h"
#include "rc95sup_upgrade.h"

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

    /* The selected installation media supplies the loose kernel last. */
    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\\\?\\GLOBALROOT%.*s\\ntoskrnl.exe",
                                (int)(Data->USetupData.SourcePath.Length / sizeof(WCHAR)),
                                Data->USetupData.SourcePath.Buffer)))
        return ERROR_INSUFFICIENT_BUFFER;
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

    Context->Installation = Installation;
    Context->Partition = Partition;
    Context->Phase = Rc95UpgradeValidated;
    return ERROR_SUCCESS;
}

DWORD
Rc95UpgradeMarkFilesDeployed(PSETUPDATA Data, RC95_UPGRADE_CONTEXT *Context)
{
    if (Context->Phase != Rc95UpgradeValidated ||
        Data->CurrentInstallation != Context->Installation ||
        InstallPartition != Context->Partition)
        return ERROR_INVALID_DATA;
    Context->Phase = Rc95UpgradeFilesDeployed;
    return ERROR_SUCCESS;
}

ERROR_NUMBER
Rc95UpgradeMigrateRegistry(PSETUPDATA Data, RC95_UPGRADE_CONTEXT *Context,
                           WCHAR DriveLetter, PREGISTRY_STATUS_ROUTINE StatusRoutine)
{
    ERROR_NUMBER Error;
    if (Context->Phase != Rc95UpgradeFilesDeployed)
        return ERROR_INITIALIZE_REGISTRY;
    Error = UpdateRegistry(&Data->USetupData, TRUE, Data->PartitionList,
                           DriveLetter, Data->SelectedLanguageId, StatusRoutine, NULL);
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
