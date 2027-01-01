/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Synchronous file and registry syscall marshalling
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "redirection.h"
#define WOW_IO_LIMIT (1024u * 1024u)

/* Make a stable native snapshot of the counted name before changing it.
 * Object attributes have already been converted, including optional QoS. */
static NTSTATUS
Wow64SnapshotName(PUNICODE_STRING Name, BOOLEAN Registry, BOOLEAN Redirect, PVOID *Allocation)
{
    SIZE_T Units = Name->Length / sizeof(WCHAR), Capacity = Units + 16;
    PWCHAR Buffer;
    NTSTATUS Status;
    int Changed;
    *Allocation = NULL;
    if (Capacity > MAXUSHORT / sizeof(WCHAR)) return STATUS_NAME_TOO_LONG;
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Capacity * sizeof(WCHAR));
    if (!Buffer) return STATUS_NO_MEMORY;
    Status = Wow64ReadGuest(PtrToUlong(Name->Buffer), Buffer, Name->Length);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        return Status;
    }
    Buffer[Units] = 0;
    if (Registry)
        Changed = WowRedirectKey((uint16_t *)Buffer, &Units, Capacity, Redirect);
    else
    {
        SIZE_T RootLength = 0;
        while (RootLength < RTL_NUMBER_OF(SharedUserData->NtSystemRoot) &&
               SharedUserData->NtSystemRoot[RootLength]) ++RootLength;
        Changed = WowRedirectFile((uint16_t *)Buffer, &Units, Capacity,
                                  (const uint16_t *)SharedUserData->NtSystemRoot, RootLength, Redirect);
    }
    if (Changed < 0)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        return STATUS_OBJECT_NAME_INVALID;
    }
    Name->Buffer = Buffer;
    Name->Length = (USHORT)(Units * sizeof(WCHAR));
    Name->MaximumLength = (USHORT)(Capacity * sizeof(WCHAR));
    *Allocation = Buffer;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64IoStatus(ULONG Address, const IO_STATUS_BLOCK *Native)
{
    RC95_WOW64_IOSB32 Guest;
    if (Native->Information > MAXULONG) return STATUS_INTEGER_OVERFLOW;
    Guest.Status = (ULONG)Native->Status;
    Guest.Information = (ULONG)Native->Information;
    return Wow64WriteGuest(Address, &Guest, sizeof(Guest));
}
static NTSTATUS
Wow64OpenFile(const ULONG *A, BOOLEAN Create, BOOLEAN Redirect)
{
    OBJECT_ATTRIBUTES Object;
    UNICODE_STRING Name;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER Size;
    HANDLE File = NULL;
    PVOID Path = NULL;
    ULONG Options = A[Create ? 8 : 5];
    NTSTATUS Status, Copy;
    if (!A[2] || !Rc95Wow64GuestRange(A[0], sizeof(ULONG)) ||
        !Rc95Wow64GuestRange(A[3], sizeof(RC95_WOW64_IOSB32)) ||
        !Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[3], sizeof(RC95_WOW64_IOSB32)))
        return STATUS_INVALID_PARAMETER;
    if ((Options & FILE_SYNCHRONOUS_IO_ALERT) ||
        ((Options & FILE_SYNCHRONOUS_IO_NONALERT) && !(A[1] & SYNCHRONIZE)))
        return STATUS_NOT_SUPPORTED;
    Status = Wow64CaptureObject(A[2], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Object.ObjectName) return STATUS_INVALID_PARAMETER;
    Status = Wow64SnapshotName(&Name, FALSE, Redirect && !Object.RootDirectory, &Path);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Io, sizeof(Io));
    Io.Status = STATUS_UNSUCCESSFUL;
    if (Create)
    {
        if (A[4])
        {
            Status = Wow64ReadGuest(A[4], &Size, sizeof(Size));
            if (!NT_SUCCESS(Status)) goto Done;
        }
        /* EAs have a variable linked-record format; defer until a dedicated
         * validated capture exists. Never pass guest pointers as native I/O. */
        if (A[9] || A[10]) { Status = STATUS_NOT_SUPPORTED; goto Done; }
        Status = NtCreateFile(&File, A[1], &Object, &Io, A[4] ? &Size : NULL,
                              A[5], A[6], A[7], Options, NULL, 0);
    }
    else Status = NtOpenFile(&File, A[1], &Object, &Io, A[4], Options);
    if (NT_SUCCESS(Status))
    {
        Copy = Wow64IoStatus(A[3], &Io);
        if (NT_SUCCESS(Copy))
        {
            Copy = Wow64PublishHandle(A[0], File);
            File = NULL;
        }
        if (!NT_SUCCESS(Copy)) Status = Copy;
    }
Done:
    if (File) NtClose(File);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Path);
    return Status;
}

/* Snapshot a counted search pattern or value name without treating it
 * as a path. A native syscall must never read the guest name a second time. */
static NTSTATUS
Wow64CaptureIoName(ULONG Address, PUNICODE_STRING Name, PVOID *Allocation)
{
    NTSTATUS Status;
    *Allocation = NULL;
    Status = Wow64CaptureName(Address, Name);
    if (!NT_SUCCESS(Status)) return Status;
    if (Name->Length)
    {
        *Allocation = RtlAllocateHeap(RtlGetProcessHeap(), 0, Name->Length);
        if (!*Allocation) return STATUS_NO_MEMORY;
        Status = Wow64ReadGuest(PtrToUlong(Name->Buffer), *Allocation, Name->Length);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, *Allocation);
            *Allocation = NULL;
            return Status;
        }
    }
    Name->Buffer = *Allocation;
    Name->MaximumLength = Name->Length;
    return STATUS_SUCCESS;
}

/* Complete a native synchronous I/O operation before releasing any staging
 * buffer. Directory I/O is limited to nonalertable synchronous file objects.
 * The other metadata services are synchronous even on asynchronous files. */
static NTSTATUS
Wow64FinishMetadataIo(HANDLE File, PIO_STATUS_BLOCK Io, NTSTATUS Status)
{
    if (Status == STATUS_PENDING)
    {
        do { NtWaitForSingleObject(File, FALSE, NULL); }
        while (*(volatile NTSTATUS *)&Io->Status == STATUS_PENDING);
        Status = Io->Status;
    }
    if (Io->Status == STATUS_PENDING) { Io->Status = Status; Io->Information = 0; }
    return Status;
}

static BOOLEAN
Wow64FileQueryClass(ULONG Class)
{
    switch (Class)
    {
        case FileBasicInformation:
        case FileStandardInformation:
        case FileInternalInformation:
        case FileEaInformation:
        case FileAccessInformation:
        case FileNameInformation:
        case FilePositionInformation:
        case FileModeInformation:
        case FileAlignmentInformation:
        case FileAlternateNameInformation:
        case FileNetworkOpenInformation:
            return TRUE;
        default: return FALSE;
    }
}

static BOOLEAN
Wow64VolumeQueryClass(ULONG Class)
{
    switch (Class)
    {
        case FileFsVolumeInformation:
        case FileFsSizeInformation:
        case FileFsDeviceInformation:
        case FileFsAttributeInformation:
        case FileFsFullSizeInformation:
            return TRUE;
        default: return FALSE;
    }
}

static NTSTATUS
Wow64FileInformation(const ULONG *A, ULONG Operation)
{
    BOOLEAN Directory = Operation == Rc95Wow64QueryDirectoryFile;
    BOOLEAN Flush = Operation == Rc95Wow64FlushBuffersFile;
    ULONG IoAddress = A[Directory ? 4 : 1];
    ULONG Address = Flush ? 0 : A[Directory ? 5 : 2];
    ULONG Length = Flush ? 0 : A[Directory ? 6 : 3];
    ULONG Class = Flush ? 0 : A[Directory ? 7 : 4];
    HANDLE File = NULL;
    PVOID Buffer = NULL, Pattern = NULL;
    UNICODE_STRING Name;
    IO_STATUS_BLOCK Io, Query;
    FILE_MODE_INFORMATION Mode;
    NTSTATUS Status, Copy;

    if (Directory)
    {
        if (A[1] || A[2] || A[3]) return STATUS_NOT_SUPPORTED;
        if (A[8] > TRUE || A[10] > TRUE) return STATUS_INVALID_PARAMETER;
        if (Class != FileNamesInformation) return STATUS_INVALID_INFO_CLASS;
    }
    else if (!Flush &&
             !(Operation == Rc95Wow64QueryInformationFile ?
               Wow64FileQueryClass(Class) : Wow64VolumeQueryClass(Class)))
        return STATUS_INVALID_INFO_CLASS;
    if (!Flush && (!Length || Length > WOW_IO_LIMIT ||
        !Rc95Wow64GuestRange(Address, Length) ||
        !Rc95Wow64Disjoint(IoAddress, sizeof(RC95_WOW64_IOSB32), Address, Length)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(IoAddress, sizeof(RC95_WOW64_IOSB32));
    if (!NT_SUCCESS(Status)) return Status;
    if (Directory && A[9])
    {
        Status = Wow64CaptureIoName(A[9], &Name, &Pattern);
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Directory)
    {
        Status = NtQueryInformationFile(File, &Query, &Mode, sizeof(Mode), FileModeInformation);
        if (!NT_SUCCESS(Status)) goto Done;
        if (!(Mode.Mode & FILE_SYNCHRONOUS_IO_NONALERT))
        { Status = STATUS_NOT_SUPPORTED; goto Done; }
    }
    if (!Flush)
    {
        Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (!Buffer) { Status = STATUS_NO_MEMORY; goto Done; }
    }
    Io.Status = STATUS_PENDING;
    Io.Information = 0;
    if (Flush)
        Status = NtFlushBuffersFile(File, &Io);
    else if (Directory)
        Status = NtQueryDirectoryFile(File, NULL, NULL, NULL, &Io, Buffer, Length,
                                     (FILE_INFORMATION_CLASS)Class, (BOOLEAN)A[8],
                                     A[9] ? &Name : NULL, (BOOLEAN)A[10]);
    else if (Operation == Rc95Wow64QueryInformationFile)
        Status = NtQueryInformationFile(File, &Io, Buffer, Length, (FILE_INFORMATION_CLASS)Class);
    else
        Status = NtQueryVolumeInformationFile(File, &Io, Buffer, Length, (FS_INFORMATION_CLASS)Class);
    Status = Wow64FinishMetadataIo(File, &Io, Status);
    if (Io.Information > Length)
    {
        Status = Io.Status = STATUS_INTEGER_OVERFLOW;
        Io.Information = 0;
    }
    if (!Flush && Io.Information && (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW))
    {
        Copy = Wow64WriteGuest(Address, Buffer, Io.Information);
        if (!NT_SUCCESS(Copy)) { Status = Copy; goto Done; }
    }
    Copy = Wow64IoStatus(IoAddress, &Io);
    if (!NT_SUCCESS(Copy)) Status = Copy;
Done:
    if (Pattern) RtlFreeHeap(RtlGetProcessHeap(), 0, Pattern);
    if (Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    if (File) NtClose(File);
    return Status;
}

/* The public FILE_COMPLETION_INFORMATION has two pointer-width fields.
 * Native object manager checks the completion-port handle and modify access.
 * This operation never retains the guest information or IOSB address. */
static NTSTATUS
Wow64SetInformationFile(const ULONG *A)
{
    struct { ULONG Port, Key; } Guest;
    FILE_COMPLETION_INFORMATION Native;
    union { LARGE_INTEGER Align; UCHAR Bytes[40]; } Fixed;
    PVOID Input;
    ULONG Length;
    HANDLE File = NULL;
    IO_STATUS_BLOCK Io;
    RC95_WOW64_IOSB32 Preflight;
    NTSTATUS Status, Copy;

    switch (A[4])
    {
        case FileCompletionInformation: Length = sizeof(Guest); break;
        case FileBasicInformation: Length = sizeof(FILE_BASIC_INFORMATION); break;
        case FilePositionInformation:
        case FileAllocationInformation:
        case FileEndOfFileInformation: Length = sizeof(LARGE_INTEGER); break;
        case FileDispositionInformation: Length = sizeof(BOOLEAN); break;
        default: return STATUS_INVALID_INFO_CLASS;
    }
    C_ASSERT(sizeof(FILE_BASIC_INFORMATION) == 40);
    if (A[3] != Length) return STATUS_INFO_LENGTH_MISMATCH;
    if (!Rc95Wow64Disjoint(A[1], sizeof(Preflight), A[2], Length))
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&Fixed, sizeof(Fixed));
    if (A[4] == FileCompletionInformation)
    {
        Status = Wow64ReadGuest(A[2], &Guest, sizeof(Guest));
        if (!NT_SUCCESS(Status)) return Status;
        Native.Port = Wow64Handle(Guest.Port);
        Native.Key = UlongToPtr(Guest.Key);
        Input = &Native;
        Length = sizeof(Native);
    }
    else
    {
        Status = Wow64ReadGuest(A[2], Fixed.Bytes, Length);
        if (!NT_SUCCESS(Status)) return Status;
        if (A[4] == FileDispositionInformation && Fixed.Bytes[0] > TRUE)
            return STATUS_INVALID_PARAMETER;
        Input = Fixed.Bytes;
    }
    Status = Wow64ReadGuest(A[1], &Preflight, sizeof(Preflight));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64WriteGuest(A[1], &Preflight, sizeof(Preflight));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Io.Status = STATUS_PENDING;
    Io.Information = 0;
    Status = NtSetInformationFile(File, &Io, Input, Length, (FILE_INFORMATION_CLASS)A[4]);
    Status = Wow64FinishMetadataIo(File, &Io, Status);
    NtClose(File);
    Copy = Wow64IoStatus(A[1], &Io);
    return NT_SUCCESS(Copy) ? Status : Copy;
}

static NTSTATUS
Wow64ControlFile(const ULONG *A, BOOLEAN Fs)
{
    HANDLE File = NULL;
    PVOID Input = NULL, Output = NULL;
    IO_STATUS_BLOCK Io, Query;
    FILE_MODE_INFORMATION Mode;
    RC95_WOW64_IOSB32 Preflight;
    NTSTATUS Status, Copy;
    if (A[1] || A[2] || A[3] || (A[5] & 3) == 3) return STATUS_NOT_SUPPORTED;
    if (!Rc95Wow64ControlValid(A[4], A[5], A[6], A[7], A[8], A[9])) return STATUS_INVALID_PARAMETER;
    Status = Wow64ReadGuest(A[4], &Preflight, sizeof(Preflight));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64WriteGuest(A[4], &Preflight, sizeof(Preflight));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Query, &Mode, sizeof(Mode), FileModeInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!(Mode.Mode & FILE_SYNCHRONOUS_IO_NONALERT))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Input = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[7], 1u));
    Output = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[9], 1u));
    if (!Input || !Output) { Status = STATUS_NO_MEMORY; goto Done; }
    if (A[7])
    {
        Status = Wow64ReadGuest(A[6], Input, A[7]);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    /* Direct methods describe an MDL over the second buffer. Preserve its
     * initial contents for input and in/out controls instead of silently
     * substituting a zeroed buffer. METHOD_IN_DIRECT is read-only. */
    if ((A[5] & 3) && A[9])
    {
        Status = Wow64ReadGuest(A[8], Output, A[9]);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Io.Status = STATUS_PENDING; Io.Information = 0;
    if (Fs)
        Status = NtFsControlFile(File, NULL, NULL, NULL, &Io, A[5],
                                A[7] ? Input : NULL, A[7], A[9] ? Output : NULL, A[9]);
    else
        Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Io, A[5],
                                      A[7] ? Input : NULL, A[7], A[9] ? Output : NULL, A[9]);
    if (Status == STATUS_PENDING)
    {
        do { NtWaitForSingleObject(File, FALSE, NULL); } while (*(volatile NTSTATUS *)&Io.Status == STATUS_PENDING);
        Status = Io.Status;
    }
    if (Io.Status == STATUS_PENDING) { Io.Status = Status; Io.Information = 0; }
    if (Io.Information > A[9]) { Status = STATUS_INTEGER_OVERFLOW; Io.Status = Status; Io.Information = 0; }
    if ((A[5] & 3) != 1 && Io.Information && (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW))
    {
        Copy = Wow64WriteGuest(A[8], Output, Io.Information);
        if (!NT_SUCCESS(Copy)) { Status = Copy; goto Done; }
    }
    Copy = Wow64IoStatus(A[4], &Io);
    if (!NT_SUCCESS(Copy)) Status = Copy;
Done:
    if (Input) RtlFreeHeap(RtlGetProcessHeap(), 0, Input);
    if (Output) RtlFreeHeap(RtlGetProcessHeap(), 0, Output);
    NtClose(File);
    return Status;
}

static NTSTATUS
Wow64FileTransfer(const ULONG *A, BOOLEAN Write)
{
    IO_STATUS_BLOCK Io;
    FILE_MODE_INFORMATION Mode;
    LARGE_INTEGER Offset;
    ULONG Key;
    HANDLE File = NULL;
    PVOID Buffer = NULL;
    NTSTATUS Status, Copy;
    /* No asynchronous I/O, APC callback, event or guest IO_STATUS_BLOCK
     * address is ever retained by the native kernel. */
    if (A[1] || A[2] || A[3]) return STATUS_NOT_SUPPORTED;
    if (A[6] > WOW_IO_LIMIT ||
        !Rc95Wow64GuestRange(A[4], sizeof(RC95_WOW64_IOSB32)) ||
        (A[6] && !Rc95Wow64GuestRange(A[5], A[6])) ||
        !Rc95Wow64Disjoint(A[4], sizeof(RC95_WOW64_IOSB32), A[5], A[6]))
        return STATUS_INVALID_PARAMETER;
    if (A[7])
    {
        Status = Wow64ReadGuest(A[7], &Offset, sizeof(Offset));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (A[8])
    {
        Status = Wow64ReadGuest(A[8], &Key, sizeof(Key));
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationFile(File, &Io, &Mode, sizeof(Mode), FileModeInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!(Mode.Mode & FILE_SYNCHRONOUS_IO_NONALERT))
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[6], 1u));
    if (!Buffer) { Status = STATUS_NO_MEMORY; goto Done; }
    if (Write)
    {
        Status = Wow64ReadGuest(A[5], Buffer, A[6]);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Io.Status = STATUS_PENDING;
    Io.Information = 0;
    if (Write)
        Status = NtWriteFile(File, NULL, NULL, NULL, &Io, Buffer, A[6],
                             A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
    else
        Status = NtReadFile(File, NULL, NULL, NULL, &Io, Buffer, A[6],
                            A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
    /* Synchronous nonalertable file objects complete before returning. */
    if (Status == STATUS_PENDING)
    {
        do { NtWaitForSingleObject(File, FALSE, NULL); } while (*(volatile NTSTATUS *)&Io.Status == STATUS_PENDING);
        Status = Io.Status;
    }
    if (Io.Status != STATUS_PENDING)
    {
        if (Io.Information > A[6]) { Status = STATUS_INTEGER_OVERFLOW; goto Done; }
        if (!Write && Io.Information && (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW))
        {
            Copy = Wow64WriteGuest(A[5], Buffer, Io.Information);
            if (!NT_SUCCESS(Copy)) { Status = Copy; goto Done; }
        }
        Copy = Wow64IoStatus(A[4], &Io);
        if (!NT_SUCCESS(Copy)) Status = Copy;
    }
Done:
    if (Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    NtClose(File);
    return Status;
}

static NTSTATUS
Wow64OpenKey(const ULONG *A, BOOLEAN Create)
{
    OBJECT_ATTRIBUTES Object;
    UNICODE_STRING Name, Class;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    HANDLE Key = NULL;
    PVOID Path = NULL, ClassData = NULL;
    ULONG Access = A[1], Disposition;
    NTSTATUS Status, Copy;
    if (!A[2] || !Rc95Wow64GuestRange(A[0], sizeof(ULONG)) ||
        (Access & (KEY_WOW64_32KEY | KEY_WOW64_64KEY)) == (KEY_WOW64_32KEY | KEY_WOW64_64KEY))
        return STATUS_INVALID_PARAMETER;
    if (Create && A[6] && (!Rc95Wow64GuestRange(A[6], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[6], sizeof(ULONG))))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureObject(A[2], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Object.ObjectName) return STATUS_INVALID_PARAMETER;
    /* Relative key handles already bind a physical registry view. An
     * explicit alternate-view request cannot safely be inferred from a
     * handle with no provenance; fail rather than silently choose a view. */
    if (Object.RootDirectory && (Access & (KEY_WOW64_32KEY | KEY_WOW64_64KEY)))
        return STATUS_NOT_SUPPORTED;
    Status = Wow64SnapshotName(&Name, TRUE, !Object.RootDirectory && !(Access & KEY_WOW64_64KEY), &Path);
    if (!NT_SUCCESS(Status)) return Status;
    Access &= ~(KEY_WOW64_32KEY | KEY_WOW64_64KEY);
    if (Create)
    {
        if (A[4])
        {
            Status = Wow64CaptureIoName(A[4], &Class, &ClassData);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        Status = NtCreateKey(&Key, Access, &Object, A[3], A[4] ? &Class : NULL,
                             A[5], A[6] ? &Disposition : NULL);
    }
    else Status = NtOpenKey(&Key, Access, &Object);
    if (NT_SUCCESS(Status))
    {
        Copy = Create && A[6] ? Wow64WriteGuest(A[6], &Disposition, sizeof(Disposition)) : STATUS_SUCCESS;
        if (NT_SUCCESS(Copy))
        {
            Copy = Wow64PublishHandle(A[0], Key);
            Key = NULL;
        }
        if (!NT_SUCCESS(Copy)) Status = Copy;
    }
Done:
    if (Key) NtClose(Key);
    if (ClassData) RtlFreeHeap(RtlGetProcessHeap(), 0, ClassData);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Path);
    return Status;
}

/* These public registry information records have offsets/counts rather
 * than native pointers. Do not expose native-only or Align64 classes. */
static NTSTATUS
Wow64KeyInformation(const ULONG *A, ULONG Operation)
{
    BOOLEAN Query = Operation == Rc95Wow64QueryKey;
    ULONG Class = A[Query ? 1 : 2], Address = A[Query ? 2 : 3];
    ULONG Length = A[Query ? 3 : 4], Result = A[Query ? 4 : 5], Returned = 0;
    PVOID Data;
    NTSTATUS Status, Copy;

    if (Operation == Rc95Wow64EnumerateValueKey)
    {
        if (Class > KeyValuePartialInformation) return STATUS_INVALID_INFO_CLASS;
    }
    else if (Class > KeyCachedInformation ||
             (!Query && Class > KeyFullInformation))
        return STATUS_INVALID_INFO_CLASS;
    if (Length > WOW_IO_LIMIT || (Length && !Rc95Wow64GuestRange(Address, Length)) ||
        (Length && !Rc95Wow64Disjoint(Address, Length, Result, sizeof(ULONG))))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(Result, sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Data = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(Length, 1u));
    if (!Data) return STATUS_NO_MEMORY;
    if (Query)
        Status = NtQueryKey(Wow64Handle(A[0]), (KEY_INFORMATION_CLASS)Class, Data, Length, &Returned);
    else if (Operation == Rc95Wow64EnumerateKey)
        Status = NtEnumerateKey(Wow64Handle(A[0]), A[1], (KEY_INFORMATION_CLASS)Class,
                                Data, Length, &Returned);
    else
        Status = NtEnumerateValueKey(Wow64Handle(A[0]), A[1], (KEY_VALUE_INFORMATION_CLASS)Class,
                                     Data, Length, &Returned);
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW || Status == STATUS_BUFFER_TOO_SMALL)
    {
        if (NT_SUCCESS(Status) && Returned > Length) Status = STATUS_INTEGER_OVERFLOW;
        else
        {
            if (Status != STATUS_BUFFER_TOO_SMALL && min(Returned, Length))
            {
                Copy = Wow64WriteGuest(Address, Data, min(Returned, Length));
                if (!NT_SUCCESS(Copy)) { Status = Copy; goto Done; }
            }
            Copy = Wow64WriteGuest(Result, &Returned, sizeof(Returned));
            if (!NT_SUCCESS(Copy)) Status = Copy;
        }
    }
Done:
    RtlFreeHeap(RtlGetProcessHeap(), 0, Data);
    return Status;
}

static NTSTATUS
Wow64ValueKey(const ULONG *A, ULONG Operation)
{
    UNICODE_STRING Name;
    PVOID Data = NULL, NameData = NULL;
    ULONG Returned = 0;
    NTSTATUS Status, Copy;

    if (Operation == Rc95Wow64QueryValueKey)
    {
        if (A[2] > KeyValuePartialInformation || A[4] > WOW_IO_LIMIT ||
            (A[4] && (!Rc95Wow64GuestRange(A[3], A[4]) ||
                      !Rc95Wow64Disjoint(A[3], A[4], A[5], sizeof(ULONG)))))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ProbeSyncOutput(A[5], sizeof(ULONG));
        if (!NT_SUCCESS(Status)) return Status;
    }
    else if (Operation == Rc95Wow64SetValueKey && A[5] > WOW_IO_LIMIT)
        return STATUS_INVALID_PARAMETER;

    Status = Wow64CaptureIoName(A[1], &Name, &NameData);
    if (!NT_SUCCESS(Status)) return Status;
    if (Operation == Rc95Wow64DeleteValueKey)
    {
        Status = NtDeleteValueKey(Wow64Handle(A[0]), &Name);
        goto Done;
    }
    if (Operation == Rc95Wow64SetValueKey)
    {
        if (A[5])
        {
            Data = RtlAllocateHeap(RtlGetProcessHeap(), 0, A[5]);
            if (!Data) { Status = STATUS_NO_MEMORY; goto Done; }
            Status = Wow64ReadGuest(A[4], Data, A[5]);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        Status = NtSetValueKey(Wow64Handle(A[0]), &Name, A[2], A[3], Data, A[5]);
        goto Done;
    }
    Data = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[4], 1u));
    if (!Data) { Status = STATUS_NO_MEMORY; goto Done; }
    Status = NtQueryValueKey(Wow64Handle(A[0]), &Name, (KEY_VALUE_INFORMATION_CLASS)A[2],
                             Data, A[4], &Returned);
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW)
    {
        if (NT_SUCCESS(Status) && Returned > A[4]) { Status = STATUS_INTEGER_OVERFLOW; goto Done; }
        if (Status != STATUS_BUFFER_TOO_SMALL)
        {
            Copy = Wow64WriteGuest(A[3], Data, min(Returned, A[4]));
            if (!NT_SUCCESS(Copy)) { Status = Copy; goto Done; }
        }
        Copy = Wow64WriteGuest(A[5], &Returned, sizeof(Returned));
        if (!NT_SUCCESS(Copy)) Status = Copy;
    }
Done:
    if (NameData) RtlFreeHeap(RtlGetProcessHeap(), 0, NameData);
    if (Data) RtlFreeHeap(RtlGetProcessHeap(), 0, Data);
    return Status;
}
