/*
 * PROJECT:    Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Access and update the mounted system BCD registry hive
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>
#include <strsafe.h>

#include "bcdedit.h"
#include "bcdlive.h"
#include "bcdlive_policy.h"
#include <reactos/rc95bcdcurrent.h>

static LONG
QueryRegistryString(HKEY Root, PCWSTR KeyName, PCWSTR ValueName,
                    PWSTR Buffer, DWORD Capacity)
{
    HKEY Key;
    DWORD Type, Size, Characters;
    LONG Error;

    if (Capacity < 2)
        return ERROR_INVALID_PARAMETER;
    Size = (Capacity - 1) * sizeof(WCHAR);
    Error = RegOpenKeyExW(Root, KeyName, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegQueryValueExW(Key, ValueName, NULL, &Type, (BYTE *)Buffer, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (Type != REG_SZ || Size < sizeof(WCHAR) ||
        Size >= Capacity * sizeof(WCHAR) || Size % sizeof(WCHAR))
        return ERROR_INVALID_DATA;
    Characters = Size / sizeof(WCHAR);
    Buffer[Characters] = UNICODE_NULL; /* REG_SZ need not have a terminator. */
    if (wcslen(Buffer) != Characters && wcslen(Buffer) != Characters - 1)
        return ERROR_INVALID_DATA;
    return ERROR_SUCCESS;
}

/* A normal key named BCD00000000 is not sufficient: require the kernel's
 * loaded-hive list to identify a file on the actual system partition. */
LONG
OpenLiveStore(HKEY *Root, PWSTR Path, DWORD PathCapacity)
{
    WCHAR Partition[MAX_PATH];
    LONG Error;

    *Root = NULL;
    Error = QueryRegistryString(HKEY_LOCAL_MACHINE,
                                L"SYSTEM\\CurrentControlSet\\Control\\hivelist",
                                L"\\REGISTRY\\MACHINE\\BCD00000000",
                                Path, PathCapacity);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = QueryRegistryString(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup",
                                L"SystemPartition", Partition, ARRAYSIZE(Partition));
    if (Error != ERROR_SUCCESS)
        return Error;
    if (!BcdIsCanonicalLivePath(Partition, Path))
        return ERROR_INVALID_DATA;
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"BCD00000000", 0, KEY_READ, Root);
}

/* Unlike {default}, this identity comes from the boot that is running.
 * The HARDWARE hive is rebuilt each boot, so a missing handoff never falls
 * back to stale persistent configuration. */
BOOL
ResolveCurrentBcdEntry(const RC95BCD_HIVE *Hive, char Name[39])
{
    WCHAR WideGuid[39 + 1];
    uint32_t Object;
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;

    if (QueryRegistryString(HKEY_LOCAL_MACHINE, RC95_BCD_CURRENT_REGISTRY_PATH,
                            RC95_BCD_CURRENT_REGISTRY_VALUE,
                            WideGuid, ARRAYSIZE(WideGuid)) != ERROR_SUCCESS ||
        wcslen(WideGuid) != RC95_BCD_CURRENT_GUID_CHARS ||
        !NormalizeObjectName(WideGuid, Name) ||
        !Rc95BcdCurrentGuid(Name, RC95_BCD_CURRENT_GUID_CHARS, NULL) ||
        Rc95BcdFindObject(Hive, Name, &Object) != Rc95LdrSuccess ||
        Rc95BcdFindElement(Hive, Object, RC95BCD_OSLOADER_SYSTEM_ROOT, &Value) != Rc95LdrSuccess ||
        Rc95BcdDecodeElement(RC95BCD_OSLOADER_SYSTEM_ROOT, &Value, &View) != Rc95LdrSuccess ||
        View.Kind != Rc95BcdElementString || !View.StringCharacters ||
        Rc95BcdFindElement(Hive, Object, RC95BCD_OSLOADER_OS_DEVICE, &Value) != Rc95LdrSuccess ||
        Rc95BcdDecodeElement(RC95BCD_OSLOADER_OS_DEVICE, &Value, &View) != Rc95LdrSuccess ||
        View.Kind != Rc95BcdElementDevice)
        return FALSE;
    return TRUE;
}

/* An explicit /store edit must never replace the registry manager's open
 * backing file, including when the caller names it through a different
 * drive letter or a hard link. A missing hive-list entry is normal in PE. */
LONG
VerifyDetachedStore(PCWSTR Path)
{
    WCHAR Mounted[MAX_PATH * 2], NativePath[MAX_PATH * 2 + 32];
    HANDLE Offline = INVALID_HANDLE_VALUE, Live = INVALID_HANDLE_VALUE;
    BY_HANDLE_FILE_INFORMATION A, B;
    LONG Error;

    Error = QueryRegistryString(HKEY_LOCAL_MACHINE,
                                L"SYSTEM\\CurrentControlSet\\Control\\hivelist",
                                L"\\REGISTRY\\MACHINE\\BCD00000000",
                                Mounted, ARRAYSIZE(Mounted));
    if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Error != ERROR_SUCCESS)
        return Error;
    if (FAILED(StringCchPrintfW(NativePath, ARRAYSIZE(NativePath),
                                L"\\\\?\\GLOBALROOT%s", Mounted)))
        return ERROR_INVALID_DATA;

    Offline = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Offline == INVALID_HANDLE_VALUE)
        return GetLastError();

    Live = CreateFileW(NativePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Live == INVALID_HANDLE_VALUE)
        Error = GetLastError();
    else if (!GetFileInformationByHandle(Offline, &A) || !GetFileInformationByHandle(Live, &B))
        Error = GetLastError();
    else if (A.dwVolumeSerialNumber == B.dwVolumeSerialNumber &&
             A.nFileIndexHigh == B.nFileIndexHigh && A.nFileIndexLow == B.nFileIndexLow)
        Error = ERROR_SHARING_VIOLATION;
    else
        Error = ERROR_SUCCESS;

    if (Live != INVALID_HANDLE_VALUE)
        CloseHandle(Live);
    CloseHandle(Offline);
    return Error;
}

/* RegSaveKey produces a consistent snapshot of the mounted hive. Use the
 * existing RC95LDR parser for enumeration, validation and alias resolution;
 * never read or replace the registry manager's open backing file. */
LONG
SnapshotLiveStore(HKEY Root, BYTE **Image, SIZE_T *Size)
{
    HANDLE Token = NULL;
    TOKEN_PRIVILEGES Privileges, Previous;
    DWORD PreviousSize = sizeof(Previous), Count;
    WCHAR Directory[MAX_PATH], Temp[MAX_PATH];
    BOOL Adjusted = FALSE, FileCreated = FALSE;
    LONG Error = ERROR_SUCCESS;

    *Image = NULL;
    *Size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return GetLastError();
    Privileges.PrivilegeCount = 1;
    if (!LookupPrivilegeValueW(NULL, SE_BACKUP_NAME, &Privileges.Privileges[0].Luid))
    {
        Error = GetLastError();
        goto Done;
    }
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(ERROR_SUCCESS);
    if (!AdjustTokenPrivileges(Token, FALSE, &Privileges, sizeof(Previous), &Previous, &PreviousSize))
    {
        Error = GetLastError();
        goto Done;
    }
    Adjusted = TRUE;
    Error = GetLastError();
    if (Error != ERROR_SUCCESS)
        goto Done;

    Count = GetTempPathW(ARRAYSIZE(Directory), Directory);
    if (!Count || Count >= ARRAYSIZE(Directory))
    {
        Error = Count ? ERROR_BUFFER_OVERFLOW : GetLastError();
        goto Done;
    }
    if (!GetTempFileNameW(Directory, L"BCD", 0, Temp))
    {
        Error = GetLastError();
        goto Done;
    }
    /* RegSaveKey requires a file that does not exist. It must create the
       snapshot itself; don't overwrite a file created by another process. */
    if (!DeleteFileW(Temp))
    {
        Error = GetLastError();
        goto Done;
    }
    Error = RegSaveKeyW(Root, Temp, NULL);
    if (Error != ERROR_SUCCESS)
        goto Done;
    FileCreated = TRUE;
    if (!ReadStore(Temp, Image, Size))
        Error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;

Done:
    if (FileCreated)
        DeleteFileW(Temp);
    if (Adjusted)
        AdjustTokenPrivileges(Token, FALSE, &Previous, 0, NULL, NULL);
    CloseHandle(Token);
    return Error;
}

static BOOL
ValueMatches(HKEY Key, const RC95BCD_VALUE *Value)
{
    DWORD Type, Size = 0;
    BYTE *Buffer;
    LONG Error;
    BOOL Match;

    Error = RegQueryValueExW(Key, L"Element", NULL, &Type, NULL, &Size);
    if (!Value)
        return Error == ERROR_FILE_NOT_FOUND;
    if (Error != ERROR_SUCCESS || Type != Value->Type || Size != Value->Length)
        return FALSE;
    Buffer = (BYTE *)malloc(Size ? Size : 1);
    if (!Buffer)
        return FALSE;
    Error = RegQueryValueExW(Key, L"Element", NULL, &Type, Buffer, &Size);
    Match = Error == ERROR_SUCCESS && Type == Value->Type && Size == Value->Length &&
            (!Size || !memcmp(Buffer, Value->Data, Size));
    free(Buffer);
    return Match;
}

static BOOL
ValidateLiveUpdate(HKEY Root, const char *Name, uint32_t Id,
                   const RC95BCD_VALUE *Expected)
{
    BYTE *Image = NULL;
    SIZE_T Size = 0;
    RC95BCD_HIVE Hive;
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;
    uint32_t Object;
    BOOL Valid;

    if (SnapshotLiveStore(Root, &Image, &Size) != ERROR_SUCCESS)
        return FALSE;
    Valid = Rc95BcdOpenHive(Image, Size, &Hive) == Rc95LdrSuccess &&
            Rc95BcdValidateHiveBins(Image, Size) == Rc95LdrSuccess &&
            Rc95BcdFindObject(&Hive, Name, &Object) == Rc95LdrSuccess &&
            Rc95BcdFindElement(&Hive, Object, Id, &Value) == Rc95LdrSuccess &&
            Value.Type == Expected->Type && Value.Length == Expected->Length &&
            !memcmp(Value.Data, Expected->Data, Value.Length) &&
            Rc95BcdDecodeElement(Id, &Value, &View) == Rc95LdrSuccess &&
            ValidateWindowsBoot(&Hive);
    free(Image);
    return Valid;
}

/* Caller holds the BCDEDIT system-store mutex and owns the snapshot.
 * Registry APIs create and flush the new element without breaking the
 * loaded hive's backing-file identity or bypassing the registry log. */
BOOL
SetLiveElement(HKEY Root, const RC95BCD_HIVE *Hive, const char *Name,
               uint32_t Id, const BYTE *Data, uint32_t Length)
{
    HKEY Elements = NULL, Element = NULL;
    WCHAR ElementsPath[80], ElementName[9], WideName[39];
    RC95BCD_VALUE Previous, NewValue, *OldValue = NULL, SystemRoot;
    RC95BCD_ELEMENT_VIEW View;
    RC95LDR_STATUS Status;
    uint32_t Object;
    DWORD Disposition = REG_OPENED_EXISTING_KEY, Index;
    LONG Error = ERROR_INVALID_DATA;
    BOOL Success = FALSE, Written = FALSE;

    if (Rc95BcdFindObject(Hive, Name, &Object) != Rc95LdrSuccess ||
        (Id == RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT ?
         strcmp(Name, RC95BCD_BOOTMGR_GUID) != 0 :
         (Id != 0x12000004u &&
         Rc95BcdFindElement(Hive, Object, RC95BCD_OSLOADER_SYSTEM_ROOT, &SystemRoot) != Rc95LdrSuccess)))
        goto Done;

    Status = Rc95BcdFindElement(Hive, Object, Id, &Previous);
    if (Status == Rc95LdrSuccess)
    {
        if (Previous.Type != REG_BINARY)
            goto Done;
        OldValue = &Previous;
    }
    else if (Status != Rc95LdrNotFound)
        goto Done;

    ZeroMemory(&NewValue, sizeof(NewValue));
    NewValue.Type = REG_BINARY;
    NewValue.Data = Data;
    NewValue.Length = Length;
    if (Rc95BcdDecodeElement(Id, &NewValue, &View) != Rc95LdrSuccess)
        goto Done;

    for (Index = 0; Index < ARRAYSIZE(WideName); ++Index)
        WideName[Index] = (WCHAR)(unsigned char)Name[Index];
    if (FAILED(StringCchPrintfW(ElementsPath, ARRAYSIZE(ElementsPath),
                                L"Objects\\%s\\Elements", WideName)) ||
        FAILED(StringCchPrintfW(ElementName, ARRAYSIZE(ElementName), L"%08lx", (unsigned long)Id)))
        goto Done;

    /* Never create an arbitrary object or Elements parent. */
    Error = RegOpenKeyExW(Root, ElementsPath, 0, KEY_ENUMERATE_SUB_KEYS |
                          KEY_QUERY_VALUE | KEY_CREATE_SUB_KEY, &Elements);
    if (Error != ERROR_SUCCESS)
        goto Done;

    Error = RegOpenKeyExW(Elements, ElementName, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Element);
    if (Error == ERROR_FILE_NOT_FOUND && !OldValue)
        Error = RegCreateKeyExW(Elements, ElementName, 0, NULL, REG_OPTION_NON_VOLATILE,
                               KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Element, &Disposition);
    if (Error != ERROR_SUCCESS)
        goto Done;
    if (!ValueMatches(Element, OldValue))
    {
        Error = ERROR_INVALID_DATA;
        goto Done;
    }

    Error = RegSetValueExW(Element, L"Element", 0, REG_BINARY, Data, Length);
    if (Error != ERROR_SUCCESS)
        goto Done;
    Written = TRUE;
    Error = RegFlushKey(Root);
    if (Error == ERROR_SUCCESS &&
        ValueMatches(Element, &NewValue) &&
        ValidateLiveUpdate(Root, Name, Id, &NewValue))
        Success = TRUE;
    else if (Error == ERROR_SUCCESS)
        Error = ERROR_INVALID_DATA;

Done:
    if (!Success && Written)
    {
        LONG RestoreError = ERROR_INVALID_DATA;
        /* Do not overwrite a third-party change made after our write. */
        if (ValueMatches(Element, &NewValue))
        {
            RestoreError = OldValue ?
                RegSetValueExW(Element, L"Element", 0, OldValue->Type,
                               OldValue->Data, OldValue->Length) :
                RegDeleteValueW(Element, L"Element");
            if (RestoreError == ERROR_SUCCESS)
                RestoreError = RegFlushKey(Root);
            if (RestoreError == ERROR_SUCCESS && !ValueMatches(Element, OldValue))
                RestoreError = ERROR_INVALID_DATA;
        }
        if (RestoreError != ERROR_SUCCESS)
            fwprintf(stderr, L"BCDEDIT: live update failed and rollback could not be verified (error %ld).\n",
                     RestoreError);
    }
    if (Element)
    {
        DWORD Subkeys, Values;
        BOOL Remove = !Success && Disposition == REG_CREATED_NEW_KEY &&
            RegQueryInfoKeyW(Element, NULL, NULL, NULL, &Subkeys, NULL, NULL,
                             &Values, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
            Subkeys == 0 && Values == 0;
        RegCloseKey(Element);
        if (Remove)
        {
            if (RegDeleteKeyW(Elements, ElementName) != ERROR_SUCCESS ||
                RegFlushKey(Root) != ERROR_SUCCESS)
                fwprintf(stderr, L"BCDEDIT: could not remove the unused new element key.\n");
        }
    }
    if (Elements)
        RegCloseKey(Elements);
    if (!Success)
        fwprintf(stderr, L"BCDEDIT: live registry update failed (error %ld).\n", Error);
    return Success;
}
