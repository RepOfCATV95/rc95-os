/*
 * PROJECT:     Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:     GPL-3.0-or-later
 * FILE:        base/applications/cmdutils/bcdedit/bcdedit.c
 * PURPOSE:     Inspect, validate and update live and offline BCD registry hives.
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdint.h>

#include "bcdedit.h"
#include "bcdlive.h"
#include "rc95bcddevice.h"
#include <reactos/rc95bcdcurrent.h>
#include <string.h>

VOID
Usage(VOID)
{
    wprintf(L"BCDEDIT - Boot Configuration Data store editor\n\n"
            L"Usage: bcdedit [/system | /store <BCD-file>] /enum [active|all|bootmgr|osloader|inherit|device|{object-guid}]\n"
            L"       bcdedit /createstore <new-file>\n"
            L"       bcdedit /store <file> /create [{guid}] /d <text> /application osloader\n"
            L"       bcdedit /store <file> /create {bootmgr} /d <text>\n"
            L"       bcdedit /store <file> /create [{guid}] /d <text> /device\n"
            L"       bcdedit [/system | /store <BCD-file>] /validate\n"
            L"       bcdedit [/system | /store <BCD-file>] /set {guid|default|current} quietboot|sos|winpe yes|no\n"
            L"       bcdedit [/system | /store <BCD-file>] /set {guid|default|current} loadoptions|description <text>\n"
            L"       bcdedit [/system | /store <BCD-file>] /displayorder {id} [{id} ...]\n"
            L"       bcdedit [/system | /store <BCD-file>] /displayorder {id} /addfirst|/addlast\n"
            L"       bcdedit [/system | /store <BCD-file>] /displayorder (show order)\n"
            L"       bcdedit /?\n\n"
            L"Without /store, BCDEDIT uses the mounted HKLM\\BCD00000000 system hive.\n"
            L"Without an operation, BCDEDIT enumerates the chosen store.\n"
            L"Run elevated for system-store access and edits.\n"
            L"Offline BIOS store: S:\\Boot\\BCD; UEFI store: S:\\EFI\\catv95\\Boot\\BCD.\n"
            L"BCD-Template files are not editable. Never use /store on a mounted hive.\n"
            L"{current} selects the entry used for this boot (live system store only).\n"
            L"{bootmgr}, {default} and explicit object GUIDs are also supported.\n");
}

BOOL
ReadStore(PCWSTR Path, BYTE **Image, SIZE_T *ImageSize)
{
    HANDLE File;
    LARGE_INTEGER Size;
    BYTE *Buffer;
    DWORD Read = 0;

    *Image = NULL;
    *ImageSize = 0;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    if (!GetFileSizeEx(File, &Size) || Size.QuadPart < RC95BCD_HIVE_HEADER_SIZE ||
        (ULONGLONG)Size.QuadPart > BCD_MAX_STORE_SIZE)
    {
        SetLastError(ERROR_INVALID_DATA);
        CloseHandle(File);
        return FALSE;
    }

    Buffer = (BYTE *)malloc((SIZE_T)Size.QuadPart);
    if (Buffer == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        CloseHandle(File);
        return FALSE;
    }

    if (!ReadFile(File, Buffer, (DWORD)Size.QuadPart, &Read, NULL) ||
        Read != (DWORD)Size.QuadPart)
    {
        DWORD Error = GetLastError();
        free(Buffer);
        CloseHandle(File);
        SetLastError(Error ? Error : ERROR_READ_FAULT);
        return FALSE;
    }

    CloseHandle(File);
    *Image = Buffer;
    *ImageSize = (SIZE_T)Size.QuadPart;
    return TRUE;
}

BOOL
GuidToText(const RC95BCD_GUID *Guid, WCHAR Text[39])
{
    static const WCHAR Hex[] = L"0123456789abcdef";
    BYTE Bytes[16];
    unsigned i, p = 0;

    if (Guid == NULL || Text == NULL)
        return FALSE;

    Bytes[0] = (BYTE)(Guid->Data1 >> 24);
    Bytes[1] = (BYTE)(Guid->Data1 >> 16);
    Bytes[2] = (BYTE)(Guid->Data1 >> 8);
    Bytes[3] = (BYTE)Guid->Data1;
    Bytes[4] = (BYTE)(Guid->Data2 >> 8);
    Bytes[5] = (BYTE)Guid->Data2;
    Bytes[6] = (BYTE)(Guid->Data3 >> 8);
    Bytes[7] = (BYTE)Guid->Data3;
    CopyMemory(Bytes + 8, Guid->Data4, 8);

    Text[p++] = L'{';
    for (i = 0; i < 16; ++i)
    {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            Text[p++] = L'-';
        Text[p++] = Hex[Bytes[i] >> 4];
        Text[p++] = Hex[Bytes[i] & 0xf];
    }
    Text[p++] = L'}';
    Text[p] = UNICODE_NULL;
    return TRUE;
}

BOOL
NormalizeObjectName(PCWSTR Input, char Output[39])
{
    size_t i, Length;
    if (Input == NULL)
        return FALSE;
    if (!_wcsicmp(Input, L"{bootmgr}"))
    {
        memcpy(Output, RC95BCD_BOOTMGR_GUID, 39);
        return TRUE;
    }
    Length = wcslen(Input);
    if (Length != 38 || Input[0] != L'{' || Input[37] != L'}')
        return FALSE;
    for (i = 0; i < Length; ++i)
    {
        WCHAR Ch = Input[i];
        if (Ch >= L'A' && Ch <= L'F')
            Ch += L'a' - L'A';
        if (i == 9 || i == 14 || i == 19 || i == 24)
        {
            if (Ch != L'-')
                return FALSE;
        }
        else if (i != 0 && i != 37 &&
                 !((Ch >= L'0' && Ch <= L'9') || (Ch >= L'a' && Ch <= L'f')))
            return FALSE;
        Output[i] = (char)Ch;
    }
    Output[38] = '\0';
    return TRUE;
}

static BOOL
ResolveObjectName(const RC95BCD_HIVE *Hive, PCWSTR Input, char Name[39], BOOL Live)
{
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;
    uint32_t Manager;
    WCHAR Display[39];

    if (!_wcsicmp(Input, L"{current}"))
    {
        if (!Live)
        {
            fwprintf(stderr, L"BCDEDIT: {current} is only defined for the live system store.\n");
            return FALSE;
        }
        if (!ResolveCurrentBcdEntry(Hive, Name))
        {
            fwprintf(stderr, L"BCDEDIT: the running boot entry was not published or is absent from this store.\n"
                     L"Boot with the updated RC95LDR and kernel, or use an explicit object GUID.\n");
            return FALSE;
        }
        return TRUE;
    }
    if (_wcsicmp(Input, L"{default}"))
        return NormalizeObjectName(Input, Name);
    if (Rc95BcdFindObject(Hive, RC95BCD_BOOTMGR_GUID, &Manager) != Rc95LdrSuccess ||
        Rc95BcdFindElement(Hive, Manager, RC95BCD_BOOTMGR_DEFAULT_ELEMENT, &Value) != Rc95LdrSuccess ||
        Rc95BcdDecodeElement(RC95BCD_BOOTMGR_DEFAULT_ELEMENT, &Value, &View) != Rc95LdrSuccess ||
        View.Kind != Rc95BcdElementObject)
        return FALSE;
    return GuidToText(&View.ObjectGuid, Display) && NormalizeObjectName(Display, Name);
}

static void
PrintPartition(const RC95BCD_PARTITION_DEVICE *Device)
{
    if (Device->Encoding == Rc95BcdPartitionMbr)
        wprintf(L"MBR signature=%08lx offset=%I64u bytes",
                (unsigned long)Device->Identity.MbrDiskSignature,
                (unsigned __int64)Device->Identity.MbrPartitionOffsetBytes);
    else
    {
        RC95BCD_GUID Guid;
        WCHAR Disk[39], Partition[39];
        Rc95BcdReadGuid(Device->GptDiskGuid, 16, &Guid);
        GuidToText(&Guid, Disk);
        Rc95BcdReadGuid(Device->Identity.GptUniqueGuid, 16, &Guid);
        GuidToText(&Guid, Partition);
        wprintf(L"GPT disk=%s partition=%s", Disk, Partition);
    }
}

VOID
PrintElementValue(uint32_t Id, const RC95BCD_VALUE *Value)
{
    RC95BCD_ELEMENT_VIEW View;
    RC95LDR_STATUS Status;
    uint32_t i;

    wprintf(L"    %08lx  REG_%s  %lu bytes",
            (unsigned long)Id,
            Value->Type == REG_NONE ? L"NONE" :
            Value->Type == REG_SZ ? L"SZ" :
            Value->Type == REG_EXPAND_SZ ? L"EXPAND_SZ" :
            Value->Type == 3 ? L"BINARY" :
            Value->Type == 4 ? L"DWORD" :
            Value->Type == REG_MULTI_SZ ? L"MULTI_SZ" :
            Value->Type == REG_QWORD ? L"QWORD" : L"UNKNOWN",
            (unsigned long)Value->Length);

    switch (Id)
    {
        case 0x11000001u: wprintf(L" (device)"); break;
        case 0x12000002u: wprintf(L" (path)"); break;
        case 0x12000004u: wprintf(L" (description)"); break;
        case 0x12000030u: wprintf(L" (loadoptions)"); break;
        case 0x21000001u: wprintf(L" (osdevice)"); break;
        case 0x22000002u: wprintf(L" (systemroot)"); break;
        case 0x23000003u: wprintf(L" (default)"); break;
        case 0x24000001u: wprintf(L" (displayorder)"); break;
        case 0x25000004u: wprintf(L" (timeout)"); break;
        default: break;
    }

    Status = Rc95BcdDecodeElement(Id, Value, &View);
    if (Status != Rc95LdrSuccess)
    {
        wprintf(L" (opaque or unsupported payload)\n");
        return;
    }

    switch (View.Kind)
    {
        case Rc95BcdElementString:
            wprintf(L" = \"");
            for (i = 0; i < View.StringCharacters; ++i)
            {
                uint16_t Ch = Rc95LdrReadU16(View.StringData + i * 2);
                if (Ch >= 0x20 && Ch < 0x7f)
                    wprintf(L"%c", (WCHAR)Ch);
                else
                    wprintf(L"\\u%04x", (unsigned)Ch);
            }
            wprintf(L"\"");
            break;

        case Rc95BcdElementInteger:
            wprintf(L" = 0x%I64x", (unsigned long long)View.IntegerValue);
            break;

        case Rc95BcdElementBoolean:
            wprintf(L" = %s", View.BooleanValue ? L"Yes" : L"No");
            break;

        case Rc95BcdElementObject:
        {
            WCHAR GuidText[39];
            GuidToText(&View.ObjectGuid, GuidText);
            wprintf(L" = %s", GuidText);
            break;
        }

        case Rc95BcdElementObjectList:
            for (i = 0; i < View.ItemCount; ++i)
            {
                RC95BCD_GUID Guid;
                WCHAR Display[39];
                if (Rc95BcdReadGuid(View.Items + i * 16u, 16, &Guid) == Rc95LdrSuccess &&
                    GuidToText(&Guid, Display))
                    wprintf(L" %s", Display);
            }
            break;

        case Rc95BcdElementIntegerList:
            wprintf(L" (%lu integer entries)",
                    (unsigned long)View.ItemCount);
            break;

        case Rc95BcdElementDevice:
        {
            RC95BCD_PARTITION_DEVICE Partition;
            RC95BCD_RAMDISK_DEVICE Ramdisk;
            if (Rc95BcdDecodePartitionDevice(&View, &Partition) == Rc95LdrSuccess)
            {
                wprintf(L" = ");
                PrintPartition(&Partition);
            }
            else if (Rc95BcdDecodeRamdiskDevice(&View, &Ramdisk) == Rc95LdrSuccess)
            {
                WCHAR Options[39];
                GuidToText(&Ramdisk.OptionsObject, Options);
                wprintf(L" = WIM RAMDISK backing ");
                PrintPartition(&Ramdisk.BackingPartition);
                wprintf(L" path=\"");
                for (i = 0; i < Ramdisk.WimPathCharacters; ++i)
                    wprintf(L"%lc", (WCHAR)Ramdisk.WimPath[i]);
                wprintf(L"\" options=%s", Options);
            }
            else
                wprintf(L" (device type %lu, unsupported or invalid descriptor)",
                        (unsigned long)View.DeviceType);
            break;
        }

        case Rc95BcdElementBinary:
            wprintf(L" (binary)");
            break;

        default:
            break;
    }
    wprintf(L"\n");
}

RC95LDR_STATUS
PrintElement(uint32_t Id, const RC95BCD_VALUE *Value, void *Context)
{
    (void)Context;
    if (Value == NULL)
        return Rc95LdrInvalidParameter;
    PrintElementValue(Id, Value);
    return Rc95LdrSuccess;
}

BOOL
EnumerateObject(const RC95BCD_HIVE *Hive,
                const char *ObjectName,
                PCWSTR DisplayName)
{
    uint32_t ObjectCell, Type;
    RC95LDR_STATUS Status;
    Status = Rc95BcdFindObject(Hive, ObjectName, &ObjectCell);
    if (Status != Rc95LdrSuccess)
    {
        fwprintf(stderr, L"BCDEDIT: object %s was not found (status %u).\n",
                 DisplayName, (unsigned)Status);
        return FALSE;
    }

    if (Rc95BcdGetObjectType(Hive, ObjectCell, &Type) != Rc95LdrSuccess)
        return FALSE;
    wprintf(L"\nObject: %s (%s, type 0x%08lx)\n", DisplayName,
        Type == RC95BCD_OBJECT_BOOT_MANAGER ? L"Boot Manager" :
        Type == RC95BCD_OBJECT_OS_LOADER ? L"OS Loader" :
        (Type & RC95BCD_OBJECT_CLASS_MASK) == RC95BCD_OBJECT_INHERITED_CLASS ? L"Inherited settings" :
        Type == RC95BCD_OBJECT_DEVICE_OPTIONS ? L"Device options" : L"Other",
        (unsigned long)Type);
    Status = Rc95BcdEnumerateElements(Hive, ObjectCell, PrintElement, NULL);
    if (Status == Rc95LdrNotFound)
        return TRUE;
    if (Status != Rc95LdrSuccess)
    {
        fwprintf(stderr, L"BCDEDIT: element enumeration failed (status %u).\n",
                 (unsigned)Status);
        return FALSE;
    }
    return TRUE;
}

static RC95LDR_STATUS
PrintObject(const RC95BCD_OBJECT_INFO *Info, void *Opaque)
{
    const RC95BCD_HIVE *Hive = (const RC95BCD_HIVE *)Opaque;
    WCHAR Name[39];
    unsigned i;
    for (i = 0; i < 39u; ++i)
        Name[i] = (WCHAR)Info->Guid[i];
    return EnumerateObject(Hive, Info->Guid, Name) ? Rc95LdrSuccess : Rc95LdrCorruptData;
}

static BOOL
EnumerateObjectsByMode(const RC95BCD_HIVE *Hive, PCWSTR Mode)
{
    uint32_t Mask = UINT32_MAX, Type = 0;
    RC95LDR_STATUS Status;
    if (!Mode || !_wcsicmp(Mode, L"active"))
        Status = Rc95BcdEnumerateActiveObjects(Hive, PrintObject, (void *)Hive);
    else
    {
        if (!_wcsicmp(Mode, L"all")) Mask = 0;
        else if (!_wcsicmp(Mode, L"bootmgr")) Type = RC95BCD_OBJECT_BOOT_MANAGER;
        else if (!_wcsicmp(Mode, L"osloader")) Type = RC95BCD_OBJECT_OS_LOADER;
        else if (!_wcsicmp(Mode, L"device")) Type = RC95BCD_OBJECT_DEVICE_OPTIONS;
        else if (!_wcsicmp(Mode, L"inherit"))
        {
            Mask = RC95BCD_OBJECT_CLASS_MASK;
            Type = RC95BCD_OBJECT_INHERITED_CLASS;
        }
        else return FALSE;
        Status = Rc95BcdEnumerateObjects(Hive, Mask, Type, PrintObject, (void *)Hive);
    }
    if (Status != Rc95LdrSuccess)
        fwprintf(stderr, L"BCDEDIT: object enumeration failed (status %u).\n", (unsigned)Status);
    return Status == Rc95LdrSuccess;
}

static BOOL
CreateDetachedStore(PCWSTR Path)
{
    WCHAR Full[MAX_PATH], Temp[MAX_PATH], *Part;
    DWORD Count, Written;
    BYTE *Image = NULL, *Scratch = NULL;
    HANDLE File = INVALID_HANDLE_VALUE;
    BOOL Created = FALSE, Success = FALSE;
    Count = GetFullPathNameW(Path, ARRAYSIZE(Full), Full, &Part);
    if (!Count || Count >= ARRAYSIZE(Full) || !Part || !_wcsicmp(Part, L"BCD-Template"))
        return FALSE;
    Image = (BYTE *)malloc(RC95BCD_EMPTY_STORE_SIZE);
    Scratch = (BYTE *)malloc(2u * RC95BCD_EMPTY_STORE_SIZE);
    if (!Image || !Scratch ||
        Rc95BcdInitializeStore(Image, RC95BCD_EMPTY_STORE_SIZE, Scratch,
                              2u * RC95BCD_EMPTY_STORE_SIZE) != Rc95LdrSuccess)
        goto Done;
    *Part = UNICODE_NULL;
    if (!GetTempFileNameW(Full, L"BCD", 0, Temp))
        goto Done;
    Created = TRUE;
    File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE ||
        !WriteFile(File, Image, RC95BCD_EMPTY_STORE_SIZE, &Written, NULL) ||
        Written != RC95BCD_EMPTY_STORE_SIZE || !FlushFileBuffers(File))
        goto Done;
    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;
    /* No replacement flag: never overwrite an existing store. */
    Success = MoveFileExW(Temp, Path, MOVEFILE_WRITE_THROUGH);
Done:
    if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    if (Created && !Success) DeleteFileW(Temp);
    free(Scratch);
    free(Image);
    return Success;
}

/* Parse the same bounded settings for live and detached stores. */
static BOOL
ParseSetting(PCWSTR Setting, PCWSTR Argument, uint32_t *Id,
             uint32_t *Boolean, const BYTE **Data, uint32_t *Length)
{
    if (!_wcsicmp(Setting, L"quietboot") || !_wcsicmp(Setting, L"sos") ||
        !_wcsicmp(Setting, L"winpe"))
    {
        if (!_wcsicmp(Setting, L"winpe"))
            *Id = RC95BCD_OSLOADER_WINPE_MODE;
        else
            *Id = !_wcsicmp(Setting, L"quietboot") ?
                RC95BCD_OSLOADER_GRAPHICS_MODE_DISABLED : RC95BCD_OSLOADER_SOS_BOOT;
        if (!_wcsicmp(Argument, L"yes")) *Boolean = 1;
        else if (!_wcsicmp(Argument, L"no")) *Boolean = 0;
        else return FALSE;
        *Data = (const BYTE *)Boolean;
        *Length = sizeof(*Boolean);
    }
    else if (!_wcsicmp(Setting, L"description") || !_wcsicmp(Setting, L"loadoptions"))
    {
        *Id = !_wcsicmp(Setting, L"description") ? 0x12000004u : RC95BCD_LIBRARY_LOAD_OPTIONS_STRING;
        if (wcslen(Argument) > 1023u)
            return FALSE;
        if (*Id == RC95BCD_LIBRARY_LOAD_OPTIONS_STRING)
        {
            char Options[1024];
            size_t I, Count = wcslen(Argument);
            for (I = 0; I < Count; ++I)
                Options[I] = Argument[I] <= 0x7f ? (char)Argument[I] : '?';
            if (Rc95BcdCurrentScan(Options, Count, NULL) != 0)
            {
                fwprintf(stderr, L"BCDEDIT: RC95BCDENTRY is reserved loader metadata.\n");
                return FALSE;
            }
        }
        *Data = (const BYTE *)Argument;
        *Length = (uint32_t)((wcslen(Argument) + 1u) * sizeof(WCHAR));
    }
    else
        return FALSE;

    return TRUE;
}

/* Only edit explicitly selected, detached stores. Work on a private copy,
 * verify the loader's hive contract, then replace the original file. */
static BOOL
SetOfflineElement(PCWSTR Path, const BYTE *Original, SIZE_T Size,
                  const char *ObjectName, uint32_t Id, const BYTE *Data, uint32_t Length,
                  uint32_t CreateType)
{
    WCHAR Full[MAX_PATH], Temp[MAX_PATH], *FilePart;
    BYTE *Image = NULL, *Scratch = NULL, *Current = NULL;
    SIZE_T Capacity = Size + 0x10000u, ScratchSize = Capacity * 2u;
    size_t NewSize = Size;
    SIZE_T CurrentSize;
    RC95BCD_HIVE Hive;
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;
    uint32_t Object, Type;
    DWORD Count, Written;
    HANDLE File = INVALID_HANDLE_VALUE;
    BOOL Success = FALSE, TempCreated = FALSE;

    Count = GetFullPathNameW(Path, ARRAYSIZE(Full), Full, &FilePart);
    if (!Count || Count >= ARRAYSIZE(Full) || !FilePart ||
        !_wcsicmp(FilePart, L"BCD-Template") ||
        GetFileAttributesW(Full) == INVALID_FILE_ATTRIBUTES ||
        (GetFileAttributesW(Full) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return FALSE;

    if (Capacity > BCD_MAX_STORE_SIZE)
        goto Done;
    Image = (BYTE *)calloc(1, Capacity);
    Scratch = (BYTE *)malloc(ScratchSize);
    if (!Image || !Scratch)
        goto Done;
    memcpy(Image, Original, Size);
    if (Rc95BcdGrowHiveBins(Image, Capacity, Scratch, ScratchSize, 0x10000u, &NewSize) != Rc95LdrSuccess ||
        Rc95BcdOpenHive(Image, NewSize, &Hive) != Rc95LdrSuccess)
        goto Done;

    if (CreateType)
    {
        if (Rc95BcdCreateObject(Image, NewSize, Scratch, ScratchSize, ObjectName,
                               CreateType, Data, Length, &Object) != Rc95LdrSuccess ||
            Rc95BcdOpenHive(Image, NewSize, &Hive) != Rc95LdrSuccess ||
            Rc95BcdGetObjectType(&Hive, Object, &Type) != Rc95LdrSuccess ||
            Type != CreateType)
            goto Done;
    }
    else
    {
        if (Rc95BcdFindObject(&Hive, ObjectName, &Object) != Rc95LdrSuccess ||
            Rc95BcdGetObjectType(&Hive, Object, &Type) != Rc95LdrSuccess)
            goto Done;
        /* Restrict OS-loader options to typed loader objects. */
        if (Id == RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT)
        {
            if (strcmp(ObjectName, RC95BCD_BOOTMGR_GUID))
                goto Done;
        }
        else if (Id != 0x12000004u &&
            Type != RC95BCD_OBJECT_OS_LOADER)
            goto Done;
        if (Rc95BcdUpsertElement(Image, NewSize, Scratch, ScratchSize, Object, Id, Data, Length) != Rc95LdrSuccess ||
            Rc95BcdValidateHiveBins(Image, NewSize) != Rc95LdrSuccess ||
            Rc95BcdOpenHive(Image, NewSize, &Hive) != Rc95LdrSuccess ||
            Rc95BcdFindObject(&Hive, ObjectName, &Object) != Rc95LdrSuccess ||
            Rc95BcdFindElement(&Hive, Object, Id, &Value) != Rc95LdrSuccess ||
            Rc95BcdDecodeElement(Id, &Value, &View) != Rc95LdrSuccess ||
            Value.Length != Length || memcmp(Value.Data, Data, Length) ||
            (Id == RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT && !ValidateWindowsBoot(&Hive)))
            goto Done;
    }
    if (Rc95BcdValidateHiveBins(Image, NewSize) != Rc95LdrSuccess)
        goto Done;

    *FilePart = UNICODE_NULL;
    if (!GetTempFileNameW(Full, L"BCD", 0, Temp))
        goto Done;
    TempCreated = TRUE;
    File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE || !WriteFile(File, Image, (DWORD)NewSize, &Written, NULL) ||
        Written != NewSize || !FlushFileBuffers(File))
        goto Done;
    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;

    /* Reject a store that changed since it was loaded. The caller must not
       modify the same offline store concurrently. */
    if (!ReadStore(Path, &Current, &CurrentSize) || CurrentSize != Size ||
        memcmp(Current, Original, Size))
        goto Done;
    if (VerifyDetachedStore(Path) != ERROR_SUCCESS)
        goto Done;
    Success = MoveFileExW(Temp, Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);

Done:
    if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    if (TempCreated && !Success) DeleteFileW(Temp);
    free(Current);
    free(Scratch);
    free(Image);
    return Success;
}

BOOL
ValidateWindowsBoot(const RC95BCD_HIVE *Hive)
{
    size_t Count = 0;
    RC95LDR_BCD_BOOT_CANDIDATE *Candidates =
        (RC95LDR_BCD_BOOT_CANDIDATE *)calloc(RC95BCD_MAX_DISPLAY_ORDER, sizeof(*Candidates));
    BOOL Success = Candidates &&
        Rc95BcdCollectWindowsBootCandidates(Hive, Candidates, RC95BCD_MAX_DISPLAY_ORDER, &Count) == Rc95LdrSuccess &&
        Count != 0;
    free(Candidates);
    if (Success)
        wprintf(L"Valid RC95LDR hive: %lu Windows-loader candidate(s).\n", (unsigned long)Count);
    else
        fwprintf(stderr, L"BCDEDIT: no valid RC95LDR boot candidates or unsupported boot order.\n");
    return Success;
}

static BOOL
PrepareDisplayOrder(const RC95BCD_HIVE *Hive, PCWSTR *Arguments, uint32_t Count,
                    BOOL Live, RC95BCD_ORDER_MODE Mode, BYTE *Payload, uint32_t *Length)
{
    BYTE Guids[RC95BCD_MAX_DISPLAY_ORDER * 16u];
    uint32_t Manager, Object, i;
    char Name[39];
    RC95LDR_STATUS Status;

    if (Rc95BcdFindObject(Hive, RC95BCD_BOOTMGR_GUID, &Manager) != Rc95LdrSuccess)
        return FALSE;
    for (i = 0; i < Count; ++i)
    {
        if (!ResolveObjectName(Hive, Arguments[i], Name, Live) ||
            !strcmp(Name, RC95BCD_BOOTMGR_GUID) ||
            Rc95BcdFindObject(Hive, Name, &Object) != Rc95LdrSuccess ||
            Rc95BcdParseObjectGuid(Name, Guids + i * 16u) != Rc95LdrSuccess)
        {
            fwprintf(stderr, L"BCDEDIT: invalid display-order entry: %s\n", Arguments[i]);
            return FALSE;
        }
    }
    Status = Rc95BcdBuildDisplayOrder(Hive, Manager, Guids, Count, Mode, Payload, Length);
    if (Status != Rc95LdrSuccess)
        fwprintf(stderr, L"BCDEDIT: invalid, duplicate or oversized display-order list (status %u).\n",
                 (unsigned)Status);
    return Status == Rc95LdrSuccess;
}

int
wmain(int argc, WCHAR **argv)
{
    PCWSTR StorePath = NULL, ObjectArg = NULL, Setting = NULL, Argument = NULL;
    PCWSTR EnumMode = NULL, NewStore = NULL, Description = NULL;
    WCHAR GeneratedName[39];
    uint32_t CreateType = 0;
    WCHAR MountedPath[MAX_PATH * 2];
    char ObjectName[39];
    BYTE *Image = NULL;
    SIZE_T ImageSize = 0;
    RC95BCD_HIVE Hive;
    RC95LDR_STATUS Status;
    BOOL Success = FALSE, SystemSpecified = FALSE, Locked = FALSE;
    HKEY LiveRoot = NULL;
    HANDLE Mutex = NULL;
    int i, Operation = 0;
    uint32_t Id = 0, Boolean = 0, Length = 0;
    const BYTE *Data = NULL;
    PCWSTR OrderArgs[RC95BCD_MAX_DISPLAY_ORDER];
    uint32_t OrderCount = 0;
    BYTE OrderPayload[RC95BCD_DISPLAY_ORDER_BYTES];
    RC95BCD_ORDER_MODE OrderMode = Rc95BcdOrderReplace;

    if (argc == 2 &&
        (wcscmp(argv[1], L"/?") == 0 || wcscmp(argv[1], L"-?") == 0))
    {
        Usage();
        return 0;
    }

    for (i = 1; i < argc; ++i)
    {
        if (!_wcsicmp(argv[i], L"/store") && i + 1 < argc && !StorePath && !SystemSpecified)
            StorePath = argv[++i];
        else if (!_wcsicmp(argv[i], L"/system") && !StorePath && !SystemSpecified)
            SystemSpecified = TRUE;
        else if (!_wcsicmp(argv[i], L"/enum") && !Operation)
        {
            Operation = 1;
            if (i + 1 < argc && argv[i + 1][0] != L'/')
            {
                if (argv[i + 1][0] == L'{')
                    ObjectArg = argv[++i];
                else
                    EnumMode = argv[++i];
            }
        }
        else if (!_wcsicmp(argv[i], L"/createstore") && !Operation && i + 1 < argc)
        {
            Operation = 6;
            NewStore = argv[++i];
        }
        else if (!_wcsicmp(argv[i], L"/create") && !Operation)
        {
            Operation = 5;
            if (i + 1 < argc && argv[i + 1][0] != L'/')
                ObjectArg = argv[++i];
        }
        else if (Operation == 5 && !_wcsicmp(argv[i], L"/d") && !Description && i + 1 < argc)
            Description = argv[++i];
        else if (Operation == 5 && !_wcsicmp(argv[i], L"/application") &&
                 !CreateType && i + 1 < argc && !_wcsicmp(argv[i + 1], L"osloader"))
        {
            ++i;
            CreateType = RC95BCD_OBJECT_OS_LOADER;
        }
        else if (Operation == 5 && !_wcsicmp(argv[i], L"/device") && !CreateType)
            CreateType = RC95BCD_OBJECT_DEVICE_OPTIONS;
        else if (!_wcsicmp(argv[i], L"/validate") && !Operation)
            Operation = 2;
        else if (!_wcsicmp(argv[i], L"/displayorder") && !Operation)
        {
            Operation = 4;
            while (i + 1 < argc && argv[i + 1][0] != L'/')
            {
                if (OrderCount == RC95BCD_MAX_DISPLAY_ORDER)
                {
                    Usage();
                    return 1;
                }
                OrderArgs[OrderCount++] = argv[++i];
            }
            if (i + 1 < argc &&
                (!_wcsicmp(argv[i + 1], L"/addfirst") ||
                 !_wcsicmp(argv[i + 1], L"/addlast")))
            {
                if (OrderCount != 1)
                {
                    Usage();
                    return 1;
                }
                OrderMode = !_wcsicmp(argv[++i], L"/addfirst") ?
                    Rc95BcdOrderFirst : Rc95BcdOrderLast;
            }
        }
        else if (!_wcsicmp(argv[i], L"/set") && !Operation && i + 3 < argc)
        {
            Operation = 3;
            ObjectArg = argv[++i];
            Setting = argv[++i];
            Argument = argv[++i];
        }
        else
        {
            Usage();
            return 1;
        }
    }
    if (!Operation)
        Operation = 1;
    if (Operation == 6)
    {
        if (StorePath || SystemSpecified || !CreateDetachedStore(NewStore))
        {
            fwprintf(stderr, L"BCDEDIT: could not create a new detached store.\n");
            return 1;
        }
        wprintf(L"Created BCD store: %s\n", NewStore);
        return 0;
    }
    if (Operation == 5)
    {
        GUID Guid;
        if (!StorePath || !Description || wcslen(Description) > 1023u)
        {
            Usage();
            return 1;
        }
        if (!ObjectArg && CreateType && SUCCEEDED(CoCreateGuid(&Guid)) &&
            StringFromGUID2(&Guid, GeneratedName, ARRAYSIZE(GeneratedName)))
            ObjectArg = GeneratedName;
        if (!ObjectArg || !NormalizeObjectName(ObjectArg, ObjectName))
            return 1;
        if (!strcmp(ObjectName, RC95BCD_BOOTMGR_GUID) && !CreateType)
            CreateType = RC95BCD_OBJECT_BOOT_MANAGER;
        if (!CreateType || (!strcmp(ObjectName, RC95BCD_BOOTMGR_GUID) &&
                            CreateType != RC95BCD_OBJECT_BOOT_MANAGER))
            return 1;
        Data = (const BYTE *)Description;
        Length = (uint32_t)((wcslen(Description) + 1u) * sizeof(WCHAR));
    }
    if (Operation == 3 && !ParseSetting(Setting, Argument, &Id, &Boolean, &Data, &Length))
    {
        fwprintf(stderr, L"BCDEDIT: unsupported setting or value.\n");
        return 1;
    }

    if (!StorePath)
    {
        LONG Error;
        DWORD Wait;
        /* Serialize this utility's live-store snapshots and edits across
           sessions. Other registry clients still must not edit concurrently. */
        Mutex = CreateMutexW(NULL, FALSE, L"Global\\RC95BcdEditSystemStore");
        if (!Mutex)
        {
            fwprintf(stderr, L"BCDEDIT: cannot open system-store mutex (error %lu).\n", GetLastError());
            goto Done;
        }
        Wait = WaitForSingleObject(Mutex, 30000);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED)
        {
            fwprintf(stderr, L"BCDEDIT: system store is busy or inaccessible.\n");
            goto Done;
        }
        Locked = TRUE;
        Error = OpenLiveStore(&LiveRoot, MountedPath, ARRAYSIZE(MountedPath));
        if (Error != ERROR_SUCCESS)
        {
            fwprintf(stderr, L"BCDEDIT: no verified mounted RC95LDR system store (error %ld).\n"
                     L"Use an elevated prompt or /store for a detached BCD file.\n", Error);
            goto Done;
        }
        Error = SnapshotLiveStore(LiveRoot, &Image, &ImageSize);
        if (Error != ERROR_SUCCESS)
        {
            fwprintf(stderr, L"BCDEDIT: cannot read mounted system hive (error %ld). "
                     L"An elevated prompt with backup privilege is required.\n", Error);
            goto Done;
        }
        wprintf(L"System BCD: %s\nRegistry: HKLM\\BCD00000000\n", MountedPath);
    }
    else
    {
        if (Operation == 3 || Operation == 5 || (Operation == 4 && OrderCount))
        {
            LONG Error = VerifyDetachedStore(StorePath);
            if (Error != ERROR_SUCCESS)
            {
                fwprintf(stderr, L"BCDEDIT: cannot establish that /store is detached (error %ld). "
                         L"Use /system for the mounted BCD or edit from recovery.\n", Error);
                goto Done;
            }
        }
        if (!ReadStore(StorePath, &Image, &ImageSize))
        {
            fwprintf(stderr, L"BCDEDIT: cannot read %s (error %lu).\n", StorePath, GetLastError());
            goto Done;
        }
        wprintf(L"Offline BCD store: %s\n", StorePath);
    }

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status == Rc95LdrSuccess)
        Status = Rc95BcdValidateHiveBins(Image, ImageSize);
    if (Status != Rc95LdrSuccess)
        fwprintf(stderr, L"BCDEDIT: invalid or unsupported BCD hive (status %u).\n", (unsigned)Status);
    else if (Operation != 5 && ObjectArg && !ResolveObjectName(&Hive, ObjectArg, ObjectName, LiveRoot != NULL))
        fwprintf(stderr, L"BCDEDIT: invalid or unresolved object: %s\n", ObjectArg);
    else if (Operation == 1)
        Success = ObjectArg ? EnumerateObject(&Hive, ObjectName, ObjectArg) : EnumerateObjectsByMode(&Hive, EnumMode);
    else if (Operation == 2)
        Success = ValidateWindowsBoot(&Hive);
    else if (Operation == 4 && !OrderCount)
    {
        uint32_t Manager;
        RC95BCD_VALUE Value;
        RC95BCD_ELEMENT_VIEW View;
        Id = RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT;
        Success = Rc95BcdFindObject(&Hive, RC95BCD_BOOTMGR_GUID, &Manager) == Rc95LdrSuccess &&
            Rc95BcdFindElement(&Hive, Manager, Id, &Value) == Rc95LdrSuccess &&
            Rc95BcdDecodeElement(Id, &Value, &View) == Rc95LdrSuccess;
        if (Success)
            PrintElementValue(Id, &Value);
        else
            fwprintf(stderr, L"BCDEDIT: display order unavailable.\n");
    }
    else
    {
        if (Operation == 4)
        {
            if (!PrepareDisplayOrder(&Hive, OrderArgs, OrderCount, LiveRoot != NULL,
                                     OrderMode, OrderPayload, &Length))
                goto Done;
            memcpy(ObjectName, RC95BCD_BOOTMGR_GUID, sizeof(ObjectName));
            Id = RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT;
            Data = OrderPayload;
        }
        if (LiveRoot)
        {
            /* Refuse edits to a system store that cannot already be consumed
               by RC95LDR. The live updater validates the flushed result too. */
            if (Operation == 4 || ValidateWindowsBoot(&Hive))
                Success = SetLiveElement(LiveRoot, &Hive, ObjectName, Id, Data, Length);
        }
        else
            Success = SetOfflineElement(StorePath, Image, ImageSize, ObjectName, Id, Data, Length, CreateType);
        if (Success)
        {
            if (Operation == 5)
                wprintf(L"Created object %s.\n", ObjectArg);
            else
                wprintf(L"BCD element updated successfully.\n");
            if (LiveRoot)
                wprintf(L"The change applies to subsequent boots.\n");
        }
        else
            fwprintf(stderr, L"BCDEDIT: store update failed.\n");
    }

Done:
    free(Image);
    if (LiveRoot) RegCloseKey(LiveRoot);
    if (Locked) ReleaseMutex(Mutex);
    if (Mutex) CloseHandle(Mutex);
    return Success ? 0 : 1;
}
