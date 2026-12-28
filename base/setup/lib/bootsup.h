/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bootloader support functions
 * COPYRIGHT:   Copyright 2017-2024 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
 *              Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#define BOOT_INSTALL_UPGRADE 0x100u

NTSTATUS
NTAPI
InstallBootManagerAndBootEntries(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING SystemRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath,
    _In_ ULONG_PTR Options);

NTSTATUS
NTAPI
InstallBootManagerAndBootEntriesEx(
    ARCHITECTURE_TYPE ArchType, PCUNICODE_STRING SystemRootPath,
    PCUNICODE_STRING SourceRootPath, PCUNICODE_STRING DestinationArcPath,
    ULONG_PTR Options, PCUNICODE_STRING OsVolume, PCUNICODE_STRING OsPath,
    ULONG OsDiskNumber);

NTSTATUS
NTAPI
InstallBootcodeToRemovable(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PCUNICODE_STRING RemovableRootPath,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath);

/* EOF */

NTSTATUS NTAPI RecoverSetupBootJournals(VOID);

/* Shared persistent recovery identity; no device numbers are serialized. */
typedef struct _BOOT_DEVICE_IDENTITY
{
    ULONG Style;
    ULONG Signature;
    GUID DiskId;
    GUID PartitionId;
    LONGLONG Start;
    LONGLONG Length;
    LONGLONG DiskLength;
    ULONG SectorSize;
    ULONG WholeDisk;
    ULONG PartitionType;
} BOOT_DEVICE_IDENTITY;

NTSTATUS QueryBootDeviceIdentity(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity);
/* Optional current device number is not serialized in recovery journals. */
/* Raw handles must have been opened on a known physical disk/partition. */
NTSTATUS QueryBootDeviceIdentityRaw(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity, PULONG DiskNumber);
NTSTATUS QueryBootDeviceIdentityEx(HANDLE Device, BOOT_DEVICE_IDENTITY *Identity, PULONG DiskNumber);
BOOLEAN IsValidBootIdentity(const BOOT_DEVICE_IDENTITY *Id);
NTSTATUS ResolveBootDevice(const BOOT_DEVICE_IDENTITY *Expected, PWSTR Path, SIZE_T Capacity);

NTSTATUS
InstallEfiBootEntries(
    _In_ PCUNICODE_STRING EspRoot,
    _In_ PCUNICODE_STRING OsVolume,
    _In_ PCUNICODE_STRING OsPath,
    _In_ PCUNICODE_STRING SourceRoot,
    _In_ ULONG OsDiskNumber,
    _In_ BOOLEAN Upgrade);

NTSTATUS RegisterEfiBootEntry(PCUNICODE_STRING EspRoot, ULONG ExpectedDisk);
