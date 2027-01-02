/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bootloader support functions
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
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
#include "utils/wimoperator.h"
#include "utils/efibootoption.h"
#include <ndk/exfuncs.h>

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

/* File paths use a trailing separator, but raw volume handles must not:
 * opening the filesystem root makes sector I/O and storage IOCTLs fail. */
static NTSTATUS
OpenRawBootDevice(
    PCWSTR Path,
    PHANDLE DeviceHandle,
    ACCESS_MASK DesiredAccess,
    ULONG ShareAccess)
{
    UNICODE_STRING Name;
    RtlInitUnicodeString(&Name, Path);
    TrimTrailingPathSeparators_UStr(&Name);
    if (!Name.Length)
        return STATUS_INVALID_PARAMETER;
    return pOpenDeviceEx_UStr(&Name, DeviceHandle, DesiredAccess, ShareAccess);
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

    Status = OpenRawBootDevice(DevicePath, &DeviceHandle,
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
    UNICODE_STRING FileName;
    HANDLE DeviceHandle = NULL, FileHandle = NULL;
    PVOID Buffer = NULL;

    if (Length == 0 || (Length % SECTORSIZE) != 0)
        return STATUS_INVALID_PARAMETER;

    Buffer = RtlAllocateHeap(ProcessHeap, 0, Length);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = OpenRawBootDevice(DevicePath, &DeviceHandle,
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

    Status = OpenRawBootDevice(DestinationDevicePath, &DeviceHandle,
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
                  0x1FE - 0x1B8);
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


/* veneer.exe is the flat BIOS VNR1 shim, not the native PE module or
 * veneer.efi. Require the precise on-disk contract before any write. */
static BOOLEAN
IsVeneerBootImage(const BOOTCODE *Image)
{
    const UCHAR *Data = Image->BootCode;
    USHORT Entry;
    if (!Data || Image->Length != SECTORSIZE ||
        *(const ULONG *)Data != 0x31524E56 ||
        Data[SECTORSIZE - 2] != 0x55 || Data[SECTORSIZE - 1] != 0xAA)
        return FALSE;
    Entry = *(const USHORT *)(Data + sizeof(ULONG));
    return Entry >= sizeof(ULONG) + sizeof(USHORT) && Entry < SECTORSIZE - 2;
}

static NTSTATUS
ReadVeneerBootImage(PCWSTR Path, BOOTCODE *Image)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Io;
    FILE_STANDARD_INFORMATION Standard;
    HANDLE File;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, GENERIC_READ | SYNCHRONIZE, &ObjectAttributes,
                        &Io, FILE_SHARE_READ, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard),
                                    FileStandardInformation);
    if (NT_SUCCESS(Status) && (Io.Information < sizeof(Standard) ||
                               Standard.EndOfFile.QuadPart != SECTORSIZE))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (NT_SUCCESS(Status))
        Status = ReadBootCodeByHandle(Image, File, SECTORSIZE);
    NtClose(File);
    if (NT_SUCCESS(Status) && !IsVeneerBootImage(Image))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (!NT_SUCCESS(Status))
        FreeBootCode(Image);
    return Status;
}

/* Prefer the deployed WIM Boot/PCAT layout, then the loose media boot/
 * and legacy loader/ layouts. Resolve before modifying a disk. */
static NTSTATUS
GetMediaBootFile(
    _Out_writes_(Capacity) PWSTR Path,
    _In_ SIZE_T Capacity,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCWSTR FileName)
{
    NTSTATUS Status = CombinePaths(Path, Capacity, 4,
                                  SourceRootPath->Buffer, L"Boot", L"PCAT", FileName);
    if (!NT_SUCCESS(Status) || DoesFileExist_2(NULL, Path))
        return Status;
    Status = CombinePaths(Path, Capacity, 3,
                          SourceRootPath->Buffer, L"boot", FileName);
    if (!NT_SUCCESS(Status) || DoesFileExist_2(NULL, Path))
        return Status;
    Status = CombinePaths(Path, Capacity, 3,
                          SourceRootPath->Buffer, L"loader", FileName);
    if (!NT_SUCCESS(Status)) return Status;
    return DoesFileExist_2(NULL, Path) ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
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
    DISK_GEOMETRY Geometry;
    SIZE_T PartitionArrayBytes;

    Status = GetMediaBootFile(SourcePath, ARRAYSIZE(SourcePath), SourceRootPath, L"veneer.exe");
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    RtlInitUnicodeString(&DeviceName, DestinationDevicePathBuffer);
    Status = ReadVeneerBootImage(SourcePath, &VeneerImage);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = pOpenDeviceEx_UStr(&DeviceName, &DiskHandle,
                                GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = NtDeviceIoControlFile(DiskHandle, NULL, NULL, NULL, &IoStatusBlock,
                                  IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0,
                                  &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    if (IoStatusBlock.Information != sizeof(Geometry) || Geometry.BytesPerSector != SECTORSIZE)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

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

    if (IoStatusBlock.Information > LayoutSize || IoStatusBlock.Information <
        FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
    {
        Status = STATUS_INFO_LENGTH_MISMATCH;
        goto Cleanup;
    }

    if (DriveLayout->PartitionStyle != PARTITION_STYLE_MBR)
    {
        Status = STATUS_NOT_SUPPORTED;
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
            BOOTCODE ExistingVeneer = { ExistingSector, sizeof(ExistingSector) };
            BOOTCODE ExistingMbr = {0};
            BOOLEAN Owned = FALSE;
            Status = ReadBootCodeByHandle(&ExistingMbr, DiskHandle, SECTORSIZE);
            if (NT_SUCCESS(Status))
            {
                const UCHAR *Mbr = ExistingMbr.BootCode;
                Owned = IsVeneerBootImage(&ExistingVeneer) &&
                        *(const ULONG *)(Mbr + 0x1B0) == 1 &&
                        *(const USHORT *)(Mbr + 0x1B4) == 1 &&
                        *(const USHORT *)(Mbr + 0x1B6) == 0 &&
                        Mbr[510] == 0x55 && Mbr[511] == 0xAA;
            }
            FreeBootCode(&ExistingMbr);
            if (!Owned)
            {
                DPRINT1("Refusing to overwrite occupied MBR gap sector 1\n");
                Status = STATUS_ACCESS_DENIED;
                goto Cleanup;
            }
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

    /* Preserve the disk signature, reserved word and partition table;
       keep the validated signature from the new template. */
    RtlCopyMemory((PUCHAR)NewMbr.BootCode + 0x1B8,
                  (PUCHAR)OriginalMbr.BootCode + 0x1B8,
                  0x1FE - 0x1B8);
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

        Status = GetMediaBootFile(SourceMbrPathBuffer, ARRAYSIZE(SourceMbrPathBuffer), SourceRootPath, L"veneer_mbr.bin");
        if (!NT_SUCCESS(Status)) return Status;
        InstallMbrCallback = InstallVeneerMbrBootCode;
    }
    else
    {
        Status = GetMediaBootFile(SourceMbrPathBuffer, ARRAYSIZE(SourceMbrPathBuffer), SourceRootPath, L"regular_mbr.bin");
        if (!NT_SUCCESS(Status)) return Status;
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
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_opt_ PCUNICODE_STRING OsPath)
{
    /* Set the SYSTEM, HIDDEN and READONLY attributes on the boot loader files. */
    static const ULONG ProtectAttribs =
        (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY);

    NTSTATUS Status;
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];

    /* The extracted OS owns the reusable PCAT payload. WINLOAD itself is
     * already deployed to the OS system32, not the system partition. */
    if (OsPath && !DoesFileExist_2(OsPath->Buffer, L"system32\\winload.exe"))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    Status = OsPath ? CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 2,
                                   OsPath->Buffer, L"Boot\\PCAT\\rc95ldr.sys") :
                      GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath),
                                       SourceRootPath, L"rc95ldr.sys");
    if (!NT_SUCCESS(Status)) return Status;
    Status = CombinePaths(DstPath, ARRAYSIZE(DstPath), 2, SystemRootPath->Buffer, L"rc95ldr.sys");
    if (!NT_SUCCESS(Status)) return Status;

    DPRINT("Copy: %S ==> %S\n", SrcPath, DstPath);
    Status = SetupCopyFile(SrcPath, DstPath, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SetupCopyFile(rc95ldr.sys) failed (Status 0x%08lx)\n", Status);
        return Status;
    }
    Status = SetupSetFileAttributes(DstPath, ProtectAttribs);
    if (!NT_SUCCESS(Status)) return Status;

    if (OsPath) return STATUS_SUCCESS;

    /* Legacy removable-media caller. */
    Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"winload.exe");
    if (!NT_SUCCESS(Status)) return Status;
    Status = CombinePaths(DstPath, ARRAYSIZE(DstPath), 3, SystemRootPath->Buffer, L"system32", L"winload.exe");
    if (!NT_SUCCESS(Status)) return Status;

    DPRINT("Copy: %S ==> %S\n", SrcPath, DstPath);
    Status = SetupCopyFile(SrcPath, DstPath, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SetupCopyFile(system32\\winload.exe) failed (Status 0x%08lx)\n", Status);
        return Status;
    }
    return SetupSetFileAttributes(DstPath, ProtectAttribs);
}

/* Copy an extracted boot asset (or legacy media file) to its firmware-visible
 * destination and create its parent directory. */
static NTSTATUS
InstallSetupFileEx(
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCWSTR SourceRelativePath,
    _In_ PCUNICODE_STRING DestinationRoot,
    _In_ PCWSTR DestinationRelativePath,
    _In_ BOOLEAN FailIfExists)
{
    WCHAR Source[MAX_PATH];
    WCHAR Destination[MAX_PATH];
    WCHAR *Separator;
    NTSTATUS Status;

    Status = CombinePaths(Source, ARRAYSIZE(Source), 2,
                          SourceRootPath->Buffer, SourceRelativePath);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!DoesFileExist_2(NULL, Source))
    {
        DPRINT1("Setup boot file is absent: %S\n", Source);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    Status = CombinePaths(Destination, ARRAYSIZE(Destination), 2,
                          DestinationRoot->Buffer, DestinationRelativePath);
    if (!NT_SUCCESS(Status))
        return Status;
    Separator = wcsrchr(Destination, OBJ_NAME_PATH_SEPARATOR);
    if (!Separator)
        return STATUS_INVALID_PARAMETER;
    *Separator = UNICODE_NULL;
    Status = SetupCreateDirectory(Destination);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SetupCreateDirectory(%S) failed (Status 0x%08lx)\n",
                Destination, Status);
        return Status;
    }
    *Separator = OBJ_NAME_PATH_SEPARATOR;

    DPRINT("Copy BCD template: %S ==> %S\n", Source, Destination);
    return SetupCopyFile(Source, Destination, FailIfExists);
}

static NTSTATUS
InstallSetupFile(PCUNICODE_STRING SourceRoot, PCWSTR Source,
                 PCUNICODE_STRING DestinationRoot, PCWSTR Destination)
{
    return InstallSetupFileEx(SourceRoot, Source, DestinationRoot, Destination, FALSE);
}

static NTSTATUS
QueryEfiFile(PCUNICODE_STRING Root, PCWSTR Relative)
{
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Info;
    NTSTATUS Status = CombinePaths(Path, ARRAYSIZE(Path), 2, Root->Buffer, Relative);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtQueryAttributesFile(&Attributes, &Info);
    if (NT_SUCCESS(Status) &&
        (Info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return STATUS_ACCESS_DENIED;
    return Status;
}


/* Seed only the authoritative store from the immutable installation template.
 * Media boot BCD files may contain machine-specific or recovery settings. */
static NTSTATUS
InstallBcdTemplate(
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationRoot,
    _In_ BOOLEAN Efi,
    _In_opt_ PCUNICODE_STRING OsPath)
{
    return InstallSetupFile(OsPath ? OsPath : SourceRootPath,
                            OsPath ? (Efi ? L"Boot\\EFI\\BCD-Template" :
                                            L"Boot\\PCAT\\BCD-Template") :
                                     L"boot\\BCD-Template",
                            DestinationRoot,
                            Efi ? L"EFI\\catv95\\Boot\\BCD" : L"Boot\\BCD");
}


/*
 * Create or update the firmware-specific BCD store for RC95LDR/WINLOAD.
 * The device descriptor is derived from the selected volume and its
 * physical disk; no synthetic MBR signature or GPT GUID is permitted.
 */
static NTSTATUS
InstallBcdBootEntry(
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ HANDLE SystemVolumeHandle,
    _In_ ULONG DiskNumber,
    _In_ BOOLEAN Upgrade,
    _In_ BOOLEAN Efi,
    _In_opt_ PCWSTR OsRoot,
    _In_opt_ PCUNICODE_STRING OsPath)
{
    NTSTATUS Status, CloseStatus;
    BOOLEAN Seeded = FALSE;
    BOOT_DEVICE_IDENTITY DiskIdentity;
    ULONG LiveDiskNumber;
    PVOID BootStoreHandle = NULL;
    RC95LDR_PARTITION_IDENTITY Identity;
    UCHAR DevicePayload[44];
    WCHAR LoaderPath[MAX_PATH];
    size_t DevicePayloadLength = 0;
    RC95LDR_STATUS BcdStatus;
    union
    {
        ULONGLONG Alignment;
        UCHAR Buffer[FIELD_OFFSET(BOOT_STORE_ENTRY, OsOptions) + sizeof(BCD_NTOS_OPTIONS)];
    } EntryStorage;
    PBOOT_STORE_ENTRY BootEntry = (PBOOT_STORE_ENTRY)EntryStorage.Buffer;
    PBCD_NTOS_OPTIONS BcdOptions =
        (PBCD_NTOS_OPTIONS)BootEntry->OsOptions;

    if (SystemRootPath == NULL || SourceRootPath == NULL ||
        SystemVolumeHandle == NULL || DiskNumber == ULONG_MAX)
        return STATUS_INVALID_PARAMETER;

    Status = QueryBootDeviceIdentityRaw(SystemVolumeHandle, &DiskIdentity, &LiveDiskNumber);
    if (!NT_SUCCESS(Status)) return Status;
    if (LiveDiskNumber != DiskNumber || !IsValidBootIdentity(&DiskIdentity) ||
        DiskIdentity.WholeDisk || DiskIdentity.Start <= 0)
        return STATUS_WRONG_VOLUME;

    RtlZeroMemory(&Identity, sizeof(Identity));
    if (DiskIdentity.Style == PARTITION_STYLE_MBR)
    {
        Identity.Kind = Rc95LdrPartitionIdMbr;
        Identity.MbrDiskSignature = DiskIdentity.Signature;
        Identity.MbrPartitionOffsetBytes = (ULONGLONG)DiskIdentity.Start;
    }
    else if (DiskIdentity.Style == PARTITION_STYLE_GPT)
    {
        Identity.Kind = Rc95LdrPartitionIdGpt;
        RtlCopyMemory(Identity.GptDiskGuid, &DiskIdentity.DiskId, 16);
        RtlCopyMemory(Identity.GptUniqueGuid, &DiskIdentity.PartitionId, 16);
    }
    else return STATUS_NOT_SUPPORTED;

    BcdStatus = Rc95BcdEncodePartitionDevice(&Identity,
                                             DevicePayload,
                                             sizeof(DevicePayload),
                                             &DevicePayloadLength);
    if (BcdStatus != Rc95LdrSuccess)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    /* Resolve the real destination identity before copying any seed.
       Preserve an existing store, even during a new installation. */
    if (Efi ?
        !DoesFileExist_2(SystemRootPath->Buffer, L"EFI\\catv95\\Boot\\BCD") :
        !DoesFileExist_2(SystemRootPath->Buffer, L"Boot\\BCD"))
    {
        Status = InstallBcdTemplate(SourceRootPath, SystemRootPath, Efi, OsPath);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Seeded = TRUE;
    }

    /* The seed or an existing firmware-specific store must be present before
       the boot-store editor is opened. */
    if (!Efi && !DoesFileExist_2(SystemRootPath->Buffer, L"Boot\\BCD") &&
        DoesFileExist_2(SystemRootPath->Buffer, L"EFI\\catv95\\Boot\\BCD"))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }
    Status = OpenBootStore(&BootStoreHandle, SystemRootPath->Buffer,
                           BootMgr, Efi ? BS_OpenAlwaysEfi : BS_OpenAlways, BS_ReadWriteAccess);
    if (!NT_SUCCESS(Status)) goto Cleanup;

    RtlZeroMemory(&EntryStorage, sizeof(EntryStorage));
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
    if (!OsRoot) OsRoot = L"\\WINNT";
    Status = RtlStringCchPrintfW(LoaderPath, ARRAYSIZE(LoaderPath),
                                 L"%s\\system32\\%s", OsRoot,
                                 Efi ? L"winload.efi" : L"winload.exe");
    if (!NT_SUCCESS(Status)) goto Cleanup;
    BcdOptions->ApplicationPath = LoaderPath;
    BcdOptions->SystemRoot = OsRoot;
    BcdOptions->OsLoadOptions = L"/FASTDETECT";
    BcdOptions->PreserveExistingSettings = Upgrade && !Seeded;

    Status = AddBootStoreEntry(BootStoreHandle, BootEntry, 0);
    CloseStatus = CloseBootStore(BootStoreHandle);
    BootStoreHandle = NULL;
    if (NT_SUCCESS(Status))
        Status = CloseStatus;

    /* RC95LDR reads the vendor BCD directly. Never populate another
     * operating system's EFI namespace. */

Cleanup:
    if (BootStoreHandle)
        CloseBootStore(BootStoreHandle);
    return Status;
}

/* The caller supplies an existing ESP and the selected OS partition.
 * Never run BIOS sector installation on this path. */
NTSTATUS
InstallEfiBootEntries(
    _In_ PCUNICODE_STRING EspRoot,
    _In_ PCUNICODE_STRING OsVolume,
    _In_ PCUNICODE_STRING OsPath,
    _In_ PCUNICODE_STRING SourceRoot,
    _In_ ULONG OsDiskNumber,
    _In_ BOOLEAN Upgrade)
{
    static const GUID EspType = {0xc12a7328,0xf81f,0x11d2,{0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b}};
    static const GUID DataType = {0xebd0a0a2,0xb9e5,0x4433,{0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7}};
    UNICODE_STRING Volume;
    BOOT_DEVICE_IDENTITY EspId, OsId;
    ULONG EspDisk, OsDisk;
    HANDLE Esp = NULL, Os = NULL;
    PARTITION_INFORMATION_EX Part;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    WCHAR Fs[MAX_PATH];
    PCWSTR Root;
#if defined(_M_AMD64) || defined(__x86_64__) || defined(__amd64__)
    static const PCWSTR EfiBootImage = L"EFI\\Boot\\bootx64.efi";
#elif defined(_M_IX86) || defined(__i386__)
    static const PCWSTR EfiBootImage = L"EFI\\Boot\\bootia32.efi";
#else
    static const PCWSTR EfiBootImage = NULL;
#endif
    SIZE_T Prefix;
    if (!EfiBootImage || !EspRoot || !OsVolume || !OsPath || !SourceRoot ||
        !EspRoot->Buffer || !OsVolume->Buffer || !OsPath->Buffer)
        return STATUS_INVALID_PARAMETER;
    Prefix = OsVolume->Length / sizeof(WCHAR);
    if (!Prefix || OsPath->Length <= OsVolume->Length ||
        !RtlPrefixUnicodeString(OsVolume, OsPath, TRUE))
        return STATUS_INVALID_PARAMETER;
    Root = OsPath->Buffer + Prefix;
    if (Root[-1] == L'\\') --Root;
    if (*Root != L'\\' || !Root[1]) return STATUS_INVALID_PARAMETER;
    Volume = *EspRoot;
    TrimTrailingPathSeparators_UStr(&Volume);
    Status = pOpenDeviceEx_UStr(&Volume, &Esp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDeviceIoControlFile(Esp, NULL, NULL, NULL, &Io,
        IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Part, sizeof(Part));
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information < sizeof(Part) || Part.PartitionStyle != PARTITION_STYLE_GPT ||
        RtlCompareMemory(&Part.Gpt.PartitionType, &EspType, sizeof(GUID)) != sizeof(GUID))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Status = GetFileSystemName_UStr(NULL, Esp, Fs, sizeof(Fs));
    if (!NT_SUCCESS(Status)) goto Done;
    if (_wcsicmp(Fs, L"FAT32") && _wcsicmp(Fs, L"FAT"))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Volume = *OsVolume;
    TrimTrailingPathSeparators_UStr(&Volume);
    Status = pOpenDeviceEx_UStr(&Volume, &Os, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = QueryBootDeviceIdentityRaw(Esp, &EspId, &EspDisk);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = QueryBootDeviceIdentityRaw(Os, &OsId, &OsDisk);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!IsValidBootIdentity(&EspId) || !IsValidBootIdentity(&OsId) ||
        EspId.Style != PARTITION_STYLE_GPT || OsId.Style != PARTITION_STYLE_GPT ||
        EspId.WholeDisk || OsId.WholeDisk || EspDisk != OsDiskNumber ||
        OsDisk != OsDiskNumber ||
        RtlCompareMemory(&EspId.DiskId, &OsId.DiskId, sizeof(GUID)) != sizeof(GUID) ||
        RtlCompareMemory(&EspId.PartitionId, &OsId.PartitionId, sizeof(GUID)) == sizeof(GUID))
    { Status = STATUS_WRONG_VOLUME; goto Done; }
    Status = NtDeviceIoControlFile(Os, NULL, NULL, NULL, &Io,
        IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Part, sizeof(Part));
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information < sizeof(Part) || Part.PartitionStyle != PARTITION_STYLE_GPT ||
        RtlCompareMemory(&Part.Gpt.PartitionType, &DataType, sizeof(GUID)) != sizeof(GUID))
    { Status = STATUS_WRONG_VOLUME; goto Done; }

    Status = InstallSetupFile(OsPath, L"Boot\\EFI\\winload.efi",
                              OsPath, L"system32\\winload.efi");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = InstallBcdBootEntry(EspRoot, SourceRoot, Os, OsDiskNumber,
                                 Upgrade, TRUE, Root, OsPath);
    if (!NT_SUCCESS(Status)) goto Done;

    /* Publish the same layout the build stages on the ISO: the RC95LDR
       directory, the CATV 95 firmware path, and the architecture-standard
       removable-media fallback. */
    Status = InstallSetupFile(OsPath, L"Boot\\EFI\\bootmgfw.efi",
                              EspRoot, L"EFI\\catv95\\Boot\\bootmgfw.efi");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = InstallSetupFile(OsPath, L"Boot\\EFI\\rc95ldr.efi",
                              EspRoot, L"EFI\\catv95\\Boot\\rc95ldr.efi");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = InstallSetupFile(OsPath, L"Boot\\EFI\\rc95ldr.efi",
                              EspRoot, L"EFI\\rc95ldr\\rc95ldr.efi");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = InstallSetupFile(OsPath, L"Boot\\EFI\\winload.efi",
                              EspRoot, L"EFI\\rc95ldr\\winload.efi");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = QueryEfiFile(EspRoot, EfiBootImage);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
    {
        Status = InstallSetupFileEx(OsPath, L"Boot\\EFI\\rc95ldr.efi",
                                    EspRoot, EfiBootImage, TRUE);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else if (!NT_SUCCESS(Status))
        goto Done;
    else
        DPRINT1("Preserving existing EFI fallback: %S\n", EfiBootImage);

    /* Missing optional source files are harmless; a destination I/O
       failure must still abort the installation transaction. */
    Status = QueryEfiFile(OsPath, L"Boot\\EFI\\veneer.efi");
    if (NT_SUCCESS(Status))
    {
        Status = InstallSetupFile(OsPath, L"Boot\\EFI\\veneer.efi",
                                  EspRoot, L"EFI\\rc95ldr\\veneer.efi");
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND)
        goto Done;
    Status = QueryEfiFile(OsPath, L"Boot\\EFI\\mkbtrfs.efi");
    if (NT_SUCCESS(Status))
    {
        Status = InstallSetupFile(OsPath, L"Boot\\EFI\\mkbtrfs.efi",
                                  EspRoot, L"EFI\\rc95ldr\\mkbtrfs.efi");
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND)
        goto Done;
    Status = STATUS_SUCCESS;

Done:
    if (Os) NtClose(Os);
    if (Esp) NtClose(Esp);
    return Status;
}

/* Firmware registration is intentionally performed after the file transaction
 * commits. Platforms without runtime variable services retain the fallback. */
NTSTATUS
RegisterEfiBootEntry(PCUNICODE_STRING EspRoot, ULONG ExpectedDisk)
{
    static GUID Global = {0x8be4df61,0x93ca,0x11d2,{0xaa,0x0d,0x00,0xe0,0x98,0x03,0x2b,0x8c}};
    static const GUID EspType = {0xc12a7328,0xf81f,0x11d2,{0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b}};
    UNICODE_STRING Volume, Name, OrderName;
    HANDLE Handle;
    BOOT_DEVICE_IDENTITY Id;
    PARTITION_INFORMATION_EX Part;
    IO_STATUS_BLOCK Io;
    ULONG Disk, Size, Attr, Count, i, j, Candidate = MAXULONG;
    UCHAR Option[256], Existing[256];
    USHORT Order[1024], Updated[1025];
    WCHAR NameBuffer[9];
    BOOLEAN PreviousPrivilege, Created = FALSE;
    NTSTATUS Status;
    const ULONG VariableAttributes = 7;

    if (!EspRoot || !EspRoot->Buffer)
        return STATUS_INVALID_PARAMETER;
    Status = QueryEfiFile(EspRoot, L"EFI\\catv95\\Boot\\rc95ldr.efi");
    if (!NT_SUCCESS(Status)) return Status;
    Volume = *EspRoot;
    TrimTrailingPathSeparators_UStr(&Volume);
    Status = pOpenDeviceEx_UStr(&Volume, &Handle, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status)) return Status;
    Status = QueryBootDeviceIdentityRaw(Handle, &Id, &Disk);
    if (NT_SUCCESS(Status))
    {
        if (!IsValidBootIdentity(&Id) || Id.WholeDisk ||
            Id.Style != PARTITION_STYLE_GPT || Disk != ExpectedDisk)
            Status = STATUS_WRONG_VOLUME;
        else
        {
            Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Io,
                IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Part, sizeof(Part));
            if (NT_SUCCESS(Status) && (Io.Information < sizeof(Part) ||
                Part.PartitionStyle != PARTITION_STYLE_GPT ||
                RtlCompareMemory(&Part.Gpt.PartitionType, &EspType, sizeof(GUID)) != sizeof(GUID) ||
                RtlCompareMemory(&Part.Gpt.PartitionId, &Id.PartitionId, sizeof(GUID)) != sizeof(GUID) ||
                Part.StartingOffset.QuadPart != Id.Start || Part.PartitionLength.QuadPart != Id.Length))
                Status = STATUS_WRONG_VOLUME;
        }
    }
    NtClose(Handle);
    if (!NT_SUCCESS(Status)) return Status;
    Size = (ULONG)Rc95EfiBuildOption(Option, sizeof(Option), Part.PartitionNumber,
                                Id.Start / Id.SectorSize, Id.Length / Id.SectorSize,
                                (const uint8_t *)&Id.PartitionId);
    if (!Size) return STATUS_INVALID_PARAMETER;

    Status = RtlAdjustPrivilege(SE_SYSTEM_ENVIRONMENT_PRIVILEGE, TRUE, FALSE, &PreviousPrivilege);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&OrderName, L"BootOrder");
    Count = sizeof(Order);
    Attr = 0;
    Status = NtQuerySystemEnvironmentValueEx(&OrderName, &Global, Order, &Count, &Attr);
    if (Status == STATUS_VARIABLE_NOT_FOUND)
        Count = 0;
    else if (!NT_SUCCESS(Status))
        goto Done;
    else if (Count > sizeof(Order) || Count % sizeof(USHORT) || Attr != VariableAttributes)
    { Status = STATUS_DATA_ERROR; goto Done; }
    Count /= sizeof(USHORT);

    /* Reuse an exact existing entry; never replace an unrelated Boot####. */
    for (i = 0; i < Count; ++i)
    {
        ULONG Length = sizeof(Existing);
        RtlStringCchPrintfW(NameBuffer, ARRAYSIZE(NameBuffer), L"Boot%04X", (ULONG)Order[i]);
        RtlInitUnicodeString(&Name, NameBuffer);
        Status = NtQuerySystemEnvironmentValueEx(&Name, &Global, Existing, &Length, &Attr);
        if (NT_SUCCESS(Status) && Length == Size && Attr == VariableAttributes &&
            RtlCompareMemory(Option, Existing, Size) == Size)
        { Candidate = Order[i]; break; }
        if (!NT_SUCCESS(Status) && Status != STATUS_VARIABLE_NOT_FOUND &&
            Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW)
            goto Done;
    }
    if (Candidate == MAXULONG)
    {
        if (Count == ARRAYSIZE(Order)) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Done; }
        for (i = 0; i < 1024; ++i)
        {
            ULONG Length = sizeof(Existing);
            /* Do not appropriate an empty but referenced slot. */
            for (j = 0; j < Count && Order[j] != i; ++j) {}
            if (j != Count) continue;
            RtlStringCchPrintfW(NameBuffer, ARRAYSIZE(NameBuffer), L"Boot%04X", i);
            RtlInitUnicodeString(&Name, NameBuffer);
            Status = NtQuerySystemEnvironmentValueEx(&Name, &Global, Existing, &Length, &Attr);
            if (Status == STATUS_VARIABLE_NOT_FOUND)
            { Candidate = i; break; }
            if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_TOO_SMALL &&
                Status != STATUS_BUFFER_OVERFLOW)
                goto Done;
        }
        if (Candidate == MAXULONG) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Done; }
        Status = NtSetSystemEnvironmentValueEx(&Name, &Global, Option, Size, VariableAttributes);
        if (!NT_SUCCESS(Status)) goto Done;
        Created = TRUE;
    }

    /* Preserve the order of every other firmware entry. */
    Updated[0] = (USHORT)Candidate;
    for (i = 0, j = 1; i < Count; ++i)
        if (Order[i] != Candidate) Updated[j++] = Order[i];
    if (j == Count && RtlCompareMemory(Order, Updated, j * sizeof(USHORT)) == j * sizeof(USHORT))
    { Status = STATUS_SUCCESS; goto Done; }
    Status = NtSetSystemEnvironmentValueEx(&OrderName, &Global, Updated,
                                          j * sizeof(USHORT), VariableAttributes);
    if (!NT_SUCCESS(Status) && Created)
    {
        /* Delete only our own new entry, and only if the original order
         * can still be confirmed. An ambiguous firmware write is left intact. */
        ULONG Length = sizeof(Updated);
        NTSTATUS Check = NtQuerySystemEnvironmentValueEx(&OrderName, &Global, Updated, &Length, &Attr);
        if ((Check == STATUS_VARIABLE_NOT_FOUND && !Count) ||
            (NT_SUCCESS(Check) && Attr == VariableAttributes && Length == Count * sizeof(USHORT) &&
             RtlCompareMemory(Order, Updated, Length) == Length))
            NtSetSystemEnvironmentValueEx(&Name, &Global, NULL, 0, 0);
    }
Done:
    RtlAdjustPrivilege(SE_SYSTEM_ENVIRONMENT_PRIVILEGE, PreviousPrivilege, FALSE, &PreviousPrivilege);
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
        !SectorsPerCluster || (SectorsPerCluster & (SectorsPerCluster - 1)) ||
        !ReservedSectors || !FatCount || !RootDirectoryBytes ||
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
    UCHAR OriginalBackup[SECTORSIZE];
    BOOLEAN PrimaryAttempted = FALSE, BackupAttempted = FALSE, Locked = FALSE;
    NTSTATUS RestoreStatus;

    Status = ReadBootCodeByHandle(&OriginalVbr, RootPartition, SECTORSIZE);
    if (!NT_SUCCESS(Status))
        return Status;
    BytesPerSector = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0B);
    BackupBootSector = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x32);
    ReservedSectors = *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x0E);
    if (BytesPerSector != SECTORSIZE || ReservedSectors == 0 ||
        !((PUCHAR)OriginalVbr.BootCode)[0x0D] ||
        (((PUCHAR)OriginalVbr.BootCode)[0x0D] &
         (((PUCHAR)OriginalVbr.BootCode)[0x0D] - 1)) ||
        !((PUCHAR)OriginalVbr.BootCode)[0x10] ||
        *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x11) ||
        *(PUSHORT)((PUCHAR)OriginalVbr.BootCode + 0x16) ||
        !*(PULONG)((PUCHAR)OriginalVbr.BootCode + 0x24) ||
        *(PULONG)((PUCHAR)OriginalVbr.BootCode + 0x2C) < 2 ||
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

    /* At this point the image file is closed, so a same-volume source
     * does not prevent taking an exclusive lock. */
    if (DstPath == RootPartition)
    {
        Status = NtFsControlFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                                 FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
        if (!NT_SUCCESS(Status)) goto Cleanup;
        Locked = TRUE;
    }

    /* Capture the secondary sector before modifying either sector. */
    if (BackupBootSector != 0 && BackupBootSector != 0xFFFF)
    {
        FileOffset.QuadPart = (LONGLONG)BackupBootSector * SECTORSIZE;
        Status = NtReadFile(RootPartition, NULL, NULL, NULL, &IoStatusBlock,
                            OriginalBackup, sizeof(OriginalBackup), &FileOffset, NULL);
        if (NT_SUCCESS(Status) && IoStatusBlock.Information != sizeof(OriginalBackup))
            Status = STATUS_END_OF_FILE;
        if (!NT_SUCCESS(Status)) goto Cleanup;
    }

    /* Preserve the formatter-owned FAT32 BPB (bytes 0x03 through 0x59). */
    RtlCopyMemory((PUCHAR)NewVbr.BootCode + 3,
                  (PUCHAR)OriginalVbr.BootCode + 3,
                  0x5A - 3);

    FileOffset.QuadPart = 0;
    PrimaryAttempted = TRUE;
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
        BackupAttempted = TRUE;
        Status = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                             NewVbr.BootCode, NewVbr.Length,
                             &FileOffset, NULL);
        if (NT_SUCCESS(Status) && IoStatusBlock.Information != NewVbr.Length)
            Status = STATUS_DISK_FULL;
    }

    if (NT_SUCCESS(Status) && Locked)
        Status = NtFlushBuffersFile(DstPath, &IoStatusBlock);

Cleanup:
    if (!NT_SUCCESS(Status))
    {
        if (BackupAttempted)
        {
            FileOffset.QuadPart = (LONGLONG)BackupBootSector * SECTORSIZE;
            RestoreStatus = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                                        OriginalBackup, sizeof(OriginalBackup), &FileOffset, NULL);
            if (!NT_SUCCESS(RestoreStatus) || IoStatusBlock.Information != sizeof(OriginalBackup))
                DPRINT1("FAT32 backup VBR restoration failed: 0x%08lx\n", RestoreStatus);
        }
        if (PrimaryAttempted)
        {
            FileOffset.QuadPart = 0;
            RestoreStatus = NtWriteFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                                        OriginalVbr.BootCode, OriginalVbr.Length, &FileOffset, NULL);
            if (!NT_SUCCESS(RestoreStatus) || IoStatusBlock.Information != OriginalVbr.Length)
                DPRINT1("FAT32 primary VBR restoration failed: 0x%08lx\n", RestoreStatus);
        }
    }
    if (Locked)
    {
        if (!NT_SUCCESS(Status) && (PrimaryAttempted || BackupAttempted))
            NtFlushBuffersFile(DstPath, &IoStatusBlock);
        RestoreStatus = NtFsControlFile(DstPath, NULL, NULL, NULL, &IoStatusBlock,
                                        FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
        if (NT_SUCCESS(Status)) Status = RestoreStatus;
    }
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
        NTSTATUS Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"fat_mbr.bin");
        if (!NT_SUCCESS(Status)) return Status;
        return InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer,
                                     InstallRc95Fat32BootCode);
    }

    if (_wcsicmp(FileSystemName, L"FAT") == 0)
    {
        NTSTATUS Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"fat16_mbr.bin");
        if (!NT_SUCCESS(Status)) return Status;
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
    WCHAR VbrPath[MAX_PATH];

    UNREFERENCED_PARAMETER(DestinationArcPath);

    Status = GetMediaBootFile(VbrPath, ARRAYSIZE(VbrPath), SourceRootPath, L"btrfs_mbr.bin");
    if (!NT_SUCCESS(Status)) return Status;

    /* Validate both source and destination; a PE image with the same name
       is not the one-sector real-mode VNR1 shim consumed by the VBR. */
    {
        BOOTCODE Veneer = {0};
        BOOTCODE Installed = {0};
        Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"veneer.exe");
        if (!NT_SUCCESS(Status)) return Status;
        Status = CombinePaths(DstPath, ARRAYSIZE(DstPath), 2,
                              SystemRootPath->Buffer, L"veneer.exe");
        if (!NT_SUCCESS(Status)) return Status;
        Status = ReadVeneerBootImage(SrcPath, &Veneer);
        if (!NT_SUCCESS(Status)) return Status;
        Status = SetupCopyFile(SrcPath, DstPath, FALSE);
        if (NT_SUCCESS(Status))
            Status = ReadVeneerBootImage(DstPath, &Installed);
        if (NT_SUCCESS(Status) &&
            RtlCompareMemory(Veneer.BootCode, Installed.BootCode, SECTORSIZE) != SECTORSIZE)
            Status = STATUS_DATA_ERROR;
        FreeBootCode(&Installed);
        FreeBootCode(&Veneer);
        if (!NT_SUCCESS(Status)) return Status;
        Status = SetupSetFileAttributes(DstPath,
            FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY);
        if (!NT_SUCCESS(Status)) return Status;
    }

    return InstallBootCodeToDisk(VbrPath, SystemRootPath->Buffer,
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
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DestinationArcPath);

    Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"ntfs_mbr.bin");
    if (!NT_SUCCESS(Status)) return Status;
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
/* In-memory recovery records, scoped to one BIOS installation. */

static BOOLEAN
BootIdentityLegacyIoctl(NTSTATUS Status)
{
    return Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NOT_SUPPORTED ||
           Status == STATUS_NOT_IMPLEMENTED || Status == STATUS_INVALID_PARAMETER;
}

NTSTATUS
QueryBootDeviceIdentityRaw(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity, PULONG DiskNumber)
{
    STORAGE_DEVICE_NUMBER Number;
    PARTITION_INFORMATION_EX Part;
    DISK_GEOMETRY Geometry;
    GET_LENGTH_INFORMATION Length;
    PDRIVE_LAYOUT_INFORMATION_EX Layout = NULL;
    HANDLE Disk = NULL;
    IO_STATUS_BLOCK Io;
    UNICODE_STRING Name;
    WCHAR Path[MAX_PATH];
    NTSTATUS Status;
    GUID ZeroGuid = {0};
    RtlZeroMemory(Identity, sizeof(*Identity));
    Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Io,
        IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number));
    if (!NT_SUCCESS(Status)) return Status;
    if (Io.Information < sizeof(Number) || Number.DeviceType != FILE_DEVICE_DISK ||
        Number.DeviceNumber == ULONG_MAX || Number.PartitionNumber == ULONG_MAX)
        return STATUS_NOT_SUPPORTED;
    Status = RtlStringCchPrintfW(Path, ARRAYSIZE(Path),
                                L"\\Device\\Harddisk%lu\\Partition0", Number.DeviceNumber);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, Path);
    Status = pOpenDeviceEx_UStr(&Name, &Disk, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status)) return Status;
    Layout = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, 65536);
    if (!Layout) { Status = STATUS_NO_MEMORY; goto Done; }
    Status = NtDeviceIoControlFile(Disk, NULL, NULL, NULL, &Io,
        IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, 65536);
    if (BootIdentityLegacyIoctl(Status))
    {
        PDRIVE_LAYOUT_INFORMATION Legacy = (PDRIVE_LAYOUT_INFORMATION)Layout;
        ULONG i;
        Status = NtDeviceIoControlFile(Disk, NULL, NULL, NULL, &Io,
            IOCTL_DISK_GET_DRIVE_LAYOUT, NULL, 0, Legacy, 65536);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information < FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry) ||
            !Legacy->Signature ||
            Legacy->PartitionCount > (Io.Information -
                FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION, PartitionEntry)) /
                sizeof(PARTITION_INFORMATION))
            { Status = STATUS_NOT_SUPPORTED; goto Done; }
        /* Do not mistake a protective MBR for an ordinary MBR layout. */
        for (i = 0; i < Legacy->PartitionCount; ++i)
            if (Legacy->PartitionEntry[i].PartitionType == 0xEE)
                { Status = STATUS_NOT_SUPPORTED; goto Done; }
        Identity->Style = PARTITION_STYLE_MBR;
        Identity->Signature = Legacy->Signature;
    }
    else
    {
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information < FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
            { Status = STATUS_DATA_ERROR; goto Done; }
        Identity->Style = Layout->PartitionStyle;
        if (Layout->PartitionStyle == PARTITION_STYLE_MBR && Layout->Mbr.Signature)
            Identity->Signature = Layout->Mbr.Signature;
        else if (Layout->PartitionStyle == PARTITION_STYLE_GPT &&
                 RtlCompareMemory(&Layout->Gpt.DiskId, &ZeroGuid, sizeof(GUID)) != sizeof(GUID))
            Identity->DiskId = Layout->Gpt.DiskId;
        else { Status = STATUS_NOT_SUPPORTED; goto Done; }
    }
    Status = NtDeviceIoControlFile(Disk, NULL, NULL, NULL, &Io,
        IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information < sizeof(Geometry) || Geometry.BytesPerSector < 512 || Geometry.BytesPerSector > 65536 ||
        (Geometry.BytesPerSector & (Geometry.BytesPerSector - 1)))
        { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Identity->SectorSize = Geometry.BytesPerSector;
    Status = NtDeviceIoControlFile(Disk, NULL, NULL, NULL, &Io,
        IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information < sizeof(Length) || Length.Length.QuadPart <= 0)
        { Status = STATUS_DATA_ERROR; goto Done; }
    Identity->DiskLength = Length.Length.QuadPart;
    Identity->WholeDisk = Number.PartitionNumber == 0;
    if (Identity->WholeDisk)
        Identity->Length = Identity->DiskLength;
    else
    {
        Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Io,
            IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Part, sizeof(Part));
        if (Identity->Style == PARTITION_STYLE_MBR && BootIdentityLegacyIoctl(Status))
        {
            PARTITION_INFORMATION Legacy;
            Status = NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Io,
                IOCTL_DISK_GET_PARTITION_INFO, NULL, 0, &Legacy, sizeof(Legacy));
            if (!NT_SUCCESS(Status)) goto Done;
            if (Io.Information < sizeof(Legacy) || Legacy.PartitionNumber != Number.PartitionNumber)
                { Status = STATUS_DATA_ERROR; goto Done; }
            RtlZeroMemory(&Part, sizeof(Part));
            Part.PartitionStyle = PARTITION_STYLE_MBR;
            Part.StartingOffset = Legacy.StartingOffset;
            Part.PartitionLength = Legacy.PartitionLength;
            Part.PartitionNumber = Legacy.PartitionNumber;
            Part.Mbr.PartitionType = Legacy.PartitionType;
            Io.Information = sizeof(Part);
        }
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information < sizeof(Part) || Part.PartitionNumber != Number.PartitionNumber ||
            Part.PartitionStyle != Identity->Style ||
            Part.StartingOffset.QuadPart < 0 || Part.PartitionLength.QuadPart <= 0 ||
            Part.StartingOffset.QuadPart > Identity->DiskLength ||
            Part.PartitionLength.QuadPart > Identity->DiskLength - Part.StartingOffset.QuadPart)
            { Status = STATUS_DATA_ERROR; goto Done; }
        Identity->Start = Part.StartingOffset.QuadPart;
        Identity->Length = Part.PartitionLength.QuadPart;
        if (Part.PartitionStyle == PARTITION_STYLE_GPT)
        {
            Identity->PartitionId = Part.Gpt.PartitionId;
            if (RtlCompareMemory(&Identity->PartitionId, &ZeroGuid, sizeof(GUID)) == sizeof(GUID))
                { Status = STATUS_NOT_SUPPORTED; goto Done; }
        }
        else Identity->PartitionType = Part.Mbr.PartitionType;
    }
    if (DiskNumber) *DiskNumber = Number.DeviceNumber;
    Status = STATUS_SUCCESS;
Done:
    if (Layout) RtlFreeHeap(ProcessHeap, 0, Layout);
    NtClose(Disk);
    return Status;
}

/* Extract only a physical volume's native name from a resolved file name.
 * A virtual WIM or RAM disk must never be interpreted as a physical disk
 * merely because it reports a storage device number. */
static SIZE_T
BootPhysicalVolumePrefix(PCUNICODE_STRING Name)
{
    static const WCHAR Volume[] = L"\\Device\\HarddiskVolume";
    static const WCHAR Disk[] = L"\\Device\\Harddisk";
    static const WCHAR Partition[] = L"\\Partition";
    static const WCHAR RawDisk[] = L"\\DR";
    SIZE_T Count = Name->Length / sizeof(WCHAR), Index, First;
    BOOLEAN DiskPath = FALSE;

    if (!Name->Buffer || Name->Length % sizeof(WCHAR))
        return 0;
    if (Count > ARRAYSIZE(Volume) - 1 &&
        !_wcsnicmp(Name->Buffer, Volume, ARRAYSIZE(Volume) - 1))
        Index = ARRAYSIZE(Volume) - 1;
    else if (Count > ARRAYSIZE(Disk) - 1 &&
             !_wcsnicmp(Name->Buffer, Disk, ARRAYSIZE(Disk) - 1))
    {
        Index = ARRAYSIZE(Disk) - 1;
        DiskPath = TRUE;
    }
    else return 0;

    First = Index;
    while (Index < Count && Name->Buffer[Index] >= L'0' && Name->Buffer[Index] <= L'9')
        ++Index;
    if (Index == First) return 0;
    if (DiskPath)
    {
        if (Count - Index > ARRAYSIZE(Partition) - 1 &&
            !_wcsnicmp(Name->Buffer + Index, Partition, ARRAYSIZE(Partition) - 1))
            Index += ARRAYSIZE(Partition) - 1;
        else if (Count - Index > ARRAYSIZE(RawDisk) - 1 &&
                 !_wcsnicmp(Name->Buffer + Index, RawDisk, ARRAYSIZE(RawDisk) - 1))
        {
            /* The class disk FDO may be named HarddiskN\DRN. Only accept
             * a raw device handle, never a file beneath this name. */
            Index += ARRAYSIZE(RawDisk) - 1;
            First = Index;
            while (Index < Count && Name->Buffer[Index] >= L'0' && Name->Buffer[Index] <= L'9')
                ++Index;
            return Index > First && Index == Count ? Index : 0;
        }
        else return 0;
        First = Index;
        while (Index < Count && Name->Buffer[Index] >= L'0' && Name->Buffer[Index] <= L'9')
            ++Index;
        if (Index == First) return 0;
    }
    return (Index == Count || Name->Buffer[Index] == L'\\') ? Index : 0;
}

NTSTATUS
QueryBootDeviceIdentityEx(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity, PULONG DiskNumber)
{
    struct { OBJECT_NAME_INFORMATION Info; WCHAR Buffer[1024]; } Object;
    ULONG Returned;
    SIZE_T Prefix;
    UNICODE_STRING Volume;
    HANDLE VolumeHandle;
    NTSTATUS Status;

    RtlZeroMemory(Identity, sizeof(*Identity));
    if (DiskNumber) *DiskNumber = MAXULONG;
    Status = NtQueryObject(Device, ObjectNameInformation, &Object, sizeof(Object), &Returned);
    if (!NT_SUCCESS(Status))
        return Status;
    Prefix = BootPhysicalVolumePrefix(&Object.Info.Name);
    if (!Prefix)
        return STATUS_NOT_SUPPORTED;

    /* For files and directories, query the backing volume rather than
     * sending disk IOCTLs to a filesystem file object. Even the root
     * directory may have a name equal to the volume's device name.
     * The original handle remains open during identification. */
    Volume = Object.Info.Name;
    Volume.Length = Volume.MaximumLength = (USHORT)(Prefix * sizeof(WCHAR));
    Status = pOpenDeviceEx_UStr(&Volume, &VolumeHandle, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = QueryBootDeviceIdentityRaw(VolumeHandle, Identity, DiskNumber);
    NtClose(VolumeHandle);
    if (NT_SUCCESS(Status) && Identity->WholeDisk)
        return STATUS_WRONG_VOLUME;
    return Status;
}

NTSTATUS
QueryBootDeviceIdentity(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity)
{
    return QueryBootDeviceIdentityEx(Device, Identity, NULL);
}

/* Reject malformed serialized identities before opening any target. */
BOOLEAN
IsValidBootIdentity(const BOOT_DEVICE_IDENTITY *Id)
{
    GUID Zero = {0};
    if (Id->SectorSize < 512 || Id->SectorSize > 65536 ||
        (Id->SectorSize & (Id->SectorSize - 1)) || Id->WholeDisk > 1 ||
        Id->DiskLength <= 0 || Id->Length <= 0 || Id->Start < 0 ||
        Id->Start > Id->DiskLength || Id->Length > Id->DiskLength - Id->Start ||
        Id->Start % Id->SectorSize || Id->Length % Id->SectorSize ||
        Id->DiskLength % Id->SectorSize)
        return FALSE;
    if (Id->WholeDisk && (Id->Start || Id->Length != Id->DiskLength))
        return FALSE;
    if (Id->Style == PARTITION_STYLE_MBR)
        return Id->Signature != 0 &&
               (Id->WholeDisk || Id->PartitionType != 0);
    if (Id->Style == PARTITION_STYLE_GPT)
        return RtlCompareMemory(&Id->DiskId, &Zero, sizeof(GUID)) != sizeof(GUID) &&
               (Id->WholeDisk ||
                RtlCompareMemory(&Id->PartitionId, &Zero, sizeof(GUID)) != sizeof(GUID));
    return FALSE;
}

static NTSTATUS
ValidateBootDeviceIdentity(HANDLE Device, const BOOT_DEVICE_IDENTITY *Expected)
{
    BOOT_DEVICE_IDENTITY Actual;
    NTSTATUS Status = QueryBootDeviceIdentityRaw(Device, &Actual, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (RtlCompareMemory(&Actual, Expected, sizeof(Actual)) != sizeof(Actual))
        return STATUS_WRONG_VOLUME;
    return STATUS_SUCCESS;
}

/* Enumerate disk devices rather than trusting the saved disk number.
 * Reject ambiguous disk signatures/GUIDs even if partition geometry differs. */
NTSTATUS
ResolveBootDevice(const BOOT_DEVICE_IDENTITY *Expected, PWSTR Path, SIZE_T Capacity)
{
    ULONG DiskNumber, PartitionNumber, Matches = 0, Selected = 0;
    WCHAR Candidate[MAX_PATH];
    UNICODE_STRING Name;
    HANDLE Device;
    BOOT_DEVICE_IDENTITY Actual;
    NTSTATUS Status;
    if (!IsValidBootIdentity(Expected)) return STATUS_DATA_ERROR;
    /* Explicit finite scan; sparse numbering is permitted. */
    for (DiskNumber = 0; DiskNumber < 1024; ++DiskNumber)
    {
        RtlStringCchPrintfW(Candidate, ARRAYSIZE(Candidate),
                            L"\\Device\\Harddisk%lu\\Partition0", DiskNumber);
        RtlInitUnicodeString(&Name, Candidate);
        Status = pOpenDeviceEx_UStr(&Name, &Device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
        if (!NT_SUCCESS(Status))
        {
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND ||
                Status == STATUS_NO_SUCH_DEVICE) continue;
            return Status;
        }
        Status = QueryBootDeviceIdentityRaw(Device, &Actual, NULL);
        NtClose(Device);
        if (Status == STATUS_NOT_SUPPORTED) continue;
        if (!NT_SUCCESS(Status)) return Status;
        if (Actual.Style != Expected->Style) continue;
        if ((Actual.Style == PARTITION_STYLE_MBR && Actual.Signature == Expected->Signature) ||
            (Actual.Style == PARTITION_STYLE_GPT &&
             RtlCompareMemory(&Actual.DiskId, &Expected->DiskId, sizeof(GUID)) == sizeof(GUID)))
        {
            if (++Matches > 1) return STATUS_OBJECT_NAME_COLLISION;
            Selected = DiskNumber;
        }
    }
    if (!Matches) return STATUS_WRONG_VOLUME;
    Matches = 0;
    for (PartitionNumber = Expected->WholeDisk ? 0 : 1;
         PartitionNumber < (Expected->WholeDisk ? 1 : 1024); ++PartitionNumber)
    {
        RtlStringCchPrintfW(Candidate, ARRAYSIZE(Candidate),
                            L"\\Device\\Harddisk%lu\\Partition%lu", Selected, PartitionNumber);
        RtlInitUnicodeString(&Name, Candidate);
        Status = pOpenDeviceEx_UStr(&Name, &Device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
        if (!NT_SUCCESS(Status))
        {
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND ||
                Status == STATUS_NO_SUCH_DEVICE) continue;
            return Status;
        }
        Status = ValidateBootDeviceIdentity(Device, Expected);
        NtClose(Device);
        if (Status == STATUS_WRONG_VOLUME) continue;
        if (!NT_SUCCESS(Status)) return Status;
        if (++Matches > 1) return STATUS_OBJECT_NAME_COLLISION;
        Status = RtlStringCchCopyW(Path, Capacity, Candidate);
        if (!NT_SUCCESS(Status)) return Status;
    }
    return Matches == 1 ? STATUS_SUCCESS : STATUS_WRONG_VOLUME;
}

typedef struct _BOOT_RECOVERY_RECORD
{
    struct _BOOT_RECOVERY_RECORD *Next;
    WCHAR Path[MAX_PATH];
    BOOLEAN LockVolume;
    LARGE_INTEGER Offset;
    ULONG Length;
    BOOT_DEVICE_IDENTITY Identity;
    UCHAR Data[1];
} BOOT_RECOVERY_RECORD;

/* On-disk format: fixed header followed by Length original bytes.
 * No pointers or handles are serialized. Existing journals are never overwritten.
 * Recovery must validate physical disk identity before replaying these records. */
typedef struct _BOOT_JOURNAL_HEADER
{
    ULONG Magic;
    ULONG Version;
    ULONG Length;
    ULONG LockVolume;
    LONGLONG Offset;
    WCHAR Path[MAX_PATH];
    BOOT_DEVICE_IDENTITY Identity;
    ULONG Checksum;
} BOOT_JOURNAL_HEADER;

static NTSTATUS
OpenBootJournal(PCWSTR Path, ULONG Disposition, HANDLE *File)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtCreateFile(File, GENERIC_WRITE | DELETE | SYNCHRONIZE,
                        &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                        Disposition, FILE_NON_DIRECTORY_FILE |
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH |
                        FILE_OPEN_REPARSE_POINT, NULL, 0);
}

typedef enum _BOOT_TRANSACTION_STATE
{
    BootTransactionActive = 1,
    BootTransactionCommitting,
    BootTransactionCommitted,
    BootTransactionRollingBack,
    BootTransactionRolledBack
} BOOT_TRANSACTION_STATE;

/* State frames use a distinct magic and the same fixed header size.
 * A reader must reject incomplete frames and invalid transitions. */
static NTSTATUS
AppendBootTransactionState(PCWSTR Path, BOOT_TRANSACTION_STATE State)
{
    BOOT_JOURNAL_HEADER Header;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER End;
    HANDLE File;
    NTSTATUS Status;
    ULONG Index;
    RtlZeroMemory(&Header, sizeof(Header));
    Header.Magic = 0x31534252; /* RBS1 */
    Header.Version = 2;
    Header.LockVolume = (ULONG)State;
    Header.Checksum = 2166136261u;
    for (Index = 0; Index < FIELD_OFFSET(BOOT_JOURNAL_HEADER, Checksum); ++Index)
        Header.Checksum = (Header.Checksum ^ ((PUCHAR)&Header)[Index]) * 16777619u;
    Status = OpenBootJournal(Path, FILE_OPEN, &File);
    if (!NT_SUCCESS(Status)) return Status;
    End.HighPart = -1;
    End.LowPart = (ULONG)-1; /* NT append sentinel: ByteOffset == -1 */
    Status = NtWriteFile(File, NULL, NULL, NULL, &Io, &Header, sizeof(Header), &End, NULL);
    if (NT_SUCCESS(Status) && Io.Information != sizeof(Header)) Status = STATUS_DISK_FULL;
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(File, &Io);
    NtClose(File);
    return Status;
}

static NTSTATUS
FlushBootRecoveryTargets(BOOT_RECOVERY_RECORD *Record)
{
    while (Record)
    {
        UNICODE_STRING Name;
        HANDLE Device;
        IO_STATUS_BLOCK Io;
        NTSTATUS Status;
        RtlInitUnicodeString(&Name, Record->Path);
        Status = pOpenDeviceEx_UStr(&Name, &Device, GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE);
        if (!NT_SUCCESS(Status)) return Status;
        Status = NtFlushBuffersFile(Device, &Io);
        NtClose(Device);
        if (!NT_SUCCESS(Status)) return Status;
        Record = Record->Next;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
AppendBootJournal(PCWSTR Path, BOOT_RECOVERY_RECORD *Record)
{
    BOOT_JOURNAL_HEADER Header;
    HANDLE File;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER End;
    ULONG Index;
    NTSTATUS Status;
    RtlZeroMemory(&Header, sizeof(Header));
    Header.Magic = 0x314A4252; /* RBJ1 */
    Header.Version = 2;
    Header.Length = Record->Length;
    Header.LockVolume = Record->LockVolume;
    Header.Offset = Record->Offset.QuadPart;
    RtlCopyMemory(Header.Path, Record->Path, sizeof(Header.Path));
    Header.Identity = Record->Identity;
    Header.Checksum = 2166136261u;
    for (Index = 0; Index < FIELD_OFFSET(BOOT_JOURNAL_HEADER, Checksum); ++Index)
        Header.Checksum = (Header.Checksum ^ ((PUCHAR)&Header)[Index]) * 16777619u;
    for (Index = 0; Index < Record->Length; ++Index)
        Header.Checksum = (Header.Checksum ^ Record->Data[Index]) * 16777619u;
    Status = OpenBootJournal(Path, FILE_OPEN, &File);
    if (!NT_SUCCESS(Status)) return Status;
    End.HighPart = -1;
    End.LowPart = (ULONG)-1; /* NT append sentinel: ByteOffset == -1 */
    Status = NtWriteFile(File, NULL, NULL, NULL, &Io, &Header, sizeof(Header), &End, NULL);
    if (NT_SUCCESS(Status) && Io.Information != sizeof(Header)) Status = STATUS_DISK_FULL;
    if (NT_SUCCESS(Status))
    {
        Status = NtWriteFile(File, NULL, NULL, NULL, &Io, Record->Data, Record->Length, &End, NULL);
        if (NT_SUCCESS(Status) && Io.Information != Record->Length) Status = STATUS_DISK_FULL;
    }
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(File, &Io);
    NtClose(File);
    return Status;
}

static NTSTATUS
CaptureBootRange(BOOT_RECOVERY_RECORD **Head, PCWSTR Path, LONGLONG Offset, ULONG Length, BOOLEAN LockVolume, PCWSTR JournalPath)
{
    BOOT_RECOVERY_RECORD *Record;
    UNICODE_STRING Name;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    HANDLE Device = NULL;
    Record = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                             FIELD_OFFSET(BOOT_RECOVERY_RECORD, Data) + Length);
    if (!Record) return STATUS_NO_MEMORY;
    Status = RtlStringCchCopyW(Record->Path, _countof(Record->Path), Path);
    if (!NT_SUCCESS(Status)) { RtlFreeHeap(ProcessHeap, 0, Record); return Status; }
    Record->LockVolume = LockVolume;
    RtlInitUnicodeString(&Name, Record->Path);
    TrimTrailingPathSeparators_UStr(&Name);
    Record->Path[Name.Length / sizeof(WCHAR)] = UNICODE_NULL;
    Status = OpenRawBootDevice(Record->Path, &Device, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (NT_SUCCESS(Status))
    {
        Status = QueryBootDeviceIdentityRaw(Device, &Record->Identity, NULL);
        if (NT_SUCCESS(Status) && Record->Identity.SectorSize != SECTORSIZE)
            Status = STATUS_NOT_SUPPORTED;
        if (NT_SUCCESS(Status) && (Offset < 0 || Offset > Record->Identity.Length || Length > Record->Identity.Length - Offset))
            Status = STATUS_INVALID_PARAMETER;
        Record->Offset.QuadPart = Offset;
        Record->Length = Length;
        if (NT_SUCCESS(Status)) Status = NtReadFile(Device, NULL, NULL, NULL, &Io, Record->Data,
                            Length, &Record->Offset, NULL);
        if (NT_SUCCESS(Status) && Io.Information != Length) Status = STATUS_END_OF_FILE;
    }
    if (Device) NtClose(Device);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(ProcessHeap, 0, Record);
        return Status;
    }
    Status = AppendBootJournal(JournalPath, Record);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(ProcessHeap, 0, Record);
        return Status;
    }
    Record->Next = *Head;
    *Head = Record;
    return STATUS_SUCCESS;
}

static NTSTATUS
FinishBootRecovery(BOOT_RECOVERY_RECORD *Record, BOOLEAN Restore)
{
    NTSTATUS Result = STATUS_SUCCESS;
    while (Record)
    {
        BOOT_RECOVERY_RECORD *Next = Record->Next;
        if (Restore)
        {
            IO_STATUS_BLOCK Io;
            HANDLE Device = NULL;
            UNICODE_STRING Name;
            BOOLEAN Locked = FALSE;
            NTSTATUS Status;
            Status = Record->Identity.SectorSize == SECTORSIZE ?
                ResolveBootDevice(&Record->Identity, Record->Path, ARRAYSIZE(Record->Path)) : STATUS_NOT_SUPPORTED;
            RtlInitUnicodeString(&Name, Record->Path);
            if (NT_SUCCESS(Status)) Status = pOpenDeviceEx_UStr(&Name, &Device, GENERIC_READ | GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE);
            if (NT_SUCCESS(Status)) Status = ValidateBootDeviceIdentity(Device, &Record->Identity);
            if (NT_SUCCESS(Status) && Record->LockVolume)
            {
                Status = NtFsControlFile(Device, NULL, NULL, NULL, &Io, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
                Locked = NT_SUCCESS(Status);
            }
            if (NT_SUCCESS(Status)) Status = NtWriteFile(Device, NULL, NULL, NULL, &Io,
                                          Record->Data, Record->Length, &Record->Offset, NULL);
            if (NT_SUCCESS(Status) && Io.Information != Record->Length) Status = STATUS_DISK_FULL;
            if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Device, &Io);
            if (Locked) NtFsControlFile(Device, NULL, NULL, NULL, &Io, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
            if (Device) NtClose(Device);
            if (!NT_SUCCESS(Status))
            {
                Result = Status;
                DPRINT1("Boot recovery failed at offset %I64d: %08lx\n", Record->Offset.QuadPart, Status);
            }
        }
        RtlFreeHeap(ProcessHeap, 0, Record);
        Record = Next;
    }
    return Result;
}

/* Validate the complete journal before deciding whether recovery is needed.
 * Version 1 contains device paths but no stable disk identity: never replay
 * its raw writes automatically after a reboot. */
static NTSTATUS
InspectBootJournalEx(PCWSTR Path, BOOT_TRANSACTION_STATE *LastState, BOOLEAN ValidateOnly)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_STANDARD_INFORMATION Info;
    HANDLE File;
    BOOT_RECOVERY_RECORD *Recovery = NULL;
    BOOT_RECOVERY_RECORD *Record;
    LARGE_INTEGER Offset, FrameStart;
    FILE_END_OF_FILE_INFORMATION Truncate;
    FILE_BASIC_INFORMATION Basic;
    BOOT_JOURNAL_HEADER Header;
    UCHAR Data[12 * SECTORSIZE];
    ULONG Hash, Index, Count = 0;
    NTSTATUS Status;
    *LastState = 0;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, GENERIC_READ | GENERIC_WRITE | DELETE | SYNCHRONIZE, &Attributes,
                        &Io, 0, FILE_NON_DIRECTORY_FILE |
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Io, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) goto Invalid;
    Offset.QuadPart = 0;
    if (Info.EndOfFile.QuadPart < 0 || Info.EndOfFile.QuadPart > 1024 * 1024)
        goto Invalid;
    while (Offset.QuadPart < Info.EndOfFile.QuadPart)
    {
        FrameStart = Offset;
        if (++Count > 64) goto Invalid;
        if (Info.EndOfFile.QuadPart - Offset.QuadPart < sizeof(Header)) goto TornTail;
        Status = NtReadFile(File, NULL, NULL, NULL, &Io, &Header, sizeof(Header), &Offset, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information != sizeof(Header) || Header.Version != 2) goto Invalid;
        Offset.QuadPart += sizeof(Header);
        Hash = 2166136261u;
        if (Header.Magic == 0x31534252)
        {
            ULONG State = Header.LockVolume;
            if (Header.Length != 0 || Header.Offset != 0) goto Invalid;
            for (Index = 0; Index < FIELD_OFFSET(BOOT_JOURNAL_HEADER, Checksum); ++Index)
                Hash = (Hash ^ ((PUCHAR)&Header)[Index]) * 16777619u;
            if (Hash != Header.Checksum) goto Invalid;
            if (!((*LastState == 0 && State == BootTransactionActive) ||
                  (*LastState == BootTransactionActive &&
                   (State == BootTransactionCommitting || State == BootTransactionRollingBack)) ||
                  (*LastState == BootTransactionCommitting &&
                   (State == BootTransactionCommitted || State == BootTransactionRollingBack)) ||
                  (*LastState == BootTransactionRollingBack && State == BootTransactionRolledBack)))
                goto Invalid;
            *LastState = (BOOT_TRANSACTION_STATE)State;
        }
        else if (Header.Magic == 0x314A4252)
        {
            if (*LastState != BootTransactionActive || !Header.Length ||
                Header.Length > sizeof(Data) || Header.Length % SECTORSIZE ||
                Header.Offset < 0 || Header.Offset % SECTORSIZE ||
                Header.LockVolume > 1 || Header.Path[MAX_PATH - 1] != 0 ||
                !Header.Path[0])
                goto Invalid;
            if (Info.EndOfFile.QuadPart - Offset.QuadPart < Header.Length) goto TornTail;
            Status = NtReadFile(File, NULL, NULL, NULL, &Io, Data, Header.Length, &Offset, NULL);
            if (!NT_SUCCESS(Status)) goto Done;
            if (Io.Information != Header.Length) goto Invalid;
            for (Index = 0; Index < FIELD_OFFSET(BOOT_JOURNAL_HEADER, Checksum); ++Index)
                Hash = (Hash ^ ((PUCHAR)&Header)[Index]) * 16777619u;
            for (Index = 0; Index < Header.Length; ++Index)
                Hash = (Hash ^ Data[Index]) * 16777619u;
            if (Hash != Header.Checksum) goto Invalid;
            {
                HANDLE Target;
                UNICODE_STRING TargetName;
                if (!IsValidBootIdentity(&Header.Identity) || Header.Identity.SectorSize != SECTORSIZE) goto Invalid;
                if (Header.Offset > Header.Identity.Length || Header.Length > Header.Identity.Length - Header.Offset)
                    goto Invalid;
                Status = ResolveBootDevice(&Header.Identity, Header.Path, ARRAYSIZE(Header.Path));
                if (!NT_SUCCESS(Status)) goto Done;
                RtlInitUnicodeString(&TargetName, Header.Path);
                Status = pOpenDeviceEx_UStr(&TargetName, &Target, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE);
                if (!NT_SUCCESS(Status)) goto Done;
                Status = ValidateBootDeviceIdentity(Target, &Header.Identity);
                NtClose(Target);
                if (!NT_SUCCESS(Status)) goto Done;
            }
            Record = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY,
                                     FIELD_OFFSET(BOOT_RECOVERY_RECORD, Data) + Header.Length);
            if (!Record) { Status = STATUS_NO_MEMORY; goto Done; }
            Record->Identity = Header.Identity;
            Record->Length = Header.Length;
            Record->Offset.QuadPart = Header.Offset;
            Record->LockVolume = (BOOLEAN)Header.LockVolume;
            RtlCopyMemory(Record->Path, Header.Path, sizeof(Record->Path));
            RtlCopyMemory(Record->Data, Data, Header.Length);
            Record->Next = Recovery;
            Recovery = Record;
            Offset.QuadPart += Header.Length;
        }
        else goto Invalid;
    }
Replay:
    if (ValidateOnly) { Status = STATUS_SUCCESS; goto Done; }
    if (*LastState == 0 || *LastState == BootTransactionCommitted || *LastState == BootTransactionRolledBack)
    {
        FILE_DISPOSITION_INFORMATION Disposition;
        Disposition.DeleteFile = TRUE;
        Status = NtSetInformationFile(File, &Io, &Disposition, sizeof(Disposition),
                                      FileDispositionInformation);
    }
    else
    {
        /* Close the journal before taking any exclusive volume lock. */
        NtClose(File);
        File = NULL;
        if (*LastState != BootTransactionRollingBack)
        {
            Status = AppendBootTransactionState(Path, BootTransactionRollingBack);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        Status = FinishBootRecovery(Recovery, TRUE);
        Recovery = NULL;
        if (!NT_SUCCESS(Status)) goto Done;
        Status = AppendBootTransactionState(Path, BootTransactionRolledBack);
        if (!NT_SUCCESS(Status)) goto Done;
        *LastState = BootTransactionRolledBack;
        Status = OpenBootJournal(Path, FILE_OPEN, &File);
        if (NT_SUCCESS(Status))
        {
            FILE_DISPOSITION_INFORMATION Disposition;
            Disposition.DeleteFile = TRUE;
            Status = NtSetInformationFile(File, &Io, &Disposition, sizeof(Disposition),
                                          FileDispositionInformation);
        }
    }
    goto Done;
TornTail:
    /* Only an incomplete final frame is repairable. A complete frame with
     * a bad checksum is corruption, not evidence of an interrupted append.
     * Writers flush each undo frame before modifying its target. */
    if (*LastState == BootTransactionCommitted || *LastState == BootTransactionRolledBack)
        goto Invalid;
    if (ValidateOnly) { Status = STATUS_SUCCESS; goto Done; }
    Truncate.EndOfFile = FrameStart;
    Status = NtSetInformationFile(File, &Io, &Truncate, sizeof(Truncate),
                                  FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtFlushBuffersFile(File, &Io);
    if (!NT_SUCCESS(Status)) goto Done;
    goto Replay;
Invalid:
    DPRINT1("Invalid or incomplete boot recovery journal; preserving original file\n");
    Status = STATUS_DATA_ERROR;
Done:
    if (File) NtClose(File);
    FinishBootRecovery(Recovery, FALSE);
    return Status;
}

static NTSTATUS
InspectBootJournal(PCWSTR Path, BOOT_TRANSACTION_STATE *LastState)
{
    return InspectBootJournalEx(Path, LastState, FALSE);
}

/* Stage recovery is independent of image replacement recovery. Remove the
 * temporary archive first, even if restoring OS files later fails. */
static NTSTATUS
CheckPendingWimRecovery(PCWSTR PartitionPath)
{
    static const PCWSTR Journals[] = {SETUP_WIM_STAGE_JOURNAL, SETUP_WIM_RECOVERY_JOURNAL};
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Basic;
    NTSTATUS Status;
    ULONG Index, Orphans;

    for (Index = 0; Index < ARRAYSIZE(Journals); ++Index)
    {
        Status = CombinePaths(Path, ARRAYSIZE(Path), 2, PartitionPath, Journals[Index]);
        if (!NT_SUCCESS(Status)) return Status;
        RtlInitUnicodeString(&Name, Path);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtQueryAttributesFile(&Attributes, &Basic);
        if (NT_SUCCESS(Status))
        {
            Status = Index == 0 ? RecoverWimStagingJournal(Path) : RecoverWimReplacementJournal(Path);
            if (!NT_SUCCESS(Status)) return Status;
        }
        else if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND)
            return Status;
    }

    Status = DiscoverWimOrphans(PartitionPath, &Orphans);
    if (!NT_SUCCESS(Status)) return Status;
    return Orphans ? STATUS_OBJECT_NAME_COLLISION : STATUS_SUCCESS;
}

/* Use a fresh on-disk inventory, not the UI's pending partition edits. */
NTSTATUS NTAPI
RecoverSetupBootJournals(VOID)
{
    PPARTLIST List = CreatePartitionList();
    PLIST_ENTRY DiskLink, PartLink;
    ULONG Pass;
    NTSTATUS Status = STATUS_SUCCESS;
    if (!List) return STATUS_INSUFFICIENT_RESOURCES;
    /* Validate every discovered journal before modifying any target. */
    for (Pass = 0; Pass < 2; ++Pass)
    for (DiskLink = List->DiskListHead.Flink;
         DiskLink != &List->DiskListHead; DiskLink = DiskLink->Flink)
    {
        PDISKENTRY Disk = CONTAINING_RECORD(DiskLink, DISKENTRY, ListEntry);
        PLIST_ENTRY Heads[] = {&Disk->PrimaryPartListHead,
                              &Disk->LogicalPartListHead, &Disk->GptPartListHead};
        ULONG Index;
        for (Index = 0; Index < ARRAYSIZE(Heads); ++Index)
        {
            for (PartLink = Heads[Index]->Flink; PartLink != Heads[Index]; PartLink = PartLink->Flink)
            {
                PPARTENTRY Part = CONTAINING_RECORD(PartLink, PARTENTRY, ListEntry);
                WCHAR JournalPath[MAX_PATH];
                BOOT_TRANSACTION_STATE State;
                if (!Part->IsPartitioned || Part->New || !Part->DeviceName[0])
                    continue;
                Status = CheckPendingWimRecovery(Part->DeviceName);
                if (!NT_SUCCESS(Status)) goto Done;
                Status = RtlStringCchPrintfW(JournalPath, ARRAYSIZE(JournalPath),
                                            L"%ws\\rc95boot.recovery", Part->DeviceName);
                if (!NT_SUCCESS(Status)) goto Done;
                Status = InspectBootJournalEx(JournalPath, &State, Pass == 0);
                if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
                    Status = STATUS_SUCCESS;
                if (!NT_SUCCESS(Status)) goto Done;
            }
        }
    }
Done:
    DestroyPartitionList(List);
    return Status;
}

/* Check every required source before committing files, BCD or raw sectors.
 * WIM-deployed boot assets are authoritative for an installed OS. */
static NTSTATUS
ValidateBootSectorAsset(PCUNICODE_STRING Source, PCWSTR File, ULONG Size,
                        BOOLEAN Veneer)
{
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Name;
    BOOTCODE Image = {0};
    NTSTATUS Status = GetMediaBootFile(Path, ARRAYSIZE(Path), Source, File);
    if (!NT_SUCCESS(Status)) return Status;
    if (Veneer)
        Status = ReadVeneerBootImage(Path, &Image);
    else
    {
        RtlInitUnicodeString(&Name, Path);
        Status = ReadBootCodeFromFile(&Image, &Name, Size);
    }
    FreeBootCode(&Image);
    if (!NT_SUCCESS(Status))
        DPRINT1("Invalid boot-sector asset %S: 0x%08lx\n", Path, Status);
    return Status;
}

static
NTSTATUS
InstallBootManagerAndBootEntriesWorker(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING SystemRootPath,
    _Inout_ PHANDLE SystemVolumeHandle,
    _In_ ULONG DiskNumber, // const STORAGE_DEVICE_NUMBER* DeviceNumber,
    _In_ PARTITION_STYLE DiskStyle,
    _In_ BOOLEAN IsSuperFloppy,
    _In_ PCWSTR FileSystem,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ ULONG_PTR Options,
    _In_opt_ PCUNICODE_STRING OsVolume,
    _In_opt_ PCUNICODE_STRING OsPath,
    _In_ ULONG OsDiskNumber)
{
    NTSTATUS Status, StateStatus, RestoreStatus;
    BOOT_RECOVERY_RECORD *Recovery = NULL;
    WCHAR JournalPath[MAX_PATH];
    HANDLE JournalFile;
    BOOT_TRANSACTION_STATE PreviousState;
    BOOLEAN IsBIOS = ((ArchType == ARCH_PcAT) || (ArchType == ARCH_NEC98x86));
    UCHAR InstallType = (Options & 0x03);
    PCUNICODE_STRING BootSectorSource = OsPath ? OsPath : SourceRootPath;
    DISK_GEOMETRY Geometry;
    IO_STATUS_BLOCK GeometryIo;
    BOOLEAN Btrfs = !_wcsicmp(FileSystem, L"BTRFS");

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

    /* The persistent BIOS recovery journal currently records 512-byte
       sectors. Reject unsupported geometry before touching files or BCD. */
    Status = NtDeviceIoControlFile(*SystemVolumeHandle, NULL, NULL, NULL,
        &GeometryIo, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0,
        &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status)) return Status;
    if (GeometryIo.Information < sizeof(Geometry) || Geometry.BytesPerSector != SECTORSIZE)
        return STATUS_NOT_SUPPORTED;
    if (InstallType <= 1)
    {
        PCWSTR Asset = Btrfs ? L"btrfs_mbr.bin" :
            !_wcsicmp(FileSystem, L"NTFS") ? L"ntfs_mbr.bin" :
            !_wcsicmp(FileSystem, L"FAT32") ? L"fat_mbr.bin" : L"fat16_mbr.bin";
        ULONG Size = Btrfs ? BTRFS_BOOTSECTOR_SIZE :
            !_wcsicmp(FileSystem, L"NTFS") ? NTFS_BOOTSECTOR_SIZE : SECTORSIZE;
        Status = ValidateBootSectorAsset(BootSectorSource, Asset, Size, FALSE);
        if (!NT_SUCCESS(Status)) return Status;
        if (Btrfs)
        {
            Status = ValidateBootSectorAsset(BootSectorSource, L"veneer.exe", SECTORSIZE, TRUE);
            if (!NT_SUCCESS(Status)) return Status;
        }
        if (InstallType == 1 && DiskStyle == PARTITION_STYLE_MBR && !IsSuperFloppy)
        {
            Status = ValidateBootSectorAsset(BootSectorSource,
                Btrfs ? L"veneer_mbr.bin" : L"regular_mbr.bin", SECTORSIZE, FALSE);
            if (!NT_SUCCESS(Status)) return Status;
        }
    }
    else
    {
        Status = ValidateBootSectorAsset(SourceRootPath, L"fat.bin", SECTORSIZE, FALSE);
        if (!NT_SUCCESS(Status)) return Status;
    }

    /* Refuse to overwrite an interrupted installation's recovery data. */
    Status = CombinePaths(JournalPath, ARRAYSIZE(JournalPath), 2,
                          SystemRootPath->Buffer, L"rc95boot.recovery");
    if (!NT_SUCCESS(Status)) return Status;
    NtClose(*SystemVolumeHandle);
    *SystemVolumeHandle = NULL;
    Status = InspectBootJournal(JournalPath, &PreviousState);
    if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND &&
        Status != STATUS_OBJECT_PATH_NOT_FOUND)
        return Status;
    Status = OpenBootJournal(JournalPath, FILE_CREATE, &JournalFile);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Cannot create boot recovery journal; inspect any existing journal: %08lx\n", Status);
        return Status;
    }
    NtClose(JournalFile);
    Status = AppendBootTransactionState(JournalPath, BootTransactionActive);
    if (!NT_SUCCESS(Status)) return Status;

    /* Install the payload first, then update the existing BCD store. Do not
       write BIOS boot code if the BCD store cannot be opened or updated. */
    Status = InstallBootloaderFiles(SystemRootPath, SourceRootPath, OsPath);
    if (!NT_SUCCESS(Status))
        goto RecoveryDone;
    {
        UNICODE_STRING VolumeName = *SystemRootPath;
        TrimTrailingPathSeparators_UStr(&VolumeName);
        Status = pOpenDeviceEx_UStr(&VolumeName, SystemVolumeHandle, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE);
        if (!NT_SUCCESS(Status)) goto RecoveryDone;
    }
    if (OsPath && OsVolume)
    {
        HANDLE OsHandle;
        UNICODE_STRING Name = *OsVolume;
        PCWSTR Root;
        TrimTrailingPathSeparators_UStr(&Name);
        if (!RtlPrefixUnicodeString(&Name, OsPath, TRUE) ||
            OsPath->Length <= Name.Length ||
            OsPath->Buffer[Name.Length / sizeof(WCHAR)] != L'\\' ||
            OsPath->Length <= Name.Length + sizeof(WCHAR))
            Status = STATUS_INVALID_PARAMETER;
        else
        {
            Root = OsPath->Buffer + Name.Length / sizeof(WCHAR);
            Status = pOpenDeviceEx_UStr(&Name, &OsHandle, GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE);
            if (NT_SUCCESS(Status))
            {
                Status = InstallBcdBootEntry(SystemRootPath, SourceRootPath, OsHandle,
                    OsDiskNumber, !!(Options & BOOT_INSTALL_UPGRADE), FALSE, Root, OsPath);
                NtClose(OsHandle);
            }
        }
    }
    else
        Status = InstallBcdBootEntry(SystemRootPath, SourceRootPath, *SystemVolumeHandle,
            DiskNumber, !!(Options & BOOT_INSTALL_UPGRADE), FALSE, NULL, NULL);
    /* Release the discovery handle before any exclusive volume lock. */
    NtClose(*SystemVolumeHandle);
    *SystemVolumeHandle = NULL;
    if (!NT_SUCCESS(Status))
        goto RecoveryDone;

    if (InstallType <= 1)
    {
        ULONG Length = SECTORSIZE;
        if (_wcsicmp(FileSystem, L"NTFS") == 0) Length = 8 * SECTORSIZE;
        if (_wcsicmp(FileSystem, L"BTRFS") == 0) Length = BTRFS_BOOTSECTOR_SIZE;
        /* Recovery records retain bytes, not volume handles. */
        {
            Status = CaptureBootRange(&Recovery, SystemRootPath->Buffer, 0, Length, TRUE, JournalPath);
            if (!NT_SUCCESS(Status)) goto RecoveryDone;
            if (_wcsicmp(FileSystem, L"FAT32") == 0)
            {
                USHORT Backup = *(PUSHORT)(Recovery->Data + 0x32);
                USHORT Reserved = *(PUSHORT)(Recovery->Data + 0x0E);
                if (Backup && Backup != 0xFFFF)
                {
                    if (Backup >= Reserved) { Status = STATUS_INVALID_PARAMETER; goto RecoveryDone; }
                    Status = CaptureBootRange(&Recovery, SystemRootPath->Buffer,
                                              (LONGLONG)Backup * SECTORSIZE, SECTORSIZE, TRUE, JournalPath);
                    if (!NT_SUCCESS(Status)) goto RecoveryDone;
                }
            }
        }
        /* Step 1: Write the VBR */
        Status = InstallVBRToPartition(SystemRootPath,
                                       BootSectorSource,
                                       DestinationArcPath,
                                       FileSystem);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("InstallVBRToPartition() failed (Status 0x%08lx)\n", Status);
            goto RecoveryDone;
        }

        /* Step 2: Write the MBR if the disk containing the
         * system partition is MBR and not a super-floppy */
        if ((InstallType == 1) && (DiskStyle == PARTITION_STYLE_MBR) && !IsSuperFloppy)
        {
            WCHAR SystemDiskPath[MAX_PATH];
            RtlStringCchPrintfW(SystemDiskPath, _countof(SystemDiskPath),
                                L"\\Device\\Harddisk%d\\Partition0",
                                DiskNumber);
            /* Capture gap first, then MBR, so rollback restores MBR first. */
            if (_wcsicmp(FileSystem, L"BTRFS") == 0)
            {
                Status = CaptureBootRange(&Recovery, SystemDiskPath, SECTORSIZE, SECTORSIZE, FALSE, JournalPath);
                if (!NT_SUCCESS(Status)) goto RecoveryDone;
            }
            Status = CaptureBootRange(&Recovery, SystemDiskPath, 0, SECTORSIZE, FALSE, JournalPath);
            if (!NT_SUCCESS(Status)) goto RecoveryDone;
            Status = InstallMbrBootCodeToDisk(SystemRootPath,
                                              BootSectorSource,
                                              SystemDiskPath,
                                              FileSystem);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("InstallMbrBootCodeToDisk() failed (Status 0x%08lx)\n", Status);
                goto RecoveryDone;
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
        Status = GetMediaBootFile(SrcPath, ARRAYSIZE(SrcPath), SourceRootPath, L"fat.bin");
        if (!NT_SUCCESS(Status)) goto RecoveryDone;

        DPRINT1("Install FAT12 bootcode: %S ==> %S\n", SrcPath, SystemRootPath->Buffer);
        Status = CaptureBootRange(&Recovery, SystemRootPath->Buffer, 0, SECTORSIZE, TRUE, JournalPath);
        if (!NT_SUCCESS(Status)) goto RecoveryDone;
        Status = InstallBootCodeToDisk(SrcPath, SystemRootPath->Buffer, InstallFat12BootCode);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("InstallBootCodeToDisk(FAT12) failed (Status 0x%08lx)\n", Status);
            goto RecoveryDone;
        }
    }

RecoveryDone:
    if (NT_SUCCESS(Status))
    {
        Status = AppendBootTransactionState(JournalPath, BootTransactionCommitting);
        if (NT_SUCCESS(Status))
            Status = FlushBootRecoveryTargets(Recovery);
        if (NT_SUCCESS(Status))
        {
            /* A failed terminal append may already have reached storage.
             * Do not roll back an ambiguously committed transaction. */
            StateStatus = AppendBootTransactionState(JournalPath, BootTransactionCommitted);
            FinishBootRecovery(Recovery, FALSE);
            return StateStatus;
        }
    }

    /* An unsuccessful append may have left a torn frame. Never append
     * another state behind it; use the same validated restart reader. */
    FinishBootRecovery(Recovery, FALSE);
    Recovery = NULL;
    RestoreStatus = InspectBootJournal(JournalPath, &PreviousState);
    if (!NT_SUCCESS(RestoreStatus))
        return RestoreStatus;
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
 * BIOS installation creates or updates a BCD store and never creates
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
InstallBootManagerAndBootEntriesEx(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ ULONG_PTR Options,
    _In_opt_ PCUNICODE_STRING OsVolume,
    _In_opt_ PCUNICODE_STRING OsPath,
    _In_ ULONG OsDiskNumber)
{
    NTSTATUS Status;
    HANDLE DeviceHandle;
    FILE_FS_DEVICE_INFORMATION DeviceInfo;
    ULONG DiskNumber;
    PARTITION_STYLE PartitionStyle;
    BOOLEAN IsSuperFloppy;
    WCHAR FileSystem[MAX_PATH+1];

    /* Remove any trailing backslash if needed */
    UNICODE_STRING RootPartition;

    if (!SystemRootPath || !SystemRootPath->Buffer || !SystemRootPath->Length ||
        !SourceRootPath || !SourceRootPath->Buffer ||
        !DestinationArcPath || !DestinationArcPath->Buffer)
        return STATUS_INVALID_PARAMETER;
    RootPartition = *SystemRootPath;
    TrimTrailingPathSeparators_UStr(&RootPartition);
    if (!RootPartition.Length)
        return STATUS_INVALID_PARAMETER;

    if ((OsVolume == NULL) != (OsPath == NULL))
        return STATUS_INVALID_PARAMETER;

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
    if (NT_SUCCESS(Status) && !*FileSystem)
        Status = STATUS_UNRECOGNIZED_VOLUME;
    if (!NT_SUCCESS(Status))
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

        PARTITION_INFORMATION_EX PartEx;
        PARTITION_INFORMATION PartitionInfo;

        /* Retrieve the disk number. NOTE: Fails for floppy disks. */
        Status = NtDeviceIoControlFile(DeviceHandle,
                                       NULL, NULL, NULL,
                                       &IoStatusBlock,
                                       IOCTL_STORAGE_GET_DEVICE_NUMBER,
                                       NULL, 0,
                                       &DeviceNumber, sizeof(DeviceNumber));
        if (!NT_SUCCESS(Status))
            goto Quit; /* This may be a dynamic volume, which is unsupported */
        if (IoStatusBlock.Information < sizeof(DeviceNumber) ||
            DeviceNumber.DeviceType != DeviceInfo.DeviceType)
        {
            Status = STATUS_DATA_ERROR;
            goto Quit;
        }
        if (DeviceNumber.DeviceNumber == ULONG_MAX)
        {
            DPRINT1("Invalid disk number reported, bail out\n");
            Status = STATUS_NOT_FOUND;
            goto Quit;
        }

        /* A GEOMETRY_EX query may return only the fixed geometry header.
         * It does not guarantee a DISK_PARTITION_INFO extension on a volume.
         * Query the volume's partition style directly. Only legacy MBR
         * implementations may fall back to the non-EX partition request. */
        Status = NtDeviceIoControlFile(DeviceHandle, NULL, NULL, NULL,
                                       &IoStatusBlock, IOCTL_DISK_GET_PARTITION_INFO_EX,
                                       NULL, 0, &PartEx, sizeof(PartEx));
        if (BootIdentityLegacyIoctl(Status))
            PartitionStyle = PARTITION_STYLE_MBR;
        else
        {
            if (!NT_SUCCESS(Status)) goto Quit;
            if (IoStatusBlock.Information < sizeof(PartEx))
            {
                Status = STATUS_DATA_ERROR;
                goto Quit;
            }
            PartitionStyle = PartEx.PartitionStyle;
        }

        if (PartitionStyle != PARTITION_STYLE_MBR &&
            PartitionStyle != PARTITION_STYLE_GPT)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Quit;
        }

        DiskNumber = DeviceNumber.DeviceNumber;
        IsSuperFloppy = FALSE;
        if (PartitionStyle == PARTITION_STYLE_MBR)
        {
            Status = NtDeviceIoControlFile(DeviceHandle, NULL, NULL, NULL,
                                           &IoStatusBlock, IOCTL_DISK_GET_PARTITION_INFO,
                                           NULL, 0, &PartitionInfo, sizeof(PartitionInfo));
            if (!NT_SUCCESS(Status)) goto Quit;
            if (IoStatusBlock.Information < sizeof(PartitionInfo))
            {
                Status = STATUS_DATA_ERROR;
                goto Quit;
            }
            /* A protective MBR is not a legacy MBR disk. */
            if (PartitionInfo.PartitionType == 0xEE)
            {
                Status = STATUS_NOT_SUPPORTED;
                goto Quit;
            }
            IsSuperFloppy = PartitionInfo.StartingOffset.QuadPart == 0 &&
                            PartitionInfo.HiddenSectors == 0;
        }
    }

    Status = InstallBootManagerAndBootEntriesWorker(
                ArchType, SystemRootPath, &DeviceHandle,
                DiskNumber, PartitionStyle, IsSuperFloppy, FileSystem,
                SourceRootPath, DestinationArcPath, Options,
                OsVolume, OsPath, OsDiskNumber);

Quit:
    if (DeviceHandle) NtClose(DeviceHandle);
    return Status;
}

NTSTATUS
NTAPI
InstallBootManagerAndBootEntries(
    ARCHITECTURE_TYPE ArchType,
    PCUNICODE_STRING SystemRootPath,
    PCUNICODE_STRING SourceRootPath,
    PCUNICODE_STRING DestinationArcPath,
    ULONG_PTR Options)
{
    return InstallBootManagerAndBootEntriesEx(ArchType, SystemRootPath,
        SourceRootPath, DestinationArcPath, Options, NULL, NULL, MAXULONG);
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
    UNICODE_STRING RootDrive;

    if (!RemovableRootPath || !RemovableRootPath->Buffer || !RemovableRootPath->Length ||
        !SourceRootPath || !SourceRootPath->Buffer ||
        !DestinationArcPath || !DestinationArcPath->Buffer)
        return STATUS_INVALID_PARAMETER;
    RootDrive = *RemovableRootPath;
    TrimTrailingPathSeparators_UStr(&RootDrive);
    if (!RootDrive.Length)
        return STATUS_INVALID_PARAMETER;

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
