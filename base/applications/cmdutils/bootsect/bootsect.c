/*
 * PROJECT:    RC95-OS Bootsect
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Install RC95LDR BIOS boot code on a local volume
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <wchar.h>
#include <strsafe.h>

#include "bootsect_core.h"

/* Documented Win32 control code; older SDK headers omit this definition. */
#ifndef FSCTL_ALLOW_EXTENDED_DASD_IO
#define FSCTL_ALLOW_EXTENDED_DASD_IO CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 32, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

typedef struct _VOLUME_IO
{
    HANDLE Handle;
    BYTE *Buffer;                /* Page-aligned raw I/O bounce buffer */
    DWORD FirstError;            /* Preserve the original failure through rollback */
} VOLUME_IO;

static void
Usage(void)
{
    wprintf(L"RC95-OS Bootsect - native RC95LDR BIOS volume boot code\n"
            L"Usage: bootsect [/rc95ldr] [/check] [/source <WINNT-directory>] <drive:>\n"
            L"       bootsect /?\n\n"
            L"  /rc95ldr  Install boot code that loads \\RC95LDR.SYS (default).\n"
            L"  /check    Inspect the volume without writing; report pending changes.\n"
            L"  /source   Read the matching staged Boot\\PCAT image rather than embedded code.\n\n"
            L"Supported volumes: FAT16, FAT32 and NTFS with 512-byte logical sectors.\n"
            L"The volume must be lockable to update it. Administrator access is required.\n"
            L"Use BCDBOOT <WINNT-directory> /s <drive:> /f BIOS for RC95LDR.SYS and Boot\\BCD.\n"
            L"Bootsect does not change the MBR or edit BCD.\n");
}

static void
ReportError(const WCHAR *Operation, DWORD Error)
{
    WCHAR Message[512];

    fwprintf(stderr, L"%ls (error %lu)", Operation, (unsigned long)Error);
    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, Error, 0, Message, ARRAYSIZE(Message), NULL))
        fwprintf(stderr, L": %ls", Message);
    else
        fwprintf(stderr, L"\n");
}

static int
RememberError(VOLUME_IO *Volume, DWORD Error)
{
    if (!Volume->FirstError)
        Volume->FirstError = Error;
    return 0;
}

static int
Seek(VOLUME_IO *Volume, uint64_t Sector)
{
    LARGE_INTEGER Offset;

    /* The layout validator restricts the absolute LBA to 32 bits. */
    Offset.QuadPart = (LONGLONG)(Sector * BOOTSECT_SECTOR_SIZE);
    if (!SetFilePointerEx(Volume->Handle, Offset, NULL, FILE_BEGIN))
        return RememberError(Volume, GetLastError());
    return 1;
}

static int
ReadSectors(void *Context, uint64_t Sector, unsigned Count, void *Buffer)
{
    VOLUME_IO *Volume = Context;
    DWORD Bytes = Count * BOOTSECT_SECTOR_SIZE, Transferred;

    if (!Seek(Volume, Sector))
        return 0;
    if (!ReadFile(Volume->Handle, Volume->Buffer, Bytes, &Transferred, NULL))
        return RememberError(Volume, GetLastError());
    if (Transferred != Bytes)
        return RememberError(Volume, ERROR_HANDLE_EOF);

    CopyMemory(Buffer, Volume->Buffer, Bytes);
    return 1;
}

static int
WriteSectors(void *Context, uint64_t Sector, unsigned Count, const void *Buffer)
{
    VOLUME_IO *Volume = Context;
    DWORD Bytes = Count * BOOTSECT_SECTOR_SIZE, Transferred;

    if (!Seek(Volume, Sector))
        return 0;
    CopyMemory(Volume->Buffer, Buffer, Bytes);
    if (!WriteFile(Volume->Handle, Volume->Buffer, Bytes, &Transferred, NULL))
        return RememberError(Volume, GetLastError());
    if (Transferred != Bytes)
        return RememberError(Volume, ERROR_WRITE_FAULT);
    return 1;
}

static int
FlushVolume(void *Context)
{
    VOLUME_IO *Volume = Context;
    if (!FlushFileBuffers(Volume->Handle))
        return RememberError(Volume, GetLastError());
    return 1;
}

static BOOL
VolumeControl(HANDLE Handle, DWORD Code)
{
    DWORD Returned;
    return DeviceIoControl(Handle, Code, NULL, 0, NULL, 0, &Returned, NULL);
}

static BOOL
VolumeGeometry(HANDLE Handle, unsigned *BytesPerSector,
               uint64_t *VolumeSectors, uint64_t *FirstSector)
{
    DISK_GEOMETRY Geometry;
    PARTITION_INFORMATION_EX Partition;
    GET_LENGTH_INFORMATION Length;
    DWORD Returned;

    if (!DeviceIoControl(Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY,
                         NULL, 0, &Geometry, sizeof(Geometry), &Returned, NULL))
        return FALSE;
    if (Returned < sizeof(Geometry))
        goto Invalid;

    *BytesPerSector = Geometry.BytesPerSector;
    if (*BytesPerSector != BOOTSECT_SECTOR_SIZE)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!DeviceIoControl(Handle, IOCTL_DISK_GET_PARTITION_INFO_EX,
                         NULL, 0, &Partition, sizeof(Partition), &Returned, NULL))
        return FALSE;
    if (Returned < sizeof(Partition) ||
        (Partition.PartitionStyle != PARTITION_STYLE_MBR &&
         Partition.PartitionStyle != PARTITION_STYLE_GPT) ||
        Partition.StartingOffset.QuadPart < 0 ||
        Partition.StartingOffset.QuadPart % BOOTSECT_SECTOR_SIZE ||
        Partition.PartitionLength.QuadPart <= 0 ||
        Partition.PartitionLength.QuadPart % BOOTSECT_SECTOR_SIZE)
        goto Invalid;

    if (!DeviceIoControl(Handle, IOCTL_DISK_GET_LENGTH_INFO,
                         NULL, 0, &Length, sizeof(Length), &Returned, NULL))
        return FALSE;
    if (Returned < sizeof(Length) ||
        Length.Length.QuadPart != Partition.PartitionLength.QuadPart)
        goto Invalid;

    *FirstSector = (uint64_t)Partition.StartingOffset.QuadPart / BOOTSECT_SECTOR_SIZE;
    *VolumeSectors = (uint64_t)Length.Length.QuadPart / BOOTSECT_SECTOR_SIZE;
    return TRUE;

Invalid:
    SetLastError(ERROR_INVALID_DATA);
    return FALSE;
}

static const WCHAR *
LayoutName(BOOTSECT_FS FileSystem)
{
    switch (FileSystem)
    {
        case BootsectFat16: return L"FAT16";
        case BootsectFat32: return L"FAT32";
        case BootsectNtfs: return L"NTFS";
        default: return L"Unknown";
    }
}

static void
ReportResult(BOOTSECT_RESULT Result, DWORD Error)
{
    const WCHAR *Message;

    switch (Result)
    {
        case BootsectUnsupportedSectorSize:
            Message = L"Only 512-byte logical sectors are supported.";
            break;
        case BootsectInvalidBpb:
            Message = L"Invalid or inconsistent filesystem boot record.";
            break;
        case BootsectUnsupportedFilesystem:
            Message = L"Only FAT16, FAT32 and NTFS are supported (not FAT12).";
            break;
        case BootsectUnsupportedLayout:
            Message = L"The volume layout is incompatible with the native BIOS boot code.";
            break;
        case BootsectInvalidImage:
            Message = L"The staged PCAT boot image is missing or has an invalid VBR layout.";
            break;
        case BootsectReadFailed:
            Message = L"Unable to capture the existing boot sectors; nothing was written.";
            break;
        case BootsectChangedVolume:
            Message = L"The volume changed while being checked; nothing was written.";
            break;
        case BootsectRestored:
            Message = L"Update failed; attempted sectors were restored and verified.";
            break;
        case BootsectRestoreFailed:
            Message = L"Update failed AND restoration could not be verified. "
                      L"The volume may not boot; repair it before restarting.";
            break;
        default:
            Message = L"Unexpected boot sector error.";
            break;
    }

    fwprintf(stderr, L"%ls\n", Message);
    if (Error)
        ReportError(L"Raw volume I/O", Error);
}

/* Read staged images before locking the destination; the source installation
 * can be on that very volume. Only the selected filesystem image is required. */
static unsigned
ReadPcatImage(PCWSTR Source, PCWSTR Name, BYTE *Buffer, DWORD Expected)
{
    WCHAR Path[MAX_PATH * 4];
    HANDLE File;
    LARGE_INTEGER Size;
    DWORD Read = 0;
    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\Boot\\PCAT\\%s", Source, Name)))
        return 0;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return 0;
    if (!GetFileSizeEx(File, &Size) || Size.QuadPart != Expected ||
        !ReadFile(File, Buffer, Expected, &Read, NULL) || Read != Expected)
        Read = 0;
    CloseHandle(File);
    return Read;
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR Root[] = L"X:\\";
    WCHAR Device[] = L"\\\\.\\X:";
    WCHAR FileSystem[32];
    WCHAR Drive = 0;
    PCWSTR Source = NULL;
    BYTE Fat16[512], Fat32[512], Ntfs[4096];
    unsigned Fat16Size = 0, Fat32Size = 0, NtfsSize = 0;
    int CheckOnly = 0, NativeOption = 0, Changed, Index, ExitCode = 1;
    BOOL Locked = FALSE;
    unsigned BytesPerSector;
    uint64_t VolumeSectors, FirstSector;
    uint8_t Primary[BOOTSECT_SECTOR_SIZE];
    BOOTSECT_LAYOUT Layout;
    BOOTSECT_RESULT Result;
    VOLUME_IO Volume;
    BOOTSECT_IO Io;
    DWORD Error, Type;

    if (argc == 2 && (!_wcsicmp(argv[1], L"/?") || !_wcsicmp(argv[1], L"/help")))
    {
        Usage();
        return 0;
    }

    for (Index = 1; Index < argc; ++Index)
    {
        const WCHAR *Arg = argv[Index];

        if (!_wcsicmp(Arg, L"/rc95ldr") && !NativeOption)
            NativeOption = 1;
        else if (!_wcsicmp(Arg, L"/check") && !CheckOnly)
            CheckOnly = 1;
        else if (!_wcsicmp(Arg, L"/source") && !Source && Index + 1 < argc)
            Source = argv[++Index];
        else if (!Drive && wcslen(Arg) == 2 && Arg[1] == L':' &&
                 ((Arg[0] >= L'A' && Arg[0] <= L'Z') ||
                  (Arg[0] >= L'a' && Arg[0] <= L'z')))
            Drive = Arg[0];
        else
        {
            fwprintf(stderr, L"Invalid or duplicate argument: %ls\n", Arg);
            Usage();
            return 1;
        }
    }

    if (!Drive)
    {
        Usage();
        return 1;
    }

    Root[0] = Device[4] = Drive;
    Type = GetDriveTypeW(Root);
    if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE)
    {
        fwprintf(stderr, L"%ls is not a local disk volume.\n", Root);
        return 1;
    }

    /* Confirm the mounted filesystem before locking out further opens. */
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL,
                               FileSystem, ARRAYSIZE(FileSystem)))
    {
        ReportError(L"Cannot identify the mounted filesystem", GetLastError());
        return 1;
    }
    if (_wcsicmp(FileSystem, L"FAT") && _wcsicmp(FileSystem, L"FAT16") &&
        _wcsicmp(FileSystem, L"FAT32") && _wcsicmp(FileSystem, L"NTFS"))
    {
        ReportResult(BootsectUnsupportedFilesystem, 0);
        return 1;
    }

    if (Source)
    {
        Fat16Size = ReadPcatImage(Source, L"fat16_mbr.bin", Fat16, sizeof(Fat16));
        Fat32Size = ReadPcatImage(Source, L"fat_mbr.bin", Fat32, sizeof(Fat32));
        NtfsSize = ReadPcatImage(Source, L"ntfs_mbr.bin", Ntfs, sizeof(Ntfs));
    }

    ZeroMemory(&Volume, sizeof(Volume));
    Volume.Handle = CreateFileW(Device,
                                GENERIC_READ | (CheckOnly ? 0 : GENERIC_WRITE),
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING,
                                FILE_FLAG_NO_BUFFERING |
                                (CheckOnly ? 0 : FILE_FLAG_WRITE_THROUGH),
                                NULL);
    if (Volume.Handle == INVALID_HANDLE_VALUE)
    {
        ReportError(L"Cannot open the volume", GetLastError());
        return 1;
    }

    Volume.Buffer = VirtualAlloc(NULL, BOOTSECT_MAX_SECTORS * BOOTSECT_SECTOR_SIZE,
                                 MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Volume.Buffer)
    {
        ReportError(L"Cannot allocate the raw I/O buffer", GetLastError());
        goto Cleanup;
    }

    /* Never downgrade to an unlocked write, even on a busy system partition. */
    if (!CheckOnly)
    {
        if (!VolumeControl(Volume.Handle, FSCTL_LOCK_VOLUME))
        {
            ReportError(L"Cannot lock the volume; no boot sectors were written", GetLastError());
            goto Cleanup;
        }
        Locked = TRUE;
    }

    if (!VolumeGeometry(Volume.Handle, &BytesPerSector, &VolumeSectors, &FirstSector))
    {
        ReportError(L"Cannot establish a supported 512-byte partition geometry", GetLastError());
        goto Cleanup;
    }

    if (!ReadSectors(&Volume, 0, 1, Primary))
    {
        ReportResult(BootsectReadFailed, Volume.FirstError);
        goto Cleanup;
    }

    Result = BootsectGetLayout(Primary, BytesPerSector, VolumeSectors, FirstSector, &Layout);
    if (Result != BootsectSuccess)
    {
        ReportResult(Result, 0);
        goto Cleanup;
    }

    /*
     * FAT drivers may report either FAT or the exact FAT variant. NTFS
     * must agree with its OEM ID, and a reported exact FAT variant must
     * agree with the cluster-count classification.
     */
    if ((_wcsicmp(FileSystem, L"NTFS") == 0) != (Layout.FileSystem == BootsectNtfs) ||
        (!_wcsicmp(FileSystem, L"FAT16") && Layout.FileSystem != BootsectFat16) ||
        (!_wcsicmp(FileSystem, L"FAT32") && Layout.FileSystem != BootsectFat32))
    {
        ReportResult(BootsectInvalidBpb, 0);
        goto Cleanup;
    }

    if (Layout.FileSystem == BootsectNtfs)
    {
        /*
         * The NTFS backup is outside the filesystem's addressable range.
         * RC95 raw volume handles already allow that access; Windows may
         * require this FSCTL. A complete backup read is still mandatory.
         */
        if (!VolumeControl(Volume.Handle, FSCTL_ALLOW_EXTENDED_DASD_IO))
        {
            Error = GetLastError();
            if (Error != ERROR_INVALID_FUNCTION && Error != ERROR_NOT_SUPPORTED &&
                Error != ERROR_INVALID_PARAMETER && Error != ERROR_CALL_NOT_IMPLEMENTED)
            {
                ReportError(L"Cannot enable access to the NTFS backup sector", Error);
                goto Cleanup;
            }
        }
    }

    wprintf(L"%lc: %ls, %u boot sector(s)",
            Drive, LayoutName(Layout.FileSystem), Layout.ImageSectors);
    if (Layout.BackupSector != BOOTSECT_NO_BACKUP)
        wprintf(L", backup sector %I64u", (unsigned long long)Layout.BackupSector);
    wprintf(L".\n");

    Io.Context = &Volume;
    Io.Read = ReadSectors;
    Io.Write = WriteSectors;
    Io.Flush = FlushVolume;
    if (Source)
    {
        const BYTE *Image = Layout.FileSystem == BootsectFat16 ? Fat16 :
                            Layout.FileSystem == BootsectFat32 ? Fat32 : Ntfs;
        unsigned ImageSize = Layout.FileSystem == BootsectFat16 ? Fat16Size :
                             Layout.FileSystem == BootsectFat32 ? Fat32Size : NtfsSize;
        Result = BootsectUpdateWithImage(&Io, &Layout, Primary, Image, ImageSize,
                                         CheckOnly, &Changed);
    }
    else
        Result = BootsectUpdate(&Io, &Layout, Primary, CheckOnly, &Changed);
    if (Result != BootsectSuccess)
    {
        ReportResult(Result, Volume.FirstError);
        if (Result == BootsectRestoreFailed)
            ExitCode = 2;
        goto Cleanup;
    }

    if (!Changed)
        wprintf(L"The native RC95LDR volume boot code is already up to date.\n");
    else if (CheckOnly)
        wprintf(L"The native RC95LDR boot code would be updated. Nothing was written.\n");
    else
        wprintf(L"The native RC95LDR volume boot code was installed and verified.\n"
                L"BIOS boot also requires \\RC95LDR.SYS and \\Boot\\BCD (use BCDBOOT /f BIOS).\n");

    ExitCode = 0;

Cleanup:
    if (Locked && !VolumeControl(Volume.Handle, FSCTL_UNLOCK_VOLUME))
    {
        ReportError(L"Cannot explicitly unlock the volume; closing the handle", GetLastError());
        if (!ExitCode)
            ExitCode = 1;
    }
    if (Volume.Buffer)
        VirtualFree(Volume.Buffer, 0, MEM_RELEASE);
    CloseHandle(Volume.Handle);
    return ExitCode;
}
