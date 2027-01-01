/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Event-based asynchronous PE32 file I/O marshalling
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_ASYNC_H
#define RC95_WOW64_ASYNC_H
#define WOW_ASYNC_BYTES (1024u * 1024u)

struct _WOW_ASYNC
{
    HANDLE File, NativeEvent, GuestEvent, Worker;
    IO_STATUS_BLOCK Io;
    PVOID Buffer;
    ULONG GuestBuffer, GuestIosb, Length;
    BOOLEAN Write, Direct, ApcReserved;
    WOW_RUN *Owner;
    ULONG ApcRoutine, ApcContext;
};

/* Reserve callback capacity before submitting the IRP, not after it has
 * completed. Worker publication must never take WowRunLock: shutdown
 * waits for workers with that lock held. The request pins the run until
 * the worker terminates, and ApcLock serializes against guest queue pops. */
static VOID
WowAsyncApc(WOW_ASYNC *Request, BOOLEAN Deliver)
{
    WOW_RUN *Run = Request->Owner;
    WOW_APC *Apc;
    if (!Request->ApcReserved) return;
    if (!WowLockLiveApcQueue(Run))
    {
        /* Its owner is dead; no callbacks or reservation consumers remain. */
        Request->ApcReserved = FALSE;
        return;
    }
    Request->ApcReserved = FALSE;
    --Run->ApcReserved;
    if (Deliver)
    {
        Apc = &Run->Apcs[Run->ApcCount++];
        Apc->Routine = Request->ApcRoutine;
        Apc->Argument = Request->ApcContext;
        Apc->Argument2 = Request->GuestIosb;
        Apc->Argument3 = 0;
        Apc->Count = 3;
        NtSetEvent(Run->ApcEvent, NULL);
    }
    RtlReleaseSRWLockExclusive(&Run->ApcLock);
}

static VOID
WowAsyncFree(WOW_ASYNC *Request)
{
    WowAsyncApc(Request, FALSE);
    if (Request->Worker) NtClose(Request->Worker);
    if (Request->NativeEvent) NtClose(Request->NativeEvent);
    if (Request->GuestEvent) NtClose(Request->GuestEvent);
    if (Request->File) NtClose(Request->File);
    if (Request->Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, Request->Buffer);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Request);
}

static NTSTATUS
WowAsyncPublish(WOW_ASYNC *Request, NTSTATUS Status)
{
    RC95_WOW64_IOSB32 Guest;
    if (Request->Io.Information > Request->Length)
    {
        Status = STATUS_INTEGER_OVERFLOW;
        Request->Io.Information = 0;
    }
    /* The caller must retain its buffer and IOSB until the guest event is
     * signaled. The native I/O manager never sees those guest addresses. */
    _SEH2_TRY
    {
        if (!Request->Direct && !Request->Write && Request->Io.Information &&
            (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW))
            RtlCopyMemory(UlongToPtr(Request->GuestBuffer), Request->Buffer,
                          Request->Io.Information);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        Request->Io.Information = 0;
    }
    _SEH2_END;
    Guest.Status = Status;
    Guest.Information = (ULONG)Request->Io.Information;
    _SEH2_TRY { RtlCopyMemory(UlongToPtr(Request->GuestIosb), &Guest, sizeof(Guest)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    /* Publish guest data first. Its event is separate from the I/O manager's
     * event, so observers never see completion with a native-layout IOSB. */
    if (Request->GuestEvent) NtSetEvent(Request->GuestEvent, NULL);
    return Status;
}

static ULONG NTAPI
WowAsyncFinish(PVOID Argument)
{
    WOW_ASYNC *Request = Argument;
    if (Request->Direct)
    {
        /* The kernel has written the guest IOSB and data before signaling
         * this private event or queuing the IOCP packet. Do NOT access the
         * guest storage: a completion consumer may already have reused it. */
        LARGE_INTEGER Poll;
        Poll.QuadPart = 0;
        NtWaitForSingleObject(Request->NativeEvent, FALSE, NULL);
        if (Request->GuestEvent &&
            NtWaitForSingleObject(Request->Owner->Thread, FALSE, &Poll) == STATUS_TIMEOUT)
            NtSetEvent(Request->GuestEvent, NULL);
        WowAsyncApc(Request, TRUE);
        return STATUS_SUCCESS;
    }
    /* Private notification event cannot be reset by the guest. A return
     * from the wait does not by itself permit freeing a pending IOSB. */
    do
    {
        NtWaitForSingleObject(Request->NativeEvent, FALSE, NULL);
    } while (*(volatile NTSTATUS *)&Request->Io.Status == STATUS_PENDING);
    return (ULONG)WowAsyncPublish(Request, Request->Io.Status);
}

/* A signaled worker handle alone is insufficient: the worker could
 * itself have been force-terminated before kernel I/O completion.
 * Direct requests require the private kernel event to be signaled.
 * Shadow requests require the native status to leave STATUS_PENDING. */
static VOID
WowAsyncReap(WOW_RUN *Run)
{
    LARGE_INTEGER Poll;
    ULONG i;
    WOW_ASYNC *Request;
    Poll.QuadPart = 0;
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
    {
        Request = Run->Requests[i];
        if (!Request) continue;
        if (Request->Worker)
        {
            if (NtWaitForSingleObject(Request->Worker, FALSE, &Poll) != STATUS_SUCCESS) continue;
        }
        else if (!Request->Direct ||
                 NtWaitForSingleObject(Run->Thread, FALSE, &Poll) != STATUS_SUCCESS)
            continue;
        if (Request->Direct)
        {
            if (!Request->NativeEvent ||
                NtWaitForSingleObject(Request->NativeEvent, FALSE, &Poll) != STATUS_SUCCESS)
                continue;
        }
        else if (*(volatile NTSTATUS *)&Request->Io.Status == STATUS_PENDING) continue;
        WowAsyncFree(Request);
        Run->Requests[i] = NULL;
    }
}

static BOOLEAN
WowAsyncPending(WOW_RUN *Run)
{
    ULONG i;
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i]) return TRUE;
    return FALSE;
}

static VOID
WowAsyncDrain(WOW_RUN *Run)
{
    ULONG i;
    IO_STATUS_BLOCK Cancel;
    WowAsyncReap(Run);
    /* Cancel by retained identity; never cancel other operations merely
     * because they share a file handle. Wait for completion workers. */
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i])
            NtCancelIoFileEx(Run->Requests[i]->File, Run->Requests[i]->Direct ?
                             (PIO_STATUS_BLOCK)UlongToPtr(Run->Requests[i]->GuestIosb) :
                             &Run->Requests[i]->Io, &Cancel);
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i] && Run->Requests[i]->Worker)
            NtWaitForSingleObject(Run->Requests[i]->Worker, FALSE, NULL);
    /* Verify kernel completion independently; unresolved requests retain
     * their owner arena rather than being freed after a killed worker. */
    WowAsyncReap(Run);
}

static NTSTATUS
WowAsyncSubmit(WOW_RUN *Run, const ULONG *A, ULONG Operation)
{
    WOW_ASYNC *Request;
    LARGE_INTEGER Offset;
    ULONG Key, i, j;
    RC95_WOW64_NAME32 GuestName;
    UNICODE_STRING Name;
    BOOLEAN Directory = Operation == Rc95Wow64QueryDirectoryFile;
    BOOLEAN Control = Operation == Rc95Wow64DeviceIoControl || Operation == Rc95Wow64FsControl;
    BOOLEAN Write = Operation == Rc95Wow64WriteFile;
    PIO_STATUS_BLOCK NativeIosb;
    PVOID Context;
    FILE_MODE_INFORMATION Mode;
    IO_STATUS_BLOCK Query, Cancel;
    NTSTATUS Status;
    RC95_WOW64_IOSB32 Pending = {STATUS_PENDING, 0};

    if (!A[1] && !A[2] && !A[3]) return STATUS_NOT_SUPPORTED;
    if (A[4] & 3) return STATUS_INVALID_PARAMETER;
    if (A[2] && !Rc95Wow64GuestRange(A[2], 1)) return STATUS_INVALID_PARAMETER;
    if (Directory)
    {
        if (A[7] != FileNamesInformation || A[8] > TRUE || A[10] > TRUE ||
            !A[6] || A[6] > WOW_ASYNC_BYTES ||
            !Rc95Wow64GuestRange(A[4], sizeof(Pending)) ||
            !Rc95Wow64GuestRange(A[5], A[6]) ||
            !Rc95Wow64Disjoint(A[4], sizeof(Pending), A[5], A[6]) ||
            (A[9] && !Rc95Wow64GuestRange(A[9], sizeof(GuestName))))
            return STATUS_INVALID_PARAMETER;
    }
    else if (Control)
    {
        if ((A[5] & 3) == 3) return STATUS_NOT_SUPPORTED;
        if (!Rc95Wow64ControlValid(A[4], A[5], A[6], A[7], A[8], A[9])) return STATUS_INVALID_PARAMETER;
    }
    else if (A[6] > WOW_ASYNC_BYTES ||
        !Rc95Wow64GuestRange(A[4], sizeof(Pending)) ||
        (A[6] && !Rc95Wow64GuestRange(A[5], A[6])) ||
        !Rc95Wow64Disjoint(A[4], sizeof(Pending), A[5], A[6]) ||
        (A[7] && !Rc95Wow64GuestRange(A[7], sizeof(Offset))) ||
        (A[8] && !Rc95Wow64GuestRange(A[8], sizeof(Key))))
        return STATUS_INVALID_PARAMETER;

    WowAsyncReap(Run);
    for (i = 0; i < WOW_ASYNC_LIMIT && Run->Requests[i]; ++i) { }
    if (i == WOW_ASYNC_LIMIT) return STATUS_QUOTA_EXCEEDED;
    for (j = 0; j < WOW_ASYNC_LIMIT; ++j)
        if (Run->Requests[j] && Run->Requests[j]->GuestIosb == A[4])
            return STATUS_DEVICE_BUSY;
    Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Request));
    if (!Request) return STATUS_NO_MEMORY;
    Request->Write = Write;
    /* All truly asynchronous files use the guest IOSB identity in the
     * kernel, including event-only I/O. This permits cross-thread cancel
     * without a user-mode table walk or a stale native shadow pointer. */
    Request->Direct = TRUE;
    Request->Owner = Run;
    Request->ApcRoutine = A[2];
    Request->ApcContext = A[3];
    Request->Length = Control ? A[9] : A[6];
    Request->GuestBuffer = Control ? A[8] : A[5];
    Request->GuestIosb = A[4];
    _SEH2_TRY
    {
        if (Directory && A[9])
        {
            RtlCopyMemory(&GuestName, UlongToPtr(A[9]), sizeof(GuestName));
            if ((GuestName.Length & 1) || GuestName.Length > GuestName.MaximumLength ||
                (GuestName.Length && !Rc95Wow64GuestRange(GuestName.Buffer, GuestName.Length)))
                RtlRaiseStatus(STATUS_INVALID_PARAMETER);
            Name.Buffer = UlongToPtr(GuestName.Buffer);
            Name.Length = Name.MaximumLength = GuestName.Length;
        }
        if (!Directory && !Control && A[7]) RtlCopyMemory(&Offset, UlongToPtr(A[7]), sizeof(Offset));
        if (!Directory && !Control && A[8]) RtlCopyMemory(&Key, UlongToPtr(A[8]), sizeof(Key));
        /* Preflight without publishing pending on a validation failure. */
        *(volatile ULONG *)UlongToPtr(A[4]) = *(volatile ULONG *)UlongToPtr(A[4]);
        *(volatile ULONG *)UlongToPtr(A[4] + 4) = *(volatile ULONG *)UlongToPtr(A[4] + 4);
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtDuplicateObject(NtCurrentProcess(), (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]),
                               NtCurrentProcess(), &Request->File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) goto Done;
    if (A[1])
    {
        Status = NtDuplicateObject(NtCurrentProcess(), (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[1]),
                                   NtCurrentProcess(), &Request->GuestEvent, EVENT_MODIFY_STATE, 0, 0);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = NtQueryInformationFile(Request->File, &Query, &Mode, sizeof(Mode), FileModeInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Mode.Mode & FILE_SYNCHRONOUS_IO_ALERT)
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    if (Mode.Mode & FILE_SYNCHRONOUS_IO_NONALERT)
    {
        if (!Request->GuestEvent || Control || Directory || A[2]) { Status = STATUS_NOT_SUPPORTED; goto Done; }
        /* A synchronous file cannot have a completion port. Keep the
         * existing event-only marshaller for overlapped Win32 callers. */
        Request->Direct = FALSE;
    }
    if (!Request->Direct)
    {
        Request->Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[6], 1u));
        if (!Request->Buffer) { Status = STATUS_NO_MEMORY; goto Done; }
        _SEH2_TRY
        {
            if (Write && A[6]) RtlCopyMemory(Request->Buffer, UlongToPtr(A[5]), A[6]);
            Status = STATUS_SUCCESS;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
        if (!NT_SUCCESS(Status)) goto Done;
    }
    if (A[2])
    {
        RtlAcquireSRWLockExclusive(&Run->ApcLock);
        if (Run->ApcCount + Run->ApcReserved >= WOW_APC_LIMIT) Status = STATUS_QUOTA_EXCEEDED;
        else
        {
            ++Run->ApcReserved;
            Request->ApcReserved = TRUE;
            Status = STATUS_SUCCESS;
        }
        RtlReleaseSRWLockExclusive(&Run->ApcLock);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    Status = NtCreateEvent(&Request->NativeEvent, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Request->GuestEvent)
    {
        Status = NtClearEvent(Request->GuestEvent);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    _SEH2_TRY { RtlCopyMemory(UlongToPtr(A[4]), &Pending, sizeof(Pending)); Status = STATUS_SUCCESS; }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) goto Done;
    Request->Io.Status = STATUS_PENDING;
    Request->Io.Information = 0;
    /* Register before the kernel can retain the IOSB. Force-termination
     * during submission must never lead a later reaper to release it. */
    Run->Requests[i] = Request;
    NativeIosb = Request->Direct ?
        (PIO_STATUS_BLOCK)UlongToPtr(A[4] | (A[2] ? RC95_WOW64_IOSB_APC_TAG : RC95_WOW64_IOSB_TAG)) :
        &Request->Io;
    Context = Request->Direct && !A[2] ? UlongToPtr(A[3]) : NULL;
    if (Directory)
        Status = NtQueryDirectoryFile(Request->File, Request->NativeEvent, NULL, Context,
                                      NativeIosb, UlongToPtr(A[5]), A[6], FileNamesInformation,
                                      (BOOLEAN)A[8], A[9] ? &Name : NULL, (BOOLEAN)A[10]);
    else if (Operation == Rc95Wow64DeviceIoControl)
        Status = NtDeviceIoControlFile(Request->File, Request->NativeEvent, NULL, Context,
                                      NativeIosb, A[5], UlongToPtr(A[6]), A[7],
                                      UlongToPtr(A[8]), A[9]);
    else if (Operation == Rc95Wow64FsControl)
        Status = NtFsControlFile(Request->File, Request->NativeEvent, NULL, Context,
                                NativeIosb, A[5], UlongToPtr(A[6]), A[7],
                                UlongToPtr(A[8]), A[9]);
    else if (Write)
        Status = NtWriteFile(Request->File, Request->NativeEvent, NULL, Context, NativeIosb,
                             Request->Direct ? UlongToPtr(A[5]) : Request->Buffer,
                             A[6], A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
    else
        Status = NtReadFile(Request->File, Request->NativeEvent, NULL, Context, NativeIosb,
                            Request->Direct ? UlongToPtr(A[5]) : Request->Buffer,
                            A[6], A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
    if (Status == STATUS_PENDING)
    {
        Status = RtlCreateUserThread(NtCurrentProcess(), NULL, FALSE, 0, 0, 0,
                                     WowAsyncFinish, Request, &Request->Worker, NULL);
        if (NT_SUCCESS(Status))
        {
            return STATUS_PENDING;
        }
        /* Thread creation failure must not strand memory retained by an IRP.
         * Cancel and synchronously drain using the same captured storage. */
        NtCancelIoFileEx(Request->File, Request->Direct ?
                         (PIO_STATUS_BLOCK)UlongToPtr(Request->GuestIosb) : &Request->Io, &Cancel);
        if (Request->Direct)
        {
            WowAsyncFinish(Request);
            /* Do not read guest IOSB after possible IOCP consumption. */
            Status = STATUS_PENDING;
        }
        else Status = (NTSTATUS)WowAsyncFinish(Request);
    }
    else if (Request->Direct)
    {
        /* An immediate error does not queue completion. Publish failure
         * ourselves; success/warning was already published by the kernel. */
        if (NT_ERROR(Status))
        {
            Request->Io.Information = 0;
            Status = WowAsyncPublish(Request, Status);
        }
        else
        {
            if (Request->GuestEvent) NtSetEvent(Request->GuestEvent, NULL);
            WowAsyncApc(Request, TRUE);
        }
    }
    else
    {
        if (Request->Io.Status == STATUS_PENDING) Request->Io.Status = Status;
        Status = WowAsyncPublish(Request, Status);
    }
Done:
    if (Run->Requests[i] == Request) Run->Requests[i] = NULL;
    WowAsyncFree(Request);
    return Status;
}
/* Translate a specific guest IOSB to the exact retained native request
 * identity. The kernel also verifies the supplied file object and thread.
 * No broad cancellation fallback when the specific request is missing. */
static NTSTATUS
WowAsyncCancel(WOW_RUN *Run, const ULONG *A)
{
    ULONG i;
    WOW_ASYNC *Request;
    WowAsyncReap(Run);
    if (!A[1]) return Wow64CancelFileEx(A, NULL);
    if (!Rc95Wow64GuestRange(A[1], sizeof(RC95_WOW64_IOSB32))) return STATUS_INVALID_PARAMETER;
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if ((Request = Run->Requests[i]) && Request->GuestIosb == A[1])
            return Wow64CancelFileEx(A, Request->Direct ?
                                    (PIO_STATUS_BLOCK)UlongToPtr(A[1]) : &Request->Io);
    /* Async requests on any controlled thread use the stripped guest
     * IOSB address. The kernel validates file and process identity. */
    return Wow64CancelFileEx(A, (PIO_STATUS_BLOCK)UlongToPtr(A[1]));
}
#endif
