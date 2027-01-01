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
    PVOID Path = NULL;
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
    /* Relative key handles already bind a physical registry view. */
    Status = Wow64SnapshotName(&Name, TRUE, !Object.RootDirectory && !(Access & KEY_WOW64_64KEY), &Path);
    if (!NT_SUCCESS(Status)) return Status;
    Access &= ~(KEY_WOW64_32KEY | KEY_WOW64_64KEY);
    if (Create)
    {
        if (A[4])
        {
            Status = Wow64CaptureName(A[4], &Class);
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
    RtlFreeHeap(RtlGetProcessHeap(), 0, Path);
    return Status;
}

static NTSTATUS
Wow64ValueKey(const ULONG *A, ULONG Operation)
{
    UNICODE_STRING Name;
    PVOID Data = NULL;
    ULONG Returned = 0;
    NTSTATUS Status, Copy;
    Status = Wow64CaptureName(A[1], &Name);
    if (!NT_SUCCESS(Status)) return Status;
    if (Operation == Rc95Wow64DeleteValueKey)
        return NtDeleteValueKey(Wow64Handle(A[0]), &Name);
    if (Operation == Rc95Wow64QueryValueKey &&
        (A[4] > WOW_IO_LIMIT || (A[4] && !Rc95Wow64GuestRange(A[3], A[4]))))
        return STATUS_INVALID_PARAMETER;
    if (Operation == Rc95Wow64SetValueKey)
    {
        if (A[5] > WOW_IO_LIMIT) return STATUS_INVALID_PARAMETER;
        if (A[5])
        {
            Data = RtlAllocateHeap(RtlGetProcessHeap(), 0, A[5]);
            if (!Data) return STATUS_NO_MEMORY;
            Status = Wow64ReadGuest(A[4], Data, A[5]);
            if (!NT_SUCCESS(Status)) goto Done;
        }
        Status = NtSetValueKey(Wow64Handle(A[0]), &Name, A[2], A[3], Data, A[5]);
        goto Done;
    }
    if (A[2] > KeyValuePartialInformation || !Rc95Wow64GuestRange(A[5], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(A[3], A[4], A[5], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Data = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[4], 1u));
    if (!Data) return STATUS_NO_MEMORY;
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
    if (Data) RtlFreeHeap(RtlGetProcessHeap(), 0, Data);
    return Status;
}
