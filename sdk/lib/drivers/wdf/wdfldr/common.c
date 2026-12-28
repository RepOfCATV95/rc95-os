/*
 * PROJECT:     ReactOS WdfLdr driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfLdr driver - common functions
 * COPYRIGHT:   Copyright 2019 Max Korostil <mrmks04@yandex.ru>
 *              Copyright 2021 Victor Perevertkin <victor.perevertkin@reactos.org>
 */

#include "wdfloader.h"


VOID
FxLdrAcquireLoadedModuleLock(VOID)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&WdfLdrGlobals.LoadedModulesListLock, TRUE);
}

VOID
FxLdrReleaseLoadedModuleLock(VOID)
{
    ExReleaseResourceLite(&WdfLdrGlobals.LoadedModulesListLock);
    KeLeaveCriticalRegion();
}

BOOLEAN
FxLdrValidPath(
    _In_opt_ PCUNICODE_STRING Path)
{
    return Path && Path->Buffer &&
           Path->Length >= sizeof(WCHAR) &&
           !(Path->Length % sizeof(WCHAR)) &&
           Path->Length <= Path->MaximumLength;
}

VOID
GetNameFromPath(
    _In_ PCUNICODE_STRING Path,
    _Out_ PUNICODE_STRING Name)
{
    USHORT start, count;

    if (!Name) return;
    RtlZeroMemory(Name, sizeof(*Name));
    if (!FxLdrValidPath(Path)) return;

    count = Path->Length / sizeof(WCHAR);
    start = count;
    while (start && Path->Buffer[start - 1] != L'\\')
        --start;

    if (start == count) return;
    Name->Buffer = Path->Buffer + start;
    Name->Length = Name->MaximumLength = (count - start) * sizeof(WCHAR);
}

/* Registry string lengths include a trailing NUL when one is present.
 * Never inspect beyond DataLength or truncate an odd byte count. */
NTSTATUS
FxLdrRegistryString(
    _In_ PKEY_VALUE_PARTIAL_INFORMATION Value,
    _Out_ PUNICODE_STRING String)
{
    USHORT count, i;

    RtlZeroMemory(String, sizeof(*String));
    if (!Value) return STATUS_INVALID_PARAMETER;
    if (Value->Type != REG_SZ && Value->Type != REG_EXPAND_SZ)
        return STATUS_OBJECT_TYPE_MISMATCH;
    if (!Value->DataLength || Value->DataLength > MAXUSHORT ||
        Value->DataLength % sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;

    count = (USHORT)(Value->DataLength / sizeof(WCHAR));
    if (((PWCHAR)Value->Data)[count - 1] == UNICODE_NULL)
        --count;
    if (!count) return STATUS_INVALID_PARAMETER;
    for (i = 0; i < count; ++i)
        if (((PWCHAR)Value->Data)[i] == UNICODE_NULL)
            return STATUS_INVALID_PARAMETER;

    String->Buffer = (PWCHAR)Value->Data;
    String->Length = String->MaximumLength = count * sizeof(WCHAR);
    return STATUS_SUCCESS;
}

NTSTATUS
GetImageName(
    _In_ PCUNICODE_STRING ServicePath,
    _Out_ PUNICODE_STRING ImageName)
{
    NTSTATUS status;
    OBJECT_ATTRIBUTES objectAttributes;
    UNICODE_STRING name;
    UNICODE_STRING path;
    BOOLEAN defaultImage = FALSE;
    PKEY_VALUE_PARTIAL_INFORMATION pKeyValPartial = NULL;
    HANDLE keyHandle = NULL;
    UNICODE_STRING valueName = RTL_CONSTANT_STRING(L"ImagePath");

    if (!ImageName) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(ImageName, sizeof(*ImageName));
    if (!FxLdrValidPath(ServicePath)) return STATUS_INVALID_PARAMETER;

    InitializeObjectAttributes(&objectAttributes,
                               (PUNICODE_STRING)ServicePath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    status = ZwOpenKey(&keyHandle, KEY_READ, &objectAttributes);

    if (!NT_SUCCESS(status))
    {
        __DBGPRINT(("ERROR: GetImageName failed with status 0x%x\n", status));
        return status;
    }

    status = FxLdrQueryData(keyHandle, &valueName, WDFLDR_TAG, &pKeyValPartial);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        /* The I/O manager defaults an absent ImagePath to service.sys. */
        defaultImage = TRUE;
        GetNameFromPath(ServicePath, &name);
    }
    else
    {
        if (!NT_SUCCESS(status)) goto clean;
        status = FxLdrRegistryString(pKeyValPartial, &path);
        if (!NT_SUCCESS(status)) goto clean;
        GetNameFromPath(&path, &name);
    }

    if (name.Length == 0)
    {
        status = STATUS_INVALID_PARAMETER;
        __DBGPRINT(("ERROR: GetNameFromPathW could not find a name, status 0x%x\n", status));
        goto clean;
    }

    status = RtlUShortAdd(name.Length, defaultImage ? sizeof(L".sys") : sizeof(WCHAR),
                          &ImageName->Length);

    if (!NT_SUCCESS(status))
    {
        status = STATUS_INTEGER_OVERFLOW;
        __DBGPRINT(("ERROR: size computation failed with Status 0x%x\n", status));
        goto clean;
    }

    ImageName->Buffer = ExAllocatePoolWithTag(PagedPool, ImageName->Length, WDFLDR_TAG);

    if (ImageName->Buffer != NULL)
    {
        RtlZeroMemory(ImageName->Buffer, ImageName->Length);
        ImageName->MaximumLength = ImageName->Length;
        ImageName->Length = 0;
        RtlCopyUnicodeString(ImageName, &name);
        if (defaultImage)
            status = RtlAppendUnicodeToString(ImageName, L".sys");
        if (!NT_SUCCESS(status))
        {
            ExFreePoolWithTag(ImageName->Buffer, WDFLDR_TAG);
            goto clean;
        }

        __DBGPRINT(("Version Image Name \"%wZ\"\n", ImageName));
    }
    else
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        __DBGPRINT(("ERROR: ExAllocatePoolWithTag failed with Status 0x%x\n", status));
    }

clean:
    if (!NT_SUCCESS(status)) RtlZeroMemory(ImageName, sizeof(*ImageName));
    if (keyHandle)
    {
        ZwClose(keyHandle);
    }
    if (pKeyValPartial)
    {
        ExFreePoolWithTag(pKeyValPartial, WDFLDR_TAG);
    }

    return status;
}

NTSTATUS
GetImageInfo(
    _In_ PCUNICODE_STRING ImageName,
    _Out_ PVOID* ImageBase,
    _Out_ PULONG ImageSize)
{
    ANSI_STRING ansiImageName;
    NTSTATUS status;

    if (!ImageBase || !ImageSize) return STATUS_INVALID_PARAMETER;
    *ImageBase = NULL;
    *ImageSize = 0;
    if (!FxLdrValidPath(ImageName)) return STATUS_INVALID_PARAMETER;

    status = RtlUnicodeStringToAnsiString(&ansiImageName, ImageName, TRUE);

    if (!NT_SUCCESS(status))
    {
        __DBGPRINT(("ERROR: RtlUnicodeStringToAnsiString failed with Status 0x%x\n", status));
        return status;
    }

    PAUX_MODULE_EXTENDED_INFO modulesBuffer;
    ULONG modulesSize = 0;
    for (;;)
    {
        status = AuxKlibQueryModuleInformation(&modulesSize,
                                               sizeof(AUX_MODULE_EXTENDED_INFO),
                                               NULL);
        if (!NT_SUCCESS(status))
        {
            goto clean;
        }

        if (modulesSize < sizeof(AUX_MODULE_EXTENDED_INFO))
        {
            status = STATUS_NOT_FOUND;
            goto clean;
        }

        modulesBuffer = ExAllocatePoolZero(PagedPool, modulesSize, WDFLDR_TAG);
        if (modulesBuffer == NULL)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            __DBGPRINT(("ERROR: ExAllocatePoolWithTag failed\n"));

            goto clean;
        }

        status = AuxKlibQueryModuleInformation(&modulesSize,
                                               sizeof(AUX_MODULE_EXTENDED_INFO),
                                               modulesBuffer);
        if (status == STATUS_BUFFER_TOO_SMALL)
        {
            ExFreePoolWithTag(modulesBuffer, WDFLDR_TAG);
            continue;
        }
        else
        {
            break;
        }
    }

    if (NT_SUCCESS(status))
    {
        status = STATUS_NOT_FOUND;
        for (SIZE_T i = 0; i < modulesSize / sizeof(AUX_MODULE_EXTENDED_INFO); i++)
        {
            // Compare our image name to names returned by AuxKlib
            if (modulesBuffer[i].FileNameOffset < AUX_KLIB_MODULE_PATH_LEN &&
                ansiImageName.Length < AUX_KLIB_MODULE_PATH_LEN - modulesBuffer[i].FileNameOffset &&
                modulesBuffer[i].FullPathName[modulesBuffer[i].FileNameOffset + ansiImageName.Length] == 0 &&
                _strnicmp(&modulesBuffer[i].FullPathName[modulesBuffer[i].FileNameOffset],
                          ansiImageName.Buffer, ansiImageName.Length) == 0)
            {
                *ImageBase = modulesBuffer[i].BasicInfo.ImageBase;
                *ImageSize = modulesBuffer[i].ImageSize;
                status = STATUS_SUCCESS;
                break;
            }
        }
    }
    else
    {
        __DBGPRINT(("ERROR: AuxKlibQueryModuleInformation failed with Status 0x%x\n", status));
    }

    ExFreePoolWithTag(modulesBuffer, WDFLDR_TAG);

clean:
    RtlFreeAnsiString(&ansiImageName);
    return status;
}
