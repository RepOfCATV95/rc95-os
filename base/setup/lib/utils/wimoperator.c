/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal WIM image deployment for CATV 95 Setup
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <precomp.h>
#include "filesup.h"
#include "../setuplib.h" /* GetSourcePaths */
#include "wimoperator.h"
#include "wimstagepolicy.h"
#include "../bootsup.h"
#include <libwim/wim_image.h>
#include <libwim/sha1.h>
#include <winioctl.h>

/* User-mode FSCTL wire structures; do not include kernel-mode ntifs.h. */
#ifndef FSCTL_QUERY_ALLOCATED_RANGES
#define FSCTL_QUERY_ALLOCATED_RANGES CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 51, METHOD_NEITHER, FILE_READ_DATA)
#endif
typedef struct _SETUP_WIM_ALLOCATED_RANGE
{
    LARGE_INTEGER FileOffset;
    LARGE_INTEGER Length;
} SETUP_WIM_ALLOCATED_RANGE;

typedef struct _SETUP_WIM_SET_SPARSE
{
    BOOLEAN SetSparse;
} SETUP_WIM_SET_SPARSE;

#define NDEBUG
#include <debug.h>

/* Source offsets are 64-bit; libwim currently accepts a size_t archive size. */
#define SETUP_WIM_IO_SIZE      (256UL * 1024UL)
#define SETUP_WIM_MAX_BLOB     (128UL * 1024UL * 1024UL)
#define SETUP_WIM_PATH_CHARS   1024
#define SETUP_WIM_STAGING_DIR  L"rc95wim.dir"

static const WCHAR *const WimSourceNames[] = {
    L"sources\\install.wim", L"install.wim"
};

static void *
WimAlloc(void *Context, size_t Size)
{
    UNREFERENCED_PARAMETER(Context);
    return RtlAllocateHeap(ProcessHeap, 0, Size ? Size : 1);
}

static void
WimFree(void *Context, void *Block)
{
    UNREFERENCED_PARAMETER(Context);
    if (Block)
        RtlFreeHeap(ProcessHeap, 0, Block);
}

static NTSTATUS
WimStatus(WIM_READER_STATUS Status)
{
    switch (Status)
    {
        case WIM_READER_OK:               return STATUS_SUCCESS;
        case WIM_READER_INVALID_ARGUMENT: return STATUS_INVALID_PARAMETER;
        case WIM_READER_OUT_OF_MEMORY:    return STATUS_NO_MEMORY;
        case WIM_READER_UNSUPPORTED:      return STATUS_NOT_SUPPORTED;
        case WIM_READER_BUFFER_TOO_SMALL: return STATUS_BUFFER_TOO_SMALL;
        case WIM_READER_BAD_SIGNATURE:    return STATUS_INVALID_IMAGE_FORMAT;
        default:                          return STATUS_FILE_CORRUPT_ERROR;
    }
}

/* CompressionType is the installation directory (historically WINNT or
 * Windows), not the WIM compression codec. Compression is chosen by libwim
 * from the archive header. */
static NTSTATUS
WimDestinationName(PCWSTR Name, PWSTR Destination, SIZE_T Capacity)
{
    SIZE_T Length = 0, i;
    PCWSTR Start;
    NTSTATUS Status;

    if (!Name || !*Name)
        Name = L"Windows";
    Start = Name;
    while (*Start == L'\\')
        ++Start;
    if (!*Start)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; Start[i]; ++i)
    {
        WCHAR C = Start[i];
        if (C == L'\\' || C == L'/' || C == L':' || C == L'.' ||
            C == L'*' || C == L'?' || C == L'"' || C == L'<' ||
            C == L'>' || C == L'|' || C < 32)
            return STATUS_OBJECT_NAME_INVALID;
        Length++;
    }
    if (Length > 64)
        return STATUS_NAME_TOO_LONG;
    Status = RtlStringCchCopyW(Destination, Capacity, Start);
    return Status;
}

static WIM_READER_STATUS
WimSetupReadAt(void *Context, uint64_t Offset, void *Buffer, size_t Length)
{
    HANDLE File = (HANDLE)Context;
    while (Length)
    {
        LARGE_INTEGER Position;
        IO_STATUS_BLOCK Io;
        ULONG Count = (ULONG)min(Length, (SIZE_T)SETUP_WIM_IO_SIZE);
        NTSTATUS Status;
        if (Offset > 0x7fffffffffffffffULL - Count)
            return WIM_READER_BAD_RESOURCE;
        Position.QuadPart = (LONGLONG)Offset;
        Status = NtReadFile(File, NULL, NULL, NULL, &Io, Buffer, Count, &Position, NULL);
        if (!NT_SUCCESS(Status) || Io.Information != Count)
        {
            DPRINT1("WIM source read failed at %I64u: 0x%08lx\n", Offset, Status);
            return WIM_READER_BAD_RESOURCE;
        }
        Offset += Count;
        Buffer = (PUCHAR)Buffer + Count;
        Length -= Count;
    }
    return WIM_READER_OK;
}

/* Use exactly the same media selection for validation, protection and extraction.
 * The first existing archive is authoritative, including an invalid archive. */
NTSTATUS
OpenSetupWimSource(PCWSTR Root, PHANDLE File)
{
    WCHAR FullName[SETUP_WIM_PATH_CHARS];
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status = STATUS_OBJECT_NAME_NOT_FOUND;
    SIZE_T i;

    *File = NULL;
    if (!Root || !*Root)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < ARRAYSIZE(WimSourceNames); ++i)
    {
        Status = CombinePaths(FullName, ARRAYSIZE(FullName), 2, Root, WimSourceNames[i]);
        if (!NT_SUCCESS(Status))
            return Status;
        RtlInitUnicodeString(&Path, FullName);
        InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenFile(File, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                            &Attributes, &Io, FILE_SHARE_READ,
                            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
        if (NT_SUCCESS(Status))
        {
            DPRINT1("WIM source: %S\n", FullName);
            return Status;
        }
        DPRINT1("WIM source candidate: %S (0x%08lx)\n", FullName, Status);
        if (Status != STATUS_OBJECT_NAME_NOT_FOUND &&
            Status != STATUS_OBJECT_PATH_NOT_FOUND)
            return Status;
    }
    return Status;
}

/* Takes ownership of the open archive, including on failure. */
static NTSTATUS
WimOpenSource(HANDLE LocalFile, WIM_READER **Reader,
              HANDLE *File, HANDLE *Section, PVOID *View)
{
    NTSTATUS Status;
    FILE_STANDARD_INFORMATION Info;
    IO_STATUS_BLOCK IoStatus;
    WIM_READER_OPTIONS Options;
    WIM_READER_STATUS ReaderStatus;

    *Reader = NULL;
    *File = NULL;
    *Section = NULL;
    *View = NULL;

    Status = NtQueryInformationFile(LocalFile, &IoStatus, &Info,
                                    sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status))
        goto Quit;
    if (Info.EndOfFile.QuadPart < WIM_HEADER_MIN_SIZE)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Quit;
    }
    if ((ULONGLONG)Info.EndOfFile.QuadPart > (SIZE_T)-1)
    {
        Status = STATUS_FILE_TOO_LARGE;
        goto Quit;
    }

    RtlZeroMemory(&Options, sizeof(Options));
    Options.StructureSize = sizeof(Options);
    Options.MaximumResourceSize = SETUP_WIM_MAX_BLOB;
    Options.Allocator.Allocate = WimAlloc;
    Options.Allocator.Free = WimFree;
    ReaderStatus = WimReaderOpenSource(Reader, (SIZE_T)Info.EndOfFile.QuadPart,
                                      WimSetupReadAt, LocalFile, &Options);
    Status = WimStatus(ReaderStatus);
    if (NT_SUCCESS(Status))
    {
        WIM_HEADER_INFO Header;
        ReaderStatus = WimReaderGetHeaderInfo(*Reader, &Header);
        Status = WimStatus(ReaderStatus);
        if (NT_SUCCESS(Status) && Header.TotalParts != 1)
            Status = STATUS_NOT_SUPPORTED;
        if (!NT_SUCCESS(Status))
        {
            WimReaderClose(*Reader);
            *Reader = NULL;
        }
    }

Quit:
    if (NT_SUCCESS(Status))
    {
        *File = LocalFile;
    }
    else
    {
        NtClose(LocalFile);
    }
    return Status;
}

static NTSTATUS
WimFindSource(PCWSTR SourceRootPath, WIM_READER **Reader, HANDLE *File,
              HANDLE *Section, PVOID *View)
{
    NTSTATUS Status;
    UNICODE_STRING SourcePath = {0}, SourceRoot = {0}, SourceDir = {0};
    HANDLE LocalFile;

    *Reader = NULL;
    *File = NULL;
    *Section = NULL;
    *View = NULL;
    if (SourceRootPath && *SourceRootPath)
    {
        Status = OpenSetupWimSource(SourceRootPath, &LocalFile);
    }
    else
    {
        Status = GetSourcePaths(&SourcePath, &SourceRoot, &SourceDir);
        if (NT_SUCCESS(Status))
        {
            Status = OpenSetupWimSource(SourceRoot.Buffer, &LocalFile);
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND ||
                Status == STATUS_OBJECT_PATH_NOT_FOUND)
                Status = OpenSetupWimSource(SourcePath.Buffer, &LocalFile);
        }
    }
    if (NT_SUCCESS(Status))
        Status = WimOpenSource(LocalFile, Reader, File, Section, View);
    RtlFreeUnicodeString(&SourceDir);
    RtlFreeUnicodeString(&SourceRoot);
    RtlFreeUnicodeString(&SourcePath);
    return Status;
}

/* WIM dentries contain UTF-8 names; decode strictly before joining them to
 * a native NT path. Invalid UTF-8 is an error, not a replacement character. */
static NTSTATUS
WimAppendName(PWSTR Path, SIZE_T Capacity, const char *Name)
{
    SIZE_T Used = wcslen(Path), Start = Used, i = 0;
    ULONG Codepoint;
    if (!Name || !*Name || !strcmp(Name, ".") || !strcmp(Name, ".."))
        return STATUS_OBJECT_NAME_INVALID;
    if (Used && Path[Used - 1] != L'\\')
    {
        if (Used + 1 >= Capacity) return STATUS_NAME_TOO_LONG;
        Path[Used++] = L'\\';
    }
    while (Name[i])
    {
        UCHAR First = (UCHAR)Name[i++];
        unsigned More = 0, j;
        ULONG Min = 0;
        if (First < 0x80) Codepoint = First;
        else if (First >= 0xC2 && First <= 0xDF)
        { Codepoint = First & 0x1F; More = 1; Min = 0x80; }
        else if (First >= 0xE0 && First <= 0xEF)
        { Codepoint = First & 0x0F; More = 2; Min = 0x800; }
        else if (First >= 0xF0 && First <= 0xF4)
        { Codepoint = First & 0x07; More = 3; Min = 0x10000; }
        else return STATUS_OBJECT_NAME_INVALID;
        for (j = 0; j < More; ++j)
        {
            UCHAR Next;
            if (!Name[i]) return STATUS_OBJECT_NAME_INVALID;
            Next = (UCHAR)Name[i++];
            if ((Next & 0xC0) != 0x80) return STATUS_OBJECT_NAME_INVALID;
            Codepoint = (Codepoint << 6) | (Next & 0x3F);
        }
        if (Codepoint < Min || Codepoint > 0x10FFFF ||
            (Codepoint >= 0xD800 && Codepoint <= 0xDFFF) ||
            Codepoint < 32 || Codepoint == '/' || Codepoint == '\\' ||
            Codepoint == ':' || Codepoint == '*' || Codepoint == '?' ||
            Codepoint == '"' || Codepoint == '<' || Codepoint == '>' ||
            Codepoint == '|')
            return STATUS_OBJECT_NAME_INVALID;
        if (Codepoint < 0x10000)
        {
            if (Used + 1 >= Capacity) return STATUS_NAME_TOO_LONG;
            Path[Used++] = (WCHAR)Codepoint;
        }
        else
        {
            if (Used + 2 >= Capacity) return STATUS_NAME_TOO_LONG;
            Codepoint -= 0x10000;
            Path[Used++] = (WCHAR)(0xD800 + (Codepoint >> 10));
            Path[Used++] = (WCHAR)(0xDC00 + (Codepoint & 0x3FF));
        }
    }
    /* Reject Win32 normalization, device-name aliases and trailing dots/spaces.
     * Native NT paths also must not walk outside the destination. */
    if (Used == Start || Path[Used - 1] == L'.' || Path[Used - 1] == L' ')
        return STATUS_OBJECT_NAME_INVALID;
    Path[Used] = 0;
    {
        /* NTFS/DOS compatibility: avoid names that normalize to device names
         * or collide with another extracted file on case-insensitive volumes. */
        WCHAR Base[9];
        SIZE_T K = 0, Begin = Start;
        while (Begin < Used && Path[Begin] == L'\\') ++Begin;
        while (Begin + K < Used && K < ARRAYSIZE(Base) - 1 &&
               Path[Begin + K] != L'.')
        {
            WCHAR Ch = Path[Begin + K];
            Base[K++] = (Ch >= L'a' && Ch <= L'z') ? Ch - 32 : Ch;
        }
        Base[K] = 0;
        if (!wcscmp(Base, L"CON") || !wcscmp(Base, L"PRN") ||
            !wcscmp(Base, L"AUX") || !wcscmp(Base, L"NUL") ||
            (K == 4 && ((!wcsncmp(Base, L"COM", 3) ||
                         !wcsncmp(Base, L"LPT", 3)) &&
                        Base[3] >= L'1' && Base[3] <= L'9')))
            return STATUS_OBJECT_NAME_INVALID;
    }
    return STATUS_SUCCESS;
}

/* Delete only a file created by this extraction, using its original handle.
 * Never reopen a pathname or remove a preexisting destination. */
static VOID
WimDiscardOutput(HANDLE File)
{
    FILE_DISPOSITION_INFORMATION Disposition;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Disposition.DeleteFile = TRUE;
    Status = NtSetInformationFile(File, &IoStatus, &Disposition,
                                  sizeof(Disposition), FileDispositionInformation);
    if (!NT_SUCCESS(Status))
        DPRINT1("WIM partial-file cleanup failed: 0x%08lx\n", Status);
}

static NTSTATUS
WimCreateOutput(PCWSTR Path, BOOLEAN Directory, PHANDLE File, PBOOLEAN Created, BOOLEAN Replace)
{
    NTSTATUS Status;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    ULONG Disposition;
    ULONG Options;
    FILE_BASIC_INFORMATION Basic;

    *File = NULL;
    *Created = FALSE;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name,
                               OBJ_CASE_INSENSITIVE,
                               NULL, NULL);
    Disposition = Replace ? FILE_OVERWRITE : FILE_CREATE;
    Options = FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT |
              (Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
    Status = NtCreateFile(File,
                          (Directory ? FILE_LIST_DIRECTORY : (FILE_READ_DATA | FILE_WRITE_DATA)) | DELETE |
                          FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                          &Attributes, &IoStatus, NULL,
                          Directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, Disposition, Options, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    *Created = (IoStatus.Information == FILE_CREATED);
    /* Refuse reparse objects (including preexisting directories). */
    Status = NtQueryInformationFile(*File, &IoStatus, &Basic, sizeof(Basic),
                                    FileBasicInformation);
    if (NT_SUCCESS(Status) && (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        Status = STATUS_ACCESS_DENIED;
    if (!NT_SUCCESS(Status))
    {
        if (*Created) WimDiscardOutput(*File);
        NtClose(*File);
        *File = NULL;
    }
    return Status;
}

/* Versioned, fixed-size write-ahead intent records. Intent alone is not
 * proof of ownership: restart replay must not delete objects from these
 * records until stable volume and object identity support is available. */
typedef struct _WIM_JOURNAL_FRAME {
    ULONG Magic, Version, Kind;
    LARGE_INTEGER ObjectId;
    LARGE_INTEGER CreationTime;
    ULONG VolumeSerial;
    BOOT_DEVICE_IDENTITY DeviceIdentity;
    WCHAR Path[SETUP_WIM_PATH_CHARS];
    ULONG Checksum;
} WIM_JOURNAL_FRAME;

/* Store original basic metadata in the unused tail of the fixed path field.
 * Older records have a zero-filled tail. Keep the final WCHAR zero. */
typedef struct _WIM_SAVED_BASIC
{
    ULONG Magic;
    FILE_BASIC_INFORMATION Basic;
} WIM_SAVED_BASIC;

static NTSTATUS
WimSaveBasic(WIM_JOURNAL_FRAME *Frame, const FILE_BASIC_INFORMATION *Basic)
{
    WIM_SAVED_BASIC Saved;
    SIZE_T Bytes = sizeof(Frame->Path);
    SIZE_T Offset = Bytes - sizeof(Saved) - sizeof(WCHAR);
    if ((wcslen(Frame->Path) + 1) * sizeof(WCHAR) > Offset)
        return STATUS_NAME_TOO_LONG;
    RtlZeroMemory(&Saved, sizeof(Saved));
    Saved.Magic = 0x324D4257;
    Saved.Basic = *Basic;
    RtlCopyMemory((PUCHAR)Frame->Path + Offset, &Saved, sizeof(Saved));
    return STATUS_SUCCESS;
}

static NTSTATUS
WimRestoreBasic(HANDLE File, const WIM_JOURNAL_FRAME *Frame)
{
    WIM_SAVED_BASIC Saved;
    IO_STATUS_BLOCK Io;
    SIZE_T Offset = sizeof(Frame->Path) - sizeof(Saved) - sizeof(WCHAR);
    NTSTATUS Status;
    RtlCopyMemory(&Saved, (const UCHAR *)Frame->Path + Offset, sizeof(Saved));
    if (Saved.Magic != 0x314D4257 && Saved.Magic != 0x324D4257) return STATUS_SUCCESS; /* legacy record */
    if ((wcslen(Frame->Path) + 1) * sizeof(WCHAR) > Offset)
        return STATUS_DATA_ERROR;
    Status = NtSetInformationFile(File, &Io, &Saved.Basic, sizeof(Saved.Basic),
                                  FileBasicInformation);
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(File, &Io);
    return Status;
}

static ULONG
WimJournalChecksum(const WIM_JOURNAL_FRAME *Frame)
{
    ULONG i, Hash = 2166136261u;
    for (i = 0; i < FIELD_OFFSET(WIM_JOURNAL_FRAME, Checksum); ++i)
        Hash = (Hash ^ ((const UCHAR *)Frame)[i]) * 16777619u;
    return Hash;
}

/* Query the mounted filesystem, not a drive letter or disk signature.
 * A zero serial is legal; successful query and equality are what matter. */
static NTSTATUS
WimQueryVolumeSerial(HANDLE File, PULONG Serial)
{
    union {
        FILE_FS_VOLUME_INFORMATION Info;
        UCHAR Bytes[1024];
    } Buffer;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    RtlZeroMemory(&Buffer, sizeof(Buffer));
    Status = NtQueryVolumeInformationFile(File, &Io, &Buffer, sizeof(Buffer),
                                          FileFsVolumeInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Io.Information < FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel))
        return STATUS_DATA_ERROR;
    *Serial = Buffer.Info.VolumeSerialNumber;
    return STATUS_SUCCESS;
}

static NTSTATUS
WimJournalAppendEx(HANDLE Journal, ULONG Kind, PCWSTR Path, HANDLE Object, WIM_JOURNAL_FRAME *Saved)
{
    WIM_JOURNAL_FRAME Frame;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    LARGE_INTEGER AppendOffset;
    RtlZeroMemory(&Frame, sizeof(Frame));
    Frame.Magic = 0x314D4957; /* WIM1 */
    Frame.Version = 4;
    Frame.Kind = Kind;
    Status = QueryBootDeviceIdentity(Journal, &Frame.DeviceIdentity);
    if (!NT_SUCCESS(Status)) { DPRINT1("WIM journal device identity failed: 0x%08lx\n", Status); return Status; }
    if (!IsValidBootIdentity(&Frame.DeviceIdentity) || Frame.DeviceIdentity.WholeDisk)
        return STATUS_WRONG_VOLUME;
    Status = WimQueryVolumeSerial(Journal, &Frame.VolumeSerial);
    if (!NT_SUCCESS(Status)) { DPRINT1("WIM journal volume serial failed: 0x%08lx\n", Status); return Status; }
    Status = RtlStringCchCopyW(Frame.Path, ARRAYSIZE(Frame.Path), Path);
    if (!NT_SUCCESS(Status)) return Status;
    if (Object)
    {
        FILE_INTERNAL_INFORMATION Internal;
        FILE_BASIC_INFORMATION Basic;
        ULONG ObjectSerial;
        BOOT_DEVICE_IDENTITY ObjectIdentity;
        Status = NtQueryInformationFile(Object, &Io, &Internal, sizeof(Internal), FileInternalInformation);
        if (!NT_SUCCESS(Status)) return Status;
        Status = NtQueryInformationFile(Object, &Io, &Basic, sizeof(Basic), FileBasicInformation);
        if (!NT_SUCCESS(Status)) return Status;
        Status = QueryBootDeviceIdentity(Object, &ObjectIdentity);
        if (!NT_SUCCESS(Status)) return Status;
        if (RtlCompareMemory(&ObjectIdentity, &Frame.DeviceIdentity, sizeof(ObjectIdentity)) != sizeof(ObjectIdentity))
            return STATUS_WRONG_VOLUME;
        Status = WimQueryVolumeSerial(Object, &ObjectSerial);
        if (!NT_SUCCESS(Status)) return Status;
        if (!Internal.IndexNumber.QuadPart || (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return STATUS_NOT_SUPPORTED;
        if (Kind == 9)
        {
            Status = WimSaveBasic(&Frame, &Basic);
            if (!NT_SUCCESS(Status)) return Status;
        }
        Frame.ObjectId = Internal.IndexNumber;
        Frame.CreationTime = Basic.CreationTime;
        if (ObjectSerial != Frame.VolumeSerial) return STATUS_WRONG_VOLUME;
    }
    Frame.Checksum = WimJournalChecksum(&Frame);
    /* Reads during ownership verification must never move the append location. */
    AppendOffset.QuadPart = -1;
    Status = NtWriteFile(Journal, NULL, NULL, NULL, &Io, &Frame, sizeof(Frame), &AppendOffset, NULL);
    if (NT_SUCCESS(Status) && Io.Information != sizeof(Frame)) Status = STATUS_DISK_FULL;
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Journal, &Io);
    if (!NT_SUCCESS(Status)) DPRINT1("WIM journal append/flush kind %lu failed: %S (0x%08lx)\n", Kind, Path, Status);
    if (NT_SUCCESS(Status) && Saved) *Saved = Frame;
    return Status;
}

static NTSTATUS
WimJournalAppend(HANDLE Journal, ULONG Kind, PCWSTR Path, HANDLE Object)
{
    return WimJournalAppendEx(Journal, Kind, Path, Object, NULL);
}

/* Compare the live handle, not merely the pathname. The caller must keep
 * this handle open through any future destructive replay operation. */
static NTSTATUS
WimValidateLiveObject(HANDLE File, const WIM_JOURNAL_FRAME *Expected)
{
    FILE_INTERNAL_INFORMATION Internal;
    FILE_BASIC_INFORMATION Basic;
    BOOT_DEVICE_IDENTITY Identity;
    IO_STATUS_BLOCK Io;
    ULONG Serial;
    NTSTATUS Status;
    if (Expected->Kind != 3 && Expected->Kind != 4 && Expected->Kind != 9 && Expected->Kind != 10 && Expected->Kind != 11 && Expected->Kind != 12 && Expected->Kind != 13) return STATUS_INVALID_PARAMETER;
    Status = NtQueryInformationFile(File, &Io, &Internal, sizeof(Internal), FileInternalInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if ((Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !!(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != (Expected->Kind == 4 || Expected->Kind == 12) ||
        Internal.IndexNumber.QuadPart != Expected->ObjectId.QuadPart ||
        Basic.CreationTime.QuadPart != Expected->CreationTime.QuadPart)
        return STATUS_WRONG_VOLUME;
    Status = WimQueryVolumeSerial(File, &Serial);
    if (!NT_SUCCESS(Status)) return Status;
    if (Serial != Expected->VolumeSerial) return STATUS_WRONG_VOLUME;
    Status = QueryBootDeviceIdentity(File, &Identity);
    if (!NT_SUCCESS(Status)) return Status;
    return RtlCompareMemory(&Identity, &Expected->DeviceIdentity, sizeof(Identity)) == sizeof(Identity)
        ? STATUS_SUCCESS : STATUS_WRONG_VOLUME;
}

static NTSTATUS
WimValidateJournalHandle(HANDLE File, BOOLEAN RepairTail)
{
    WIM_JOURNAL_FRAME Frame;
    IO_STATUS_BLOCK Io;
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    LARGE_INTEGER Offset, ValidEnd;
    FILE_END_OF_FILE_INFORMATION End;
    ULONG State = 0, CurrentSerial;
    BOOT_DEVICE_IDENTITY CurrentIdentity;
    WCHAR Resolved[MAX_PATH];
    NTSTATUS Status;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { Status = STATUS_DATA_ERROR; goto Done; }
    Status = QueryBootDeviceIdentity(File, &CurrentIdentity);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!IsValidBootIdentity(&CurrentIdentity) || CurrentIdentity.WholeDisk)
        { Status = STATUS_WRONG_VOLUME; goto Done; }
    Status = ResolveBootDevice(&CurrentIdentity, Resolved, ARRAYSIZE(Resolved));
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimQueryVolumeSerial(File, &CurrentSerial);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    /* Never guess the identity of a torn header or discard a complete
     * corrupt frame. Only a physically short final append is repairable. */
    if (Standard.EndOfFile.QuadPart < (LONGLONG)sizeof(Frame))
        { Status = STATUS_DATA_ERROR; goto Done; }
    ValidEnd.QuadPart = Standard.EndOfFile.QuadPart -
                        Standard.EndOfFile.QuadPart % sizeof(Frame);
    if (!RepairTail && ValidEnd.QuadPart != Standard.EndOfFile.QuadPart)
        { Status = STATUS_DATA_ERROR; goto Done; }
    for (Offset.QuadPart = 0; Offset.QuadPart < ValidEnd.QuadPart; Offset.QuadPart += sizeof(Frame))
    {
        Status = NtReadFile(File, NULL, NULL, NULL, &Io, &Frame, sizeof(Frame), &Offset, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information != sizeof(Frame) || Frame.Magic != 0x314D4957 ||
            Frame.Version != 4 || Frame.Kind > 13 ||
            (Offset.QuadPart == 0 ? Frame.Kind != 0 : Frame.Kind == 0) ||
            !Frame.Path[0] || Frame.Path[ARRAYSIZE(Frame.Path)-1] ||
            Frame.Checksum != WimJournalChecksum(&Frame))
        { Status = STATUS_DATA_ERROR; goto Done; }
        if (!IsValidBootIdentity(&Frame.DeviceIdentity) || Frame.DeviceIdentity.WholeDisk)
            { Status = STATUS_DATA_ERROR; goto Done; }
        if (RtlCompareMemory(&Frame.DeviceIdentity, &CurrentIdentity, sizeof(CurrentIdentity)) != sizeof(CurrentIdentity))
            { Status = STATUS_WRONG_VOLUME; goto Done; }
        if (Frame.VolumeSerial != CurrentSerial) { Status = STATUS_WRONG_VOLUME; goto Done; }
        /* 3/4 confirm created objects; 5/6 commit; 7/8 rollback. */
        if (Frame.Kind <= 4 || Frame.Kind >= 9) {
            if (State || (Frame.Kind >= 3 && !Frame.ObjectId.QuadPart))
                { Status = STATUS_DATA_ERROR; goto Done; }
        } else {
            if (!((State == 0 && (Frame.Kind == 5 || Frame.Kind == 7)) ||
                  (State == 5 && Frame.Kind == 6) ||
                  (State == 7 && Frame.Kind == 8)))
                { Status = STATUS_DATA_ERROR; goto Done; }
            State = Frame.Kind;
        }
    }
    if (ValidEnd.QuadPart != Standard.EndOfFile.QuadPart)
    {
        /* Every complete frame has passed identity, checksum and state
         * validation. Flush the repaired length before any replay append. */
        End.EndOfFile = ValidEnd;
        Status = NtSetInformationFile(File, &Io, &End, sizeof(End),
                                      FileEndOfFileInformation);
        if (!NT_SUCCESS(Status)) goto Done;
        Status = NtFlushBuffersFile(File, &Io);
        if (!NT_SUCCESS(Status)) goto Done;
        DPRINT1("Repaired incomplete WIM journal tail\\n");
    }
Done:
    return Status;
}

NTSTATUS
ValidateWimRecoveryJournal(PCWSTR Path)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    HANDLE File;
    NTSTATUS Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, GENERIC_READ | SYNCHRONIZE, &Attributes, &Io, 0,
                        FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimValidateJournalHandle(File, FALSE);
    NtClose(File);
    return Status;
}

static NTSTATUS
WimOpenRecoveryJournal(PCWSTR Target, PCWSTR JournalName, PHANDLE Journal)
{
    WCHAR Path[SETUP_WIM_PATH_CHARS];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    *Journal = NULL;
    Status = CombinePaths(Path, ARRAYSIZE(Path), 2, Target, JournalName);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(Journal, GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE, &Attributes,
                          &Io, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT |
                          FILE_WRITE_THROUGH | FILE_OPEN_REPARSE_POINT, NULL, 0);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimJournalAppend(*Journal, 0, Target, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WIM recovery journal initialization failed: %S (0x%08lx)\n", Path, Status);
        /* No deployment writes have occurred. Remove only our new journal,
         * never a preexisting journal that caused FILE_CREATE to fail. */
        WimDiscardOutput(*Journal);
        NtClose(*Journal);
        *Journal = NULL;
    }
    return Status;
}

typedef struct _WIM_TRANSACTION {
    HANDLE Journal;
    struct _WIM_UNDO_ENTRY *Undo;
} WIM_TRANSACTION;

static NTSTATUS WimReplayJournal(HANDLE Journal, BOOLEAN Commit);
static NTSTATUS WimReplayStagingJournal(HANDLE Journal);
static NTSTATUS WimValidateStageJournal(HANDLE Journal);

static NTSTATUS
WimCloseRecoveryJournal(HANDLE Journal, BOOLEAN Commit, BOOLEAN Staging)
{
    NTSTATUS Status, CloseStatus;
    if (!Journal) return STATUS_SUCCESS;
    Status = WimValidateJournalHandle(Journal, TRUE);
    if (NT_SUCCESS(Status) && Staging) Status = WimValidateStageJournal(Journal);
    if (NT_SUCCESS(Status)) Status = Staging ? WimReplayStagingJournal(Journal) : WimReplayJournal(Journal, Commit);
    if (!NT_SUCCESS(Status))
        DPRINT1("WIM recovery retained: 0x%08lx\n", Status);
    CloseStatus = NtClose(Journal);
    return NT_SUCCESS(Status) ? CloseStatus : Status;
}

typedef struct _WIM_UNDO_ENTRY {
    struct _WIM_UNDO_ENTRY *Next;
    BOOLEAN Directory;
    WIM_JOURNAL_FRAME Identity;
    WCHAR Path[1];
} WIM_UNDO_ENTRY;

static VOID
WimFinishUndo(WIM_UNDO_ENTRY *Entry, BOOLEAN Rollback)
{
    while (Entry) {
        WIM_UNDO_ENTRY *Next = Entry->Next;
        if (Rollback) {
            HANDLE File;
            UNICODE_STRING Name;
            OBJECT_ATTRIBUTES Attributes;
            IO_STATUS_BLOCK IoStatus;
            NTSTATUS Status;
            RtlInitUnicodeString(&Name, Entry->Path);
            InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
            Status = NtOpenFile(&File, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                &Attributes, &IoStatus,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                                (Entry->Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE));
            if (NT_SUCCESS(Status)) {
                Status = WimValidateLiveObject(File, &Entry->Identity);
                if (NT_SUCCESS(Status))
                    WimDiscardOutput(File);
                else
                    DPRINT1("WIM rollback refused unverified object: %S\n", Entry->Path);
                NtClose(File);
            } else if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND) {
                DPRINT1("WIM rollback open failed: %S (0x%08lx)\n", Entry->Path, Status);
            }
        }
        WimFree(NULL, Entry);
        Entry = Next;
    }
}

typedef struct {
    ULONGLONG Total, Completed;
    WIM_UNDO_ENTRY *Undo;
    HANDLE Journal;
    PSETUP_WIM_PROGRESS Callback;
    PVOID Context;
    PSETUP_WIM_BACKUP Backup;
    PCWSTR SystemDirectory;
    SIZE_T RootLength;
} WIM_PROGRESS;

static NTSTATUS
WimCountBytes(const WIM_DIRECTORY_NODE *Node, unsigned Depth, ULONGLONG *Total)
{
    SIZE_T i;
    NTSTATUS Status;
    if (Depth > 256 || !Node || !Total)
        return STATUS_INVALID_PARAMETER;
    /* Accumulate actual bytes without wraparound. Progress scaling happens
     * separately; do not divide the maximum by 100 here. */
    if (!Node->IsDirectory)
    {
        if (Node->MainStreamSize > ~((ULONGLONG)0) - *Total)
            return STATUS_FILE_CORRUPT_ERROR;
        *Total += Node->MainStreamSize;
    }
    for (i = 0; i < Node->ChildCount; ++i) {
        Status = WimCountBytes(Node->Children[i], Depth + 1, Total);
        if (!NT_SUCCESS(Status)) return Status;
    }
    return STATUS_SUCCESS;
}

/* Poll even when the displayed percentage has not changed. Reserve 100
 * for successful completion of the entire tree. */
static NTSTATUS
WimPollProgress(WIM_PROGRESS *Progress)
{
    ULONG Percent;
    if (!Progress || !Progress->Callback) return STATUS_SUCCESS;
    Percent = Progress->Total ?
        (ULONG)(Progress->Completed * 100 / Progress->Total) : 0;
    if (Percent > 99) Percent = 99;
    return Progress->Callback(Percent, Progress->Context) ?
        STATUS_SUCCESS : STATUS_CANCELLED;
}

/* Reserve the pathname before creation; close output handles before later
 * Setup stages so hive loading and loose-file replacement can proceed. */
/* Stage on the same volume, record stable ownership before publication.
 * A no-replace rename prevents overwriting an unrelated destination. */
static NTSTATUS
WimStageName(PCWSTR Path, PWSTR Stage)
{
    return RtlStringCchPrintfW(Stage, SETUP_WIM_PATH_CHARS, L"%ws.rc95-wim-stage", Path);
}

/* Atomic creation EA ties the staging object to the journal's stable
 * identity and the exact preceding intent. Unsupported EA filesystems
 * fall back to ordinary staging and conservative orphan reconciliation. */
typedef struct _WIM_STAGE_EA
{
    ULONG NextEntryOffset;
    UCHAR Flags, EaNameLength;
    USHORT EaValueLength;
    CHAR Name[10];
    UCHAR Value[sizeof(LARGE_INTEGER) * 2 + sizeof(ULONG)];
} WIM_STAGE_EA;

static NTSTATUS
WimBuildStageEa(HANDLE Journal, const WIM_JOURNAL_FRAME *Intent, WIM_STAGE_EA *Ea)
{
    FILE_INTERNAL_INFORMATION Internal;
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    Status = NtQueryInformationFile(Journal, &Io, &Internal, sizeof(Internal), FileInternalInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(Journal, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Internal.IndexNumber.QuadPart) return STATUS_NOT_SUPPORTED;
    RtlZeroMemory(Ea, sizeof(*Ea));
    Ea->EaNameLength = 9;
    Ea->EaValueLength = sizeof(Ea->Value);
    RtlCopyMemory(Ea->Name, "RC95WIMID", 10);
    RtlCopyMemory(Ea->Value, &Internal.IndexNumber, sizeof(LARGE_INTEGER));
    RtlCopyMemory(Ea->Value + sizeof(LARGE_INTEGER), &Basic.CreationTime, sizeof(LARGE_INTEGER));
    RtlCopyMemory(Ea->Value + 2 * sizeof(LARGE_INTEGER), &Intent->Checksum, sizeof(ULONG));
    return STATUS_SUCCESS;
}

static NTSTATUS
WimReadFrame(HANDLE Journal, LONGLONG Position, WIM_JOURNAL_FRAME *Frame);

static NTSTATUS
WimCreateMarkedStage(HANDLE Journal, PCWSTR Stage, BOOLEAN Directory, PHANDLE File)
{
    FILE_STANDARD_INFORMATION Standard;
    FILE_POSITION_INFORMATION Position;
    WIM_JOURNAL_FRAME Intent;
    WIM_STAGE_EA Ea;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    BOOLEAN Created;
    NTSTATUS Status;
    Status = NtQueryInformationFile(Journal, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Standard.EndOfFile.QuadPart < (LONGLONG)sizeof(Intent)) return STATUS_DATA_ERROR;
    Status = WimReadFrame(Journal, Standard.EndOfFile.QuadPart - sizeof(Intent), &Intent);
    if (!NT_SUCCESS(Status)) return Status;
    Position.CurrentByteOffset = Standard.EndOfFile;
    Status = NtSetInformationFile(Journal, &Io, &Position, sizeof(Position), FilePositionInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimBuildStageEa(Journal, &Intent, &Ea);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, Stage);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(File, (Directory ? FILE_LIST_DIRECTORY : FILE_READ_DATA | FILE_WRITE_DATA) |
                          DELETE | FILE_READ_ATTRIBUTES | FILE_READ_EA | FILE_WRITE_EA | SYNCHRONIZE,
                          &Attributes, &Io, NULL,
                          Directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_CREATE,
                          FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH |
                          (Directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE),
                          &Ea, FIELD_OFFSET(WIM_STAGE_EA, Value) + sizeof(Ea.Value));
    if (Status == STATUS_EAS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
        return WimCreateOutput(Stage, Directory, File, &Created, FALSE);
    return Status;
}

static NTSTATUS
WimCreateOwned(HANDLE Journal, PCWSTR Path, BOOLEAN Directory, ULONG Kind,
               PHANDLE File)
{
    WCHAR Stage[SETUP_WIM_PATH_CHARS];
    PFILE_RENAME_INFORMATION Rename;
    SIZE_T Bytes, Length;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    *File = NULL;
    Status = WimStageName(Path, Stage);
    if (!NT_SUCCESS(Status)) return Status;
    Length = wcslen(Path) * sizeof(WCHAR);
    Bytes = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + Length;
    Rename = WimAlloc(NULL, Bytes);
    if (!Rename) return STATUS_NO_MEMORY;
    RtlZeroMemory(Rename, Bytes);
    Rename->FileNameLength = (ULONG)Length;
    RtlCopyMemory(Rename->FileName, Path, Length);
    Status = WimCreateMarkedStage(Journal, Stage, Directory, File);
    if (!NT_SUCCESS(Status)) DPRINT1("WIM stage creation failed: %S (0x%08lx)\n", Stage, Status);
    if (NT_SUCCESS(Status))
    {
        Status = WimJournalAppend(Journal, Kind, Path, *File);
        if (!NT_SUCCESS(Status)) WimDiscardOutput(*File);
        if (NT_SUCCESS(Status))
        {
            WIM_STAGE_EA Ea;
            RtlZeroMemory(&Ea, sizeof(Ea));
            Ea.EaNameLength = 9;
            RtlCopyMemory(Ea.Name, "RC95WIMID", 10);
            Status = NtSetEaFile(*File, &Io, &Ea, FIELD_OFFSET(WIM_STAGE_EA, Value));
            if (Status == STATUS_EAS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST ||
                Status == STATUS_ACCESS_DENIED || Status == STATUS_NO_EAS_ON_FILE)
                Status = STATUS_SUCCESS;
        }
        if (NT_SUCCESS(Status))
        {
            Status = NtSetInformationFile(*File, &Io, Rename, (ULONG)Bytes, FileRenameInformation);
            if (!NT_SUCCESS(Status)) DPRINT1("WIM stage rename failed: %S (0x%08lx)\n", Path, Status);
        }
        if (!NT_SUCCESS(Status))
        {
            /* If the marker is durable, replay can find either name. */
            NtClose(*File);
            *File = NULL;
        }
    }
    WimFree(NULL, Rename);
    return Status;
}

static NTSTATUS
WimCreateTracked(PCWSTR Path, BOOLEAN Directory, PHANDLE File, WIM_PROGRESS *Progress)
{
    BOOLEAN Created;
    NTSTATUS Status;
    SIZE_T Bytes = (wcslen(Path) + 1) * sizeof(WCHAR);
    WIM_UNDO_ENTRY *Entry = WimAlloc(NULL, FIELD_OFFSET(WIM_UNDO_ENTRY, Path) + Bytes);
    if (!Entry) return STATUS_NO_MEMORY;
    if (Directory)
    {
        UNICODE_STRING Name;
        OBJECT_ATTRIBUTES Attributes;
        IO_STATUS_BLOCK Io;
        FILE_BASIC_INFORMATION Basic;
        RtlInitUnicodeString(&Name, Path);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenFile(File, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                            &Attributes, &Io, FILE_SHARE_READ,
                            FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                            FILE_SYNCHRONOUS_IO_NONALERT);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationFile(*File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
            if (NT_SUCCESS(Status) && (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Status = STATUS_ACCESS_DENIED;
            if (!NT_SUCCESS(Status)) { NtClose(*File); *File = NULL; }
            WimFree(NULL, Entry);
            return Status;
        }
        if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND)
        { WimFree(NULL, Entry); return Status; }
    }
    Status = WimJournalAppend(Progress->Journal, Directory ? 2 : 1, Path, NULL);
    if (!NT_SUCCESS(Status)) { WimFree(NULL, Entry); return Status; }
    Status = WimCreateOwned(Progress->Journal, Path, Directory, Directory ? 12 : 11, File);
    Created = NT_SUCCESS(Status);
    if (NT_SUCCESS(Status) && Created) {
        RtlZeroMemory(&Entry->Identity, sizeof(Entry->Identity));
        Entry->Directory = Directory;
        RtlCopyMemory(Entry->Path, Path, Bytes);
        Entry->Next = Progress->Undo;
        Progress->Undo = Entry;
        Status = WimJournalAppendEx(Progress->Journal, Directory ? 4 : 3, Path, *File, &Entry->Identity);
        if (!NT_SUCCESS(Status)) {
            NtClose(*File);
            *File = NULL;
        }
    } else {
        WimFree(NULL, Entry);
    }
    return Status;
}

/* Upgrade preservation manifest: only deploy inside the selected OS tree.
 * Preserve all hive files/logs, profiles, application data and boot files.
 * Boot files and registry migration are handled by their own Setup stages. */
BOOLEAN
NTAPI
WimUpgradePreserve(PCWSTR Relative, PCWSTR SystemDirectory)
{
    SIZE_T Length = wcslen(SystemDirectory);
    static const PCWSTR Protected[] = {
        L"system32\\config", L"repair", L"profiles", L"Users",
        L"Documents and Settings", L"Program Files", L"ProgramData",
        L"Temp", L"System32\\spool", L"system32\\rc95hardware.dat",
        L"system32\\$winnt$.inf", L"system32\\unattend.xml"
    };
    SIZE_T i, N;
    while (*Relative == L'\\') ++Relative;
    if (!*Relative) return FALSE;
    if (_wcsnicmp(Relative, SystemDirectory, Length) ||
        (Relative[Length] && Relative[Length] != L'\\'))
        return TRUE;
    Relative += Length;
    while (*Relative == L'\\') ++Relative;
    for (i = 0; i < ARRAYSIZE(Protected); ++i)
    {
        N = wcslen(Protected[i]);
        if (!_wcsnicmp(Relative, Protected[i], N) &&
            (!Relative[N] || Relative[N] == L'\\'))
            return TRUE;
    }
    return FALSE;
}

/* Copy through verified handles; truncate only after the backup is durable. */
static NTSTATUS
WimCopyContents(HANDLE Source, HANDLE Target)
{
    UCHAR *Buffer = WimAlloc(NULL, 65536);
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Offset;
    FILE_END_OF_FILE_INFORMATION End;
    NTSTATUS Status;
    ULONG Count;
    if (!Buffer) return STATUS_NO_MEMORY;
    Offset.QuadPart = 0;
    for (;;)
    {
        Status = NtReadFile(Source, NULL, NULL, NULL, &Io, Buffer, 65536, &Offset, NULL);
        if (Status == STATUS_END_OF_FILE) { Status = STATUS_SUCCESS; break; }
        if (!NT_SUCCESS(Status)) break;
        Count = (ULONG)Io.Information;
        if (!Count) break;
        Status = NtWriteFile(Target, NULL, NULL, NULL, &Io, Buffer, Count, &Offset, NULL);
        if (!NT_SUCCESS(Status)) break;
        if (Io.Information != Count) { Status = STATUS_DISK_FULL; break; }
        Offset.QuadPart += Count;
    }
    if (NT_SUCCESS(Status))
    {
        End.EndOfFile = Offset;
        Status = NtSetInformationFile(Target, &Io, &End, sizeof(End), FileEndOfFileInformation);
    }
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Target, &Io);
    WimFree(NULL, Buffer);
    return Status;
}

/* Versioned metadata trailer on the identity-verified backup. The original
 * data stream precedes the trailer. Bounds and checksum are checked before
 * any rollback writes. Security information includes owner, group and DACL;
 * SACL is intentionally not requested without an enabled security privilege. */
typedef struct _WIM_METADATA_TRAILER
{
    ULONG Magic, Version, SecurityLength, EaLength, Checksum;
    LARGE_INTEGER DataLength;
} WIM_METADATA_TRAILER;

#define WIM_METADATA_LIMIT (1024UL * 1024UL)
#define WIM_SECURITY_MASK (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)
#define WIM_SECURITY_FULL (WIM_SECURITY_MASK | SACL_SECURITY_INFORMATION)

static ULONG
WimMetadataHash(const WIM_METADATA_TRAILER *Header, const UCHAR *Data, ULONG Length)
{
    ULONG Hash = 2166136261u, Index;
    WIM_METADATA_TRAILER Copy = *Header;
    Copy.Checksum = 0;
    for (Index = 0; Index < sizeof(Copy); ++Index)
        Hash = (Hash ^ ((const UCHAR *)&Copy)[Index]) * 16777619u;
    for (Index = 0; Index < Length; ++Index)
        Hash = (Hash ^ Data[Index]) * 16777619u;
    return Hash;
}

static NTSTATUS
WimMetadataIo(HANDLE File, BOOLEAN Write, PVOID Buffer, ULONG Length, LONGLONG At)
{
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Offset;
    NTSTATUS Status;
    Offset.QuadPart = At;
    Status = Write ? NtWriteFile(File, NULL, NULL, NULL, &Io, Buffer, Length, &Offset, NULL)
                   : NtReadFile(File, NULL, NULL, NULL, &Io, Buffer, Length, &Offset, NULL);
    if (NT_SUCCESS(Status) && Io.Information != Length) return STATUS_DATA_ERROR;
    return Status;
}

/* Validate the complete native EA chain before using it. */
static NTSTATUS
WimCheckEaList(const UCHAR *Data, ULONG Length)
{
    ULONG At = 0, Size;
    const FILE_FULL_EA_INFORMATION *Ea;
    if (!Length) return STATUS_SUCCESS;
    for (;;)
    {
        if (Length - At < FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName))
            return STATUS_DATA_ERROR;
        Ea = (const FILE_FULL_EA_INFORMATION *)(Data + At);
        Size = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) +
               Ea->EaNameLength + 1 + Ea->EaValueLength;
        if (!Ea->EaNameLength || Size > Length - At || Ea->EaName[Ea->EaNameLength])
            return STATUS_DATA_ERROR;
        if (!Ea->NextEntryOffset) return STATUS_SUCCESS;
        if (Ea->NextEntryOffset < Size || Ea->NextEntryOffset >= Length - At ||
            (Ea->NextEntryOffset & 3)) return STATUS_DATA_ERROR;
        At += Ea->NextEntryOffset;
    }
}

static NTSTATUS
WimRestoreEaSet(HANDLE File, const UCHAR *Saved, ULONG Length)
{
    UCHAR *Current = WimAlloc(NULL, WIM_METADATA_LIMIT);
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG At = 0, Other, CurrentLength;
    if (!Current) return STATUS_NO_MEMORY;
    Status = WimCheckEaList(Saved, Length);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryEaFile(File, &Io, Current, WIM_METADATA_LIMIT, FALSE, NULL, 0, NULL, TRUE);
    if (Status == STATUS_NO_EAS_ON_FILE || Status == STATUS_NO_MORE_EAS ||
        Status == STATUS_EAS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
    {
        if (!Length) { Status = STATUS_SUCCESS; goto Done; }
        Status = NtSetEaFile(File, &Io, (PVOID)Saved, Length);
        goto Done;
    }
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information > WIM_METADATA_LIMIT) { Status = STATUS_DATA_ERROR; goto Done; }
    CurrentLength = (ULONG)Io.Information;
    Status = WimCheckEaList(Current, CurrentLength);
    if (!NT_SUCCESS(Status)) goto Done;
    while (At < CurrentLength)
    {
        PFILE_FULL_EA_INFORMATION Ea = (PFILE_FULL_EA_INFORMATION)(Current + At);
        ULONG Next = Ea->NextEntryOffset;
        BOOLEAN Found = FALSE;
        for (Other = 0; Other < Length;)
        {
            const FILE_FULL_EA_INFORMATION *Old = (const FILE_FULL_EA_INFORMATION *)(Saved + Other);
            if (Old->EaNameLength == Ea->EaNameLength && !_stricmp(Old->EaName, Ea->EaName))
            { Found = TRUE; break; }
            if (!Old->NextEntryOffset) break;
            Other += Old->NextEntryOffset;
        }
        if (!Found)
        {
            Ea->NextEntryOffset = 0;
            Ea->EaValueLength = 0;
            Ea->Flags = 0;
            Status = NtSetEaFile(File, &Io, Ea, FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + Ea->EaNameLength + 1);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        if (!Next) break;
        At += Next;
    }
    Status = Length ? NtSetEaFile(File, &Io, (PVOID)Saved, Length) : STATUS_SUCCESS;
Done:
    WimFree(NULL, Current);
    return Status;
}

/* Named stream records are embedded in the checksummed metadata payload.
 * A bounded snapshot refuses large stream sets rather than omitting data. */
typedef struct _WIM_STREAM_RECORD
{
    ULONG NameBytes, DataBytes;
} WIM_STREAM_RECORD;

static NTSTATUS
WimOpenNamedStream(PCWSTR Path, const WCHAR *Name, ULONG Bytes, ULONG Mode, PHANDLE File)
{
    WCHAR Full[SETUP_WIM_PATH_CHARS];
    UNICODE_STRING NtName;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    ULONG Index, Chars = Bytes / sizeof(WCHAR);
    NTSTATUS Status;
    if (Bytes % sizeof(WCHAR) || Chars < 8 || Name[0] != L':' ||
        _wcsnicmp(Name + Chars - 6, L":$DATA", 6)) return STATUS_DATA_ERROR;
    for (Index = 1; Index < Chars - 6; ++Index)
        if (!Name[Index] || Name[Index] == L'\\' || Name[Index] == L'/' || Name[Index] == L':')
            return STATUS_DATA_ERROR;
    Status = RtlStringCchPrintfW(Full, ARRAYSIZE(Full), L"%ws%.*ws", Path, (int)Chars, Name);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&NtName, Full);
    InitializeObjectAttributes(&Attributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtCreateFile(File, (Mode == 2 ? DELETE : Mode == 1 ? FILE_WRITE_DATA | FILE_READ_DATA : FILE_READ_DATA) | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        Mode == 1 ? FILE_OPEN_IF : FILE_OPEN,
                        FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT,
                        NULL, 0);
}

/* Version 3 stream layout precedes the name and logical contents. */
typedef struct _WIM_STREAM_LAYOUT
{
    ULONG Flags, RangeCount;
    USHORT Compression, Reserved;
} WIM_STREAM_LAYOUT;

static NTSTATUS
WimStreamControl(HANDLE File, ULONG Code, PVOID In, ULONG InLength,
                 PVOID Out, ULONG OutLength, PULONG Returned)
{
    IO_STATUS_BLOCK Io;
    NTSTATUS Status = NtFsControlFile(File, NULL, NULL, NULL, &Io, Code,
                                      In, InLength, Out, OutLength);
    if (NT_SUCCESS(Status) && Returned) *Returned = (ULONG)Io.Information;
    return Status;
}

static NTSTATUS
WimCaptureStreamLayout(HANDLE File, LONGLONG Size, WIM_STREAM_LAYOUT *Layout,
                       PVOID Ranges, ULONG Capacity)
{
    FILE_BASIC_INFORMATION Basic;
    SETUP_WIM_ALLOCATED_RANGE Query;
    IO_STATUS_BLOCK Io;
    ULONG Returned = 0;
    NTSTATUS Status;
    RtlZeroMemory(Layout, sizeof(*Layout));
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_ENCRYPTED) return STATUS_NOT_SUPPORTED;
    Layout->Flags = Basic.FileAttributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED);
    if (Layout->Flags & FILE_ATTRIBUTE_COMPRESSED)
    {
        Status = WimStreamControl(File, FSCTL_GET_COMPRESSION, NULL, 0,
                                  &Layout->Compression, sizeof(Layout->Compression), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != sizeof(Layout->Compression)) return STATUS_DATA_ERROR;
    }
    if ((Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE) && Size)
    {
        Query.FileOffset.QuadPart = 0;
        Query.Length.QuadPart = Size;
        Status = WimStreamControl(File, FSCTL_QUERY_ALLOCATED_RANGES, &Query, sizeof(Query),
                                  Ranges, Capacity, &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned > Capacity || Returned % sizeof(Query)) return STATUS_DATA_ERROR;
        Layout->RangeCount = Returned / sizeof(Query);
    }
    return STATUS_SUCCESS;
}

/* A write or truncation may retire sparse state on RC95 NTFS. Verify
 * the actual layout rather than assuming the earlier setter persisted. */
static NTSTATUS
WimVerifyRestoredLayout(HANDLE File, const WIM_STREAM_LAYOUT *Expected,
                        LONGLONG Size, const UCHAR *Ranges)
{
    WIM_STREAM_LAYOUT Actual;
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK Io;
    PUCHAR ActualRanges;
    ULONG Capacity, Index;
    NTSTATUS Status;
    if (Expected->RangeCount > WIM_METADATA_LIMIT / sizeof(SETUP_WIM_ALLOCATED_RANGE))
        return STATUS_DATA_ERROR;
    Capacity = WIM_METADATA_LIMIT;
    ActualRanges = WimAlloc(NULL, Capacity);
    if (!ActualRanges) return STATUS_NO_MEMORY;
    Status = NtFlushBuffersFile(File, &Io);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Standard.EndOfFile.QuadPart != Size)
    { Status = STATUS_DATA_ERROR; goto Done; }
    Status = WimCaptureStreamLayout(File, Size, &Actual, ActualRanges, Capacity);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Actual.Flags != Expected->Flags || Actual.Compression != Expected->Compression)
    {
        /* A fully backed sparse stream can lose its flag during restore.
         * Reassert the saved state only after all writes have completed. */
        if (Expected->Flags == (Actual.Flags | FILE_ATTRIBUTE_SPARSE_FILE) &&
            !(Actual.Flags & FILE_ATTRIBUTE_SPARSE_FILE) &&
            Actual.Compression == Expected->Compression)
        {
            SETUP_WIM_SET_SPARSE Sparse;
            Sparse.SetSparse = TRUE;
            Status = WimStreamControl(File, FSCTL_SET_SPARSE, &Sparse, sizeof(Sparse), NULL, 0, NULL);
            if (!NT_SUCCESS(Status)) goto Done;
            Status = NtFlushBuffersFile(File, &Io);
            if (!NT_SUCCESS(Status)) goto Done;
            Status = WimCaptureStreamLayout(File, Size, &Actual, ActualRanges, Capacity);
            if (!NT_SUCCESS(Status)) goto Done;
        }
    }
    if (Actual.Flags != Expected->Flags || Actual.Compression != Expected->Compression ||
        Actual.RangeCount != Expected->RangeCount)
    { Status = STATUS_DATA_ERROR; goto Done; }
    for (Index = 0; Index < Actual.RangeCount; ++Index)
    {
        SETUP_WIM_ALLOCATED_RANGE A, B;
        RtlCopyMemory(&A, ActualRanges + Index * sizeof(A), sizeof(A));
        RtlCopyMemory(&B, Ranges + Index * sizeof(B), sizeof(B));
        if (A.FileOffset.QuadPart != B.FileOffset.QuadPart ||
            A.Length.QuadPart != B.Length.QuadPart)
        { Status = STATUS_DATA_ERROR; goto Done; }
    }
    Status = STATUS_SUCCESS;
Done:
    WimFree(NULL, ActualRanges);
    return Status;
}

static NTSTATUS
WimApplyStreamLayout(HANDLE File, const WIM_STREAM_LAYOUT *Layout, const UCHAR *Ranges,
                     ULONG Size, const UCHAR *Data)
{
    FILE_END_OF_FILE_INFORMATION End;
    SETUP_WIM_SET_SPARSE Sparse;
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG Index;
    LONGLONG Last = 0;
    if (Layout->Flags & ~(FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED))
        return STATUS_DATA_ERROR;
    if (!(Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE) && Layout->RangeCount)
        return STATUS_DATA_ERROR;
    for (Index = 0; Index < Layout->RangeCount; ++Index)
    {
        SETUP_WIM_ALLOCATED_RANGE Range;
        RtlCopyMemory(&Range, Ranges + Index * sizeof(Range), sizeof(Range));
        if (Range.FileOffset.QuadPart < Last || Range.FileOffset.QuadPart > Size ||
            Range.Length.QuadPart <= 0 || Range.Length.QuadPart > Size - Range.FileOffset.QuadPart)
            return STATUS_DATA_ERROR;
        Last = Range.FileOffset.QuadPart + Range.Length.QuadPart;
    }
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    End.EndOfFile.QuadPart = 0;
    Status = NtSetInformationFile(File, &Io, &End, sizeof(End), FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if ((Basic.FileAttributes | Layout->Flags) & FILE_ATTRIBUTE_COMPRESSED)
    {
        USHORT Format = Layout->Compression;
        Status = WimStreamControl(File, FSCTL_SET_COMPRESSION, &Format, sizeof(Format), NULL, 0, NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    if ((Basic.FileAttributes | Layout->Flags) & FILE_ATTRIBUTE_SPARSE_FILE)
    {
        Sparse.SetSparse = !!(Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE);
        Status = WimStreamControl(File, FSCTL_SET_SPARSE, &Sparse, sizeof(Sparse), NULL, 0, NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    End.EndOfFile.QuadPart = Size;
    Status = NtSetInformationFile(File, &Io, &End, sizeof(End), FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (!(Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE))
    {
        Status = Size ? WimMetadataIo(File, TRUE, (PVOID)Data, Size, 0) : STATUS_SUCCESS;
        if (!NT_SUCCESS(Status)) return Status;
        return WimVerifyRestoredLayout(File, Layout, Size, Ranges);
    }
    for (Index = 0; Index < Layout->RangeCount; ++Index)
    {
        SETUP_WIM_ALLOCATED_RANGE Range;
        RtlCopyMemory(&Range, Ranges + Index * sizeof(Range), sizeof(Range));
        Status = WimMetadataIo(File, TRUE, (PVOID)(Data + (ULONG)Range.FileOffset.QuadPart),
                               (ULONG)Range.Length.QuadPart, Range.FileOffset.QuadPart);
        if (!NT_SUCCESS(Status)) return Status;
    }
    return WimVerifyRestoredLayout(File, Layout, Size, Ranges);
}

static NTSTATUS
WimSaveStreams(HANDLE Original, PCWSTR Path, UCHAR *Data, ULONG Capacity, PULONG Used)
{
    UCHAR *List = WimAlloc(NULL, WIM_METADATA_LIMIT);
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG At = 0, Length;
    *Used = 0;
    if (!List) return STATUS_NO_MEMORY;
    Status = NtQueryInformationFile(Original, &Io, List, WIM_METADATA_LIMIT, FileStreamInformation);
    if (Status == STATUS_INVALID_INFO_CLASS || Status == STATUS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
    { Status = STATUS_SUCCESS; goto Done; }
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information > WIM_METADATA_LIMIT) { Status = STATUS_DATA_ERROR; goto Done; }
    Length = (ULONG)Io.Information;
    while (At < Length)
    {
        PFILE_STREAM_INFORMATION Entry = (PFILE_STREAM_INFORMATION)(List + At);
        WIM_STREAM_RECORD Record;
        WIM_STREAM_LAYOUT Layout;
        ULONG RangeBytes;
        HANDLE Stream;
        ULONG Remaining = Length - At;
        if (Remaining < FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) ||
            Entry->StreamNameLength > Remaining - FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) ||
            Entry->StreamNameLength % sizeof(WCHAR) || Entry->StreamSize.QuadPart < 0)
        { Status = STATUS_DATA_ERROR; goto Done; }
        if (!(Entry->StreamNameLength == 7 * sizeof(WCHAR) &&
              !_wcsnicmp(Entry->StreamName, L"::$DATA", 7)))
        {
            if (Capacity - *Used < sizeof(Record) ||
                Entry->StreamNameLength > Capacity - *Used - sizeof(Record) ||
                Entry->StreamSize.QuadPart > Capacity - *Used - sizeof(Record) - Entry->StreamNameLength)
            { Status = STATUS_BUFFER_TOO_SMALL; goto Done; }
            Record.NameBytes = Entry->StreamNameLength;
            Record.DataBytes = (ULONG)Entry->StreamSize.QuadPart;
            Status = WimOpenNamedStream(Path, Entry->StreamName, Record.NameBytes, FALSE, &Stream);
            if (!NT_SUCCESS(Status)) goto Done;
            if (Capacity - *Used - sizeof(Record) - Record.NameBytes - Record.DataBytes < sizeof(Layout))
            { NtClose(Stream); Status = STATUS_BUFFER_TOO_SMALL; goto Done; }
            Status = WimCaptureStreamLayout(Stream, Record.DataBytes, &Layout,
                        Data + *Used + sizeof(Record) + sizeof(Layout),
                        Capacity - *Used - sizeof(Record) - sizeof(Layout) - Record.NameBytes - Record.DataBytes);
            if (!NT_SUCCESS(Status)) { NtClose(Stream); goto Done; }
            RangeBytes = Layout.RangeCount * sizeof(SETUP_WIM_ALLOCATED_RANGE);
            RtlCopyMemory(Data + *Used, &Record, sizeof(Record));
            *Used += sizeof(Record);
            RtlCopyMemory(Data + *Used, &Layout, sizeof(Layout));
            *Used += sizeof(Layout) + RangeBytes;
            RtlCopyMemory(Data + *Used, Entry->StreamName, Record.NameBytes);
            *Used += Record.NameBytes;
            if (Record.DataBytes) Status = WimMetadataIo(Stream, FALSE, Data + *Used, Record.DataBytes, 0);
            NtClose(Stream);
            if (!NT_SUCCESS(Status)) goto Done;
            *Used += Record.DataBytes;
        }
        if (!Entry->NextEntryOffset) break;
        if (Entry->NextEntryOffset < FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) + Entry->StreamNameLength ||
            Entry->NextEntryOffset >= Remaining || (Entry->NextEntryOffset & 7))
        { Status = STATUS_DATA_ERROR; goto Done; }
        At += Entry->NextEntryOffset;
    }
Done:
    WimFree(NULL, List);
    return Status;
}

static NTSTATUS
WimRestoreStreams(PCWSTR Path, const UCHAR *Data, ULONG Length, ULONG Version)
{
    ULONG At = 0;
    while (At < Length)
    {
        WIM_STREAM_RECORD Record;
        HANDLE Stream;
        FILE_END_OF_FILE_INFORMATION End;
        IO_STATUS_BLOCK Io;
        NTSTATUS Status;
        WCHAR Name[SETUP_WIM_PATH_CHARS];
        WIM_STREAM_LAYOUT Layout;
        const UCHAR *Ranges = NULL;
        RtlZeroMemory(&Layout, sizeof(Layout));
        if (Length - At < sizeof(Record)) return STATUS_DATA_ERROR;
        RtlCopyMemory(&Record, Data + At, sizeof(Record));
        At += sizeof(Record);
        if (Version >= 3)
        {
            if (Length - At < sizeof(Layout)) return STATUS_DATA_ERROR;
            RtlCopyMemory(&Layout, Data + At, sizeof(Layout));
            At += sizeof(Layout);
            if (Layout.RangeCount > (Length - At) / sizeof(SETUP_WIM_ALLOCATED_RANGE)) return STATUS_DATA_ERROR;
            Ranges = Data + At;
            At += Layout.RangeCount * sizeof(SETUP_WIM_ALLOCATED_RANGE);
        }
        if (Record.NameBytes > Length - At || Record.NameBytes > sizeof(Name) ||
            Record.DataBytes > Length - At - Record.NameBytes) return STATUS_DATA_ERROR;
        RtlCopyMemory(Name, Data + At, Record.NameBytes);
        Status = WimOpenNamedStream(Path, Name, Record.NameBytes, TRUE, &Stream);
        if (!NT_SUCCESS(Status)) return Status;
        At += Record.NameBytes;
        if (Version >= 3) Status = WimApplyStreamLayout(Stream, &Layout, Ranges, Record.DataBytes, Data + At);
        else
        {
            if (Record.DataBytes) Status = WimMetadataIo(Stream, TRUE, (PVOID)(Data + At), Record.DataBytes, 0);
            End.EndOfFile.QuadPart = Record.DataBytes;
            if (NT_SUCCESS(Status)) Status = NtSetInformationFile(Stream, &Io, &End, sizeof(End), FileEndOfFileInformation);
        }
        if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Stream, &Io);
        NtClose(Stream);
        if (!NT_SUCCESS(Status)) return Status;
        At += Record.DataBytes;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
WimRemoveExtraStreams(HANDLE Original, PCWSTR Path, const UCHAR *Data, ULONG Length, ULONG Version)
{
    UCHAR *List = WimAlloc(NULL, WIM_METADATA_LIMIT);
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG At = 0, Total;
    if (!List) return STATUS_NO_MEMORY;
    Status = NtQueryInformationFile(Original, &Io, List, WIM_METADATA_LIMIT, FileStreamInformation);
    if (Status == STATUS_INVALID_INFO_CLASS || Status == STATUS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
    { Status = Length ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS; goto Done; }
    if (!NT_SUCCESS(Status)) goto Done;
    if (Io.Information > WIM_METADATA_LIMIT) { Status = STATUS_DATA_ERROR; goto Done; }
    Total = (ULONG)Io.Information;
    while (At < Total)
    {
        PFILE_STREAM_INFORMATION Entry = (PFILE_STREAM_INFORMATION)(List + At);
        ULONG Pos = 0, Remaining = Total - At;
        BOOLEAN Found = FALSE;
        if (Remaining < FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) ||
            Entry->StreamNameLength > Remaining - FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) ||
            Entry->StreamNameLength % sizeof(WCHAR)) { Status = STATUS_DATA_ERROR; goto Done; }
        if (Entry->StreamNameLength == 7 * sizeof(WCHAR) &&
            !_wcsnicmp(Entry->StreamName, L"::$DATA", 7)) Found = TRUE;
        while (!Found && Pos < Length)
        {
            WIM_STREAM_RECORD Record;
            if (Length - Pos < sizeof(Record)) { Status = STATUS_DATA_ERROR; goto Done; }
            RtlCopyMemory(&Record, Data + Pos, sizeof(Record));
            Pos += sizeof(Record);
            if (Version >= 3)
            {
                WIM_STREAM_LAYOUT Layout;
                if (Length - Pos < sizeof(Layout)) { Status = STATUS_DATA_ERROR; goto Done; }
                RtlCopyMemory(&Layout, Data + Pos, sizeof(Layout));
                Pos += sizeof(Layout);
                if (Layout.RangeCount > (Length - Pos) / sizeof(SETUP_WIM_ALLOCATED_RANGE))
                { Status = STATUS_DATA_ERROR; goto Done; }
                Pos += Layout.RangeCount * sizeof(SETUP_WIM_ALLOCATED_RANGE);
            }
            if (Record.NameBytes > Length - Pos || Record.NameBytes % sizeof(WCHAR) ||
                Record.DataBytes > Length - Pos - Record.NameBytes)
            { Status = STATUS_DATA_ERROR; goto Done; }
            if (Record.NameBytes == Entry->StreamNameLength)
            {
                UNICODE_STRING A, B;
                WCHAR SavedName[SETUP_WIM_PATH_CHARS];
                if (Record.NameBytes > sizeof(SavedName)) { Status = STATUS_DATA_ERROR; goto Done; }
                RtlCopyMemory(SavedName, Data + Pos, Record.NameBytes);
                A.Buffer = SavedName; A.Length = A.MaximumLength = (USHORT)Record.NameBytes;
                B.Buffer = Entry->StreamName; B.Length = B.MaximumLength = (USHORT)Entry->StreamNameLength;
                Found = RtlEqualUnicodeString(&A, &B, TRUE);
            }
            Pos += Record.NameBytes + Record.DataBytes;
        }
        if (!Found)
        {
            HANDLE Stream;
            FILE_DISPOSITION_INFORMATION Delete;
            Status = WimOpenNamedStream(Path, Entry->StreamName, Entry->StreamNameLength, 2, &Stream);
            if (!NT_SUCCESS(Status)) goto Done;
            Delete.DeleteFile = TRUE;
            Status = NtSetInformationFile(Stream, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
            NtClose(Stream);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        if (!Entry->NextEntryOffset) break;
        if (Entry->NextEntryOffset < FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) + Entry->StreamNameLength ||
            Entry->NextEntryOffset >= Remaining || (Entry->NextEntryOffset & 7))
        { Status = STATUS_DATA_ERROR; goto Done; }
        At += Entry->NextEntryOffset;
    }
Done:
    WimFree(NULL, List);
    return Status;
}

/* Restore the unnamed stream using bounded I/O and the saved extent map.
 * Validate all ranges before changing the destination. */
static NTSTATUS
WimRestoreBaseLayout(HANDLE Backup, HANDLE Original, LONGLONG Size,
                     const WIM_STREAM_LAYOUT *Layout, const UCHAR *Ranges,
                     PUCHAR Buffer)
{
    FILE_BASIC_INFORMATION Basic;
    FILE_END_OF_FILE_INFORMATION End;
    SETUP_WIM_SET_SPARSE Sparse;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    ULONG Index, Count;
    LONGLONG Last = 0, At, Limit;
    if (Layout->Flags & ~(FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED) ||
        (!(Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE) && Layout->RangeCount) ||
        Layout->Reserved ||
        (!(Layout->Flags & FILE_ATTRIBUTE_COMPRESSED) && Layout->Compression))
        return STATUS_DATA_ERROR;
    for (Index = 0; Index < Layout->RangeCount; ++Index)
    {
        SETUP_WIM_ALLOCATED_RANGE Range;
        RtlCopyMemory(&Range, Ranges + Index * sizeof(Range), sizeof(Range));
        if (Range.FileOffset.QuadPart < Last || Range.FileOffset.QuadPart > Size ||
            Range.Length.QuadPart <= 0 || Range.Length.QuadPart > Size - Range.FileOffset.QuadPart)
            return STATUS_DATA_ERROR;
        Last = Range.FileOffset.QuadPart + Range.Length.QuadPart;
    }
    Status = NtQueryInformationFile(Original, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_ENCRYPTED) return STATUS_NOT_SUPPORTED;
    End.EndOfFile.QuadPart = 0;
    Status = NtSetInformationFile(Original, &Io, &End, sizeof(End), FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(Original, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if ((Basic.FileAttributes | Layout->Flags) & FILE_ATTRIBUTE_COMPRESSED)
    {
        USHORT Format = Layout->Compression;
        Status = WimStreamControl(Original, FSCTL_SET_COMPRESSION, &Format, sizeof(Format), NULL, 0, NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    if ((Basic.FileAttributes | Layout->Flags) & FILE_ATTRIBUTE_SPARSE_FILE)
    {
        RtlZeroMemory(&Sparse, sizeof(Sparse));
        Sparse.SetSparse = !!(Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE);
        Status = WimStreamControl(Original, FSCTL_SET_SPARSE, &Sparse, sizeof(Sparse), NULL, 0, NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    End.EndOfFile.QuadPart = Size;
    Status = NtSetInformationFile(Original, &Io, &End, sizeof(End), FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Count = (Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE) ? Layout->RangeCount : 1;
    for (Index = 0; Index < Count; ++Index)
    {
        At = 0;
        Limit = Size;
        if (Layout->Flags & FILE_ATTRIBUTE_SPARSE_FILE)
        {
            SETUP_WIM_ALLOCATED_RANGE Range;
            RtlCopyMemory(&Range, Ranges + Index * sizeof(Range), sizeof(Range));
            At = Range.FileOffset.QuadPart;
            Limit = At + Range.Length.QuadPart;
        }
        while (At < Limit)
        {
            ULONG Chunk = (ULONG)min((LONGLONG)65536, Limit - At);
            Status = WimMetadataIo(Backup, FALSE, Buffer, Chunk, At);
            if (!NT_SUCCESS(Status)) return Status;
            Status = WimMetadataIo(Original, TRUE, Buffer, Chunk, At);
            if (!NT_SUCCESS(Status)) return Status;
            At += Chunk;
        }
    }
    return WimVerifyRestoredLayout(Original, Layout, Size, Ranges);
}

static NTSTATUS
WimSaveMetadata(HANDLE Original, HANDLE Backup, PCWSTR Path)
{
    WIM_METADATA_TRAILER Header;
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK Io;
    UCHAR *Data = WimAlloc(NULL, WIM_METADATA_LIMIT);
    NTSTATUS Status;
    ULONG Needed = 0, EaBytes = 0, StreamBytes = 0;
    if (!Data) return STATUS_NO_MEMORY;
    RtlZeroMemory(&Header, sizeof(Header));
    Header.Magic = 0x314D4457;
    Header.Version = 4;
    Status = NtQueryInformationFile(Backup, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    Header.DataLength = Standard.EndOfFile;
    Status = NtQuerySecurityObject(Original, WIM_SECURITY_FULL, (PSECURITY_DESCRIPTOR)Data,
                                   WIM_METADATA_LIMIT, &Needed);
    if (Status == STATUS_NOT_SUPPORTED || Status == STATUS_INVALID_DEVICE_REQUEST)
        Needed = 0;
    else if (!NT_SUCCESS(Status)) goto Done;
    if (Needed > WIM_METADATA_LIMIT) { Status = STATUS_DATA_ERROR; goto Done; }
    Header.SecurityLength = Needed;
    if (Needed > WIM_METADATA_LIMIT - sizeof(ULONG)) { Status = STATUS_BUFFER_TOO_SMALL; goto Done; }
    Status = NtQueryEaFile(Original, &Io, Data + Needed + sizeof(ULONG), WIM_METADATA_LIMIT - Needed - sizeof(ULONG),
                           FALSE, NULL, 0, NULL, TRUE);
    if (Status == STATUS_NO_EAS_ON_FILE || Status == STATUS_EAS_NOT_SUPPORTED ||
        Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NO_MORE_EAS)
        EaBytes = 0;
    else if (!NT_SUCCESS(Status)) goto Done;
    else if (Io.Information > WIM_METADATA_LIMIT - Needed - sizeof(ULONG))
        { Status = STATUS_DATA_ERROR; goto Done; }
    else EaBytes = (ULONG)Io.Information;
    Status = WimCheckEaList(Data + Needed + sizeof(ULONG), EaBytes);
    if (!NT_SUCCESS(Status)) goto Done;
    RtlCopyMemory(Data + Needed, &EaBytes, sizeof(EaBytes));
    Header.EaLength = sizeof(ULONG) + EaBytes;
    Status = WimSaveStreams(Original, Path, Data + Needed + Header.EaLength,
                            WIM_METADATA_LIMIT - Needed - Header.EaLength, &StreamBytes);
    if (!NT_SUCCESS(Status)) goto Done;
    Header.EaLength += StreamBytes;
    Needed += Header.EaLength;
    {
        WIM_STREAM_LAYOUT Layout;
        ULONG LayoutBytes;
        if (WIM_METADATA_LIMIT - Needed < sizeof(Layout) + sizeof(ULONG))
        { Status = STATUS_BUFFER_TOO_SMALL; goto Done; }
        Status = WimCaptureStreamLayout(Original, Header.DataLength.QuadPart, &Layout,
                                        Data + Needed + sizeof(Layout),
                                        WIM_METADATA_LIMIT - Needed - sizeof(Layout) - sizeof(ULONG));
        if (!NT_SUCCESS(Status)) goto Done;
        LayoutBytes = sizeof(Layout) + Layout.RangeCount * sizeof(SETUP_WIM_ALLOCATED_RANGE);
        RtlCopyMemory(Data + Needed, &Layout, sizeof(Layout));
        RtlCopyMemory(Data + Needed + LayoutBytes, &LayoutBytes, sizeof(LayoutBytes));
        Needed += LayoutBytes + sizeof(LayoutBytes);
        Header.EaLength += LayoutBytes + sizeof(LayoutBytes);
    }
    Header.Checksum = WimMetadataHash(&Header, Data, Needed);
    if (Needed)
    {
        Status = WimMetadataIo(Backup, TRUE, Data, Needed, Header.DataLength.QuadPart);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = WimMetadataIo(Backup, TRUE, &Header, sizeof(Header), Header.DataLength.QuadPart + Needed);
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Backup, &Io);
Done:
    WimFree(NULL, Data);
    return Status;
}

static NTSTATUS
WimRestoreMetadataBackup(HANDLE Backup, HANDLE Original, const WIM_JOURNAL_FRAME *Intent)
{
    WIM_SAVED_BASIC Saved;
    WIM_METADATA_TRAILER Header;
    FILE_STANDARD_INFORMATION Standard;
    FILE_END_OF_FILE_INFORMATION End;
    IO_STATUS_BLOCK Io;
    UCHAR *Data = NULL, *Buffer = NULL;
    ULONG Length, Chunk;
    LONGLONG At;
    NTSTATUS Status;
    RtlCopyMemory(&Saved, (const UCHAR *)Intent->Path + sizeof(Intent->Path) -
                  sizeof(Saved) - sizeof(WCHAR), sizeof(Saved));
    if (Saved.Magic != 0x324D4257) return WimCopyContents(Backup, Original);
    Status = NtQueryInformationFile(Backup, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Standard.EndOfFile.QuadPart < (LONGLONG)sizeof(Header)) return STATUS_DATA_ERROR;
    Status = WimMetadataIo(Backup, FALSE, &Header, sizeof(Header), Standard.EndOfFile.QuadPart - sizeof(Header));
    if (!NT_SUCCESS(Status)) return Status;
    if (Header.Magic != 0x314D4457 || (Header.Version != 1 && Header.Version != 2 && Header.Version != 3 && Header.Version != 4) ||
        Header.SecurityLength > WIM_METADATA_LIMIT ||
        Header.EaLength > WIM_METADATA_LIMIT - Header.SecurityLength ||
        Header.DataLength.QuadPart < 0) return STATUS_DATA_ERROR;
    Length = Header.SecurityLength + Header.EaLength;
    if (Header.DataLength.QuadPart != Standard.EndOfFile.QuadPart - sizeof(Header) - Length)
        return STATUS_DATA_ERROR;
    Data = WimAlloc(NULL, Length);
    Buffer = WimAlloc(NULL, 65536);
    if (!Data || !Buffer) { Status = STATUS_NO_MEMORY; goto Done; }
    if (Length)
    {
        Status = WimMetadataIo(Backup, FALSE, Data, Length, Header.DataLength.QuadPart);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (Header.Checksum != WimMetadataHash(&Header, Data, Length))
        { Status = STATUS_DATA_ERROR; goto Done; }
    if (Header.Version == 4)
    {
        ULONG LayoutBytes;
        WIM_STREAM_LAYOUT Layout;
        const UCHAR *Ranges;
        if (Header.EaLength < sizeof(Layout) + sizeof(ULONG)) { Status = STATUS_DATA_ERROR; goto Done; }
        RtlCopyMemory(&LayoutBytes, Data + Length - sizeof(ULONG), sizeof(ULONG));
        if (LayoutBytes < sizeof(Layout) || LayoutBytes > Header.EaLength - sizeof(ULONG))
        { Status = STATUS_DATA_ERROR; goto Done; }
        RtlCopyMemory(&Layout, Data + Length - sizeof(ULONG) - LayoutBytes, sizeof(Layout));
        if ((LayoutBytes - sizeof(Layout)) % sizeof(SETUP_WIM_ALLOCATED_RANGE) ||
            Layout.RangeCount != (LayoutBytes - sizeof(Layout)) / sizeof(SETUP_WIM_ALLOCATED_RANGE))
        { Status = STATUS_DATA_ERROR; goto Done; }
        Ranges = Data + Length - sizeof(ULONG) - LayoutBytes + sizeof(Layout);
        Status = WimRestoreBaseLayout(Backup, Original, Header.DataLength.QuadPart, &Layout, Ranges, Buffer);
        if (!NT_SUCCESS(Status)) goto Done;
        Header.EaLength -= LayoutBytes + sizeof(ULONG);
    }
    else
    {
    for (At = 0; At < Header.DataLength.QuadPart; At += Chunk)
    {
        Chunk = (ULONG)min((LONGLONG)65536, Header.DataLength.QuadPart - At);
        Status = WimMetadataIo(Backup, FALSE, Buffer, Chunk, At);
        if (!NT_SUCCESS(Status)) goto Done;
        Status = WimMetadataIo(Original, TRUE, Buffer, Chunk, At);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    End.EndOfFile = Header.DataLength;
    Status = NtSetInformationFile(Original, &Io, &End, sizeof(End), FileEndOfFileInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    }
    if (Header.Version >= 2)
    {
        ULONG EaBytes;
        if (Header.EaLength < sizeof(ULONG)) { Status = STATUS_DATA_ERROR; goto Done; }
        RtlCopyMemory(&EaBytes, Data + Header.SecurityLength, sizeof(EaBytes));
        if (EaBytes > Header.EaLength - sizeof(ULONG)) { Status = STATUS_DATA_ERROR; goto Done; }
        Status = WimRestoreEaSet(Original, Data + Header.SecurityLength + sizeof(ULONG), EaBytes);
        if (NT_SUCCESS(Status)) Status = WimRestoreStreams(Intent->Path, Data + Header.SecurityLength + sizeof(ULONG) + EaBytes,
                                                           Header.EaLength - sizeof(ULONG) - EaBytes, Header.Version);
        if (NT_SUCCESS(Status)) Status = WimRemoveExtraStreams(Original, Intent->Path, Data + Header.SecurityLength + sizeof(ULONG) + EaBytes,
                                                               Header.EaLength - sizeof(ULONG) - EaBytes, Header.Version);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else if (Header.EaLength)
    {
        Status = NtSetEaFile(Original, &Io, Data + Header.SecurityLength, Header.EaLength);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (Header.SecurityLength)
    {
        Status = NtSetSecurityObject(Original, Header.Version >= 2 ? WIM_SECURITY_FULL : WIM_SECURITY_MASK, (PSECURITY_DESCRIPTOR)Data);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = NtFlushBuffersFile(Original, &Io);
Done:
    WimFree(NULL, Buffer);
    WimFree(NULL, Data);
    return Status;
}

static NTSTATUS
WimOpenExisting(PCWSTR Path, ACCESS_MASK Access, PHANDLE File)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    BOOLEAN PreviousPrivilege = FALSE, Ignored;
    NTSTATUS Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (Access & ACCESS_SYSTEM_SECURITY)
    {
        Status = RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &PreviousPrivilege);
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = NtOpenFile(File, Access | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                      &Attributes, &Io, FILE_SHARE_READ,
                      FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                      FILE_SYNCHRONOUS_IO_NONALERT);
    if (Access & ACCESS_SYSTEM_SECURITY)
        RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, PreviousPrivilege, FALSE, &Ignored);
    return Status;
}

static NTSTATUS
WimBackupName(PCWSTR Path, PWSTR Backup)
{
    return RtlStringCchPrintfW(Backup, SETUP_WIM_PATH_CHARS, L"%ws.rc95-wim-backup", Path);
}

/* In-place replacement retains the original security descriptor, EAs,
 * named streams and filesystem object identity. Do not overwrite shared
 * hard-link objects or encrypted files: raw EFS backup is not available. */
/* Native NTFS currently supports layout queries, not layout mutations.
 * Do not begin a transaction whose rollback would require those mutations. */
static NTSTATUS
WimCheckLayoutRecoverySupport(HANDLE File, ULONG Attributes)
{
    UCHAR Storage[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)];
    PFILE_FS_ATTRIBUTE_INFORMATION Info = (PFILE_FS_ATTRIBUTE_INFORMATION)Storage;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    if (!(Attributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED)))
        return STATUS_SUCCESS;
    Status = NtQueryVolumeInformationFile(File, &Io, Info, sizeof(Storage), FileFsAttributeInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Info->FileSystemNameLength == 4 * sizeof(WCHAR) &&
        !_wcsnicmp(Info->FileSystemName, L"NTFS", 4))
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

static NTSTATUS
WimValidateOverwriteMetadata(HANDLE File)
{
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimCheckLayoutRecoverySupport(File, Basic.FileAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_ENCRYPTED)
    {
        DPRINT1("WIM upgrade: raw EFS recovery backend unavailable; refusing overwrite\\n");
        return STATUS_NOT_SUPPORTED;
    }
    if (Basic.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
                                FILE_ATTRIBUTE_READONLY))
        return STATUS_NOT_SUPPORTED;
    Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (Standard.NumberOfLinks != 1)
    {
        DPRINT1("WIM upgrade: hard-link topology recovery unavailable; refusing overwrite\\n");
        return STATUS_NOT_SUPPORTED;
    }
    if (Standard.Directory || Standard.DeletePending)
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

static NTSTATUS
WimCreateUpgradeFile(PCWSTR Path, PHANDLE File, WIM_PROGRESS *Progress)
{
    NTSTATUS Status;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Basic;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtQueryAttributesFile(&Attributes, &Basic);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return WimCreateTracked(Path, FALSE, File, Progress);
    if (!NT_SUCCESS(Status)) return Status;
    if (Basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        return STATUS_ACCESS_DENIED;
    {
        HANDLE Original = NULL, Backup = NULL;
        WCHAR BackupPath[SETUP_WIM_PATH_CHARS];
        WIM_JOURNAL_FRAME Identity;
        Status = WimBackupName(Path, BackupPath);
        if (!NT_SUCCESS(Status)) return Status;
        Status = WimOpenExisting(Path, FILE_READ_DATA | FILE_WRITE_DATA | READ_CONTROL | FILE_READ_EA | ACCESS_SYSTEM_SECURITY, &Original);
        if (!NT_SUCCESS(Status)) return Status;
        Status = WimValidateOverwriteMetadata(Original);
        if (NT_SUCCESS(Status))
            Status = WimJournalAppendEx(Progress->Journal, 9, Path, Original, &Identity);
        if (NT_SUCCESS(Status))
            Status = WimCreateOwned(Progress->Journal, BackupPath, FALSE, 13, &Backup);
        if (NT_SUCCESS(Status)) Status = WimCopyContents(Original, Backup);
        if (NT_SUCCESS(Status)) Status = WimSaveMetadata(Original, Backup, Path);
        if (NT_SUCCESS(Status))
            Status = WimJournalAppend(Progress->Journal, 10, BackupPath, Backup);
        if (Backup) NtClose(Backup);
        if (NT_SUCCESS(Status))
        {
            FILE_POSITION_INFORMATION Position;
            FILE_END_OF_FILE_INFORMATION End;
            IO_STATUS_BLOCK Io;
            End.EndOfFile.QuadPart = 0;
            Position.CurrentByteOffset.QuadPart = 0;
            Status = NtSetInformationFile(Original, &Io, &End, sizeof(End), FileEndOfFileInformation);
            if (NT_SUCCESS(Status))
                Status = NtSetInformationFile(Original, &Io, &Position, sizeof(Position), FilePositionInformation);
        }
        if (NT_SUCCESS(Status)) *File = Original;
        else NtClose(Original);
        return Status;
    }
}

static NTSTATUS
WimWriteNode(WIM_READER *Reader, const WIM_DIRECTORY_NODE *Node,
             PWSTR Path, SIZE_T Capacity, unsigned Depth, WIM_PROGRESS *Progress)
{
    NTSTATUS Status;
    SIZE_T Saved, i;
    ULONGLONG Size, Offset;
    WIM_LOOKUP_ENTRY Entry;
    WIM_SHA1_CONTEXT Hash;
    UCHAR Digest[20];
    HANDLE File = NULL;
    PVOID Data = NULL;
    SIZE_T Used, Count;
    WIM_READER_STATUS ReadStatus;
    IO_STATUS_BLOCK IoStatus;
    const char *Operation = "enter node";

    if (Depth > 256)
        return STATUS_FILE_CORRUPT_ERROR;
    Status = WimPollProgress(Progress);
    if (!NT_SUCCESS(Status)) return Status;
    Saved = wcslen(Path);
    if (Node->Parent != Node)
    {
        Status = WimAppendName(Path, Capacity, Node->Name);
        if (!NT_SUCCESS(Status)) return Status;
    }

    if (Progress->Backup && WimUpgradePreserve(Path + Progress->RootLength,
                                               Progress->SystemDirectory))
    {
        ULONGLONG Skipped = 0;
        Status = WimCountBytes(Node, Depth, &Skipped);
        if (NT_SUCCESS(Status))
        {
            Progress->Completed += Skipped;
            Status = WimPollProgress(Progress);
        }
        goto Done;
    }

    /* Do not create unsupported NTFS semantics with quietly dropped data. */
    if (Node->NamedStreamCount || Node->HardLinkGroupId ||
        (Node->Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Done;
    }

    if (Node->IsDirectory)
    {
        Operation = "create directory";
        Status = WimCreateTracked(Path, TRUE, &File, Progress);
        if (!NT_SUCCESS(Status)) goto Done;
        NtClose(File);
        File = NULL;
        for (i = 0; i < Node->ChildCount; ++i)
        {
            Status = WimWriteNode(Reader, Node->Children[i], Path, Capacity,
                                  Depth + 1, Progress);
            if (!NT_SUCCESS(Status)) goto Done;
        }
    }
    else
    {
        Size = Node->MainStreamSize;
        Operation = "validate stream resource";
        if (Node->HasMainStream)
        {
            ReadStatus = WimReaderGetLookupEntry(Reader, Node->MainStreamLookupIndex, &Entry);
            Status = WimStatus(ReadStatus);
            if (!NT_SUCCESS(Status)) goto Done;
            if (Entry.PartNumber != Reader->Header.PartNumber ||
                Entry.Resource.OriginalSize != Size ||
                RtlCompareMemory(Entry.Sha1, Node->MainSha1, sizeof(Digest)) != sizeof(Digest))
            { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
        }
        else if (Size)
        { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }

        Operation = "allocate streaming buffer";
        if (Size)
        {
            Data = WimAlloc(NULL, (SIZE_T)min(Size, (ULONGLONG)SETUP_WIM_IO_SIZE));
            if (!Data) { Status = STATUS_NO_MEMORY; goto Done; }
        }
        WimSha1Initialize(&Hash);
        Operation = "create output file";
        Status = Progress->Backup ? WimCreateUpgradeFile(Path, &File, Progress) :
                 WimCreateTracked(Path, FALSE, &File, Progress);
        if (!NT_SUCCESS(Status)) goto Done;
        for (Offset = 0; Offset < Size; Offset += Count)
        {
            Status = WimPollProgress(Progress);
            if (!NT_SUCCESS(Status)) goto Done;
            Count = (SIZE_T)min(Size - Offset, (ULONGLONG)SETUP_WIM_IO_SIZE);
            Operation = "read/decompress stream range";
            ReadStatus = WimReaderReadResourceRange(Reader, &Entry.Resource, Offset,
                                                    Data, Count, &Used);
            Status = WimStatus(ReadStatus);
            if (!NT_SUCCESS(Status)) goto Done;
            if (Used != Count) { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
            WimSha1Update(&Hash, Data, Count);
            Status = WimPollProgress(Progress);
            if (!NT_SUCCESS(Status)) goto Done;
            Operation = "write output file";
            Status = NtWriteFile(File, NULL, NULL, NULL, &IoStatus,
                                 Data, (ULONG)Count, NULL, NULL);
            if (NT_SUCCESS(Status) && (ULONG_PTR)IoStatus.Information != Count)
                Status = STATUS_DISK_FULL;
            if (!NT_SUCCESS(Status)) goto Done;
            Progress->Completed += Count;
        }
        Operation = "verify stream SHA-1";
        WimSha1Finalize(&Hash, Digest);
        if (Node->HasMainStream &&
            RtlCompareMemory(Digest, Entry.Sha1, sizeof(Digest)) != sizeof(Digest))
        { Status = STATUS_FILE_CORRUPT_ERROR; goto Done; }
        /* Buffered filesystem writes support arbitrary stream lengths on
         * 4Kn as well as 512-byte media. Flush before reporting completion. */
        Operation = "flush output file";
        Status = NtFlushBuffersFile(File, &IoStatus);
        if (!NT_SUCCESS(Status)) goto Done;
        Operation = "report progress";
        Status = WimPollProgress(Progress);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = STATUS_SUCCESS;
Done:
    if (!NT_SUCCESS(Status))
        DPRINT1("WIM extraction failed during %s: %S (0x%08lx)\n", Operation, Path, Status);
    if (File) NtClose(File);
    WimFree(NULL, Data);
    Path[Saved] = 0;
    return Status;
}

static NTSTATUS
WimValidateTree(const WIM_DIRECTORY_NODE *Node, PWSTR Path,
                SIZE_T Capacity, unsigned Depth)
{
    size_t i;
    SIZE_T Saved;
    NTSTATUS Status;
    if (Depth > 256) return STATUS_FILE_CORRUPT_ERROR;
    Saved = wcslen(Path);
    if (Node->Parent != Node)
    {
        Status = WimAppendName(Path, Capacity, Node->Name);
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Node->NamedStreamCount || Node->HardLinkGroupId ||
        (Node->Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Done;
    }
    for (i = 0; i < Node->ChildCount; ++i)
    {
        Status = WimValidateTree(Node->Children[i], Path, Capacity, Depth + 1);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = STATUS_SUCCESS;
Done:
    Path[Saved] = 0;
    return Status;
}

static BOOLEAN
WimNameMatches(const char *Utf8Name, PCWSTR Name)
{
    SIZE_T i = 0;
    if (!Utf8Name || !Name) return FALSE;
    while (Utf8Name[i] && Name[i])
    {
        UCHAR A = (UCHAR)Utf8Name[i];
        WCHAR B = Name[i];
        if (A >= 'a' && A <= 'z') A -= ('a' - 'A');
        if (B >= L'a' && B <= L'z') B -= (L'a' - L'A');
        if ((WCHAR)A != B) return FALSE;
        ++i;
    }
    return !Utf8Name[i] && !Name[i];
}

static NTSTATUS
WimCheckSystemDirectory(const WIM_DIRECTORY_NODE *Root, PCWSTR Directory)
{
    SIZE_T i;
    if (!Root || !Root->IsDirectory) return STATUS_INVALID_IMAGE_FORMAT;
    for (i = 0; i < Root->ChildCount; ++i)
        if (Root->Children[i]->IsDirectory &&
            WimNameMatches(Root->Children[i]->Name, Directory))
            return STATUS_SUCCESS;
    return STATUS_OBJECT_PATH_NOT_FOUND;
}

/* Load metadata from an already-open archive (media or staged copy). */
static NTSTATUS
WimLoadImage(WIM_READER *Reader, ULONG ImageIndex, WIM_DIRECTORY_NODE **Root)
{
    WIM_READER_STATUS Status;
    size_t Count;

    *Root = NULL;
    Status = WimReaderGetImageCount(Reader, &Count);
    if (Status != WIM_READER_OK) return WimStatus(Status);
    if (!ImageIndex || ImageIndex > Count) return STATUS_INVALID_IMAGE_FORMAT;
    return WimStatus(WimReaderLoadImageDirectoryTree(Reader, ImageIndex - 1, Root));
}

static NTSTATUS
WimOpenImage(PCWSTR SourceRootPath, ULONG ImageIndex, WIM_READER **Reader, HANDLE *File,
             HANDLE *Section, PVOID *View, WIM_DIRECTORY_NODE **Root)
{
    NTSTATUS Status;

    *Root = NULL;
    Status = WimFindSource(SourceRootPath, Reader, File, Section, View);
    if (!NT_SUCCESS(Status)) return Status;
    return WimLoadImage(*Reader, ImageIndex, Root);
}

/* Never adopt a directory that merely has the reserved name. A legacy
 * unjournaled directory or an unrelated object must remain untouched. */
static NTSTATUS
WimRequireAbsent(PCWSTR Name)
{
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Basic;
    NTSTATUS Status;

    RtlInitUnicodeString(&Path, Name);
    InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtQueryAttributesFile(&Attributes, &Basic);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    return NT_SUCCESS(Status) ? STATUS_OBJECT_NAME_COLLISION : Status;
}

/* Unlike WimCreateTracked, this helper never opens an existing directory.
 * Write the intent, publish the new object under a durable ownership marker,
 * then confirm its identity at its final name before any archive I/O. */
static NTSTATUS
WimCreateArchiveObject(HANDLE Journal, PCWSTR Path, BOOLEAN Directory, PHANDLE File)
{
    NTSTATUS Status;

    *File = NULL;
    Status = WimJournalAppend(Journal, Directory ? 2 : 1, Path, NULL);
    if (NT_SUCCESS(Status))
        Status = WimCreateOwned(Journal, Path, Directory, Directory ? 12 : 11, File);
    if (NT_SUCCESS(Status))
        Status = WimJournalAppend(Journal, Directory ? 4 : 3, Path, *File);
    if (!NT_SUCCESS(Status) && *File)
    {
        NtClose(*File);
        *File = NULL;
    }
    return Status;
}

/* The archive has an independent rollback-only journal so its cleanup never
 * depends on the success of OS-file rollback. Keep that journal open across
 * copy and extraction; on interruption startup replays it before deployment. */
static NTSTATUS
WimStageArchive(PCWSTR Source, PCWSTR Target, PSETUP_WIM_PROGRESS Callback,
                PVOID Context, PHANDLE StagedFile, PHANDLE StagedDirectory,
                PHANDLE StagingJournal)
{
    WCHAR Name[SETUP_WIM_PATH_CHARS], Stage[SETUP_WIM_PATH_CHARS];
    IO_STATUS_BLOCK Io;
    FILE_STANDARD_INFORMATION Info;
    HANDLE Input = NULL, Output = NULL, Folder = NULL;
    PVOID Buffer = NULL;
    LARGE_INTEGER Offset;
    NTSTATUS Status;

    *StagedFile = *StagedDirectory = *StagingJournal = NULL;
    Status = OpenSetupWimSource(Source, &Input);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryInformationFile(Input, &Io, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Info.EndOfFile.QuadPart < WIM_HEADER_MIN_SIZE)
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
        goto Done;
    }
    if ((ULONGLONG)Info.EndOfFile.QuadPart > (SIZE_T)-1)
    {
        Status = STATUS_FILE_TOO_LARGE;
        goto Done;
    }
    Status = CombinePaths(Stage, ARRAYSIZE(Stage), 2, Target, SETUP_WIM_STAGE_JOURNAL);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = RecoverWimStagingJournal(Stage);
    if (Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND &&
        !NT_SUCCESS(Status)) goto Done;
    Status = CombinePaths(Name, ARRAYSIZE(Name), 2, Target, SETUP_WIM_STAGING_DIR);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimRequireAbsent(Name);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimStageName(Name, Stage);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimRequireAbsent(Stage);
    if (!NT_SUCCESS(Status)) goto Done;

    /* The journal header is flushed before creating either object. */
    Status = WimOpenRecoveryJournal(Target, SETUP_WIM_STAGE_JOURNAL, StagingJournal);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimCreateArchiveObject(*StagingJournal, Name, TRUE, &Folder);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = ConcatPaths(Name, ARRAYSIZE(Name), 1, L"install.wim");
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimCreateArchiveObject(*StagingJournal, Name, FALSE, &Output);
    if (!NT_SUCCESS(Status)) goto Done;
    Buffer = WimAlloc(NULL, SETUP_WIM_IO_SIZE);
    if (!Buffer)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    for (Offset.QuadPart = 0; Offset.QuadPart < Info.EndOfFile.QuadPart; )
    {
        ULONG Count = (ULONG)min((ULONGLONG)(Info.EndOfFile.QuadPart - Offset.QuadPart),
                                 (ULONGLONG)SETUP_WIM_IO_SIZE);
        if (Callback && !Callback(0, Context))
        {
            Status = STATUS_CANCELLED;
            goto Done;
        }
        Status = NtReadFile(Input, NULL, NULL, NULL, &Io, Buffer, Count, &Offset, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information != Count)
        {
            Status = STATUS_END_OF_FILE;
            goto Done;
        }
        Status = NtWriteFile(Output, NULL, NULL, NULL, &Io, Buffer, Count, &Offset, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information != Count)
        {
            Status = STATUS_DEVICE_DATA_ERROR;
            goto Done;
        }
        Offset.QuadPart += Count;
    }
    Status = NtFlushBuffersFile(Output, &Io);
    if (!NT_SUCCESS(Status)) goto Done;
    *StagedFile = Output;
    *StagedDirectory = Folder;
    Output = Folder = NULL;

Done:
    WimFree(NULL, Buffer);
    if (Input) NtClose(Input);
    if (Output) NtClose(Output);
    if (Folder) NtClose(Folder);
    return Status;
}

static void
WimCloseImage(WIM_READER *Reader, HANDLE File,
              HANDLE Section, PVOID View, WIM_DIRECTORY_NODE *Root)
{
    if (Root) WimImageDirectoryTreeFree(Reader, Root);
    if (Reader) WimReaderClose(Reader);
    if (View) UnMapFile(Section, View);
    if (File) NtClose(File);
}

NTSTATUS
QueryWimInstallImageAtSource(
    _In_ PCWSTR SourceRootPath,
    _In_ PCWSTR CompressionType, ULONG ImageIndex)
{
    NTSTATUS Status;
    WCHAR Directory[80];
    WCHAR Preflight[SETUP_WIM_PATH_CHARS] = L"";
    WIM_READER *Reader = NULL;
    WIM_DIRECTORY_NODE *Root = NULL;
    HANDLE File = NULL, Section = NULL;
    PVOID View = NULL;

    Status = WimDestinationName(CompressionType, Directory, ARRAYSIZE(Directory));
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimOpenImage(SourceRootPath, ImageIndex, &Reader, &File, &Section, &View, &Root);
    if (!NT_SUCCESS(Status))
        DPRINT1("WIM preflight: source or image metadata failed (0x%08lx)\n", Status);
    else
    {
        Status = WimCheckSystemDirectory(Root, Directory);
        if (!NT_SUCCESS(Status))
            DPRINT1("WIM preflight: required system directory '%S' missing (0x%08lx)\n", Directory, Status);
        else
        {
            Status = WimValidateTree(Root, Preflight, ARRAYSIZE(Preflight), 0);
            if (!NT_SUCCESS(Status))
                DPRINT1("WIM preflight: directory tree validation failed (0x%08lx)\n", Status);
        }
    }
    WimCloseImage(Reader, File, Section, View, Root);
    return Status;
}

static NTSTATUS
WimExtractInstallImage(
    _In_ PCWSTR SourceRootPath,
    _In_ PCWSTR TargetPartition,
    _In_ PCWSTR CompressionType,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction,
    PSETUP_WIM_BACKUP Backup, ULONG ImageIndex, BOOLEAN StageArchive)
{
    NTSTATUS Status;
    WCHAR Directory[80];
    WCHAR Destination[SETUP_WIM_PATH_CHARS];
    WIM_READER *Reader = NULL;
    WIM_DIRECTORY_NODE *Root = NULL;
    HANDLE File = NULL, Section = NULL, DirectoryHandle = NULL, StagedDirectory = NULL;
    HANDLE StagingJournal = NULL;
    PVOID View = NULL;

    WIM_PROGRESS Progress = {0};
    WIM_TRANSACTION *Pending = NULL;
    if (Transaction) *Transaction = NULL;
    Progress.Callback = Callback;
    Progress.Context = Context;
    Progress.Backup = Backup;
    Progress.SystemDirectory = Directory;

    if (!TargetPartition || !*TargetPartition)
        return STATUS_INVALID_PARAMETER;
    Status = WimDestinationName(CompressionType, Directory, ARRAYSIZE(Directory));
    if (!NT_SUCCESS(Status)) return Status;
    Status = RtlStringCchCopyW(Destination, ARRAYSIZE(Destination),
                               TargetPartition);
    if (!NT_SUCCESS(Status)) return Status;

    Progress.RootLength = wcslen(Destination);
    if (StageArchive)
    {
        HANDLE StagedFile;
        SIZE_T i;
        Status = WimStageArchive(SourceRootPath, TargetPartition, Callback, Context,
                                 &StagedFile, &StagedDirectory, &StagingJournal);
        if (!NT_SUCCESS(Status)) goto Quit;
        Status = WimOpenSource(StagedFile, &Reader, &File, &Section, &View);
        if (NT_SUCCESS(Status))
            Status = WimLoadImage(Reader, ImageIndex, &Root);
        if (!NT_SUCCESS(Status)) goto Quit;
        /* Never allow a WIM entry to replace the private staging directory. */
        for (i = 0; i < Root->ChildCount; ++i)
        {
            if (WimNameMatches(Root->Children[i]->Name, SETUP_WIM_STAGING_DIR) ||
                WimNameMatches(Root->Children[i]->Name, L"rc95wim.dir.rc95-wim-stage") ||
                WimNameMatches(Root->Children[i]->Name, SETUP_WIM_STAGE_JOURNAL) ||
                WimNameMatches(Root->Children[i]->Name, SETUP_WIM_RECOVERY_JOURNAL))
            {
                Status = STATUS_OBJECT_NAME_COLLISION;
                goto Quit;
            }
        }
    }
    else
    {
        Status = WimOpenImage(SourceRootPath, ImageIndex, &Reader, &File, &Section, &View, &Root);
        if (!NT_SUCCESS(Status)) goto Quit;
    }
    Status = WimCheckSystemDirectory(Root, Directory);
    if (!NT_SUCCESS(Status)) goto Quit;
    Status = WimValidateTree(Root, Destination, ARRAYSIZE(Destination), 0);
    if (!NT_SUCCESS(Status)) goto Quit;
    Status = WimCountBytes(Root, 0, &Progress.Total);
    if (!NT_SUCCESS(Status)) goto Quit;
    Status = WimPollProgress(&Progress);
    if (!NT_SUCCESS(Status)) goto Quit;
    if (Transaction) {
        Pending = WimAlloc(NULL, sizeof(*Pending));
        if (!Pending) { Status = STATUS_NO_MEMORY; goto Quit; }
    }
    Status = WimOpenRecoveryJournal(TargetPartition, SETUP_WIM_RECOVERY_JOURNAL, &Progress.Journal);
    if (!NT_SUCCESS(Status)) { DPRINT1("WIM deployment: recovery journal failed (0x%08lx)\n", Status); goto Quit; }
    Status = WimCreateTracked(TargetPartition, TRUE, &DirectoryHandle, &Progress);
    if (!NT_SUCCESS(Status)) { DPRINT1("WIM deployment: destination root failed (0x%08lx)\n", Status); goto Quit; }
    NtClose(DirectoryHandle);
    DirectoryHandle = NULL;
    /* WIM images contain their own top-level Windows/WINNT folder.
     * Apply the image to the volume root, not a nested Windows\Windows. */
    Status = WimWriteNode(Reader, Root, Destination, ARRAYSIZE(Destination), 0, &Progress);
    if (NT_SUCCESS(Status) && Callback && !Callback(100, Context))
        Status = STATUS_CANCELLED;
Quit:
    if (DirectoryHandle) NtClose(DirectoryHandle);
    WimCloseImage(Reader, File, Section, View, Root);
    if (StagedDirectory) NtClose(StagedDirectory);
    /* Always roll back the private archive transaction, including when the
     * image itself succeeded. Close both object handles before replay. */
    if (StagingJournal)
    {
        NTSTATUS CleanupStatus = WimCloseRecoveryJournal(StagingJournal, FALSE, TRUE);
        if (!NT_SUCCESS(CleanupStatus))
        {
            DPRINT1("WIM staging cleanup retained for restart: 0x%08lx\n", CleanupStatus);
            if (NT_SUCCESS(Status)) Status = CleanupStatus;
        }
    }
    if (NT_SUCCESS(Status) && Transaction) {
        Pending->Undo = Progress.Undo;
        Pending->Journal = Progress.Journal;
        *Transaction = Pending;
    } else {
        NTSTATUS FinalStatus;
        WimFinishUndo(Progress.Undo, FALSE);
        FinalStatus = WimCloseRecoveryJournal(Progress.Journal, NT_SUCCESS(Status), FALSE);
        if (!NT_SUCCESS(FinalStatus))
        {
            DPRINT1("WIM deployment: recovery finalization failed (0x%08lx); deployment status 0x%08lx\n",
                    FinalStatus, Status);
            /* Preserve the primary extraction failure for diagnosis and callers. */
            if (NT_SUCCESS(Status)) Status = FinalStatus;
        }
        WimFree(NULL, Pending);
    }
    return Status;
}

NTSTATUS
ExtractWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction,
    PSETUP_WIM_BACKUP Backup, ULONG ImageIndex)
{
    return WimExtractInstallImage(Source, Target, Directory, Callback, Context,
                                  Transaction, Backup, ImageIndex, FALSE);
}

NTSTATUS
ExtractStagedWimInstallImageTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction,
    PSETUP_WIM_BACKUP Backup, ULONG ImageIndex)
{
    return WimExtractInstallImage(Source, Target, Directory, Callback, Context,
                                  Transaction, Backup, ImageIndex, TRUE);
}

NTSTATUS
QueryWimInstallAtSource(PCWSTR SourceRootPath, PCWSTR CompressionType)
{
    return QueryWimInstallImageAtSource(SourceRootPath, CompressionType, 1);
}

NTSTATUS
ExtractWimInstallTransactionalEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction, PSETUP_WIM_BACKUP Backup)
{
    return ExtractWimInstallImageTransactionalEx(Source, Target, Directory,
        Callback, Context, Transaction, Backup, 1);
}

NTSTATUS
ExtractWimInstallTransactional(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context, PVOID *Transaction)
{
    return ExtractWimInstallTransactionalEx(Source, Target, Directory, Callback,
                                            Context, Transaction, NULL);
}

NTSTATUS
QueryWimInstallFromSources(PCWSTR CompressionType)
{
    return QueryWimInstallAtSource(NULL, CompressionType);
}

NTSTATUS
ExtractWimInstallIntoDir(PCWSTR TargetPartition, PCWSTR CompressionType)
{
    return ExtractWimInstallAtSource(NULL, TargetPartition, CompressionType);
}

NTSTATUS
ExtractWimInstallAtSource(PCWSTR SourceRootPath, PCWSTR TargetPartition, PCWSTR CompressionType)
{
    return ExtractWimInstallAtSourceEx(SourceRootPath, TargetPartition, CompressionType, NULL, NULL);
}

NTSTATUS ExtractWimInstallAtSourceEx(PCWSTR Source, PCWSTR Target, PCWSTR Directory,
    PSETUP_WIM_PROGRESS Callback, PVOID Context)
{
    return ExtractWimInstallTransactional(Source, Target, Directory, Callback, Context, NULL);
}

NTSTATUS FinishWimTransaction(PVOID Transaction, BOOLEAN Rollback)
{
    WIM_TRANSACTION *Pending = Transaction;
    NTSTATUS Status;
    if (!Pending) return STATUS_SUCCESS;
    WimFinishUndo(Pending->Undo, FALSE);
    Status = WimCloseRecoveryJournal(Pending->Journal, !Rollback, FALSE);
    WimFree(NULL, Pending);
    return Status;
}

/* Read a complete checksummed frame at an explicit offset. */
static NTSTATUS
WimReadFrame(HANDLE Journal, LONGLONG Position, WIM_JOURNAL_FRAME *Frame)
{
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    Offset.QuadPart = Position;
    Status = NtReadFile(Journal, NULL, NULL, NULL, &Io, Frame, sizeof(*Frame), &Offset, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (Io.Information != sizeof(*Frame) || Frame->Magic != 0x314D4957 ||
        Frame->Version != 4 || Frame->Kind > 13 ||
        !Frame->Path[0] || Frame->Path[ARRAYSIZE(Frame->Path)-1] ||
        Frame->Checksum != WimJournalChecksum(Frame))
        return STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}

/* A staging journal may contain only an interrupted prefix of the two
 * exclusive creations and rollback state. No replacement/backup operation
 * or commit marker is legal here, even if its checksum is valid. */
static NTSTATUS
WimValidateStageJournal(HANDLE Journal)
{
    WIM_STAGE_POLICY Policy = {0, 0};
    WIM_STAGE_RECORD_PATH Path;
    WIM_JOURNAL_FRAME Frame;
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK Io;
    WCHAR Directory[SETUP_WIM_PATH_CHARS], Archive[SETUP_WIM_PATH_CHARS];
    LONGLONG Offset;
    NTSTATUS Status;

    Status = NtQueryInformationFile(Journal, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimReadFrame(Journal, 0, &Frame);
    if (!NT_SUCCESS(Status)) return Status;
    if (Frame.Kind != 0) return STATUS_DATA_ERROR;
    Status = CombinePaths(Directory, ARRAYSIZE(Directory), 2, Frame.Path, SETUP_WIM_STAGING_DIR);
    if (!NT_SUCCESS(Status)) return Status;
    Status = CombinePaths(Archive, ARRAYSIZE(Archive), 2, Directory, L"install.wim");
    if (!NT_SUCCESS(Status)) return Status;

    for (Offset = sizeof(Frame); Offset < Standard.EndOfFile.QuadPart; Offset += sizeof(Frame))
    {
        Status = WimReadFrame(Journal, Offset, &Frame);
        if (!NT_SUCCESS(Status)) return Status;
        if (!_wcsicmp(Frame.Path, Directory))
            Path = WimStageDirectoryPath;
        else if (!_wcsicmp(Frame.Path, Archive))
            Path = WimStageArchivePath;
        else if (!_wcsicmp(Frame.Path, L"rollback"))
            Path = WimStageRollbackPath;
        else
            Path = WimStageOtherPath;
        if (!WimStageAcceptRecord(&Policy, Frame.Kind, Path))
            return STATUS_DATA_ERROR;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
WimDeleteRecorded(const WIM_JOURNAL_FRAME *Frame)
{
    HANDLE File;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_DISPOSITION_INFORMATION Delete;
    NTSTATUS Status, CloseStatus;
    RtlInitUnicodeString(&Name, Frame->Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, 0,
                        FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                        ((Frame->Kind == 4 || Frame->Kind == 12) ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE));
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimValidateLiveObject(File, Frame);
    if (NT_SUCCESS(Status))
    {
        Delete.DeleteFile = TRUE;
        Status = NtSetInformationFile(File, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
    }
    CloseStatus = NtClose(File);
    return NT_SUCCESS(Status) ? CloseStatus : Status;
}

/* A durable terminal marker precedes backup deletion. Rollback restores
 * every replacement before removing newly created objects in reverse order.
 * Replaying a terminal journal is cleanup-only and tolerates absent backups. */
/* An intent without a durable object identity cannot authorize deletion.
 * Missing objects are reconciled; live ambiguous objects retain the journal. */
static NTSTATUS
WimCleanupOwned(const WIM_JOURNAL_FRAME *Marker)
{
    WIM_JOURNAL_FRAME Stage = *Marker;
    NTSTATUS Status;
    Status = WimStageName(Marker->Path, Stage.Path);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimDeleteRecorded(Marker);
    if (!NT_SUCCESS(Status)) return Status;
    return WimDeleteRecorded(&Stage);
}

static NTSTATUS
WimReconcileIntent(HANDLE Journal, const WIM_JOURNAL_FRAME *Intent)
{
    WCHAR BackupPath[SETUP_WIM_PATH_CHARS], Stage[SETUP_WIM_PATH_CHARS];
    PCWSTR Path = Intent->Path;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Io;
    HANDLE File;
    NTSTATUS Status;
    BOOLEAN Staged = FALSE;
    BOOT_DEVICE_IDENTITY Identity;
    ULONG Serial;
    if (Intent->Kind == 9)
    {
        Status = WimOpenExisting(Path, FILE_READ_DATA, &File);
        if (!NT_SUCCESS(Status)) return Status;
        Status = WimValidateLiveObject(File, Intent);
        NtClose(File);
        if (!NT_SUCCESS(Status)) return Status;
        Status = WimBackupName(Path, BackupPath);
        if (!NT_SUCCESS(Status)) return Status;
        Path = BackupPath;
    }
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ,
                        FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
    {
        Status = WimStageName(Path, Stage);
        if (!NT_SUCCESS(Status)) return Status;
        RtlInitUnicodeString(&Name, Stage);
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenFile(&File, FILE_READ_ATTRIBUTES | FILE_READ_EA | DELETE | SYNCHRONIZE,
                            &Attributes, &Io, FILE_SHARE_READ,
                            FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
            return STATUS_SUCCESS;
        Path = Stage;
        Staged = TRUE;
    }
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (NT_SUCCESS(Status) && Staged &&
        !(Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !!(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == (Intent->Kind == 2))
    {
        WIM_STAGE_EA Expected, Actual;
        FILE_STANDARD_INFORMATION Standard;
        /* The creator writes data only after the ownership marker. Do not
         * delete an unconfirmed file that acquired unexpected contents. */
        Status = NtQueryInformationFile(File, &Io, &Standard, sizeof(Standard), FileStandardInformation);
        if (NT_SUCCESS(Status) && Intent->Kind != 2 &&
            (Standard.EndOfFile.QuadPart != 0 || Standard.NumberOfLinks != 1))
            Status = STATUS_OBJECT_NAME_COLLISION;
        if (NT_SUCCESS(Status)) Status = WimQueryVolumeSerial(File, &Serial);
        if (NT_SUCCESS(Status) && Serial != Intent->VolumeSerial)
            Status = STATUS_WRONG_VOLUME;
        if (NT_SUCCESS(Status)) Status = QueryBootDeviceIdentity(File, &Identity);
        if (NT_SUCCESS(Status) &&
            RtlCompareMemory(&Identity, &Intent->DeviceIdentity, sizeof(Identity)) != sizeof(Identity))
            Status = STATUS_WRONG_VOLUME;
        if (NT_SUCCESS(Status)) Status = WimBuildStageEa(Journal, Intent, &Expected);
        if (NT_SUCCESS(Status))
        {
            RtlZeroMemory(&Actual, sizeof(Actual));
            Status = NtQueryEaFile(File, &Io, &Actual, sizeof(Actual), TRUE, NULL, 0, NULL, TRUE);
            if (NT_SUCCESS(Status) && Io.Information >= FIELD_OFFSET(WIM_STAGE_EA, Value) + sizeof(Actual.Value) &&
                Actual.EaNameLength == Expected.EaNameLength &&
                Actual.EaValueLength == Expected.EaValueLength &&
                RtlCompareMemory(Actual.Name, Expected.Name, sizeof(Expected.Name)) == sizeof(Expected.Name) &&
                RtlCompareMemory(Actual.Value, Expected.Value, sizeof(Expected.Value)) == sizeof(Expected.Value))
            {
                FILE_DISPOSITION_INFORMATION Delete;
                Delete.DeleteFile = TRUE;
                Status = NtSetInformationFile(File, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
                NtClose(File);
                return Status;
            }
        }
        Status = STATUS_OBJECT_NAME_COLLISION;
    }
    NtClose(File);
    if (!NT_SUCCESS(Status)) return Status;
    DPRINT1("WIM recovery: unresolved creation or backup intent: %S\\n", Path);
    return STATUS_OBJECT_NAME_COLLISION;
}

/* Never remove the recovery journal while either directory name still
 * exists. The known archive and its unpublished name are inside that
 * directory; nonrecursive deletion deliberately refuses unexpected data. */
static NTSTATUS
WimVerifyStageCleanup(PCWSTR Target)
{
    WCHAR Directory[SETUP_WIM_PATH_CHARS], Stage[SETUP_WIM_PATH_CHARS];
    NTSTATUS Status;

    Status = CombinePaths(Directory, ARRAYSIZE(Directory), 2, Target, SETUP_WIM_STAGING_DIR);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimRequireAbsent(Directory);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimStageName(Directory, Stage);
    if (!NT_SUCCESS(Status)) return Status;
    return WimRequireAbsent(Stage);
}

/* Open an owned, non-reparse directory and hold a read-only handle that
 * denies write/delete sharing while its archive is being removed. */
static NTSTATUS
WimPinStageDirectory(PCWSTR Path, const WIM_JOURNAL_FRAME *Record, PHANDLE Directory)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    *Directory = NULL;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(Directory, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ,
                        FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        *Directory = NULL;
        return Status;
    }
    Status = WimValidateLiveObject(*Directory, Record);
    if (!NT_SUCCESS(Status))
    {
        NtClose(*Directory);
        *Directory = NULL;
    }
    return Status;
}

static BOOLEAN
WimStagePathMissing(NTSTATUS Status)
{
    return Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND;
}

/* Flush the mounted volume before declaring staging rollback complete. A
 * journal flush alone does not make the directory-entry unlinks durable. */
static NTSTATUS
WimFlushStageVolume(PCWSTR VolumePath, const WIM_JOURNAL_FRAME *Root)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    HANDLE Volume;
    BOOT_DEVICE_IDENTITY Identity;
    ULONG Serial;
    NTSTATUS Status, CloseStatus;

    RtlInitUnicodeString(&Name, VolumePath);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Volume, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status)) return Status;
    Status = QueryBootDeviceIdentity(Volume, &Identity);
    if (NT_SUCCESS(Status) &&
        RtlCompareMemory(&Identity, &Root->DeviceIdentity, sizeof(Identity)) != sizeof(Identity))
        Status = STATUS_WRONG_VOLUME;
    if (NT_SUCCESS(Status)) Status = WimQueryVolumeSerial(Volume, &Serial);
    if (NT_SUCCESS(Status) && Serial != Root->VolumeSerial)
        Status = STATUS_WRONG_VOLUME;
    if (NT_SUCCESS(Status)) Status = NtFlushBuffersFile(Volume, &Io);
    CloseStatus = NtClose(Volume);
    return NT_SUCCESS(Status) ? CloseStatus : Status;
}

/* Legacy GUI Setup did not journal its staging folder. Only an explicit
 * operator decision can authorize deletion of such a folder. Check exactly
 * the two expected names, refuse unknown data, and keep handles open through
 * deletion. This API is never used for unattended cleanup. */
NTSTATUS NTAPI
CheckLegacySetupWimStage(PCWSTR Target, BOOLEAN Remove, PBOOLEAN Present)
{
    WCHAR DirectoryPath[SETUP_WIM_PATH_CHARS], JournalPath[SETUP_WIM_PATH_CHARS], Volume[MAX_PATH];
    UNICODE_STRING Name, EntryName;
    static const UNICODE_STRING ArchiveName = RTL_CONSTANT_STRING(L"install.wim");
    static const UCHAR WimSignature[] = {'M', 'S', 'W', 'I', 'M', 0, 0, 0};
    static const PCWSTR Journals[] = {SETUP_WIM_STAGE_JOURNAL, SETUP_WIM_RECOVERY_JOURNAL};
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_BASIC_INFORMATION Basic;
    FILE_STANDARD_INFORMATION Standard;
    FILE_DISPOSITION_INFORMATION Delete;
    union { FILE_DIRECTORY_INFORMATION Entry; UCHAR Bytes[4096]; } DirectoryInfo;
    HANDLE Directory = NULL, Archive = NULL, RootHandle = NULL;
    WIM_JOURNAL_FRAME Root = {0};
    BOOT_DEVICE_IDENTITY Identity;
    ULONG Serial, i;
    BOOLEAN Restart = TRUE, FoundArchive = FALSE;
    NTSTATUS Status, CloseStatus;

    if (!Target || !*Target || !Present) return STATUS_INVALID_PARAMETER;
    *Present = FALSE;
    Status = CombinePaths(DirectoryPath, ARRAYSIZE(DirectoryPath), 2, Target, SETUP_WIM_STAGING_DIR);
    if (!NT_SUCCESS(Status)) return Status;
    RtlInitUnicodeString(&Name, DirectoryPath);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Directory, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ, FILE_DIRECTORY_FILE |
                        FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (WimStagePathMissing(Status)) return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status)) return Status;

    /* A live or abandoned journal must use normal identity-aware replay;
     * do not offer the legacy path as a way to bypass that protection. */
    for (i = 0; i < ARRAYSIZE(Journals); ++i)
    {
        Status = CombinePaths(JournalPath, ARRAYSIZE(JournalPath), 2, Target, Journals[i]);
        if (NT_SUCCESS(Status)) Status = WimRequireAbsent(JournalPath);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = NtQueryInformationFile(Directory, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }

    /* The selected target and the candidate directory must reside on the
     * same uniquely identified physical partition and filesystem. */
    RtlInitUnicodeString(&Name, Target);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&RootHandle, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = QueryBootDeviceIdentity(RootHandle, &Root.DeviceIdentity);
    if (NT_SUCCESS(Status)) Status = WimQueryVolumeSerial(RootHandle, &Root.VolumeSerial);
    if (NT_SUCCESS(Status)) Status = ResolveBootDevice(&Root.DeviceIdentity, Volume, ARRAYSIZE(Volume));
    if (NT_SUCCESS(Status)) Status = QueryBootDeviceIdentity(Directory, &Identity);
    if (NT_SUCCESS(Status)) Status = WimQueryVolumeSerial(Directory, &Serial);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Serial != Root.VolumeSerial ||
        RtlCompareMemory(&Identity, &Root.DeviceIdentity, sizeof(Identity)) != sizeof(Identity))
    {
        Status = STATUS_WRONG_VOLUME;
        goto Done;
    }

    for (;;)
    {
        SIZE_T Chars;
        PFILE_DIRECTORY_INFORMATION Entry = &DirectoryInfo.Entry;
        Status = NtQueryDirectoryFile(Directory, NULL, NULL, NULL, &Io,
                                      DirectoryInfo.Bytes, sizeof(DirectoryInfo.Bytes),
                                      FileDirectoryInformation, TRUE, NULL, Restart);
        Restart = FALSE;
        if (Status == STATUS_NO_MORE_FILES || Status == STATUS_NO_SUCH_FILE)
        {
            Status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(Status)) goto Done;
        if (Io.Information < FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName) ||
            Entry->FileNameLength % sizeof(WCHAR) ||
            Entry->FileNameLength > Io.Information - FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName))
        {
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
        Chars = Entry->FileNameLength / sizeof(WCHAR);
        if ((Chars == 1 && Entry->FileName[0] == L'.') ||
            (Chars == 2 && Entry->FileName[0] == L'.' && Entry->FileName[1] == L'.'))
            continue;
        EntryName.Buffer = Entry->FileName;
        EntryName.Length = EntryName.MaximumLength = (USHORT)Entry->FileNameLength;
        if (FoundArchive || !RtlEqualUnicodeString(&EntryName, &ArchiveName, TRUE) ||
            (Entry->FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        {
            Status = STATUS_OBJECT_NAME_COLLISION;
            goto Done;
        }
        FoundArchive = TRUE;
    }

    if (FoundArchive)
    {
        InitializeObjectAttributes(&Attributes, (PUNICODE_STRING)&ArchiveName, OBJ_CASE_INSENSITIVE, Directory, NULL);
        Status = NtOpenFile(&Archive, FILE_READ_DATA | FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE,
                            &Attributes, &Io, 0, FILE_NON_DIRECTORY_FILE |
                            FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
        if (!NT_SUCCESS(Status)) goto Done;
        Status = NtQueryInformationFile(Archive, &Io, &Basic, sizeof(Basic), FileBasicInformation);
        if (NT_SUCCESS(Status))
            Status = NtQueryInformationFile(Archive, &Io, &Standard, sizeof(Standard), FileStandardInformation);
        if (!NT_SUCCESS(Status)) goto Done;
        if ((Basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            Standard.NumberOfLinks != 1)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Done;
        }
        /* An interrupted first write may be short or empty, but arbitrary
         * data bearing the expected filename is not a legacy WIM archive. */
        if (Standard.EndOfFile.QuadPart < 0)
        {
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
        if (Standard.EndOfFile.QuadPart)
        {
            UCHAR Signature[sizeof(WimSignature)];
            LARGE_INTEGER Offset;
            ULONG Bytes = (ULONG)min((ULONGLONG)Standard.EndOfFile.QuadPart, (ULONGLONG)sizeof(Signature));
            Offset.QuadPart = 0;
            Status = NtReadFile(Archive, NULL, NULL, NULL, &Io, Signature, Bytes, &Offset, NULL);
            if (!NT_SUCCESS(Status)) goto Done;
            if (Io.Information != Bytes || RtlCompareMemory(Signature, WimSignature, Bytes) != Bytes)
            {
                Status = STATUS_INVALID_IMAGE_FORMAT;
                goto Done;
            }
        }
        Status = QueryBootDeviceIdentity(Archive, &Identity);
        if (NT_SUCCESS(Status)) Status = WimQueryVolumeSerial(Archive, &Serial);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Serial != Root.VolumeSerial ||
            RtlCompareMemory(&Identity, &Root.DeviceIdentity, sizeof(Identity)) != sizeof(Identity))
        {
            Status = STATUS_WRONG_VOLUME;
            goto Done;
        }
    }

    *Present = TRUE;
    if (!Remove) goto Done;

    /* The caller has obtained explicit consent. No recursive deletion;
     * a directory that acquired an extra entry will fail to be removed. */
    Delete.DeleteFile = TRUE;
    if (Archive)
    {
        Status = NtSetInformationFile(Archive, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
        CloseStatus = NtClose(Archive);
        Archive = NULL;
        if (NT_SUCCESS(Status)) Status = CloseStatus;
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = NtSetInformationFile(Directory, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
    CloseStatus = NtClose(Directory);
    Directory = NULL;
    if (NT_SUCCESS(Status)) Status = CloseStatus;
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimRequireAbsent(DirectoryPath);
    if (NT_SUCCESS(Status)) Status = WimFlushStageVolume(Volume, &Root);
    if (NT_SUCCESS(Status)) *Present = FALSE;
Done:
    if (Archive) NtClose(Archive);
    if (Directory) NtClose(Directory);
    if (RootHandle) NtClose(RootHandle);
    return Status;
}

/* A staging transaction is a strict sequence of at most six ownership
 * records. Only this known two-object namespace can be rebased. The stored
 * frame checksum is retained for validating an atomic creation EA, even
 * when the original disk/partition number has changed. */
typedef struct _WIM_STAGE_REPLAY
{
    WIM_JOURNAL_FRAME Root;
    WIM_JOURNAL_FRAME Records[6];
    WCHAR Volume[MAX_PATH];
    WCHAR Directory[SETUP_WIM_PATH_CHARS];
    WCHAR UnpublishedDirectory[SETUP_WIM_PATH_CHARS];
    WCHAR Archive[SETUP_WIM_PATH_CHARS];
} WIM_STAGE_REPLAY;

static NTSTATUS
WimReplayStagingJournal(HANDLE Journal)
{
    WIM_STAGE_REPLAY *Replay;
    WIM_JOURNAL_FRAME Frame;
    FILE_STANDARD_INFORMATION Standard;
    FILE_DISPOSITION_INFORMATION Delete;
    IO_STATUS_BLOCK Io;
    HANDLE Parent = NULL;
    PCWSTR ParentPath;
    ULONG Count = 0, State = 0, i;
    LONGLONG Offset;
    NTSTATUS Status;

    Replay = WimAlloc(NULL, sizeof(*Replay));
    if (!Replay) return STATUS_NO_MEMORY;

    Status = WimReadFrame(Journal, 0, &Replay->Root);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = ResolveBootDevice(&Replay->Root.DeviceIdentity, Replay->Volume, ARRAYSIZE(Replay->Volume));
    if (!NT_SUCCESS(Status)) goto Done;
    Status = CombinePaths(Replay->Directory, ARRAYSIZE(Replay->Directory), 2,
                          Replay->Volume, SETUP_WIM_STAGING_DIR);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = WimStageName(Replay->Directory, Replay->UnpublishedDirectory);
    if (!NT_SUCCESS(Status)) goto Done;

    /* WimValidateStageJournal already checked every original pathname and
     * record transition. Do not use the original paths for any live I/O. */
    Status = NtQueryInformationFile(Journal, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    for (Offset = sizeof(Frame); Offset < Standard.EndOfFile.QuadPart; Offset += sizeof(Frame))
    {
        Status = WimReadFrame(Journal, Offset, &Frame);
        if (!NT_SUCCESS(Status)) goto Done;
        if (Frame.Kind == 7 || Frame.Kind == 8)
            State = Frame.Kind;
        else
        {
            if (Count >= ARRAYSIZE(Replay->Records))
            {
                Status = STATUS_DATA_ERROR;
                goto Done;
            }
            Replay->Records[Count++] = Frame;
        }
    }

    /* Publish rollback intent before deleting anything, including an
     * incomplete creation. Retry terminal records as well. */
    if (!State)
    {
        Status = WimJournalAppend(Journal, 7, L"rollback", NULL);
        if (!NT_SUCCESS(Status)) goto Done;
        State = 7;
    }

    /* A file intent is possible only after final directory confirmation.
     * Recover a directory rename that was not durable by checking the
     * independently recorded pre-publication identity at its old name. */
    if (Count > 3)
    {
        ParentPath = Replay->Directory;
        Status = WimPinStageDirectory(ParentPath, &Replay->Records[2], &Parent);
        if (WimStagePathMissing(Status))
        {
            ParentPath = Replay->UnpublishedDirectory;
            Status = WimPinStageDirectory(ParentPath, &Replay->Records[1], &Parent);
        }
        if (!WimStagePathMissing(Status) && !NT_SUCCESS(Status)) goto Done;
        if (Parent)
        {
            Status = CombinePaths(Replay->Archive, ARRAYSIZE(Replay->Archive), 2, ParentPath, L"install.wim");
            if (!NT_SUCCESS(Status)) goto Done;
            for (i = 3; i < Count; ++i)
            {
                Status = RtlStringCchCopyW(Replay->Records[i].Path, ARRAYSIZE(Replay->Records[i].Path),
                                           Replay->Archive);
                if (!NT_SUCCESS(Status)) goto Done;
            }
            if (Count == 6)
            {
                Status = WimDeleteRecorded(&Replay->Records[5]);
                if (!NT_SUCCESS(Status)) goto Done;
            }
            if (Count >= 5)
                Status = WimCleanupOwned(&Replay->Records[4]);
            else
                Status = WimReconcileIntent(Journal, &Replay->Records[3]);
            if (!NT_SUCCESS(Status)) goto Done;
            Status = NtClose(Parent);
            Parent = NULL;
            if (!NT_SUCCESS(Status)) goto Done;
        }
    }

    /* Rebase directory records only to the fixed directory on the resolved
     * volume. Confirmed names and the old unpublished name are checked
     * independently by the existing identity-aware deletion helpers. */
    for (i = 0; i < min(Count, 3UL); ++i)
    {
        Status = RtlStringCchCopyW(Replay->Records[i].Path, ARRAYSIZE(Replay->Records[i].Path),
                                   Replay->Directory);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (Count >= 3)
    {
        Status = WimDeleteRecorded(&Replay->Records[2]);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (Count >= 2)
        Status = WimCleanupOwned(&Replay->Records[1]);
    else if (Count == 1)
        Status = WimReconcileIntent(Journal, &Replay->Records[0]);
    if (!NT_SUCCESS(Status)) goto Done;

    Status = WimVerifyStageCleanup(Replay->Volume);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Count)
    {
        Status = WimFlushStageVolume(Replay->Volume, &Replay->Root);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (State == 7)
    {
        Status = WimJournalAppend(Journal, 8, L"rollback", NULL);
        if (!NT_SUCCESS(Status)) goto Done;
    }

    Delete.DeleteFile = TRUE;
    Status = NtSetInformationFile(Journal, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
Done:
    if (Parent) NtClose(Parent);
    WimFree(NULL, Replay);
    return Status;
}

static NTSTATUS
WimReplayJournal(HANDLE Journal, BOOLEAN Commit)
{
    WIM_JOURNAL_FRAME Frame, Previous, Root;
    FILE_STANDARD_INFORMATION Standard;
    FILE_POSITION_INFORMATION Position;
    FILE_DISPOSITION_INFORMATION Delete;
    IO_STATUS_BLOCK Io;
    HANDLE Original, Backup;
    LONGLONG Offset, End;
    ULONG State = 0, Serial;
    BOOT_DEVICE_IDENTITY Identity;
    NTSTATUS Status;
    WCHAR Expected[SETUP_WIM_PATH_CHARS];
    SIZE_T RootLength;

    Status = NtQueryInformationFile(Journal, &Io, &Standard, sizeof(Standard), FileStandardInformation);
    if (!NT_SUCCESS(Status)) return Status;
    End = Standard.EndOfFile.QuadPart;
    if (End < sizeof(Frame) || End % sizeof(Frame)) return STATUS_DATA_ERROR;
    Status = WimReadFrame(Journal, 0, &Root);
    if (!NT_SUCCESS(Status)) return Status;
    if (Root.Kind != 0) return STATUS_DATA_ERROR;
    Status = QueryBootDeviceIdentity(Journal, &Identity);
    if (!NT_SUCCESS(Status)) return Status;
    Status = WimQueryVolumeSerial(Journal, &Serial);
    if (!NT_SUCCESS(Status)) return Status;
    if (!IsValidBootIdentity(&Identity) || Identity.WholeDisk) return STATUS_WRONG_VOLUME;
    RootLength = wcslen(Root.Path);
    while (RootLength && Root.Path[RootLength-1] == L'\\') --RootLength;
    Previous = Root;
    for (Offset = 0; Offset < End; Offset += sizeof(Frame))
    {
        Status = WimReadFrame(Journal, Offset, &Frame);
        if (!NT_SUCCESS(Status)) return Status;
        if (Frame.VolumeSerial != Serial ||
            RtlCompareMemory(&Identity, &Frame.DeviceIdentity, sizeof(Identity)) != sizeof(Identity))
            return STATUS_WRONG_VOLUME;
        if (Frame.Kind >= 5 && Frame.Kind <= 8)
        {
            if (!((!State && (Frame.Kind == 5 || Frame.Kind == 7)) ||
                  (State == 5 && Frame.Kind == 6) || (State == 7 && Frame.Kind == 8)))
                return STATUS_DATA_ERROR;
            State = Frame.Kind;
        }
        else
        {
            if (State || (Offset && !Frame.Kind) ||
                _wcsnicmp(Frame.Path, Root.Path, RootLength) ||
                (Frame.Path[RootLength] && Frame.Path[RootLength] != L'\\') ||
                wcsstr(Frame.Path + RootLength, L"\\..\\"))
                return STATUS_DATA_ERROR;
            if (Frame.Kind == 11 || Frame.Kind == 12)
            {
                if (Previous.Kind != Frame.Kind - 10 ||
                    _wcsicmp(Previous.Path, Frame.Path)) return STATUS_DATA_ERROR;
            }
            if (Frame.Kind == 13 &&
                (Previous.Kind != 9 ||
                 !NT_SUCCESS(WimBackupName(Previous.Path, Expected)) ||
                 _wcsicmp(Expected, Frame.Path))) return STATUS_DATA_ERROR;
            if (Frame.Kind == 10 &&
                (((Previous.Kind != 9 && Previous.Kind != 13) ||
                 (Previous.Kind == 9 && (!NT_SUCCESS(WimBackupName(Previous.Path, Expected)) ||
                 _wcsicmp(Expected, Frame.Path))) ||
                 (Previous.Kind == 13 && _wcsicmp(Previous.Path, Frame.Path))))) return STATUS_DATA_ERROR;
            if ((Frame.Kind == 3 || Frame.Kind == 4) &&
                ((Previous.Kind != Frame.Kind - 2 && Previous.Kind != Frame.Kind + 8) || _wcsicmp(Previous.Path, Frame.Path)))
                return STATUS_DATA_ERROR;
        }
        if (Previous.Kind == 1 || Previous.Kind == 2 || Previous.Kind == 9)
        {
            if (!((Previous.Kind == 1 && (Frame.Kind == 3 || Frame.Kind == 11)) ||
                  (Previous.Kind == 2 && (Frame.Kind == 4 || Frame.Kind == 12)) ||
                  (Previous.Kind == 9 && (Frame.Kind == 10 || Frame.Kind == 13))))
            {
                Status = WimReconcileIntent(Journal, &Previous);
                if (!NT_SUCCESS(Status)) return Status;
            }
        }
        if (Previous.Kind >= 11 && Previous.Kind <= 13 &&
            Frame.Kind != (Previous.Kind == 13 ? 10 : Previous.Kind - 8) &&
            (Commit || State == 5 || State == 6))
            return STATUS_DATA_ERROR;
        Previous = Frame;
    }
    if (Previous.Kind >= 11 && Previous.Kind <= 13 && Commit)
        return STATUS_DATA_ERROR;
    if (Previous.Kind == 1 || Previous.Kind == 2 || Previous.Kind == 9)
    {
        Status = WimReconcileIntent(Journal, &Previous);
        if (!NT_SUCCESS(Status)) return Status;
    }
    Position.CurrentByteOffset.QuadPart = End;
    Status = NtSetInformationFile(Journal, &Io, &Position, sizeof(Position), FilePositionInformation);
    if (!NT_SUCCESS(Status)) return Status;
    if (!State)
    {
        State = Commit ? 5 : 7;
        Status = WimJournalAppend(Journal, State, Commit ? L"commit" : L"rollback", NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (State == 7)
    {
        for (Offset = End - sizeof(Frame); Offset > 0; Offset -= sizeof(Frame))
        {
            Status = WimReadFrame(Journal, Offset, &Frame);
            if (!NT_SUCCESS(Status)) return Status;
            if (Frame.Kind == 10)
            {
                Status = WimReadFrame(Journal, Offset - sizeof(Frame), &Previous);
                if (!NT_SUCCESS(Status)) return Status;
                if (Previous.Kind == 13)
                {
                    Status = WimReadFrame(Journal, Offset - 2 * sizeof(Frame), &Previous);
                    if (!NT_SUCCESS(Status)) return Status;
                }
                Status = WimOpenExisting(Frame.Path, FILE_READ_DATA, &Backup);
                if (!NT_SUCCESS(Status)) return Status;
                Status = WimValidateLiveObject(Backup, &Frame);
                if (NT_SUCCESS(Status))
                {
                    Status = WimOpenExisting(Previous.Path, FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | WRITE_DAC | WRITE_OWNER | FILE_WRITE_EA | ACCESS_SYSTEM_SECURITY, &Original);
                    if (NT_SUCCESS(Status))
                    {
                        Status = WimValidateLiveObject(Original, &Previous);
                        if (NT_SUCCESS(Status)) Status = WimValidateOverwriteMetadata(Original);
                        if (NT_SUCCESS(Status)) Status = WimRestoreMetadataBackup(Backup, Original, &Previous);
                        if (NT_SUCCESS(Status)) Status = WimRestoreBasic(Original, &Previous);
                        NtClose(Original);
                    }
                }
                NtClose(Backup);
                if (!NT_SUCCESS(Status)) return Status;
            }
            else if (Frame.Kind == 11 || Frame.Kind == 12)
            {
                Status = WimCleanupOwned(&Frame);
                if (!NT_SUCCESS(Status)) return Status;
            }
            else if (Frame.Kind == 3 || Frame.Kind == 4)
            {
                Status = WimDeleteRecorded(&Frame);
                if (!NT_SUCCESS(Status)) return Status;
            }
        }
    }
    if (State == 5 || State == 7)
    {
        /* Explicit reads change the synchronous handle position. */
        Status = NtQueryInformationFile(Journal, &Io, &Standard, sizeof(Standard), FileStandardInformation);
        if (!NT_SUCCESS(Status)) return Status;
        Position.CurrentByteOffset = Standard.EndOfFile;
        Status = NtSetInformationFile(Journal, &Io, &Position, sizeof(Position), FilePositionInformation);
        if (!NT_SUCCESS(Status)) return Status;
        Status = WimJournalAppend(Journal, State + 1, State == 5 ? L"commit" : L"rollback", NULL);
        if (!NT_SUCCESS(Status)) return Status;
    }
    for (Offset = End - sizeof(Frame); Offset > 0; Offset -= sizeof(Frame))
    {
        Status = WimReadFrame(Journal, Offset, &Frame);
        if (!NT_SUCCESS(Status)) return Status;
        if (Frame.Kind == 13)
        {
            Status = WimCleanupOwned(&Frame);
            if (!NT_SUCCESS(Status)) return Status;
        }
        if (Frame.Kind == 10)
        {
            Status = WimDeleteRecorded(&Frame);
            if (!NT_SUCCESS(Status)) return Status;
        }
    }
    Delete.DeleteFile = TRUE;
    return NtSetInformationFile(Journal, &Io, &Delete, sizeof(Delete), FileDispositionInformation);
}

static NTSTATUS
WimRecoverJournal(PCWSTR Path, BOOLEAN Staging)
{
    HANDLE Journal;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Journal, GENERIC_READ | GENERIC_WRITE | DELETE | SYNCHRONIZE,
                        &Attributes, &Io, 0,
                        FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH);
    if (!NT_SUCCESS(Status)) return Status;
    return WimCloseRecoveryJournal(Journal, FALSE, Staging);
}

NTSTATUS
RecoverWimReplacementJournal(PCWSTR Path)
{
    return WimRecoverJournal(Path, FALSE);
}

NTSTATUS
RecoverWimStagingJournal(PCWSTR Path)
{
    return WimRecoverJournal(Path, TRUE);
}

/* Discovery is deliberately non-destructive. Names are not ownership proof.
 * Enumerate one entry at a time, never descend into reparse directories. */
static NTSTATUS
WimScanOrphans(PCWSTR Path, ULONG Depth, PULONG Count)
{
    HANDLE Directory;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_BASIC_INFORMATION Basic;
    PFILE_DIRECTORY_INFORMATION Entry;
    PWSTR Child;
    NTSTATUS Status;
    BOOLEAN Restart = TRUE;
    const ULONG Capacity = 4096;
    if (Depth > 256) return STATUS_NAME_TOO_LONG;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Directory, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(Directory, &Io, &Basic, sizeof(Basic), FileBasicInformation);
    if (!NT_SUCCESS(Status) || (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        NtClose(Directory);
        return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
    }
    Entry = WimAlloc(NULL, Capacity);
    Child = WimAlloc(NULL, SETUP_WIM_PATH_CHARS * sizeof(WCHAR));
    if (!Entry || !Child) { Status = STATUS_NO_MEMORY; goto Done; }
    for (;;)
    {
        SIZE_T Chars;
        PCWSTR Suffix;
        Status = NtQueryDirectoryFile(Directory, NULL, NULL, NULL, &Io, Entry, Capacity,
                                      FileDirectoryInformation, TRUE, NULL, Restart);
        Restart = FALSE;
        if (Status == STATUS_NO_MORE_FILES) { Status = STATUS_SUCCESS; break; }
        if (!NT_SUCCESS(Status)) break;
        if (Io.Information < FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName) ||
            Entry->FileNameLength % sizeof(WCHAR) ||
            Entry->FileNameLength > Io.Information - FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName))
        { Status = STATUS_DATA_ERROR; break; }
        Chars = Entry->FileNameLength / sizeof(WCHAR);
        if ((Chars == 1 && Entry->FileName[0] == L'.') ||
            (Chars == 2 && Entry->FileName[0] == L'.' && Entry->FileName[1] == L'.')) continue;
        Status = RtlStringCchPrintfW(Child, SETUP_WIM_PATH_CHARS, L"%ws%ws%.*ws",
                                    Path, Path[wcslen(Path)-1] == L'\\' ? L"" : L"\\",
                                    (int)Chars, Entry->FileName);
        if (!NT_SUCCESS(Status)) break;
        Suffix = wcsrchr(Child, L'.');
        if (Suffix && (!_wcsicmp(Suffix, L".rc95-wim-stage") ||
                       !_wcsicmp(Suffix, L".rc95-wim-backup")))
        {
            if (*Count == MAXULONG) { Status = STATUS_INTEGER_OVERFLOW; break; }
            ++*Count;
            DPRINT1("WIM orphan candidate: %S\\n", Child);
        }
        if ((Entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(Entry->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            Status = WimScanOrphans(Child, Depth + 1, Count);
            if (!NT_SUCCESS(Status)) break;
        }
    }
Done:
    WimFree(NULL, Child);
    WimFree(NULL, Entry);
    NtClose(Directory);
    return Status;
}

NTSTATUS
DiscoverWimOrphans(PCWSTR Volume, PULONG Count)
{
    WCHAR Root[SETUP_WIM_PATH_CHARS];
    NTSTATUS Status;
    if (!Volume || !*Volume || !Count) return STATUS_INVALID_PARAMETER;
    *Count = 0;
    Status = RtlStringCchPrintfW(Root, ARRAYSIZE(Root), L"%ws%ws", Volume,
                                Volume[wcslen(Volume)-1] == L'\\' ? L"" : L"\\");
    if (!NT_SUCCESS(Status)) return Status;
    return WimScanOrphans(Root, 0, Count);
}
