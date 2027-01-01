/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Native cross-thread cancellation regression
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
/*
 * PROJECT:         ReactOS API tests
 * LICENSE:         LGPLv2.1+ - See COPYING.LIB in the top level directory
 * PURPOSE:         Test for NtReadFile
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

#include "precomp.h"

static
BOOL
Is64BitSystem(VOID)
{
#ifdef _WIN64
    return TRUE;
#else
    NTSTATUS Status;
    ULONG_PTR IsWow64;

    Status = NtQueryInformationProcess(NtCurrentProcess(),
                                       ProcessWow64Information,
                                       &IsWow64,
                                       sizeof(IsWow64),
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        return IsWow64 != 0;
    }

    return FALSE;
#endif
}

#ifdef _WIN64
#define IsWow64() FALSE
#else
#define IsWow64() Is64BitSystem()
#endif

static
ULONG
SizeOfMdl(VOID)
{
    return Is64BitSystem() ? 48 : 28;
}

typedef struct _RC95_CANCEL_TEST
{
    HANDLE Pipe, Ready, Exit, Events[2];
    IO_STATUS_BLOCK Io[2];
    NTSTATUS Submit[2];
    UCHAR Data[2];
} RC95_CANCEL_TEST;

static DWORD WINAPI
CancelReadWorker(PVOID Parameter)
{
    RC95_CANCEL_TEST *Test = Parameter;
    ULONG i;
    for (i = 0; i < 2; ++i)
        Test->Submit[i] = NtReadFile(Test->Pipe, Test->Events[i], NULL, NULL,
                                     &Test->Io[i], &Test->Data[i], 1, NULL, NULL);
    SetEvent(Test->Ready);
    WaitForSingleObject(Test->Exit, INFINITE);
    return 0;
}

static VOID
CheckCrossThreadCancel(VOID)
{
    NTSTATUS (NTAPI *CancelEx)(HANDLE, PIO_STATUS_BLOCK, PIO_STATUS_BLOCK);
    RC95_CANCEL_TEST *Test;
    HANDLE Client = INVALID_HANDLE_VALUE, Thread = NULL;
    WCHAR Name[100];
    DWORD Written;
    IO_STATUS_BLOCK Cancel;
    NTSTATUS Status;
    ULONG i;

    CancelEx = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCancelIoFileEx");
    if (!CancelEx) { skip("NtCancelIoFileEx unavailable\n"); return; }
    Test = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Test));
    if (!Test) return;
    _swprintf(Name, L"\\\\.\\pipe\\RC95-cancel-%lu-%lu", GetCurrentProcessId(), GetCurrentThreadId());
    Test->Pipe = CreateNamedPipeW(Name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
                                  PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, NULL);
    if (Test->Pipe == INVALID_HANDLE_VALUE) { skip("Cannot create cancellation test pipe\n"); goto Cleanup; }
    Client = CreateFileW(Name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Client == INVALID_HANDLE_VALUE) { skip("Cannot connect test pipe\n"); goto Cleanup; }
    Test->Ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    Test->Exit = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < 2; ++i) Test->Events[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Test->Ready || !Test->Exit || !Test->Events[0] || !Test->Events[1]) goto Cleanup;
    Thread = CreateThread(NULL, 0, CancelReadWorker, Test, 0, NULL);
    if (!Thread) goto Cleanup;
    if (WaitForSingleObject(Test->Ready, 5000) == WAIT_OBJECT_0)
    {
        ok_hex(Test->Submit[0], STATUS_PENDING);
        ok_hex(Test->Submit[1], STATUS_PENDING);
        Status = CancelEx(Test->Pipe, &Test->Io[0], &Cancel);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS)
        {
            ok_eq_ulong(WaitForSingleObject(Test->Events[0], 5000), WAIT_OBJECT_0);
            ok_hex(Test->Io[0].Status, STATUS_CANCELLED);
            ok_eq_ulong(WaitForSingleObject(Test->Events[1], 0), WAIT_TIMEOUT);
            ok(WriteFile(Client, "x", 1, &Written, NULL), "Pipe write failed: %lu\n", GetLastError());
            ok_eq_ulong(WaitForSingleObject(Test->Events[1], 5000), WAIT_OBJECT_0);
            ok_hex(Test->Io[1].Status, STATUS_SUCCESS);
            ok_eq_ulong(Test->Io[1].Information, 1);
        }
    }
    else ok(0, "Read issuer did not signal readiness\n");

Cleanup:
    /* Closing the peer breaks any remaining reads before the issuer exits. */
    if (Client != INVALID_HANDLE_VALUE) CloseHandle(Client);
    if (Thread)
    {
        SetEvent(Test->Exit);
        if (WaitForSingleObject(Thread, 5000) != WAIT_OBJECT_0)
        {
            ok(0, "Read issuer did not exit; retaining test storage\n");
            CloseHandle(Thread);
            return;
        }
        CloseHandle(Thread);
    }
    for (i = 0; i < 2; ++i) if (Test->Events[i]) CloseHandle(Test->Events[i]);
    if (Test->Ready) CloseHandle(Test->Ready);
    if (Test->Exit) CloseHandle(Test->Exit);
    if (Test->Pipe != INVALID_HANDLE_VALUE) CloseHandle(Test->Pipe);
    HeapFree(GetProcessHeap(), 0, Test);
}

START_TEST(NtReadFile)
{
    NTSTATUS Status;
    HANDLE FileHandle;
    UNICODE_STRING FileName = RTL_CONSTANT_STRING(L"\\SystemRoot\\ntdll-apitest-NtReadFile-test.bin");
    PVOID Buffer;
    SIZE_T BufferSize;
    LARGE_INTEGER ByteOffset;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    FILE_DISPOSITION_INFORMATION DispositionInfo;
    ULONG TooLargeDataSize = (MAXUSHORT + 1 - SizeOfMdl()) / sizeof(ULONG_PTR) * PAGE_SIZE; // 0x3FF9000 on x86
    ULONG LargeMdlMaxDataSize = TooLargeDataSize - PAGE_SIZE;

    CheckCrossThreadCancel();

    trace("System is %d bits, Size of MDL: %lu\n", Is64BitSystem() ? 64 : 32, SizeOfMdl());
    trace("Max MDL data size: 0x%lx bytes\n", LargeMdlMaxDataSize);

    ByteOffset.QuadPart = 0;

    Buffer = NULL;
    BufferSize = TooLargeDataSize;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(),
                                     &Buffer,
                                     0,
                                     &BufferSize,
                                     MEM_RESERVE | MEM_COMMIT,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        skip("Failed to allocate memory, status %lx\n", Status);
        return;
    }

    InitializeObjectAttributes(&ObjectAttributes,
                               &FileName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    Status = NtCreateFile(&FileHandle,
                          FILE_READ_DATA | FILE_WRITE_DATA | DELETE | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatus,
                          NULL,
                          0,
                          0,
                          FILE_SUPERSEDE,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT |
                                                    FILE_NO_INTERMEDIATE_BUFFERING,
                          NULL,
                          0);
    ok_hex(Status, STATUS_SUCCESS);

    ByteOffset.QuadPart = 0x10000;
    Status = NtWriteFile(FileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatus,
                         Buffer,
                         BufferSize - 0x10000,
                         &ByteOffset,
                         NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ByteOffset.QuadPart = 0;

    /* non-cached, max size -- succeeds */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize - PAGE_SIZE,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_SUCCESS);

    /* non-cached, max size -- succeeds */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_SUCCESS);

    /* non-cached, too large -- fails to allocate MDL
     * Note: this returns STATUS_SUCCESS on Vista+ -- higher MDL size limit */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize + PAGE_SIZE,
                        &ByteOffset,
                        NULL);
    if (GetNTVersion() >= _WIN32_WINNT_VISTA)
        ok_hex(Status, STATUS_SUCCESS);
    else
        ok_hex(Status, STATUS_INSUFFICIENT_RESOURCES);

    /* Invalid buffer address */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        LongToPtr(-1),
                        PAGE_SIZE,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);

    /* Buffer probing fails */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        2 * LargeMdlMaxDataSize,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION); // Different to NtWriteFile

    /* non-cached, unaligned -- fails with invalid parameter */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize + 1,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_INVALID_PARAMETER); // Different to NtWriteFile

    DispositionInfo.DeleteFile = TRUE;
    Status = NtSetInformationFile(FileHandle,
                                  &IoStatus,
                                  &DispositionInfo,
                                  sizeof(DispositionInfo),
                                  FileDispositionInformation);
    ok_hex(Status, STATUS_SUCCESS);
    Status = NtClose(FileHandle);
    ok_hex(Status, STATUS_SUCCESS);

    Status = NtCreateFile(&FileHandle,
                          FILE_READ_DATA | FILE_WRITE_DATA | DELETE | SYNCHRONIZE,
                          &ObjectAttributes,
                          &IoStatus,
                          NULL,
                          0,
                          0,
                          FILE_SUPERSEDE,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                          NULL,
                          0);
    ok_hex(Status, STATUS_SUCCESS);

    ByteOffset.QuadPart = 0x10000;
    Status = NtWriteFile(FileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatus,
                         Buffer,
                         BufferSize - 0x10000,
                         &ByteOffset,
                         NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ByteOffset.QuadPart = 0;

    /* cached: succeeds with arbitrary length */
    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_SUCCESS);

    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        LargeMdlMaxDataSize + 1,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_SUCCESS);

    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatus,
                        Buffer,
                        TooLargeDataSize,
                        &ByteOffset,
                        NULL);
    ok_hex(Status, STATUS_SUCCESS);

    DispositionInfo.DeleteFile = TRUE;
    Status = NtSetInformationFile(FileHandle,
                                  &IoStatus,
                                  &DispositionInfo,
                                  sizeof(DispositionInfo),
                                  FileDispositionInformation);
    ok_hex(Status, STATUS_SUCCESS);
    Status = NtClose(FileHandle);
    ok_hex(Status, STATUS_SUCCESS);

    Status = NtFreeVirtualMemory(NtCurrentProcess(),
                                 &Buffer,
                                 &BufferSize,
                                 MEM_RELEASE);
    ok_hex(Status, STATUS_SUCCESS);
}
