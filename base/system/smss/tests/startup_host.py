#!/usr/bin/env python3
#
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise SMSS and Winlogon startup routines with host-side mocks
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[4]


def extract(path, start, end):
    source = (ROOT / path).read_text()
    begin = source.index(start)
    return source[begin:source.index(end, begin)]


def run(name, preamble, implementation, cases):
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory) / "test.c"
        binary = Path(directory) / "test"
        source.write_text(preamble + implementation + cases)
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
            "-fshort-wchar", "-fsanitize=undefined", "-fno-sanitize-recover=all",
            str(source), "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)
    print(name + ": passed")


COMMON = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#define IN
#define OUT
#define NTAPI
#define TRUE 1
#define FALSE 0
typedef uint32_t ULONG, *PULONG;
typedef uint16_t USHORT;
typedef int NTSTATUS, BOOLEAN;
typedef void VOID;
typedef void *HANDLE;
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_NO_MEMORY (-2)
#define STATUS_NAME_TOO_LONG (-3)
#define STATUS_NOT_FOUND (-4)
#define STATUS_ACCESS_DENIED (-5)
#define STATUS_DELETE_PENDING (-6)
#define STATUS_INSUFFICIENT_RESOURCES (-7)
static int allocation_fails;
#define RtlAllocateHeap(heap, flags, size) (allocation_fails ? NULL : malloc(size))
#define RtlFreeHeap(heap, flags, mem) free(mem)
"""

run("SMSS counted UTF-16 tokens", COMMON + r"""
typedef wchar_t WCHAR, *PWCHAR;
typedef struct { USHORT Length, MaximumLength; PWCHAR Buffer; } UNICODE_STRING, *PUNICODE_STRING;
#define MAXUSHORT UINT16_MAX
#define UNICODE_NULL ((WCHAR)0)
#define RtlCopyMemory memcpy
#define RtlInitUnicodeString(token, ignored) memset(token, 0, sizeof(*(token)))
#define INPUT(s) {sizeof(s) - sizeof(WCHAR), sizeof(s), (PWCHAR)(s)}
_Static_assert(sizeof(WCHAR) == 2, "NT strings use UTF-16");
""", extract("base/system/smss/smutil.c", "NTSTATUS\nNTAPI\nSmpParseToken", "NTSTATUS\nNTAPI\nSmpParseCommandLine"), r"""
int main(void)
{
    UNICODE_STRING token, input = INPUT(L"  \"C:\\Program Files\\test.exe\"  /x /y");
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_SUCCESS);
    assert(token.Length == sizeof(L"C:\\Program Files\\test.exe") - 2);
    assert(!memcmp(token.Buffer, L"C:\\Program Files\\test.exe", token.MaximumLength));
    free(token.Buffer);
    assert(SmpParseToken(&input, TRUE, &token) == STATUS_SUCCESS);
    assert(token.Length == sizeof(L"/x /y") - 2);
    assert(!memcmp(token.Buffer, L"/x /y", token.MaximumLength));
    assert(input.Length == 0);
    free(token.Buffer);

    input = (UNICODE_STRING) INPUT(L"   ");
    assert(SmpParseToken(&input, TRUE, &token) == STATUS_SUCCESS);
    assert(!token.Buffer && !input.Length);
    input = (UNICODE_STRING) INPUT(L"\"unterminated");
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_INVALID_PARAMETER);
    input = (UNICODE_STRING) INPUT(L"\"a\"b");
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_INVALID_PARAMETER);
    input = (UNICODE_STRING) INPUT(L"ab");
    input.Length = 3;
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_INVALID_PARAMETER);
    input = (UNICODE_STRING) INPUT(L"ab");
    allocation_fails = 1;
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_NO_MEMORY);
    assert(input.Length == 4 && !token.Buffer);
    allocation_fails = 0;
    WCHAR *large = malloc(65534);
    assert(large);
    for (size_t i = 0; i < 32767; ++i) large[i] = L'x';
    input = (UNICODE_STRING){65534, 65534, large};
    assert(SmpParseToken(&input, FALSE, &token) == STATUS_NAME_TOO_LONG);
    free(large);
    return 0;
}
""")

run("SMSS session ID allocation and ownership", COMMON + r"""
typedef struct list { struct list *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { int ReferenceCount, Terminating; struct { HANDLE UniqueProcess; } ClientId; } SMP_SUBSYSTEM, *PSMP_SUBSYSTEM;
typedef struct { LIST_ENTRY Entry; ULONG SessionId; PSMP_SUBSYSTEM Subsystem, OtherSubsystem; } SMP_SESSION, *PSMP_SESSION;
static int SmpKnownSubSysLock, SmpSessionListLock;
static LIST_ENTRY SmpSessionListHead = {&SmpSessionListHead, &SmpSessionListHead};
static ULONG SmpNextSessionId;
static BOOLEAN SmpNextSessionIdScanMode;
#define CONTAINING_RECORD(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
static void RtlEnterCriticalSection(int *p) { assert(!*p); ++*p; }
static void RtlLeaveCriticalSection(int *p) { assert(*p == 1); --*p; }
static void SmpDereferenceSubsystem(PSMP_SUBSYSTEM s) { assert(!SmpSessionListLock); --s->ReferenceCount; }
static void RemoveEntryList(PLIST_ENTRY p) { p->Blink->Flink = p->Flink; p->Flink->Blink = p->Blink; }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY p) { p->Flink = h; p->Blink = h->Blink; h->Blink->Flink = p; h->Blink = p; }
""", extract("base/system/smss/smsessn.c", "PSMP_SESSION\nNTAPI\nSmpSessionIdToSession", "NTSTATUS\nNTAPI\nSmpGetProcessMuSessionId"), r"""
int main(void)
{
    SMP_SUBSYSTEM a = {1, 0, {(HANDLE)1}}, b = {1, 0, {(HANDLE)2}};
    ULONG id = 99;
    allocation_fails = 1;
    assert(SmpAllocateSessionId(&a, &b, &id) == STATUS_NO_MEMORY && id == 0);
    assert(a.ReferenceCount == 1 && b.ReferenceCount == 1);
    allocation_fails = 0;
    assert(SmpAllocateSessionId(&a, &b, &id) == STATUS_SUCCESS && id == 1);
    assert(a.ReferenceCount == 2 && b.ReferenceCount == 2);
    assert(SmpAllocateSessionId(&a, NULL, &id) == STATUS_SUCCESS && id == 2);
    SmpNextSessionId = UINT32_MAX;
    assert(SmpAllocateSessionId(&a, NULL, &id) == STATUS_SUCCESS && id == UINT32_MAX);
    assert(SmpAllocateSessionId(&a, NULL, &id) == STATUS_SUCCESS && id == 3);
    assert(SmpCompleteSession(1, &b, (HANDLE)2) == STATUS_ACCESS_DENIED);
    assert(SmpCompleteSession(1, &a, (HANDLE)2) == STATUS_ACCESS_DENIED);
    assert(SmpCompleteSession(1, &a, (HANDLE)1) == STATUS_SUCCESS);
    assert(SmpCompleteSession(1, &a, (HANDLE)1) == STATUS_NOT_FOUND);
    SmpDeleteSession(2); SmpDeleteSession(UINT32_MAX); SmpDeleteSession(3);
    assert(a.ReferenceCount == 1 && b.ReferenceCount == 1);
    b.Terminating = TRUE;
    assert(SmpAllocateSessionId(&a, &b, &id) == STATUS_DELETE_PENDING && !id);
    return 0;
}
""")

run("WINLOGON bounded service readiness", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef void VOID;
typedef uint32_t DWORD;
typedef int BOOL;
typedef void *HANDLE;
#define FALSE 0
#define TRUE 1
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED UINT32_MAX
#define SYNCHRONIZE 0x100000u
#define ERROR_FILE_NOT_FOUND 2u
#define WL_LSA_READY_TIMEOUT 120000u
#define ARRAYSIZE(a) (sizeof(a)/sizeof(*(a)))
#define min(a,b) ((a) < (b) ? (a) : (b))
#define ERR(...) ((void)0)
static DWORD tick, multi_result, service_result, lsa_result, event_result, remaining, last_error;
static unsigned retries, opens, closes;
static DWORD GetTickCount(void) { return tick; }
static DWORD GetLastError(void) { return last_error; }
static void Sleep(DWORD ms) { assert(ms <= 250u); tick += ms; }
static HANDLE OpenEventW(DWORD access, BOOL inherit, const wchar_t *name)
{
    assert(access == SYNCHRONIZE && !inherit);
    assert(!memcmp(name, L"Global\\LSA_RPC_SERVER_ACTIVE", sizeof(L"Global\\LSA_RPC_SERVER_ACTIVE")));
    ++opens;
    return opens > retries ? (HANDLE)3 : NULL;
}
static DWORD WaitForMultipleObjects(DWORD count, HANDLE *h, BOOL all, DWORD timeout)
{
    assert(count == 3 && !all && timeout == WL_LSA_READY_TIMEOUT);
    assert(h[0] == (HANDLE)1 && h[1] == (HANDLE)2 && h[2] == (HANDLE)3);
    return multi_result;
}
static DWORD WaitForSingleObject(HANDLE h, DWORD timeout)
{
    if (h == (HANDLE)1) { assert(!timeout); return service_result; }
    if (h == (HANDLE)2) { assert(!timeout); return lsa_result; }
    assert(h == (HANDLE)3);
    remaining = timeout;
    return event_result;
}
static void CloseHandle(HANDLE h) { assert(h == (HANDLE)3); ++closes; }
""", extract("base/system/winlogon/winlogon.c", "static BOOL\nWaitForSystemServices", "static\nVOID\nUpdateTcpIpInformation"), r"""
int main(void)
{
    multi_result = WAIT_OBJECT_0 + 2;
    service_result = lsa_result = WAIT_TIMEOUT;
    assert(WaitForSystemServices((HANDLE)3, (HANDLE)1, (HANDLE)2));
    lsa_result = WAIT_OBJECT_0;
    assert(!WaitForSystemServices((HANDLE)3, (HANDLE)1, (HANDLE)2));
    multi_result = WAIT_OBJECT_0;
    assert(!WaitForSystemServices((HANDLE)3, (HANDLE)1, (HANDLE)2));
    multi_result = WAIT_TIMEOUT;
    assert(!WaitForSystemServices((HANDLE)3, (HANDLE)1, (HANDLE)2));

    tick = UINT32_MAX - 100; retries = 3; last_error = ERROR_FILE_NOT_FOUND;
    event_result = WAIT_OBJECT_0;
    assert(WaitForLsass() && remaining == 119250 && closes == 1);
    opens = 0; retries = 1000;
    DWORD started = tick;
    assert(!WaitForLsass() && tick - started == WL_LSA_READY_TIMEOUT && closes == 1);
    opens = 0; last_error = 5;
    assert(!WaitForLsass() && opens == 1);
    opens = 0; retries = 0; event_result = WAIT_TIMEOUT;
    assert(!WaitForLsass() && remaining == WL_LSA_READY_TIMEOUT && closes == 2);
    return 0;
}
""")

run("SMSS LPC request length and API validation", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef int NTSTATUS;
#define STATUS_SUCCESS 0
#define STATUS_INFO_LENGTH_MISMATCH (-1)
#define STATUS_NOT_IMPLEMENTED (-2)
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define RTL_NUMBER_OF(a) (sizeof(a)/sizeof(*(a)))
/* Mock the wire layout, including the 64-bit PORT_MESSAGE prefix. */
typedef struct {
    union { struct { int16_t DataLength, TotalLength; } s1; uint32_t Length; } u1;
    uint32_t Type;
    uint64_t rest[4];
} PORT_MESSAGE;
typedef struct { uint32_t id, status; } SM_SESSION_COMPLETE_MSG;
typedef struct { uint64_t data[14]; } SM_EXEC_PGM_MSG;
typedef struct { uint32_t length; uint16_t buffer[32]; } SM_LOAD_DEFERED_SUBSYSTEM_MSG;
typedef struct { uint32_t id, length; uint16_t buffer[128]; uint64_t handles[2]; } SM_START_CSR_MSG;
typedef struct { uint32_t id; } SM_STOP_CSR_MSG;
typedef struct {
    PORT_MESSAGE h;
    int ApiNumber;
    NTSTATUS ReturnValue;
    union { SM_SESSION_COMPLETE_MSG complete; SM_EXEC_PGM_MSG exec;
            SM_LOAD_DEFERED_SUBSYSTEM_MSG deferred; SM_START_CSR_MSG start;
            SM_STOP_CSR_MSG stop; } u;
} SM_API_MSG;
_Static_assert(sizeof(SM_API_MSG) == 0x148, "64-bit SM message size");
""", extract("base/system/smss/smloop.c", "static NTSTATUS\nSmpValidateApiMessage", "#if DBG"), r"""
int main(void)
{
    SM_API_MSG msg = {0};
    msg.h.u1.s1.TotalLength = sizeof(msg);
    msg.h.u1.s1.DataLength = 8 + sizeof(SM_SESSION_COMPLETE_MSG);
    msg.ApiNumber = 1;
    assert(SmpValidateApiMessage(&msg) == STATUS_SUCCESS);
    --msg.h.u1.s1.DataLength;
    assert(SmpValidateApiMessage(&msg) == STATUS_INFO_LENGTH_MISMATCH);
    msg.h.u1.s1.DataLength = 8;
    msg.ApiNumber = -1;
    assert(SmpValidateApiMessage(&msg) == STATUS_NOT_IMPLEMENTED);
    msg.ApiNumber = 7;
    assert(SmpValidateApiMessage(&msg) == STATUS_NOT_IMPLEMENTED);
    msg.ApiNumber = 5;
    msg.h.u1.s1.DataLength = 8 + sizeof(SM_START_CSR_MSG);
    assert(SmpValidateApiMessage(&msg) == STATUS_SUCCESS);
    --msg.h.u1.s1.TotalLength;
    assert(SmpValidateApiMessage(&msg) == STATUS_INFO_LENGTH_MISMATCH);
    msg.h.u1.s1.TotalLength = sizeof(msg) + 1;
    assert(SmpValidateApiMessage(&msg) == STATUS_INFO_LENGTH_MISMATCH);
    msg.h.u1.s1.TotalLength = 0;
    assert(SmpValidateApiMessage(&msg) == STATUS_INFO_LENGTH_MISMATCH);
    return 0;
}
""")
