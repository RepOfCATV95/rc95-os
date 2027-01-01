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
    BOOLEAN Write;
};

static VOID
WowAsyncFree(WOW_ASYNC *Request)
{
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
        if (!Request->Write && Request->Io.Information &&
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
    NtSetEvent(Request->GuestEvent, NULL);
    return Status;
}

static ULONG NTAPI
WowAsyncFinish(PVOID Argument)
{
    WOW_ASYNC *Request = Argument;
    /* Private notification event cannot be reset by the guest. A return
     * from the wait does not by itself permit freeing a pending IOSB. */
    do
    {
        NtWaitForSingleObject(Request->NativeEvent, FALSE, NULL);
    } while (*(volatile NTSTATUS *)&Request->Io.Status == STATUS_PENDING);
    return (ULONG)WowAsyncPublish(Request, Request->Io.Status);
}

/* Owned by the issuing WOW_RUN. No worker frees its own record, and the
 * issuer cannot release a record until the worker thread has terminated. */
static VOID
WowAsyncReap(WOW_RUN *Run)
{
    LARGE_INTEGER Timeout;
    ULONG i;
    Timeout.QuadPart = 0;
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i] && Run->Requests[i]->Worker &&
            NtWaitForSingleObject(Run->Requests[i]->Worker, FALSE, &Timeout) == STATUS_SUCCESS)
        {
            WowAsyncFree(Run->Requests[i]);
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
    /* Cancel from the issuing native thread, which preserves NtCancelIoFile
     * thread ownership semantics. Wait even if cancellation fails/races. */
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i])
            NtCancelIoFile(Run->Requests[i]->File, &Cancel);
    for (i = 0; i < WOW_ASYNC_LIMIT; ++i)
        if (Run->Requests[i])
        {
            NtWaitForSingleObject(Run->Requests[i]->Worker, FALSE, NULL);
            WowAsyncFree(Run->Requests[i]);
            Run->Requests[i] = NULL;
        }
}

static NTSTATUS
WowAsyncSubmit(WOW_RUN *Run, const ULONG *A, BOOLEAN Write)
{
    WOW_ASYNC *Request;
    LARGE_INTEGER Offset;
    ULONG Key, i;
    FILE_MODE_INFORMATION Mode;
    IO_STATUS_BLOCK Query, Cancel;
    NTSTATUS Status;
    RC95_WOW64_IOSB32 Pending = {STATUS_PENDING, 0};

    if (A[2] || A[3]) return STATUS_NOT_SUPPORTED;
    if (A[6] > WOW_ASYNC_BYTES ||
        !Rc95Wow64GuestRange(A[4], sizeof(Pending)) ||
        (A[6] && !Rc95Wow64GuestRange(A[5], A[6])) ||
        !Rc95Wow64Disjoint(A[4], sizeof(Pending), A[5], A[6]) ||
        (A[7] && !Rc95Wow64GuestRange(A[7], sizeof(Offset))) ||
        (A[8] && !Rc95Wow64GuestRange(A[8], sizeof(Key))))
        return STATUS_INVALID_PARAMETER;

    WowAsyncReap(Run);
    for (i = 0; i < WOW_ASYNC_LIMIT && Run->Requests[i]; ++i) { }
    if (i == WOW_ASYNC_LIMIT) return STATUS_QUOTA_EXCEEDED;
    Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Request));
    if (!Request) return STATUS_NO_MEMORY;
    Request->Write = Write;
    Request->Length = A[6];
    Request->GuestBuffer = A[5];
    Request->GuestIosb = A[4];
    Request->Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, max(A[6], 1u));
    if (!Request->Buffer) { Status = STATUS_NO_MEMORY; goto Done; }
    _SEH2_TRY
    {
        if (A[7]) RtlCopyMemory(&Offset, UlongToPtr(A[7]), sizeof(Offset));
        if (A[8]) RtlCopyMemory(&Key, UlongToPtr(A[8]), sizeof(Key));
        if (Write && A[6]) RtlCopyMemory(Request->Buffer, UlongToPtr(A[5]), A[6]);
        /* Preflight writable IOSB before issuing anything. */
        RtlCopyMemory(UlongToPtr(A[4]), &Pending, sizeof(Pending));
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtDuplicateObject(NtCurrentProcess(), (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[0]),
                               NtCurrentProcess(), &Request->File, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtDuplicateObject(NtCurrentProcess(), (HANDLE)(ULONG_PTR)Rc95Wow64Handle(A[1]),
                               NtCurrentProcess(), &Request->GuestEvent, EVENT_MODIFY_STATE, 0, 0);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtQueryInformationFile(Request->File, &Query, &Mode, sizeof(Mode), FileModeInformation);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Mode.Mode & FILE_SYNCHRONOUS_IO_ALERT)
    { Status = STATUS_NOT_SUPPORTED; goto Done; }
    Status = NtCreateEvent(&Request->NativeEvent, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtClearEvent(Request->GuestEvent);
    if (!NT_SUCCESS(Status)) goto Done;
    Request->Io.Status = STATUS_PENDING;
    Request->Io.Information = 0;
    /* Register before the kernel can retain the IOSB. Force-termination
     * during submission must never lead a later reaper to release it. */
    Run->Requests[i] = Request;
    if (Write)
        Status = NtWriteFile(Request->File, Request->NativeEvent, NULL, NULL, &Request->Io,
                             Request->Buffer, A[6], A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
    else
        Status = NtReadFile(Request->File, Request->NativeEvent, NULL, NULL, &Request->Io,
                            Request->Buffer, A[6], A[7] ? &Offset : NULL, A[8] ? &Key : NULL);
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
        NtCancelIoFile(Request->File, &Cancel);
        Status = (NTSTATUS)WowAsyncFinish(Request);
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
#endif
