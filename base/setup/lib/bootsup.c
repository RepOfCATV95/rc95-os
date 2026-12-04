/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bootloader support functions
 * COPYRIGHT:   ...
 *              Copyright 2017-2024 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

#include <ntddstor.h> // For STORAGE_DEVICE_NUMBER

#include "bldrsup.h"
#include "devutils.h"
#include "filesup.h"
#include "partlist.h"
#include "bootcode.h"
#include "fsutil.h"
#include "rc95bcddevice.h"

#include "setuplib.h"

#include "bootsup.h"

#define NDEBUG
#include <debug.h>

/*
 * BIG FIXME!!
 * ===========
 *
 * bootsup.c can deal with MBR code (actually it'll have at some point
 * to share or give it to partlist.c, because when we'll support GPT disks,
 * things will change a bit).
 * The BIOS install path now updates an existing BCD store and installs
 * RC95LDR/WINLOAD payloads; legacy NTLDR discovery remains separate.
 */

/* FUNCTIONS ****************************************************************/

static VOID
TrimTrailingPathSeparators_UStr(
    IN OUT PUNICODE_STRING UnicodeString)
{
    while (UnicodeString->Length >= sizeof(WCHAR) &&
           UnicodeString->Buffer[UnicodeString->Length / sizeof(WCHAR) - 1] == OBJ_NAME_PATH_SEPARATOR)
    {
        UnicodeString->Length -= sizeof(WCHAR);
    }
}

static BOOLEAN
IsThereAValidBootSector(
    _In_ PCWSTR DevicePath)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    HANDLE DeviceHandle;
    UCHAR BootSector[SECTORSIZE];
    UNICODE_STRING DeviceName;

    RtlInitUnicodeString(&DeviceName, DevicePath);
    Status = pOpenDeviceEx_UStr(&DeviceName, &DeviceHandle,
                                GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        return FALSE;

    FileOffset.QuadPart = 0;
    Status = NtReadFile(DeviceHandle, NULL, NULL, NULL, &IoStatusBlock,
                        BootSector, sizeof(BootSector), &FileOffset, NULL);
    NtClose(DeviceHandle);
    return NT_SUCCESS(Status) &&
           IoStatusBlock.Information == sizeof(BootSector) &&
           BootSector[510] == 0x55 && BootSector[511] == 0xAA;
}

static NTSTATUS
SaveBootSector(
    _In_ PCWSTR DevicePath,
    _In_ PCWSTR FilePath,
    _In_ ULONG Length)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING DeviceName, FileName;
    HANDLE DeviceHandle = NULL, FileHandle = NULL;
    PVOID Buffer = NULL;

    if (Length == 0 || (Length % SECTORSIZE) != 0)
        return STATUS_INVALID_PARAMETER;

    Buffer = RtlAllocateHeap(ProcessHeap, 0, Length);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitUnicodeString(&DeviceName, DevicePath);
    Status = pOpenDeviceEx_UStr(&DeviceName, &DeviceHandle,
                                GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    FileOffset.QuadPart = 0;
    Status = NtReadFile(DeviceHandle, NULL, NULL, NULL, &IoStatusBlock,
                        Buffer, Length, &FileOffset, NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    if (IoStatusBlock.Information != Length)
    {
        Status = STATUS_END_OF_FILE;
        goto Cleanup;
    }

    RtlInitUnicodeString(&FileName, FilePath);
    InitializeObjectAttributes(&ObjectAttributes, &FileName,
                               OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&FileHandle,
                          GENERIC_WRITE | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatusBlock,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          0,
                          FILE_OVERWRITE_IF,
                          FILE_SYNCHRONOUS_IO_NONALERT,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    FileOffset.QuadPart = 0;
    Status = NtWriteFile(FileHandle, NULL, NULL, NULL, &IoStatusBlock,
                         Buffer, Length, &FileOffset, NULL);
    if (NT_SUCCESS(Status) && IoStatusBlock.Information != Length)
        Status = STATUS_DISK_FULL;

Cleanup:
    if (FileHandle)
        NtClose(FileHandle);
    if (DeviceHandle)
        NtClose(DeviceHandle);
    if (Buffer)
        RtlFreeHeap(ProcessHeap, 0, Buffer);
    return Status;
}

static NTSTATUS
InstallBootCodeToDisk(
    _In_ PCWSTR SourcePath,
    _In_ PCWSTR DestinationDevicePath,
    _In_ PFS_INSTALL_BOOTCODE InstallCallback)
{
    NTSTATUS Status;
    HANDLE DeviceHandle;
    UNICODE_STRING DeviceName;

    RtlInitUnicodeString(&DeviceName, DestinationDevicePath);
    Status = pOpenDeviceEx_UStr(&DeviceName, &DeviceHandle,
                                GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = InstallCallback(SourcePath, DeviceHandle, DeviceHandle);
    NtClose(DeviceHandle);
    return Status;
}

static NTSTATUS
InstallRegularMbrBootCode(
    _In_ PCWSTR SourcePath,
    _In_ HANDLE DiskHandle,
    _In_ HANDLE RootPartition)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    UNICODE_STRING SourceName;
    BOOTCODE OriginalMbr = {0};
    BOOTCODE NewMbr = {0};

    UNREFERENCED_PARAMETER(RootPartition);

    Status = ReadBootCodeByHandle(&OriginalMbr, DiskHandle, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&SourceName, SourcePath);
    Status = ReadBootCodeFromFile(&NewMbr, &SourceName, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    RtlCopyMemory((PUCHAR)NewMbr.BootCode + 0x1B8,
                  (PUCHAR)OriginalMbr.BootCode + 0x1B8,
                  SECTORSIZE - 0x1B8);
    FileOffset.QuadPart = 0;
    Status = NtWriteFile(DiskHandle, NULL, NULL, NULL, &IoStatusBlock,
                         NewMbr.BootCode, NewMbr.Length,
                         &FileOffset, NULL);
    if (NT_SUCCESS(Status) && IoStatusBlock.Information != NewMbr.Length)
        Status = STATUS_DISK_FULL;

Cleanup:
    FreeBootCode(&NewMbr);
    FreeBootCode(&OriginalMbr);
    return Status;
}


static
NTSTATUS
InstallVeneerImageInMbrGap(
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCWSTR DestinationDevicePathBuffer)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    WCHAR SourcePath[MAX_PATH];
    UNICODE_STRING DeviceName;
    HANDLE DiskHandle = NULL;
    PDRIVE_LAYOUT_INFORMATION_EX DriveLayout = NULL;
    ULONG LayoutSize = 64u * 1024u;
    ULONG PartitionIndex;
    ULONGLONG FirstPartitionOffset = ~(ULONGLONG)0;
    UCHAR ExistingSector[SECTORSIZE];
    BOOTCODE VeneerImage = {0};
    static const UCHAR ZeroSector[SECTORSIZE] = {0};
    USHORT EntryOffset;
    UNICODE_STRING SourceName;
    SIZE_T PartitionArrayBytes;

    CombinePaths(SourcePath, ARRAYSIZE(SourcePath), 2,
                 SourceRootPath->Buffer, L"\\loader\\veneer.exe");
    RtlInitUnicodeString(&SourceName, SourcePath);
    RtlInitUnicodeString(&DeviceName, DestinationDevicePathBuffer);

    Status = ReadBootCodeFromFile(&VeneerImage, &SourceName, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    if (VeneerImage.Length != SECTORSIZE ||
        *(PULONG)VeneerImage.BootCode != 0x31524E56)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Cleanup;
    }

    EntryOffset = *(PUSHORT)((PUCHAR)VeneerImage.BootCode + sizeof(ULONG));
    if (EntryOffset < sizeof(ULONG) + sizeof(USHORT) ||
        EntryOffset >= VeneerImage.Length)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Cleanup;
    }

    Status = pOpenDeviceEx_UStr(&DeviceName, &DiskHandle,
                                GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    DriveLayout = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, LayoutSize);
    if (!DriveLayout)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    Status = NtDeviceIoControlFile(DiskHandle,
                                  NULL, NULL, NULL,
                                  &IoStatusBlock,
                                  IOCTL_DISK_GET_DRIVE_LAYOUT_EX,
                                  NULL, 0,
                                  DriveLayout, LayoutSize);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (DriveLayout->PartitionStyle != PARTITION_STYLE_MBR)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (IoStatusBlock.Information <
        FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
    {
        Status = STATUS_INFO_LENGTH_MISMATCH;
        goto Cleanup;
    }

    PartitionArrayBytes = IoStatusBlock.Information -
        FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry);
    if (DriveLayout->PartitionCount >
        PartitionArrayBytes / sizeof(PARTITION_INFORMATION_EX))
    {
        Status = STATUS_INFO_LENGTH_MISMATCH;
        goto Cleanup;
    }

    for (PartitionIndex = 0;
         PartitionIndex < DriveLayout->PartitionCount;
         ++PartitionIndex)
    {
        const PARTITION_INFORMATION_EX *Partition =
            &DriveLayout->PartitionEntry[PartitionIndex];

        if (Partition->StartingOffset.QuadPart < 0)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }
        if (Partition->PartitionLength.QuadPart > 0 &&
            (ULONGLONG)Partition->StartingOffset.QuadPart < FirstPartitionOffset)
        {
            FirstPartitionOffset = (ULONGLONG)Partition->StartingOffset.QuadPart;
        }
    }

    /* Sector 1 is reserved for the one-sector VNR1 image. */
    if (FirstPartitionOffset == ~(ULONGLONG)0)
    {
        Status = STATUS_NOT_FOUND;
        goto Cleanup;
    }
    if (FirstPartitionOffset < 2ull * SECTORSIZE)
    {
        Status = STATUS_DISK_FULL;
        goto Cleanup;
    }

    FileOffset.QuadPart = SECTORSIZE;
    Status = NtReadFile(DiskHandle, NULL, NULL, NULL, &IoStatusBlock,
                        ExistingSector, sizeof(ExistingSector),
                        &FileOffset, NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    if (IoStatusBlock.Information != sizeof(ExistingSector))
    {
        Status = STATUS_END_OF_FILE;
        goto Cleanup;
    }

    if (RtlCompareMemory(ExistingSector, VeneerImage.BootCode,
                        sizeof(ExistingSector)) != sizeof(ExistingSector))
    {
        if (RtlCompareMemory(ExistingSector, ZeroSector,
                             sizeof(ExistingSector)) != sizeof(ExistingSector))
        {
            DPRINT1("Refusing to overwrite occupied MBR gap sector 1\n");
            Status = STATUS_ACCESS_DENIED;
            goto Cleanup;
        }

        FileOffset.QuadPart = SECTORSIZE;
        Status = NtWriteFile(DiskHandle, NULL, NULL, NULL, &IoStatusBlock,
                             VeneerImage.BootCode, VeneerImage.Length,
                             &FileOffset, NULL);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        if (IoStatusBlock.Information != VeneerImage.Length)
            Status = STATUS_DISK_FULL;
    }

Cleanup:
    if (DriveLayout)
        RtlFreeHeap(ProcessHeap, 0, DriveLayout);
    if (DiskHandle)
        NtClose(DiskHandle);
    FreeBootCode(&VeneerImage);
    return Status;
}

static
NTSTATUS
InstallVeneerMbrBootCode(
    _In_ PCWSTR SrcPath,
    _In_ HANDLE DstPath,
    _In_ HANDLE RootPartition)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    UNICODE_STRING SourceName;
    BOOTCODE OriginalMbr = {0};
    BOOTCODE NewMbr = {0};

    UNREFERENCED_PARAMETER(RootPartition);

    Status = ReadBootCodeByHandle(&OriginalMbr, DstPath, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&SourceName, SrcPath);
    Status = ReadBootCodeFromFile(&NewMbr, &SourceName, SECTORSIZE);
    if (!NT_SUCCESS(Status))
    {
        FreeBootCode(&OriginalMbr);
        return Status;
    }

    /* Preserve the disk signature, reserved word, partition table and marker. */
    RtlCopyMemory((PUCHAR)NewMbr.BootCode + 0x1B8,
                  (PUCHAR)OriginalMbr.BootCode + 0x1B8,
                  SECTORSIZE - 0x1B8);
    *(PULONG)((PUCHAR)NewMbr.BootCode + 0x1B0) = 1;
    *(PUSHORT)((PUCHAR)NewMbr.BootCode + 0x1B4) = 1;
    *(PUSHORT)((PUCHAR)NewMbr.BootCode + 0x1B6) = 0;

    FileOffset.QuadPart = 0;
    Status = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                         NewMbr.BootCode, NewMbr.Length,
                         &FileOffset, NULL);
    if (NT_SUCCESS(Status) && IoStatusBlock.Information != NewMbr.Length)
        Status = STATUS_DISK_FULL;

    FreeBootCode(&NewMbr);
    FreeBootCode(&OriginalMbr);
    return Status;
}

static
NTSTATUS
InstallMbrBootCodeToDisk(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCWSTR DestinationDevicePathBuffer,
    _In_ PCWSTR FileSystemName)
{
    NTSTATUS Status;
    WCHAR SourceMbrPathBuffer[MAX_PATH];
    WCHAR DstPath[MAX_PATH];
    PFS_INSTALL_BOOTCODE InstallMbrCallback = InstallRegularMbrBootCode;
    BOOLEAN IsBtrfs = (_wcsicmp(FileSystemName, L"BTRFS") == 0);

#if 0
    /*
     * The DestinationDevicePathBuffer parameter has been built with
     * the following instruction by the caller; I'm not yet sure whether
     * I actually want this function to build the path instead, hence
     * I keep this code here but disabled for now...
     */
    WCHAR DestinationDevicePathBuffer[MAX_PATH];
    RtlStringCchPrintfW(DestinationDevicePathBuffer, ARRAYSIZE(DestinationDevicePathBuffer),
                        L"\\Device\\Harddisk%d\\Partition0",
                        DiskNumber);
#endif

    if (IsBtrfs)
    {
        Status = InstallVeneerImageInMbrGap(SourceRootPath,
                                            DestinationDevicePathBuffer);
        if (!NT_SUCCESS(Status))
            return Status;

        CombinePaths(SourceMbrPathBuffer, ARRAYSIZE(SourceMbrPathBuffer), 2,
                     SourceRootPath->Buffer, L"\\loader\\veneer_mbr.bin");
        InstallMbrCallback = InstallVeneerMbrBootCode;
    }
    else
    {
        CombinePaths(SourceMbrPathBuffer, ARRAYSIZE(SourceMbrPathBuffer), 2,
                     SourceRootPath->Buffer, L"\\loader\\regular_mbr.bin");
    }

    if (IsThereAValidBootSector(DestinationDevicePathBuffer))
    {
        /* Save current MBR */
        CombinePaths(DstPath, ARRAYSIZE(DstPath), 2,
                     SystemRootPath->Buffer, L"mbr.old");

        DPRINT1("Save MBR: %S ==> %S\n", DestinationDevicePathBuffer, DstPath);
        Status = SaveBootSector(DestinationDevicePathBuffer, DstPath, sizeof(PARTITION_SECTOR));
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SaveBootSector() failed (Status %lx)\n", Status);
            // Don't care if we succeeded or not saving the old MBR, just go ahead.
        }
    }

    DPRINT1("Install MBR bootcode: %S ==> %S\n",
            SourceMbrPathBuffer, DestinationDevicePathBuffer);

    /* Install the MBR */
    return InstallBootCodeToDisk(SourceMbrPathBuffer,
                                 DestinationDevicePathBuffer,
                                 InstallMbrCallback);
}

static
NTSTATUS
InstallBootloaderFiles(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath)
{
    /* Set the SYSTEM, HIDDEN and READONLY attributes on the boot loader files. */
    static const ULONG ProtectAttribs =
        (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY);

    NTSTATUS Status;
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];

    /* Install RC95LDR on the system partition, replacing any previous copy. */
    CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2, SourceRootPath->Buffer, L"\\loader\\rc95ldr.sys");
    CombinePaths(DstPath, ARRAYSIZE(DstPath), 2, SystemRootPath->Buffer, L"rc95ldr.sys");

    DPRINT("Copy: %S ==> %S\n", SrcPath, DstPath);
    Status = SetupCopyFile(SrcPath, DstPath, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SetupCopyFile(rc95ldr.sys) failed (Status 0x%08lx)\n", Status);
        return Status;
    }
    SetupSetFileAttributes(DstPath, ProtectAttribs);

    /* Install the OS loader in the installed system's system32 directory. */
    CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2, SourceRootPath->Buffer, L"\\loader\\winload.exe");
    CombinePaths(DstPath, ARRAYSIZE(DstPath), 3, SystemRootPath->Buffer, L"system32", L"winload.exe");

    DPRINT("Copy: %S ==> %S\n", SrcPath, DstPath);
    Status = SetupCopyFile(SrcPath, DstPath, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SetupCopyFile(system32\\winload.exe) failed (Status 0x%08lx)\n", Status);
        return Status;
    }
    SetupSetFileAttributes(DstPath, ProtectAttribs);

    return STATUS_SUCCESS;
}


/*
 * Update the existing BIOS BCD store for the RC95LDR/WINLOAD pair.
 * The device descriptor is derived from the selected volume and its
 * physical disk; no synthetic MBR signature or GPT GUID is permitted.
 */
static NTSTATUS
InstallBcdBootEntry(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ HANDLE SystemVolumeHandle,
    _In_ ULONG DiskNumber)
{
    NTSTATUS Status, CloseStatus;
    IO_STATUS_BLOCK IoStatusBlock;
    PARTITION_INFORMATION_EX PartitionInfo;
    PDRIVE_LAYOUT_INFORMATION_EX DriveLayout = NULL;
    const SIZE_T DriveLayoutSize = 64u * 1024u;
    WCHAR PhysicalDiskPath[MAX_PATH];
    HANDLE PhysicalDiskHandle = NULL;
    PVOID BootStoreHandle = NULL;
    RC95LDR_PARTITION_IDENTITY Identity;
    UCHAR DevicePayload[40];
    size_t DevicePayloadLength = 0;
    RC95LDR_STATUS BcdStatus;
    UCHAR EntryStorage[FIELD_OFFSET(BOOT_STORE_ENTRY, OsOptions) +
                       sizeof(BCD_NTOS_OPTIONS)];
    PBOOT_STORE_ENTRY BootEntry = (PBOOT_STORE_ENTRY)EntryStorage;
    PBCD_NTOS_OPTIONS BcdOptions =
        (PBCD_NTOS_OPTIONS)BootEntry->OsOptions;

    if (SystemRootPath == NULL || SystemVolumeHandle == NULL ||
        DiskNumber == ULONG_MAX)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&PartitionInfo, sizeof(PartitionInfo));
    Status = NtDeviceIoControlFile(SystemVolumeHandle,
                                   NULL, NULL, NULL,
                                   &IoStatusBlock,
                                   IOCTL_DISK_GET_PARTITION_INFO_EX,
                                   NULL, 0,
                                   &PartitionInfo, sizeof(PartitionInfo));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IOCTL_DISK_GET_PARTITION_INFO_EX failed (Status 0x%08lx)\n",
                Status);
        return Status;
    }

    Status = RtlStringCchPrintfW(PhysicalDiskPath,
                                 ARRAYSIZE(PhysicalDiskPath),
                                 L"\\Device\\Harddisk%lu\\Partition0",
                                 DiskNumber);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = pOpenDeviceEx(PhysicalDiskPath, &PhysicalDiskHandle,
                           GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Cannot open physical disk '%S' (Status 0x%08lx)\n",
                PhysicalDiskPath, Status);
        return Status;
    }

    DriveLayout = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                  DriveLayoutSize);
    if (DriveLayout == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    Status = NtDeviceIoControlFile(PhysicalDiskHandle,
                                   NULL, NULL, NULL,
                                   &IoStatusBlock,
                                   IOCTL_DISK_GET_DRIVE_LAYOUT_EX,
                                   NULL, 0,
                                   DriveLayout, (ULONG)DriveLayoutSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IOCTL_DISK_GET_DRIVE_LAYOUT_EX failed (Status 0x%08lx)\n",
                Status);
        goto Cleanup;
    }

    if (DriveLayout->PartitionCount >
        (DriveLayoutSize - FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX,
                                        PartitionEntry)) /
        sizeof(PARTITION_INFORMATION_EX))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
        goto Cleanup;
    }

    /* Confirm that the volume partition belongs to the physical disk we
       opened and that the partition offsets/IDs agree in both IOCTL results. */
    {
        ULONG Index;
        BOOLEAN FoundPartition = FALSE;
        for (Index = 0; Index < DriveLayout->PartitionCount; ++Index)
        {
            const PARTITION_INFORMATION_EX *Entry =
                &DriveLayout->PartitionEntry[Index];
            if (Entry->PartitionNumber != PartitionInfo.PartitionNumber)
                continue;
            if (Entry->PartitionStyle != PartitionInfo.PartitionStyle ||
                Entry->StartingOffset.QuadPart !=
                    PartitionInfo.StartingOffset.QuadPart)
                break;
            if (Entry->PartitionStyle == PARTITION_STYLE_GPT &&
                RtlCompareMemory(&Entry->Gpt.PartitionId,
                                 &PartitionInfo.Gpt.PartitionId, 16) != 16)
                break;
            FoundPartition = TRUE;
            break;
        }
        if (!FoundPartition)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }
    }

    RtlZeroMemory(&Identity, sizeof(Identity));
    if (PartitionInfo.PartitionStyle == PARTITION_STYLE_MBR &&
        DriveLayout->PartitionStyle == PARTITION_STYLE_MBR)
    {
        if (DriveLayout->Mbr.Signature == 0 ||
            PartitionInfo.StartingOffset.QuadPart <= 0)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }
        Identity.Kind = Rc95LdrPartitionIdMbr;
        Identity.MbrDiskSignature = DriveLayout->Mbr.Signature;
        Identity.MbrPartitionOffsetBytes =
            (ULONGLONG)PartitionInfo.StartingOffset.QuadPart;
    }
    else if (PartitionInfo.PartitionStyle == PARTITION_STYLE_GPT &&
             DriveLayout->PartitionStyle == PARTITION_STYLE_GPT)
    {
        static const UCHAR ZeroGuid[16] = {0};
        if (RtlCompareMemory(&DriveLayout->Gpt.DiskId,
                             ZeroGuid, sizeof(ZeroGuid)) == sizeof(ZeroGuid) ||
            RtlCompareMemory(&PartitionInfo.Gpt.PartitionId,
                             ZeroGuid, sizeof(ZeroGuid)) == sizeof(ZeroGuid))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }
        Identity.Kind = Rc95LdrPartitionIdGpt;
        RtlCopyMemory(Identity.GptDiskGuid,
                      &DriveLayout->Gpt.DiskId, 16);
        RtlCopyMemory(Identity.GptUniqueGuid,
                      &PartitionInfo.Gpt.PartitionId, 16);
    }
    else
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    BcdStatus = Rc95BcdEncodePartitionDevice(&Identity,
                                             DevicePayload,
                                             sizeof(DevicePayload),
                                             &DevicePayloadLength);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    /* BIOS Setup requires the BIOS BCD location. Do not accidentally update
       an EFI-only store, create a new hive, or fall back to freeldr.ini. */
    if (!DoesFileExist_2(SystemRootPath->Buffer, L"Boot\\BCD"))
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Cleanup;
    }
    Status = OpenBootStore(&BootStoreHandle, SystemRootPath->Buffer,
                           BootMgr, BS_OpenExisting, BS_ReadWriteAccess);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Open existing BCD store failed (Status 0x%08lx)\n", Status);
        goto Cleanup;
    }

    RtlZeroMemory(EntryStorage, sizeof(EntryStorage));
    BootEntry->Version = BootMgr;
    BootEntry->FriendlyName = L"Republic of CATV 95";
    BootEntry->OsOptionsLength = sizeof(*BcdOptions);
    RtlCopyMemory(BcdOptions->Signature, BCD_NTOS_OPTIONS_SIGNATURE,
                  sizeof(BcdOptions->Signature));
    RtlCopyMemory(BcdOptions->ObjectGuid,
                  "{7619dcc9-fafe-11d9-b411-000476eba25f}",
                  sizeof(BcdOptions->ObjectGuid));
    BcdOptions->ApplicationDevice = DevicePayload;
    BcdOptions->ApplicationDeviceLength = (ULONG)DevicePayloadLength;
    BcdOptions->OsDevice = DevicePayload;
    BcdOptions->OsDeviceLength = (ULONG)DevicePayloadLength;
    BcdOptions->ApplicationPath = L"\\Windows\\system32\\winload.exe";
    BcdOptions->SystemRoot = L"\\Windows";
    BcdOptions->OsLoadOptions = L"/FASTDETECT";

    Status = AddBootStoreEntry(BootStoreHandle, BootEntry, 0);
    CloseStatus = CloseBootStore(BootStoreHandle);
    BootStoreHandle = NULL;
    if (NT_SUCCESS(Status))
        Status = CloseStatus;

Cleanup:
    if (BootStoreHandle)
        CloseBootStore(BootStoreHandle);
    if (DriveLayout)
        RtlFreeHeap(ProcessHeap, 0, DriveLayout);
    if (PhysicalDiskHandle)
        NtClose(PhysicalDiskHandle);
    return Status;
}

static
NTSTATUS
InstallRc95Fat16BootCode(
    _In_ PCWSTR SrcPath,
    _In_ HANDLE DstPath,
    _In_ HANDLE RootPartition)
{
    NTSTATUS Status;
    ULONG BytesPerSector, SectorsPerCluster, ReservedSectors, FatCount;
    ULONG RootDirectorySectors, TotalSectors, SectorsPerFat, DataSectors;
    ULONGLONG FatSectors, RootDirectoryBytes, ClusterCount;
    BOOTCODE OriginalVbr = {0};

    Status = ReadBootCodeByHandle(&OriginalVbr, RootPartition, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        return Status;

    BytesPerSector = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0B);
    SectorsPerCluster = *((PUCHAR)OriginalVbr.BootCode + 0x0D);
    ReservedSectors = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0E);
    FatCount = *((PUCHAR)OriginalVbr.BootCode + 0x10);
    RootDirectoryBytes =
        (ULONGLONG)*(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x11) * 32;
    TotalSectors = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x13);
    if (!TotalSectors)
        TotalSectors = *(PULONG)((PUCHAR)OriginalVbr.BootCode + 0x20);
    SectorsPerFat = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x16);

    if (BytesPerSector != SECTORSIZE ||
        !SectorsPerCluster || !ReservedSectors || !FatCount ||
        !TotalSectors || !SectorsPerFat)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    RootDirectorySectors =
        (ULONG)((RootDirectoryBytes + BytesPerSector - 1) / BytesPerSector);
    FatSectors = (ULONGLONG)FatCount * SectorsPerFat;
    if (FatSectors + ReservedSectors + RootDirectorySectors >= TotalSectors)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    DataSectors = TotalSectors - (ULONG)FatSectors -
                  ReservedSectors - RootDirectorySectors;
    ClusterCount = DataSectors / SectorsPerCluster;
    if (ClusterCount < 4085 || ClusterCount >= 65525)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = InstallFat16BootCode(SrcPath, DstPath, RootPartition);

Cleanup:
    FreeBootCode(&OriginalVbr);
    return Status;
}

static
NTSTATUS
InstallRc95Fat32BootCode(
    _In_ PCWSTR SrcPath,
    _In_ HANDLE DstPath,
    _In_ HANDLE RootPartition)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER FileOffset;
    USHORT BackupBootSector;
    USHORT ReservedSectors;
    USHORT BytesPerSector;
    UNICODE_STRING SourceName;
    BOOTCODE OriginalVbr = {0};
    BOOTCODE NewVbr = {0};

    Status = ReadBootCodeByHandle(&OriginalVbr, RootPartition, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        return Status;
    BytesPerSector = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0B);
    BackupBootSector = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x32);
    ReservedSectors = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0E);
    if (BytesPerSector != SECTORSIZE || ReservedSectors == 0 ||
        (BackupBootSector != 0 && BackupBootSector != 0xFFFF &&
         BackupBootSector >= ReservedSectors))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    RtlInitUnicodeString(&SourceName, SrcPath);
    Status = ReadBootCodeFromFile(&NewVbr, &SourceName, SECTORSIZE);
    if (!NT_SUCCESS(Status))
    {
        FreeBootCode(&OriginalVbr);
        return Status;
    }

    /* Preserve the formatter-owned FAT32 BPB (bytes 0x03 through 0x59). */
    RtlCopyMemory((PUCHAR)NewVbr.BootCode + 3,
                  (PUCHAR)OriginalVbr.BootCode + 3,
                  0x5A - 3);

    FileOffset.QuadPart = 0;
    Status = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                         NewVbr.BootCode, NewVbr.Length,
                         &FileOffset, NULL);
    if (NT_SUCCESS(Status) && IoStatusBlock.Information != NewVbr.Length)
        Status = STATUS_DISK_FULL;
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (BackupBootSector != 0 && BackupBootSector != 0xFFFF)
    {
        FileOffset.QuadPart = (LONGLONG)BackupBootSector * SECTORSIZE;
        Status = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                             NewVbr.BootCode, NewVbr.Length,
                             &FileOffset, NULL);
        if (NT_SUCCESS(Status) && IoStatusBlock.Information != NewVbr.Length)
            Status = STATUS_DISK_FULL;
    }

Cleanup:
    FreeBootCode(&NewVbr);
    FreeBootCode(&OriginalVbr);
    return Status;
}

static
NTSTATUS
InstallFatBootcodeToPartition(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ PCWSTR FileSystemName)
{
    WCHAR SrcPath[MAX_PATH];

    UNREFERENCED_PARAMETER(DestinationArcPath);

    if (_wcsicmp(FileSystemName, L"FAT32") == 0)
    {
        CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                     SourceRootPath->Buffer, L"\\loader\\fat_mbr.bin");
        return InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer,
                                     InstallRc95Fat32BootCode);
    }

    if (_wcsicmp(FileSystemName, L"FAT") == 0)
    {
        CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                     SourceRootPath->Buffer, L"\\loader\\fat16_mbr.bin");
        return InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer,
                                     InstallRc95Fat16BootCode);
    }

    return STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
InstallBtrfsBootcodeToPartition(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath)
{
    NTSTATUS Status;
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];

    UNREFERENCED_PARAMETER(DestinationArcPath);

    /* Btrfs boot sectors use the filesystem veneer at the partition root. */
    CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                 SourceRootPath->Buffer, L"\\loader\\veneer.exe");
    CombinePaths(DstPath, ARRAYSIZE(DstPath), 2,
                 SystemRootPath->Buffer, L"veneer.exe");
    Status = SetupCopyFile(SrcPath, DstPath, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    SetupSetFileAttributes(DstPath,
        FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY);

    CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                 SourceRootPath->Buffer, L"\\loader\\btrfs_mbr.bin");
    return InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer,
                                 InstallBtrfsBootCode);
}

static
NTSTATUS
InstallNtfsBootcodeToPartition(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath)
{
    WCHAR SrcPath[MAX_PATH];

    UNREFERENCED_PARAMETER(DestinationArcPath);

    CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                 SourceRootPath->Buffer, L"\\loader\\ntfs_mbr.bin");
    return InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer,
                                 InstallNtfsBootCode);
}

static
NTSTATUS
InstallVBRToPartition(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ PCWSTR FileSystemName)
{
    if (_wcsicmp(FileSystemName, L"FAT")   == 0 ||
        _wcsicmp(FileSystemName, L"FAT32") == 0)
    {
        return InstallFatBootcodeToPartition(SystemRootPath,
                                             SourceRootPath,
                                             DestinationArcPath,
                                             FileSystemName);
    }
    else if (_wcsicmp(FileSystemName, L"NTFS") == 0)
    {
        return InstallNtfsBootcodeToPartition(SystemRootPath,
                                              SourceRootPath,
                                              DestinationArcPath);
    }
    else if (_wcsicmp(FileSystemName, L"BTRFS") == 0)
    {
        return InstallBtrfsBootcodeToPartition(SystemRootPath,
                                               SourceRootPath,
                                               DestinationArcPath);
    }
    /*
    else if (_wcsicmp(FileSystemName, L"EXT2")  == 0 ||
             _wcsicmp(FileSystemName, L"EXT3")  == 0 ||
             _wcsicmp(FileSystemName, L"EXT4")  == 0)
    {
        return STATUS_NOT_SUPPORTED;
    }
    */
    else
    {
        /* Unknown file system */
        DPRINT1("Unknown file system '%S'\n", FileSystemName);
    }

    return STATUS_NOT_SUPPORTED;
}


/* GENERIC FUNCTIONS *********************************************************/

/**
 * @brief
 * Helper for InstallBootManagerAndBootEntries().
 *
 * @param[in]   ArchType
 * @param[in]   SystemRootPath
 * See InstallBootManagerAndBootEntries() parameters.
 *
 * @param[in]   DiskNumber
 * The NT disk number of the system disk that contains the system partition.
 *
 * @param[in]   DiskStyle
 * The partitioning style of the system disk.
 *
 * @param[in]   IsSuperFloppy
 * Whether the system disk is a super-floppy.
 *
 * @param[in]   FileSystem
 * The file system of the system partition.
 *
 * @param[in]   SourceRootPath
 * @param[in]   DestinationArcPath
 * @param[in]   Options
 * See InstallBootManagerAndBootEntries() parameters.
 *
 * @return  An NTSTATUS code indicating success or failure.
 **/
static
NTSTATUS
InstallBootManagerAndBootEntriesWorker(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ HANDLE SystemVolumeHandle,
    _In_ ULONG DiskNumber, // const STORAGE_DEVICE_NUMBER* DeviceNumber,
    _In_ PARTITION_STYLE DiskStyle,
    _In_ BOOLEAN IsSuperFloppy,
    _In_ PCWSTR FileSystem,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ ULONG_PTR Options)
{
    NTSTATUS Status;
    BOOLEAN IsBIOS = ((ArchType == ARCH_PcAT) || (ArchType == ARCH_NEC98x86));
    UCHAR InstallType = (Options & 0x03);

    // FIXME: We currently only support BIOS-based PCs
    // TODO: Support other platforms
    if (!IsBIOS)
        return STATUS_NOT_SUPPORTED;

    if (InstallType > 2 ||
        (InstallType == 2 && _wcsicmp(FileSystem, L"FAT") != 0) ||
        (InstallType <= 1 &&
         _wcsicmp(FileSystem, L"FAT") != 0 &&
         _wcsicmp(FileSystem, L"FAT32") != 0 &&
         _wcsicmp(FileSystem, L"NTFS") != 0 &&
         _wcsicmp(FileSystem, L"BTRFS") != 0))
        return STATUS_NOT_SUPPORTED;

    /* Install the payload first, then update the existing BCD store. Do not
       write BIOS boot code if the BCD store cannot be opened or updated. */
    Status = InstallBootloaderFiles(SystemRootPath, SourceRootPath);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = InstallBcdBootEntry(SystemRootPath, SystemVolumeHandle, DiskNumber);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InstallType <= 1)
    {
        /* Step 1: Write the VBR */
        Status = InstallVBRToPartition(SystemRootPath,
                                       SourceRootPath,
                                       DestinationArcPath,
                                       FileSystem);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("InstallVBRToPartition() failed (Status 0x%08lx)\n", Status);
            return ERROR_WRITE_BOOT; // Status; STATUS_BAD_MASTER_BOOT_RECORD;
        }

        /* Step 2: Write the MBR if the disk containing the
         * system partition is MBR and not a super-floppy */
        if ((InstallType == 1) && (DiskStyle == PARTITION_STYLE_MBR) && !IsSuperFloppy)
        {
            WCHAR SystemDiskPath[MAX_PATH];
            RtlStringCchPrintfW(SystemDiskPath, _countof(SystemDiskPath),
                                L"\\Device\\Harddisk%d\\Partition0",
                                DiskNumber);
            Status = InstallMbrBootCodeToDisk(SystemRootPath,
                                              SourceRootPath,
                                              SystemDiskPath,
                                              FileSystem);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("InstallMbrBootCodeToDisk() failed (Status 0x%08lx)\n", Status);
                return ERROR_INSTALL_BOOTCODE; // Status; STATUS_BAD_MASTER_BOOT_RECORD;
            }
        }
    }
    else if (InstallType == 2)
    {
        WCHAR SrcPath[MAX_PATH];

        // FIXME: We currently only support FAT12 file system.
        if (_wcsicmp(FileSystem, L"FAT") != 0)
            return STATUS_NOT_SUPPORTED;

        // TODO: In the future, we'll be able to use InstallVBRToPartition()
        // directly, instead of re-doing manually the copy steps below.

        /* Install FAT12 bootsector */
        CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2, SourceRootPath->Buffer, L"\\loader\\fat.bin");

        DPRINT1("Install FAT12 bootcode: %S ==> %S\n", SrcPath, SystemRootPath->Buffer);
        Status = InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer, InstallFat12BootCode);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("InstallBootCodeToDisk(FAT12) failed (Status 0x%08lx)\n", Status);
            return Status;
        }
    }

    return Status;
}


NTSTATUS
GetDeviceInfo_UStr(
    _In_opt_ PCUNICODE_STRING DeviceName,
    _In_opt_ HANDLE DeviceHandle,
    _Out_ PFILE_FS_DEVICE_INFORMATION DeviceInfo)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;

    if (DeviceName && DeviceHandle)
        return STATUS_INVALID_PARAMETER_MIX;

    /* Open the device if a name has been given;
     * otherwise just use the provided handle. */
    if (DeviceName)
    {
        Status = pOpenDeviceEx_UStr(DeviceName, &DeviceHandle,
                                    FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Cannot open device '%wZ' (Status 0x%08lx)\n",
                    DeviceName, Status);
            return Status;
        }
    }

    /* Query the device */
    Status = NtQueryVolumeInformationFile(DeviceHandle,
                                          &IoStatusBlock,
                                          DeviceInfo,
                                          sizeof(*DeviceInfo),
                                          FileFsDeviceInformation);
    if (!NT_SUCCESS(Status))
        DPRINT1("FileFsDeviceInformation failed (Status 0x%08lx)\n", Status);

    /* Close the device if we've opened it */
    if (DeviceName)
        NtClose(DeviceHandle);

    return Status;
}

NTSTATUS
GetDeviceInfo(
    _In_opt_ PCWSTR DeviceName,
    _In_opt_ HANDLE DeviceHandle,
    _Out_ PFILE_FS_DEVICE_INFORMATION DeviceInfo)
{
    UNICODE_STRING DeviceNameU;

    if (DeviceName && DeviceHandle)
        return STATUS_INVALID_PARAMETER_MIX;

    if (DeviceName)
        RtlInitUnicodeString(&DeviceNameU, DeviceName);

    return GetDeviceInfo_UStr(DeviceName ? &DeviceNameU : NULL,
                              DeviceName ? NULL : DeviceHandle,
                              DeviceInfo);
}


/**
 * @brief
 * Installs the RC95LDR payloads on the system and configures boot entries.
 *
 * BIOS installation updates the existing BCD store and never creates
 * or updates a FreeLoader INI file.
 *
 * @todo
 * Split this function into just the InstallBootManager, and a separate one
 * for just the boot entries.
 *
 * @param[in]   ArchType
 * The target architecture.
 *
 * @param[in]   SystemRootPath
 * The system partition path, where the RC95LDR payload and boot settings
 * are installed.
 *
 * @param[in]   SourceRootPath
 * The installation source, where the RC95LDR and WINLOAD payloads are copied from.
 *
 * @param[in]   DestinationArcPath
 * The ReactOS installation path in ARC format.
 *
 * @param[in]   Options
 * For BIOS-based PCs:
 * LOBYTE:
 *      0: Install only on VBR;
 *      1: Install on both VBR and MBR.
 *      2: Install on removable disk.
 *
 * @return  An NTSTATUS code indicating success or failure.
 **/
NTSTATUS
NTAPI
InstallBootManagerAndBootEntries(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ ULONG_PTR Options)
{
    NTSTATUS Status;
    HANDLE DeviceHandle;
    FILE_FS_DEVICE_INFORMATION DeviceInfo;
    ULONG DiskNumber;
    PARTITION_STYLE PartitionStyle;
    BOOLEAN IsSuperFloppy;
    WCHAR FileSystem[MAX_PATH+1];

    /* Remove any trailing backslash if needed */
    UNICODE_STRING RootPartition = *SystemRootPath;
    TrimTrailingPathSeparators_UStr(&RootPartition);

    /* Open the volume */
    Status = pOpenDeviceEx_UStr(&RootPartition, &DeviceHandle,
                                GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Cannot open %wZ for bootloader installation (Status 0x%08lx)\n",
                &RootPartition, Status);
        return Status;
    }

    /* Retrieve the volume file system (it will also be mounted) */
    Status = GetFileSystemName_UStr(NULL, DeviceHandle,
                                    FileSystem, sizeof(FileSystem));
    if (!NT_SUCCESS(Status) || !*FileSystem)
    {
        DPRINT1("GetFileSystemName() failed (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* Retrieve the device type and characteristics */
    Status = GetDeviceInfo_UStr(NULL, DeviceHandle, &DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("FileFsDeviceInformation failed (Status 0x%08lx)\n", Status);
        goto Quit;
    }

    /* Ignore volumes that are NOT on usual disks */
    if (DeviceInfo.DeviceType != FILE_DEVICE_DISK /*&&
        DeviceInfo.DeviceType != FILE_DEVICE_VIRTUAL_DISK*/)
    {
        DPRINT1("Invalid volume; device type %lu\n", DeviceInfo.DeviceType);
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Quit;
    }


    /* Check whether this is a floppy or a partitionable device */
    if (DeviceInfo.Characteristics & FILE_FLOPPY_DISKETTE)
    {
        /* Floppies don't have partitions */
        // NOTE: See ntoskrnl/io/iomgr/rawfs.c!RawQueryFsSizeInfo()
        DiskNumber = ULONG_MAX;
        PartitionStyle = PARTITION_STYLE_MBR;
        IsSuperFloppy = TRUE;
    }
    else
    {
        IO_STATUS_BLOCK IoStatusBlock;
        STORAGE_DEVICE_NUMBER DeviceNumber;

        /* The maximum information a DISK_GEOMETRY_EX dynamic structure can contain */
        typedef struct _DISK_GEOMETRY_EX_INTERNAL
        {
            DISK_GEOMETRY Geometry;
            LARGE_INTEGER DiskSize;
            DISK_PARTITION_INFO Partition;
            /* Followed by: DISK_DETECTION_INFO Detection; unused here */
        } DISK_GEOMETRY_EX_INTERNAL, *PDISK_GEOMETRY_EX_INTERNAL;

        DISK_GEOMETRY_EX_INTERNAL DiskGeoEx;
        PARTITION_INFORMATION PartitionInfo;
        ULONGLONG DiskSize;

        /* Retrieve the disk number. NOTE: Fails for floppy disks. */
        Status = NtDeviceIoControlFile(DeviceHandle,
                                       NULL, NULL, NULL,
                                       &IoStatusBlock,
                                       IOCTL_STORAGE_GET_DEVICE_NUMBER,
                                       NULL, 0,
                                       &DeviceNumber, sizeof(DeviceNumber));
        if (!NT_SUCCESS(Status))
            goto Quit; /* This may be a dynamic volume, which is unsupported */
        ASSERT(DeviceNumber.DeviceType == DeviceInfo.DeviceType);
        if (DeviceNumber.DeviceNumber == ULONG_MAX)
        {
            DPRINT1("Invalid disk number reported, bail out\n");
            Status = STATUS_NOT_FOUND;
            goto Quit;
        }

        /* Retrieve the drive geometry. NOTE: Fails for floppy disks;
         * use IOCTL_DISK_GET_DRIVE_GEOMETRY instead. */
        Status = NtDeviceIoControlFile(DeviceHandle,
                                       NULL, NULL, NULL,
                                       &IoStatusBlock,
                                       IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
                                       NULL, 0,
                                       &DiskGeoEx,
                                       sizeof(DiskGeoEx));
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("IOCTL_DISK_GET_DRIVE_GEOMETRY_EX failed (Status 0x%08lx)\n", Status);
            goto Quit;
        }

        /*
         * Retrieve the volume's partition information.
         * NOTE: Fails for floppy disks.
         *
         * NOTE: We can use the non-EX IOCTL because the super-floppy test will
         * fail anyway if the disk is NOT MBR-partitioned. (If the disk is GPT,
         * the IOCTL would return only the MBR protective partition, but the
         * super-floppy test would fail due to the wrong partitioning style.)
         */
        Status = NtDeviceIoControlFile(DeviceHandle,
                                       NULL, NULL, NULL,
                                       &IoStatusBlock,
                                       IOCTL_DISK_GET_PARTITION_INFO,
                                       NULL, 0,
                                       &PartitionInfo,
                                       sizeof(PartitionInfo));
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("IOCTL_DISK_GET_PARTITION_INFO failed (Status 0x%08lx)\n", Status);
            goto Quit;
        }

        DiskNumber = DeviceNumber.DeviceNumber;
        PartitionStyle = DiskGeoEx.Partition.PartitionStyle;
        DiskSize = (ULONGLONG)DiskGeoEx.DiskSize.QuadPart;
        IsSuperFloppy = IsDiskSuperFloppy2(&DiskGeoEx.Partition,
                                           &DiskSize,
                                           &PartitionInfo);
    }

    Status = InstallBootManagerAndBootEntriesWorker(
                ArchType, SystemRootPath, DeviceHandle,
                DiskNumber, PartitionStyle, IsSuperFloppy, FileSystem,
                SourceRootPath, DestinationArcPath, Options);

Quit:
    NtClose(DeviceHandle);
    return Status;
}

NTSTATUS
NTAPI
InstallBootcodeToRemovable(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING RemovableRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath)
{
    NTSTATUS Status;
    FILE_FS_DEVICE_INFORMATION DeviceInfo;
    PCWSTR FileSystemName;
    BOOLEAN IsFloppy;

    /* Remove any trailing backslash if needed */
    UNICODE_STRING RootDrive = *RemovableRootPath;
    TrimTrailingPathSeparators_UStr(&RootDrive);

    /* Verify that the removable disk is accessible */
    if (!DoesDirExist(NULL, RemovableRootPath->Buffer))
        return STATUS_DEVICE_NOT_READY;

    /* Retrieve the device type and characteristics */
    Status = GetDeviceInfo_UStr(&RootDrive, NULL, &DeviceInfo);
    if (!NT_SUCCESS(Status))
    {
        static const UNICODE_STRING DeviceFloppy = RTL_CONSTANT_STRING(L"\\Device\\Floppy");

        DPRINT1("FileFsDeviceInformation failed (Status 0x%08lx)\n", Status);

        /* Definitively fail if the device is not a floppy */
        if (!RtlPrefixUnicodeString(&DeviceFloppy, &RootDrive, TRUE))
            return Status; /* We cannot cope with a failure */

        /* Try to fall back to something "sane" if the device may be a floppy */
        DeviceInfo.DeviceType = FILE_DEVICE_DISK;
        DeviceInfo.Characteristics = FILE_REMOVABLE_MEDIA | FILE_FLOPPY_DISKETTE;
    }

    /* Ignore volumes that are NOT on usual disks */
    if (DeviceInfo.DeviceType != FILE_DEVICE_DISK /*&&
        DeviceInfo.DeviceType != FILE_DEVICE_VIRTUAL_DISK*/)
    {
        DPRINT1("Invalid volume; device type %lu\n", DeviceInfo.DeviceType);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    /* Fail if the disk is not removable */
    if (!(DeviceInfo.Characteristics & FILE_REMOVABLE_MEDIA))
    {
        DPRINT1("Device is NOT removable!\n");
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    /* Check whether this is a floppy or another removable device */
    IsFloppy = !!(DeviceInfo.Characteristics & FILE_FLOPPY_DISKETTE);

    /* Use FAT32, unless the device is a floppy disk */
    FileSystemName = (IsFloppy ? L"FAT" : L"FAT32");

    /* Format the removable disk */
    Status = FormatFileSystem_UStr(&RootDrive,
                                   FileSystemName,
                                   (IsFloppy ? FMIFS_FLOPPY : FMIFS_REMOVABLE),
                                   NULL,
                                   TRUE,
                                   0,
                                   NULL);
    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_NOT_SUPPORTED)
            DPRINT1("%s FS non-existent on this system!\n", FileSystemName);
        else
            DPRINT1("FormatFileSystem(%s) failed (Status 0x%08lx)\n", FileSystemName, Status);
        return Status;
    }

    /* Install RC95LDR payloads and preserve the legacy FreeLoader boot-store entries. */
    Status = InstallBootManagerAndBootEntries(ArchType,
                                              RemovableRootPath,
                                              SourceRootPath,
                                              DestinationArcPath,
                                              2 /* Install on removable media */);
    if (!NT_SUCCESS(Status))
        DPRINT1("InstallBootManagerAndBootEntries() failed (Status 0x%08lx)\n", Status);
    return Status;
}

/* EOF */
