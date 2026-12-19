/*
 * PROJECT:     Republic of CATV 95 Boot Configuration Data boot file creation tool
 * LICENSE:     GPL-3.0-or-later
 * FILE:        base/applications/cmdutils/bcdboot/bcdboot.c
 * PURPOSE:     Deploy BIOS and UEFI boot environment files.
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <strsafe.h>

#include <winioctl.h>
#include <ntddstor.h> /* STORAGE_DEVICE_NUMBER */
#include <ntddvol.h>

#include "bcdboot.h"

/*
 * Resolve /s to the unique physical partition backing the selected volume.
 * BCDBOOT must not guess when a volume spans disks (for example a spanned
 * dynamic volume): a single MBR/GPT partition identity cannot describe it.
 */
BOOL
ResolveDestinationPartition(PCWSTR PartDest,
                            DESTINATION_PARTITION *aPart)
{
    WCHAR InputPath[MAX_PATH * 4];
    WCHAR VolumeMountPoint[MAX_PATH * 4];
    WCHAR VolumeName[MAX_PATH * 4];
    WCHAR DiskPath[64];
    HANDLE VolumeHandle = INVALID_HANDLE_VALUE;
    HANDLE DiskHandle = INVALID_HANDLE_VALUE;
    BYTE ExtentsBuffer[FIELD_OFFSET(VOLUME_DISK_EXTENTS, Extents) +
                       16 * sizeof(DISK_EXTENT)];
    BYTE LayoutBuffer[FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry) +
                      128 * sizeof(PARTITION_INFORMATION_EX)];
    PVOLUME_DISK_EXTENTS Extents = (PVOLUME_DISK_EXTENTS)ExtentsBuffer;
    PDRIVE_LAYOUT_INFORMATION_EX Layout =
        (PDRIVE_LAYOUT_INFORMATION_EX)LayoutBuffer;
    DWORD BytesReturned, Index;
    STORAGE_DEVICE_NUMBER DeviceNumber;
    PARTITION_INFORMATION_EX VolumePartition;
    BOOL Found = FALSE;
    DWORD Error = ERROR_SUCCESS;
    GUID ZeroGuid;

    ZeroMemory(&ZeroGuid, sizeof(ZeroGuid));

    if (PartDest == NULL || aPart == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (wcslen(PartDest) + 2 >= _countof(InputPath))
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }

    if (wcslen(PartDest) == 2 && PartDest[1] == L':')
    {
        if (FAILED(StringCchPrintfW(InputPath, _countof(InputPath),
                                    L"%s\\", PartDest)))
        {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
    }
    else
    {
        if (FAILED(StringCchCopyW(InputPath, _countof(InputPath), PartDest)))
        {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
    }

    if (!GetVolumePathNameW(InputPath, VolumeMountPoint,
                            _countof(VolumeMountPoint)))
        return FALSE;

    if (wcslen(VolumeMountPoint) == 3 && VolumeMountPoint[1] == L':')
    {
        if (FAILED(StringCchPrintfW(VolumeName, _countof(VolumeName),
                                    L"\\\\.\\%c:", VolumeMountPoint[0])))
            return FALSE;
    }
    else
    {
        if (!GetVolumeNameForVolumeMountPointW(VolumeMountPoint, VolumeName,
                                               _countof(VolumeName)))
            return FALSE;
        if (VolumeName[wcslen(VolumeName) - 1] == L'\\')
            VolumeName[wcslen(VolumeName) - 1] = UNICODE_NULL;
    }
    VolumeHandle = CreateFileW(VolumeName, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, 0, NULL);
    if (VolumeHandle == INVALID_HANDLE_VALUE)
        return FALSE;

    if (!DeviceIoControl(VolumeHandle, IOCTL_STORAGE_GET_DEVICE_NUMBER,
                         NULL, 0, &DeviceNumber, sizeof(DeviceNumber), &BytesReturned, NULL) ||
        BytesReturned < sizeof(DeviceNumber) ||
        DeviceNumber.DeviceType != FILE_DEVICE_DISK ||
        DeviceNumber.PartitionNumber == 0 || DeviceNumber.PartitionNumber == MAXDWORD ||
        !DeviceIoControl(VolumeHandle, IOCTL_DISK_GET_PARTITION_INFO_EX,
                         NULL, 0, &VolumePartition, sizeof(VolumePartition), &BytesReturned, NULL) ||
        BytesReturned < sizeof(VolumePartition) ||
        VolumePartition.PartitionNumber != DeviceNumber.PartitionNumber ||
        VolumePartition.StartingOffset.QuadPart <= 0 ||
        VolumePartition.PartitionLength.QuadPart <= 0)
    {
        Error = ERROR_INVALID_DATA;
        goto Cleanup;
    }

    /* Native partmgr may not implement the volume-manager extent IOCTL. */
    if (DeviceIoControl(VolumeHandle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                        NULL, 0, Extents, sizeof(ExtentsBuffer), &BytesReturned, NULL))
    {
        if (BytesReturned < FIELD_OFFSET(VOLUME_DISK_EXTENTS, Extents) + sizeof(DISK_EXTENT) ||
            Extents->NumberOfDiskExtents != 1 ||
            Extents->Extents[0].DiskNumber != DeviceNumber.DeviceNumber ||
            Extents->Extents[0].StartingOffset.QuadPart != VolumePartition.StartingOffset.QuadPart ||
            Extents->Extents[0].ExtentLength.QuadPart != VolumePartition.PartitionLength.QuadPart)
        {
            Error = ERROR_NOT_SUPPORTED;
            goto Cleanup;
        }
    }
    else
    {
        Error = GetLastError();
        if (Error != ERROR_INVALID_FUNCTION && Error != ERROR_NOT_SUPPORTED &&
            Error != ERROR_CALL_NOT_IMPLEMENTED && Error != ERROR_INVALID_PARAMETER)
            goto Cleanup;
        Error = ERROR_SUCCESS;
    }

    if (FAILED(StringCchPrintfW(DiskPath, _countof(DiskPath),
                                L"\\\\.\\PhysicalDrive%lu", DeviceNumber.DeviceNumber)))
    {
        Error = ERROR_INVALID_NAME;
        goto Cleanup;
    }

    DiskHandle = CreateFileW(DiskPath, 0,
                             FILE_SHARE_READ | FILE_SHARE_WRITE,
                             NULL, OPEN_EXISTING, 0, NULL);
    if (DiskHandle == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        goto Cleanup;
    }

    if (!DeviceIoControl(DiskHandle, IOCTL_DISK_GET_DRIVE_LAYOUT_EX,
                         NULL, 0, Layout, sizeof(LayoutBuffer),
                         &BytesReturned, NULL))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    if (BytesReturned < FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
    {
        Error = ERROR_INVALID_DATA;
        goto Cleanup;
    }

    if (Layout->PartitionCount >
        (BytesReturned - FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) /
            sizeof(PARTITION_INFORMATION_EX))
    {
        Error = ERROR_INVALID_DATA;
        goto Cleanup;
    }

    for (Index = 0; Index < Layout->PartitionCount; ++Index)
    {
        const PARTITION_INFORMATION_EX *Entry = &Layout->PartitionEntry[Index];

        if (Entry->PartitionNumber == DeviceNumber.PartitionNumber &&
            Entry->PartitionStyle == VolumePartition.PartitionStyle &&
            Entry->PartitionStyle == Layout->PartitionStyle &&
            Entry->StartingOffset.QuadPart == VolumePartition.StartingOffset.QuadPart &&
            Entry->PartitionLength.QuadPart == VolumePartition.PartitionLength.QuadPart &&
            (Entry->PartitionStyle != PARTITION_STYLE_GPT ||
             IsEqualGUID(&Entry->Gpt.PartitionId, &VolumePartition.Gpt.PartitionId)))
        {
            if (Found)
            {
                Error = ERROR_INVALID_DATA;
                goto Cleanup;
            }
            ZeroMemory(aPart, sizeof(*aPart));
            aPart->DiskNumber = DeviceNumber.DeviceNumber;
            aPart->PartitionNumber = Entry->PartitionNumber;
            aPart->StartingOffset = Entry->StartingOffset;
            aPart->PartitionStyle = Entry->PartitionStyle;

            if (Entry->PartitionStyle == PARTITION_STYLE_MBR)
            {
                aPart->MbrSignature = Layout->Mbr.Signature;
                if (aPart->MbrSignature == 0)
                {
                    Error = ERROR_INVALID_DATA;
                    goto Cleanup;
                }
            }
            else if (Entry->PartitionStyle == PARTITION_STYLE_GPT)
            {
                aPart->GptDiskId = Layout->Gpt.DiskId;
                aPart->GptPartitionId = Entry->Gpt.PartitionId;
                if (IsEqualGUID(&aPart->GptDiskId, &ZeroGuid) ||
                    IsEqualGUID(&aPart->GptPartitionId, &ZeroGuid))
                {
                    Error = ERROR_INVALID_DATA;
                    goto Cleanup;
                }
            }
            else
            {
                Error = ERROR_NOT_SUPPORTED;
                goto Cleanup;
            }

            Found = TRUE;
        }
    }

    if (!Found)
        Error = ERROR_NOT_FOUND;

Cleanup:
    if (DiskHandle != INVALID_HANDLE_VALUE)
        CloseHandle(DiskHandle);
    CloseHandle(VolumeHandle);

    if (!Found || Error != ERROR_SUCCESS)
    {
        SetLastError(Error != ERROR_SUCCESS ? Error : ERROR_NOT_FOUND);
        return FALSE;
    }

    return TRUE;
}

VOID
Usage(VOID)
{
    wprintf(L"BCDBOOT - Boot environment deployment tool\n\n"
            L"Usage: bcdboot <Windows-directory> /s <system-volume> [/f BIOS|UEFI|ALL] [/v]\n\n"
            L"  <Windows-directory>  Installed system root (for example C:\\WINNT)\n"
            L"  /s <volume>          Destination system volume (for example S:)\n"
            L"  /f <firmware>        BIOS, UEFI, or ALL (default: GPT=UEFI, MBR=BIOS)\n"
            L"  /v                   Display copied files and resolved partition identity\n"
            L"  /?                   Display this help\n\n"
            L"The command deploys the staged Boot\\PCAT or Boot\\EFI files and a BCD store. It does not format\n"
            L"the destination, write a partition boot sector, or modify firmware NVRAM.\n");
}

BOOL
JoinPath(WCHAR *Buffer, SIZE_T cchBuffer, PCWSTR Left, PCWSTR Right)
{
    SIZE_T cchLeft = wcslen(Left);
    PCWSTR Separator = (cchLeft && (Left[cchLeft - 1] == L'\\' ||
                                    Left[cchLeft - 1] == L'/')) ? L"" : L"\\";
    return SUCCEEDED(StringCchPrintfW(Buffer, cchBuffer, L"%s%s%s",
                                      Left, Separator, Right));
}

BOOL
EnsureDirectory(PCWSTR Path)
{
    WCHAR Buffer[MAX_PATH * 4];
    WCHAR *p;

    if (wcslen(Path) >= _countof(Buffer))
        return FALSE;
    wcscpy(Buffer, Path);

    /* The destination is a volume-rooted path (for example S:\Boot). */
    for (p = Buffer + 3; *p; ++p)
    {
        if (*p == L'\\' || *p == L'/')
        {
            WCHAR Saved = *p;
            *p = UNICODE_NULL;
            if (!CreateDirectoryW(Buffer, NULL) &&
                GetLastError() != ERROR_ALREADY_EXISTS)
                return FALSE;
            *p = Saved;
        }
    }
    if (!CreateDirectoryW(Buffer, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        return FALSE;
    return TRUE;
}

BOOL
CopyBootFile(PCWSTR SourceRoot, PCWSTR SourceRelative,
             PCWSTR DestinationRoot, PCWSTR DestinationRelative, BOOL Verbose)
{
    WCHAR Source[MAX_PATH * 4], Destination[MAX_PATH * 4], Directory[MAX_PATH * 4];
    WCHAR *Slash;

    if (!JoinPath(Source, _countof(Source), SourceRoot, SourceRelative) ||
        !JoinPath(Destination, _countof(Destination), DestinationRoot, DestinationRelative) ||
        wcslen(Destination) >= _countof(Directory))
        return FALSE;

    wcscpy(Directory, Destination);
    Slash = wcsrchr(Directory, L'\\');
    if (Slash && Slash > Directory + 2)
    {
        *Slash = UNICODE_NULL;
        if (!EnsureDirectory(Directory))
        {
            wprintf(L"BCDBOOT: cannot create directory %s (error %lu)\n",
                    Directory, GetLastError());
            return FALSE;
        }
    }

    if (!CopyFileW(Source, Destination, FALSE))
    {
        wprintf(L"BCDBOOT: cannot copy %s to %s (error %lu)\n",
                Source, Destination, GetLastError());
        return FALSE;
    }
    if (Verbose)
        wprintf(L"  %s -> %s\n", Source, Destination);
    return TRUE;
}

/*
 * Validate BCD stores with the same REGF/HBIN parser used by RC95LDR.
 * A successful file copy is not sufficient: a truncated template or an
 * inconsistent hive must never be reported as a usable boot configuration.
 */
BOOL
ValidateBcdStore(PCWSTR Path, BOOL Verbose, BOOL RequireWindowsLoader)
{
    HANDLE File;
    LARGE_INTEGER FileSize;
    BYTE *Image = NULL;
    DWORD BytesRead;
    RC95BCD_HIVE Hive;
    RC95BCD_KEY_INFO Root;
    uint32_t ObjectsCell, BootManagerCell;
    RC95LDR_BCD_BOOT_CANDIDATE *Candidates = NULL;
    size_t CandidateCount = 0;
    RC95LDR_STATUS Status;
    BOOL Success = FALSE;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        wprintf(L"BCDBOOT: cannot open BCD store %s (error %lu)\n",
                Path, GetLastError());
        return FALSE;
    }

    if (!GetFileSizeEx(File, &FileSize) ||
        FileSize.QuadPart < RC95BCD_HIVE_HEADER_SIZE ||
        (ULONGLONG)FileSize.QuadPart > 16u * 1024u * 1024u)
    {
        wprintf(L"BCDBOOT: invalid BCD store size for %s\n", Path);
        goto Cleanup;
    }

    Image = (BYTE *)malloc((SIZE_T)FileSize.QuadPart);
    if (Image == NULL)
    {
        wprintf(L"BCDBOOT: insufficient memory to validate %s\n", Path);
        goto Cleanup;
    }

    if (!ReadFile(File, Image, (DWORD)FileSize.QuadPart, &BytesRead, NULL) ||
        BytesRead != (DWORD)FileSize.QuadPart)
    {
        wprintf(L"BCDBOOT: cannot read BCD store %s (error %lu)\n",
                Path, GetLastError());
        goto Cleanup;
    }

    Status = Rc95BcdOpenHive(Image, (SIZE_T)FileSize.QuadPart, &Hive);
    if (Status == Rc95LdrSuccess)
        Status = Rc95BcdValidateHiveBins(Image, (SIZE_T)FileSize.QuadPart);
    if (Status == Rc95LdrSuccess)
        Status = Rc95BcdGetRootKey(&Hive, &Root);
    if (Status == Rc95LdrSuccess)
        Status = Rc95BcdFindSubKey(&Hive, Root.Cell, "Objects", &ObjectsCell);
    if (Status == Rc95LdrSuccess)
        Status = Rc95BcdFindObject(&Hive, RC95BCD_BOOTMGR_GUID,
                                   &BootManagerCell);

    if (Status == Rc95LdrSuccess && RequireWindowsLoader)
    {
        /* Candidate records own bounded copies of all element payloads. Keep
         * them off the stack and reject stores whose boot order cannot be
         * projected completely by the loader's fixed policy limit. */
        Candidates = (RC95LDR_BCD_BOOT_CANDIDATE *)calloc(
            128u, sizeof(*Candidates));
        if (Candidates == NULL)
            Status = Rc95LdrOutOfMemory;
        else
            Status = Rc95BcdCollectWindowsBootCandidates(
                &Hive, Candidates, 128u, &CandidateCount);
        if (Status == Rc95LdrSuccess && CandidateCount == 0)
            Status = Rc95LdrNotFound;
    }

    if (Status != Rc95LdrSuccess)
    {
        wprintf(L"BCDBOOT: BCD store %s failed RC95LDR validation (status %u)\n",
                Path, (unsigned)Status);
        goto Cleanup;
    }

    if (Verbose)
        wprintf(L"  validated BCD hive and Boot Manager object: %s\n", Path);
    Success = TRUE;

Cleanup:
    if (Candidates != NULL)
        free(Candidates);
    if (Image != NULL)
        free(Image);
    CloseHandle(File);
    return Success;
}


VOID
WriteU32LE(BYTE *Buffer, uint32_t Value)
{
    Buffer[0] = (BYTE)Value;
    Buffer[1] = (BYTE)(Value >> 8);
    Buffer[2] = (BYTE)(Value >> 16);
    Buffer[3] = (BYTE)(Value >> 24);
}

BOOL
GuidText(const GUID *Guid, char Text[39])
{
    int Count;
    if (Guid == NULL || Text == NULL)
        return FALSE;
    Count = _snprintf(Text, 39,
        "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        (unsigned long)Guid->Data1, (unsigned)Guid->Data2,
        (unsigned)Guid->Data3,
        (unsigned)Guid->Data4[0], (unsigned)Guid->Data4[1],
        (unsigned)Guid->Data4[2], (unsigned)Guid->Data4[3],
        (unsigned)Guid->Data4[4], (unsigned)Guid->Data4[5],
        (unsigned)Guid->Data4[6], (unsigned)Guid->Data4[7]);
    if (Count != 38)
    {
        Text[0] = '\0';
        return FALSE;
    }
    return TRUE;
}

/* Encode the BCD partition-device descriptor consumed by RC95LDR. */
BOOL
MakePartitionDevice(const DESTINATION_PARTITION *Partition,
                     BYTE Device[64], DWORD *DeviceLength)
{
    if (Partition == NULL || Device == NULL || DeviceLength == NULL)
        return FALSE;

    ZeroMemory(Device, 64);
    WriteU32LE(Device, 2u); /* BCD partition device */
    WriteU32LE(Device + 4, 0u); /* no additional options */

    if (Partition->PartitionStyle == PARTITION_STYLE_MBR)
    {
        if (Partition->MbrSignature == 0 ||
            Partition->StartingOffset.QuadPart <= 0)
            return FALSE;
        WriteU32LE(Device + 8, Partition->MbrSignature);
        /* BCD stores the MBR partition's byte offset, not its partition
         * number or starting LBA. */
        {
            /*
             * Encode the LARGE_INTEGER as two 32-bit words.  Variable or
             * constant 64-bit shifts pull in __aullshr on this x86 build,
             * whose /NODEFAULTLIB link does not provide that helper.
             */
            DWORD OffsetLow = (DWORD)Partition->StartingOffset.LowPart;
            DWORD OffsetHigh = (DWORD)Partition->StartingOffset.HighPart;

            Device[12] = (BYTE)OffsetLow;
            Device[13] = (BYTE)(OffsetLow >> 8);
            Device[14] = (BYTE)(OffsetLow >> 16);
            Device[15] = (BYTE)(OffsetLow >> 24);
            Device[16] = (BYTE)OffsetHigh;
            Device[17] = (BYTE)(OffsetHigh >> 8);
            Device[18] = (BYTE)(OffsetHigh >> 16);
            Device[19] = (BYTE)(OffsetHigh >> 24);
        }
        *DeviceLength = 20u;
        return TRUE;
    }

    if (Partition->PartitionStyle == PARTITION_STYLE_GPT)
    {
        GUID ZeroGuid;
        ZeroMemory(&ZeroGuid, sizeof(ZeroGuid));
        if (IsEqualGUID(&Partition->GptDiskId, &ZeroGuid) ||
            IsEqualGUID(&Partition->GptPartitionId, &ZeroGuid))
            return FALSE;
        /* Windows GUID memory layout is the on-disk BCD GUID byte layout. */
        CopyMemory(Device + 8, &Partition->GptDiskId, sizeof(GUID));
        CopyMemory(Device + 24, &Partition->GptPartitionId, sizeof(GUID));
        *DeviceLength = 40u;
        return TRUE;
    }

    return FALSE;
}

BOOL
CreateBcdElement(void *Image, SIZE_T Size, void *Scratch,
                 uint32_t ElementsCell,
                 uint32_t ElementId, uint32_t Type,
                 const void *Data, uint32_t Length)
{
    char Name[9];
    uint32_t KeyCell, ValueCell, DataCell;
    _snprintf(Name,sizeof(Name),"%08lx",(unsigned long)ElementId);
    if (Rc95BcdCreateKeyCell(Image,Size,Scratch,Size,ElementsCell,
                             Name,&KeyCell)!=Rc95LdrSuccess)
        return FALSE;
    return Rc95BcdCreateValueCell(Image,Size,Scratch,Size,KeyCell,
                                  "Element",Type,Data,Length,
                                  &ValueCell,&DataCell)==Rc95LdrSuccess;
}

/* Personalize the template's existing loader object on a private staging
 * file. The fixed identifier is shared with Setup; no extra WinPE entry is
 * left in the display order. Reuse the loader's transactional hive helpers. */
BOOL
CreateWindowsLoaderObject(PCWSTR StorePath,
                          const DESTINATION_PARTITION *Partition,
                          PCWSTR SystemRoot,
                          BOOT_MODE Mode, BOOL Verbose, BOOL PreserveSettings)
{
    static const char LoaderGuid[] = "{7619dcc9-fafe-11d9-b411-000476eba25f}";
    static const GUID LoaderId = {0x7619dcc9,0xfafe,0x11d9,{0xb4,0x11,0x00,0x04,0x76,0xeb,0xa2,0x5f}};
    static const WCHAR Options[] = L"/FASTDETECT";
    static const WCHAR Name[] = L"Republic of CATV 95";
    const DWORD WinPe = 0;
    HANDLE File = INVALID_HANDLE_VALUE;
    LARGE_INTEGER FileSize;
    BYTE *Image = NULL, *Scratch = NULL;
    SIZE_T Capacity, Size, ScratchSize;
    DWORD Read, Written, DeviceLength;
    BYTE Device[64];
    WCHAR LoaderPath[MAX_PATH * 4];
    RC95BCD_HIVE Hive;
    uint32_t Manager, Loader;
    BOOL Success = FALSE;

    if (!MakePartitionDevice(Partition, Device, &DeviceLength) ||
        FAILED(StringCchPrintfW(LoaderPath, _countof(LoaderPath),
            L"%s\\System32\\%s", SystemRoot,
            Mode == BootModeUefi ? L"winload.efi" : L"winload.exe")))
        return FALSE;

    File = CreateFileW(StorePath, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        goto Cleanup;
    if (!GetFileSizeEx(File, &FileSize) ||
        FileSize.QuadPart < RC95BCD_HIVE_HEADER_SIZE ||
        FileSize.QuadPart > 16u * 1024u * 1024u)
        goto Cleanup;
    Size = (SIZE_T)FileSize.QuadPart;
    Capacity = Size + 0x10000u;
    ScratchSize = Capacity * 2u;
    Image = (BYTE *)calloc(1, Capacity);
    Scratch = (BYTE *)malloc(ScratchSize);
    if (!Image || !Scratch ||
        !ReadFile(File, Image, (DWORD)Size, &Read, NULL) || Read != Size)
        goto Cleanup;
    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;
    if (Rc95BcdOpenHive(Image, Size, &Hive) != Rc95LdrSuccess ||
        Rc95BcdValidateHiveBins(Image, Size) != Rc95LdrSuccess ||
        Rc95BcdGrowHiveBins(Image, Capacity, Scratch, ScratchSize,
                          0x10000u, &Size) != Rc95LdrSuccess ||
        Rc95BcdOpenHive(Image, Size, &Hive) != Rc95LdrSuccess ||
        Rc95BcdFindObject(&Hive, RC95BCD_BOOTMGR_GUID, &Manager) != Rc95LdrSuccess ||
        Rc95BcdFindObject(&Hive, LoaderGuid, &Loader) != Rc95LdrSuccess)
        goto Cleanup;

#define SET_ELEMENT(Id, Data, Length) \
    (Rc95BcdUpsertElement(Image, Size, Scratch, ScratchSize, Loader, \
                          (Id), (Data), (uint32_t)(Length)) == Rc95LdrSuccess)
    if (!SET_ELEMENT(0x11000001u, Device, DeviceLength) ||
        !SET_ELEMENT(0x21000001u, Device, DeviceLength) ||
        !SET_ELEMENT(0x12000002u, LoaderPath, (wcslen(LoaderPath) + 1u) * sizeof(WCHAR)) ||
        !SET_ELEMENT(0x22000002u, SystemRoot, (wcslen(SystemRoot) + 1u) * sizeof(WCHAR)) ||
        !SET_ELEMENT(0x26000022u, &WinPe, sizeof(WinPe)) ||
        (!PreserveSettings &&
         (!SET_ELEMENT(0x12000030u, Options, sizeof(Options)) ||
          !SET_ELEMENT(0x12000004u, Name, sizeof(Name)) ||
          Rc95BcdSetBootManagerSelection(Image, Size, Scratch, ScratchSize,
                                        Manager, (const uint8_t *)&LoaderId) != Rc95LdrSuccess)) ||
        Rc95BcdValidateHiveBins(Image, Size) != Rc95LdrSuccess)
        goto Cleanup;
#undef SET_ELEMENT

    File = CreateFileW(StorePath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE ||
        !WriteFile(File, Image, (DWORD)Size, &Written, NULL) ||
        Written != Size || !FlushFileBuffers(File))
        goto Cleanup;
    Success = TRUE;
    if (Verbose)
        wprintf(L"  Personalized BCD template for %s\n", SystemRoot);

Cleanup:
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    free(Image);
    free(Scratch);
    return Success;
}

BOOL
CopyBcdTemplate(PCWSTR WindowsDirectory,
                PCWSTR SourceRelative,
                PCWSTR SystemVolume,
                PCWSTR DestinationRelative,
                const DESTINATION_PARTITION *Partition,
                PCWSTR SystemRoot,
                BOOT_MODE Mode, BOOL Verbose)
{
    WCHAR Source[MAX_PATH * 4], Destination[MAX_PATH * 4];
    WCHAR Directory[MAX_PATH * 4], Temp[MAX_PATH];
    WCHAR *Slash;
    BOOL Success = FALSE;
    PCWSTR Seed;
    DWORD Attributes;

    if (!JoinPath(Source, _countof(Source), WindowsDirectory, SourceRelative) ||
        !JoinPath(Destination, _countof(Destination), SystemVolume, DestinationRelative) ||
        FAILED(StringCchCopyW(Directory, _countof(Directory), Destination)))
        return FALSE;

    Slash = wcsrchr(Directory, L'\\');
    if (!Slash)
        return FALSE;
    *Slash = UNICODE_NULL;
    if (!EnsureDirectory(Directory) ||
        !GetTempFileNameW(Directory, L"BCD", 0, Temp))
        return FALSE;

    /* Preserve other objects in a valid existing CATV store. Never replace
       an unreadable or unrecognized existing store with the template. */
    Attributes = GetFileAttributesW(Destination);
    Seed = Source;
    if (Attributes != INVALID_FILE_ATTRIBUTES)
        Seed = Destination;
    else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
    {
        DeleteFileW(Temp);
        return FALSE;
    }

    /* Do not publish an unpersonalized seed or replace a store on failure. */
    if (CopyFileW(Seed, Temp, FALSE) &&
        SetFileAttributesW(Temp, FILE_ATTRIBUTE_NORMAL) &&
        ValidateBcdStore(Temp, Verbose, FALSE) &&
        CreateWindowsLoaderObject(Temp, Partition, SystemRoot, Mode, Verbose, Seed == Destination) &&
        ValidateBcdStore(Temp, Verbose, TRUE) &&
        MoveFileExW(Temp, Destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        Success = TRUE;
    if (!Success)
    {
        wprintf(L"BCDBOOT: failed to deploy BCD template to %s (error %lu)\n",
                Destination, GetLastError());
        DeleteFileW(Temp);
    }
    return Success;
}

int
wmain(int argc, WCHAR **argv)
{
    WCHAR WindowsDirectory[MAX_PATH * 4] = L"";
    WCHAR SystemVolume[MAX_PATH * 4] = L"";
    BOOT_MODE Mode = BootModeAll;
    BOOL ModeSpecified = FALSE;
    BOOL Verbose = FALSE;
    int i;
    BOOL Success = TRUE;
    DESTINATION_PARTITION DestinationPartition, OsPartition;
    WCHAR FullWindowsDirectory[MAX_PATH * 4], VolumeRoot[MAX_PATH * 4];
    WCHAR SystemRoot[MAX_PATH * 4];
    DWORD FullLength;
    SIZE_T RootLength;

    if (argc < 2 || wcscmp(argv[1], L"/?") == 0 ||
        wcscmp(argv[1], L"-?") == 0)
    {
        Usage();
        return argc < 2 ? 1 : 0;
    }

    if (wcslen(argv[1]) >= _countof(WindowsDirectory))
        return 1;
    wcscpy(WindowsDirectory, argv[1]);

    for (i = 2; i < argc; ++i)
    {
        if (_wcsicmp(argv[i], L"/s") == 0 && i + 1 < argc)
        {
            if (wcslen(argv[++i]) >= _countof(SystemVolume))
                return 1;
            wcscpy(SystemVolume, argv[i]);
        }
        else if (_wcsicmp(argv[i], L"/f") == 0 && i + 1 < argc)
        {
            PCWSTR Value = argv[++i];
            ModeSpecified = TRUE;
            if (_wcsicmp(Value, L"BIOS") == 0)
                Mode = BootModeBios;
            else if (_wcsicmp(Value, L"UEFI") == 0)
                Mode = BootModeUefi;
            else if (_wcsicmp(Value, L"ALL") == 0)
                Mode = BootModeAll;
            else
            {
                fwprintf(stderr, L"BCDBOOT: invalid firmware type: %s\n", Value);
                return 1;
            }
        }
        else if (_wcsicmp(argv[i], L"/v") == 0)
            Verbose = TRUE;
        else
        {
            fwprintf(stderr, L"BCDBOOT: unknown or incomplete option: %s\n", argv[i]);
            Usage();
            return 1;
        }
    }

    if ((wcslen(SystemVolume) != 2 && wcslen(SystemVolume) != 3) ||
        !((SystemVolume[0] >= L'A' && SystemVolume[0] <= L'Z') ||
          (SystemVolume[0] >= L'a' && SystemVolume[0] <= L'z')) ||
        SystemVolume[1] != L':' ||
        (SystemVolume[2] && SystemVolume[2] != L'\\'))
    {
        fwprintf(stderr, L"BCDBOOT: /s <system-volume> is required.\n");
        return 1;
    }

    SystemVolume[2] = L'\\';
    SystemVolume[3] = UNICODE_NULL;
    if (GetDriveTypeW(SystemVolume) != DRIVE_FIXED &&
        GetDriveTypeW(SystemVolume) != DRIVE_REMOVABLE)
        return 1;

    if (!ResolveDestinationPartition(SystemVolume, &DestinationPartition))
    {
        fwprintf(stderr, L"BCDBOOT: cannot resolve %s to one MBR/GPT partition (error %lu).\n",
                 SystemVolume, GetLastError());
        return 1;
    }

    if (!ModeSpecified)
        Mode = DestinationPartition.PartitionStyle == PARTITION_STYLE_GPT ? BootModeUefi : BootModeBios;

    /* /s selects where the boot files go, not which partition contains the OS. */
    FullLength = GetFullPathNameW(WindowsDirectory, _countof(FullWindowsDirectory),
                                 FullWindowsDirectory, NULL);
    if (!FullLength || FullLength >= _countof(FullWindowsDirectory) ||
        !GetVolumePathNameW(FullWindowsDirectory, VolumeRoot, _countof(VolumeRoot)) ||
        !ResolveDestinationPartition(FullWindowsDirectory, &OsPartition))
    {
        fwprintf(stderr, L"BCDBOOT: cannot resolve the installed OS partition.\n");
        return 1;
    }
    RootLength = wcslen(VolumeRoot);
    if (!RootLength || _wcsnicmp(FullWindowsDirectory, VolumeRoot, RootLength) ||
        !FullWindowsDirectory[RootLength] ||
        FAILED(StringCchPrintfW(SystemRoot, _countof(SystemRoot), L"\\%s",
                                FullWindowsDirectory + RootLength)))
        return 1;
    while (wcslen(SystemRoot) > 1 && SystemRoot[wcslen(SystemRoot) - 1] == L'\\')
        SystemRoot[wcslen(SystemRoot) - 1] = UNICODE_NULL;

    if (Verbose)
    {
        wprintf(L"Destination: disk %lu, partition %lu, offset %I64u, ",
                DestinationPartition.DiskNumber,
                DestinationPartition.PartitionNumber,
                (unsigned __int64)DestinationPartition.StartingOffset.QuadPart);
        if (DestinationPartition.PartitionStyle == PARTITION_STYLE_MBR)
            wprintf(L"MBR signature %08lx\n", DestinationPartition.MbrSignature);
        else
            wprintf(L"GPT disk/partition GUID identity resolved\n");
    }

    /* The WIM stages firmware-specific binaries and templates under WINNT\Boot.
       Validate all selected source files before copying either firmware family. */
    {
        static const PCWSTR BiosFiles[] = {
            L"Boot\\PCAT\\rc95ldr.sys", L"Boot\\PCAT\\winload.exe",
            L"Boot\\PCAT\\BCD-Template"
        };
        static const PCWSTR EfiFiles[] = {
            L"Boot\\EFI\\rc95ldr.efi", L"Boot\\EFI\\bootmgfw.efi",
            L"Boot\\EFI\\winload.efi", L"Boot\\EFI\\BCD-Template"
        };
        WCHAR Path[MAX_PATH * 4], Fs[32];
        unsigned j, Group;
        for (Group = 0; Group < 2; ++Group)
        {
            const PCWSTR *Files = Group ? EfiFiles : BiosFiles;
            unsigned Count = Group ? _countof(EfiFiles) : _countof(BiosFiles);
            if ((Group && Mode == BootModeBios) || (!Group && Mode == BootModeUefi))
                continue;
            if (Group && (!GetVolumeInformationW(SystemVolume, NULL, 0, NULL, NULL,
                                                  NULL, Fs, _countof(Fs)) ||
                          (_wcsicmp(Fs, L"FAT") && _wcsicmp(Fs, L"FAT32"))))
            {
                fwprintf(stderr, L"BCDBOOT: UEFI requires a FAT system volume.\n");
                return 1;
            }
            for (j = 0; j < Count; ++j)
            {
                DWORD Attributes;
                if (!JoinPath(Path, _countof(Path), FullWindowsDirectory, Files[j]))
                    return 1;
                Attributes = GetFileAttributesW(Path);
                if (Attributes == INVALID_FILE_ATTRIBUTES || (Attributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    fwprintf(stderr, L"BCDBOOT: missing staged boot file %s\n", Path);
                    return 1;
                }
                if (j == Count - 1 && !ValidateBcdStore(Path, Verbose, FALSE))
                    return 1;
            }
        }
    }

    if (Mode == BootModeBios || Mode == BootModeAll)
    {
        if (!CopyBootFile(FullWindowsDirectory, L"Boot\\PCAT\\winload.exe",
                          FullWindowsDirectory, L"System32\\winload.exe", Verbose) ||
            !CopyBootFile(FullWindowsDirectory, L"Boot\\PCAT\\rc95ldr.sys",
                          SystemVolume, L"rc95ldr.sys", Verbose) ||
            !CopyBcdTemplate(FullWindowsDirectory, L"Boot\\PCAT\\BCD-Template",
                             SystemVolume, L"Boot\\BCD", &OsPartition, SystemRoot, BootModeBios, Verbose))
            Success = FALSE;
    }

    if (Success && (Mode == BootModeUefi || Mode == BootModeAll))
    {
        static const PCWSTR OptionalEfi[] = { L"veneer.efi", L"mkbtrfs.efi" };
        WCHAR Source[128], Destination[128], Path[MAX_PATH * 4];
        unsigned j;
        if (!CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\winload.efi",
                          FullWindowsDirectory, L"System32\\winload.efi", Verbose) ||
            !CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\bootmgfw.efi",
                          SystemVolume, L"EFI\\catv95\\Boot\\bootmgfw.efi", Verbose) ||
            !CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\rc95ldr.efi",
                          SystemVolume, L"EFI\\catv95\\Boot\\rc95ldr.efi", Verbose) ||
            !CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\rc95ldr.efi",
                          SystemVolume, L"EFI\\rc95ldr\\rc95ldr.efi", Verbose) ||
            !CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\winload.efi",
                          SystemVolume, L"EFI\\rc95ldr\\winload.efi", Verbose))
            Success = FALSE;
#if defined(_M_AMD64) || defined(_M_IX86)
        /* Do not overwrite an existing removable-media boot manager. */
        if (Success)
        {
#ifdef _M_AMD64
            PCWSTR Fallback = L"EFI\\Boot\\bootx64.efi";
#else
            PCWSTR Fallback = L"EFI\\Boot\\bootia32.efi";
#endif
            if (!JoinPath(Path, _countof(Path), SystemVolume, Fallback))
                Success = FALSE;
            else if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
            {
                DWORD Error = GetLastError();
                if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
                    Success = CopyBootFile(FullWindowsDirectory, L"Boot\\EFI\\rc95ldr.efi",
                                           SystemVolume, Fallback, Verbose);
                else
                    Success = FALSE;
            }
        }
#endif
        for (j = 0; Success && j < _countof(OptionalEfi); ++j)
        {
            if (FAILED(StringCchPrintfW(Source, _countof(Source), L"Boot\\EFI\\%s", OptionalEfi[j])) ||
                FAILED(StringCchPrintfW(Destination, _countof(Destination), L"EFI\\rc95ldr\\%s", OptionalEfi[j])) ||
                !JoinPath(Path, _countof(Path), FullWindowsDirectory, Source))
                Success = FALSE;
            else if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
                Success = CopyBootFile(FullWindowsDirectory, Source, SystemVolume, Destination, Verbose);
        }
        if (Success)
            Success = CopyBcdTemplate(FullWindowsDirectory, L"Boot\\EFI\\BCD-Template",
                                      SystemVolume, L"EFI\\catv95\\Boot\\BCD",
                                      &OsPartition, SystemRoot, BootModeUefi, Verbose);
    }

    if (!Success)
        return 1;
    wprintf(L"BCDBOOT: boot files copied successfully.\n");
    return 0;
}
