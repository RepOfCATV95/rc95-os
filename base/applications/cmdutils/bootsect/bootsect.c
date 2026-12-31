/*
 * PROJECT:    RC95-OS Bootsect
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Install RC95LDR BIOS boot code on a local volume
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <windows.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>
#include <wchar.h>
#include <strsafe.h>

#include "bootsect_core.h"
#include "bootsect_win32.h"

/* Documented Win32 control code; older SDK headers omit this definition. */
#ifndef FSCTL_ALLOW_EXTENDED_DASD_IO
#define FSCTL_ALLOW_EXTENDED_DASD_IO CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 32, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

typedef struct _VOLUME_IO
{
    HANDLE Handle;
    HANDLE IoEvent;
    BYTE *Buffer;                /* Page-aligned raw I/O bounce buffer */
    DWORD FirstError;            /* Preserve the original failure through rollback */
    unsigned BytesPerSector;
    uint64_t SectorCount;       /* Independently verified partition bounds */
} VOLUME_IO;

#ifndef BOOTSECT_NO_MAIN
static void
Usage(void)
{
    wprintf(L"RC95-OS Bootsect - native RC95LDR BIOS volume boot code\n"
            L"Usage: bootsect [/rc95ldr] [/check] [/source <WINNT-directory>] <drive:>\n"
            L"       bootsect /?\n\n"
            L"  /rc95ldr  Install boot code that loads \\RC95LDR.SYS (default).\n"
            L"  /check    Inspect the volume without writing; report pending changes.\n"
            L"  /source   Read the matching staged Boot\\PCAT image rather than embedded code.\n\n"
            L"Supported volumes: FAT16, FAT32 and NTFS with 512- or 4096-byte logical sectors.\n"
            L"The volume must be lockable to update it. Administrator access is required.\n"
            L"Use BCDBOOT <WINNT-directory> /s <drive:> /f BIOS for RC95LDR.SYS and Boot\\BCD.\n"
            L"Bootsect does not change the MBR or edit BCD.\n");
}
#endif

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

/* Pass the byte offset to the I/O request itself. Some RC95 volume
 * stacks do not implement FilePositionInformation, and sequential file
 * pointer changes are unnecessary for raw sector reads and writes. */
static int
TransferSectors(VOLUME_IO *Volume, uint64_t Sector, unsigned Count,
                void *Buffer, int Write)
{
    OVERLAPPED Operation;
    uint64_t Offset;
    DWORD Bytes, Transferred = 0;
    BOOL Success;

    if (!Volume->BytesPerSector || !Count ||
        Count > BOOTSECT_MAX_IMAGE_BYTES / Volume->BytesPerSector ||
        Sector >= Volume->SectorCount ||
        Count > Volume->SectorCount - Sector)
        return RememberError(Volume, ERROR_INVALID_PARAMETER);

    ZeroMemory(&Operation, sizeof(Operation));
    Offset = Sector * Volume->BytesPerSector;
    Operation.Offset = (DWORD)Offset;
    Operation.OffsetHigh = (DWORD)(Offset >> 32);
    Operation.hEvent = Volume->IoEvent;
    if (!ResetEvent(Volume->IoEvent))
        return RememberError(Volume, GetLastError());

    Bytes = Count * Volume->BytesPerSector;
    if (Write)
    {
        CopyMemory(Volume->Buffer, Buffer, Bytes);
        Success = WriteFile(Volume->Handle, Volume->Buffer, Bytes,
                            &Transferred, &Operation);
    }
    else
        Success = ReadFile(Volume->Handle, Volume->Buffer, Bytes,
                           &Transferred, &Operation);

    if (!Success && GetLastError() == ERROR_IO_PENDING)
        Success = GetOverlappedResult(Volume->Handle, &Operation, &Transferred, TRUE);
    if (!Success)
        return RememberError(Volume, GetLastError());
    if (Transferred != Bytes)
        return RememberError(Volume, Write ? ERROR_WRITE_FAULT : ERROR_HANDLE_EOF);

    if (!Write)
        CopyMemory(Buffer, Volume->Buffer, Bytes);
    return 1;
}

static int
ReadSectors(void *Context, uint64_t Sector, unsigned Count, void *Buffer)
{
    return TransferSectors(Context, Sector, Count, Buffer, 0);
}

static int
WriteSectors(void *Context, uint64_t Sector, unsigned Count, const void *Buffer)
{
    return TransferSectors(Context, Sector, Count, (void *)Buffer, 1);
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
UnsupportedControl(DWORD Error)
{
    return Error == ERROR_INVALID_FUNCTION || Error == ERROR_NOT_SUPPORTED ||
           Error == ERROR_CALL_NOT_IMPLEMENTED;
}

static BOOL
VolumeGeometry(HANDLE Handle, unsigned *BytesPerSector,
               uint64_t *VolumeSectors, uint64_t *FirstSector,
               const BOOTSECT_TARGET *Expected)
{
    DISK_GEOMETRY Geometry;
    PARTITION_INFORMATION_EX Partition;
    GET_LENGTH_INFORMATION Length;
    DWORD Returned;

    if (!DeviceIoControl(Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY,
                         NULL, 0, &Geometry, sizeof(Geometry), &Returned, NULL))
        return FALSE;
    if (Returned != sizeof(Geometry))
        goto Invalid;

    *BytesPerSector = Geometry.BytesPerSector;
    if (*BytesPerSector != BOOTSECT_SECTOR_SIZE &&
        *BytesPerSector != BOOTSECT_MAX_SECTOR_SIZE)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!DeviceIoControl(Handle, IOCTL_DISK_GET_PARTITION_INFO_EX,
                         NULL, 0, &Partition, sizeof(Partition), &Returned, NULL))
    {
        PARTITION_INFORMATION Legacy;
        if (!UnsupportedControl(GetLastError()))
            return FALSE;
        /* Older RC95/NT volume stacks can expose only the MBR query. */
        if (!DeviceIoControl(Handle, IOCTL_DISK_GET_PARTITION_INFO,
                             NULL, 0, &Legacy, sizeof(Legacy), &Returned, NULL))
            return FALSE;
        if (Returned != sizeof(Legacy))
            goto Invalid;
        ZeroMemory(&Partition, sizeof(Partition));
        Partition.PartitionStyle = PARTITION_STYLE_MBR;
        Partition.StartingOffset = Legacy.StartingOffset;
        Partition.PartitionLength = Legacy.PartitionLength;
        Partition.PartitionNumber = Legacy.PartitionNumber;
    }
    else if (Returned != sizeof(Partition))
        goto Invalid;

    if ((Partition.PartitionStyle != PARTITION_STYLE_MBR &&
         Partition.PartitionStyle != PARTITION_STYLE_GPT) ||
        Partition.StartingOffset.QuadPart < 0 ||
        Partition.StartingOffset.QuadPart % *BytesPerSector ||
        Partition.PartitionLength.QuadPart <= 0 ||
        Partition.PartitionLength.QuadPart % *BytesPerSector)
        goto Invalid;

    if (DeviceIoControl(Handle, IOCTL_DISK_GET_LENGTH_INFO,
                        NULL, 0, &Length, sizeof(Length), &Returned, NULL))
    {
        if (Returned != sizeof(Length) ||
            Length.Length.QuadPart != Partition.PartitionLength.QuadPart)
            goto Invalid;
    }
    else if (!UnsupportedControl(GetLastError()))
        return FALSE;

    if (Expected)
    {
        STORAGE_DEVICE_NUMBER Number;
        if (!DeviceIoControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER,
                             NULL, 0, &Number, sizeof(Number), &Returned, NULL))
            return FALSE;
        if (Returned != sizeof(Number) || Number.DeviceType != FILE_DEVICE_DISK ||
            Number.DeviceNumber != Expected->DiskNumber ||
            Number.PartitionNumber != Expected->PartitionNumber ||
            Partition.PartitionNumber != Expected->PartitionNumber ||
            Partition.StartingOffset.QuadPart != Expected->StartingOffset ||
            Partition.PartitionStyle != PARTITION_STYLE_MBR)
            goto Invalid;
    }

    *FirstSector = (uint64_t)Partition.StartingOffset.QuadPart / *BytesPerSector;
    *VolumeSectors = (uint64_t)Partition.PartitionLength.QuadPart / *BytesPerSector;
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
            Message = L"Only 512-byte and 4096-byte logical sectors are supported.";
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
            Message = L"The staged PCAT boot image is missing, invalid or incompatible with this logical sector size.";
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

int
BootsectInstallVolume(WCHAR Drive, PCWSTR Source, int CheckOnly,
                      const BOOTSECT_TARGET *Expected)
{
    WCHAR Root[] = L"X:\\";
    WCHAR Device[] = L"\\\\.\\X:";
    WCHAR FileSystem[32];
    BYTE Fat16[512], Fat32[512], Ntfs[4096];
    unsigned Fat16Size = 0, Fat32Size = 0, NtfsSize = 0;
    int Changed, ExitCode = 1;
    BOOL Locked = FALSE;
    unsigned BytesPerSector;
    uint64_t VolumeSectors, FirstSector;
    uint8_t Primary[BOOTSECT_MAX_SECTOR_SIZE];
    BOOTSECT_LAYOUT Layout;
    BOOTSECT_RESULT Result;
    VOLUME_IO Volume;
    BOOTSECT_IO Io;
    DWORD Error, Type;

    if (!((Drive >= L'A' && Drive <= L'Z') ||
          (Drive >= L'a' && Drive <= L'z')))
        return 1;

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

    Volume.IoEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Volume.IoEvent)
    {
        ReportError(L"Cannot create raw I/O completion event", GetLastError());
        goto Cleanup;
    }

    Volume.Buffer = VirtualAlloc(NULL, BOOTSECT_MAX_IMAGE_BYTES,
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
        if (!FlushVolume(&Volume))
        {
            ReportError(L"Cannot flush the locked volume; no boot sectors were written", Volume.FirstError);
            goto Cleanup;
        }
    }

    if (!VolumeGeometry(Volume.Handle, &BytesPerSector, &VolumeSectors, &FirstSector, Expected))
    {
        ReportError(L"Cannot establish a supported partition geometry", GetLastError());
        goto Cleanup;
    }

    Volume.SectorCount = VolumeSectors;
    Volume.BytesPerSector = BytesPerSector;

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

    if (!Primary[0x1C] && !Primary[0x1D] && !Primary[0x1E] && !Primary[0x1F] && FirstSector)
        wprintf(CheckOnly ? L"Would correct zero hidden-sector BPB field to partition start %I64u.\n" :
                            L"Correcting zero hidden-sector BPB field to partition start %I64u.\n",
                (unsigned long long)FirstSector);

    wprintf(L"%lc: %ls, %u-byte logical sectors, %u boot sector(s)",
            Drive, LayoutName(Layout.FileSystem), Layout.BytesPerSector, Layout.ImageSectors);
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
    if (Volume.IoEvent)
        CloseHandle(Volume.IoEvent);
    CloseHandle(Volume.Handle);
    return ExitCode;
}


#ifndef BOOTSECT_NO_MAIN
int
wmain(int argc, WCHAR **argv)
{
    WCHAR Drive = 0;
    PCWSTR Source = NULL;
    int CheckOnly = 0, NativeOption = 0, Index;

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

    return BootsectInstallVolume(Drive, Source, CheckOnly, NULL);

}
#endif
