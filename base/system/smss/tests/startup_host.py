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
""", extract("base/system/winlogon/winlogon.c", "static BOOL\nWaitForSystemServices", "/* Registry lengths are byte counts"), r"""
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

run("WINLOGON selected control set boot acceptance", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef void VOID;
typedef void *HKEY;
typedef unsigned char *LPBYTE;
typedef uint32_t DWORD;
typedef int32_t LONG, NTSTATUS;
#define HKEY_LOCAL_MACHINE ((HKEY)1)
#define KEY_QUERY_VALUE 1u
#define ERROR_SUCCESS 0
#define REG_DWORD 4u
#define NT_SUCCESS(s) ((s) >= 0)
#define CM_BOOT_FLAG_ACCEPTED 2u
#define CM_BOOT_FLAG_MAX (CM_BOOT_FLAG_ACCEPTED + 999u)
static DWORD current = 1, type = REG_DWORD, length = sizeof(DWORD);
static LONG open_error, query_error;
static NTSTATUS boot_status;
static unsigned calls, closes, errors;
static DWORD accepted_flag;
static void LogError(const char *format, ...) { (void)format; ++errors; }
#define ERR(...) LogError(__VA_ARGS__)
static LONG RegOpenKeyExW(HKEY root, const wchar_t *path, DWORD options,
                         DWORD access, HKEY *key)
{
    assert(root == HKEY_LOCAL_MACHINE && !options && access == KEY_QUERY_VALUE);
    assert(!memcmp(path, L"SYSTEM\\Select", sizeof(L"SYSTEM\\Select")));
    if (!open_error) *key = (HKEY)2;
    return open_error;
}
static LONG RegQueryValueExW(HKEY key, const wchar_t *name, void *reserved,
                            DWORD *value_type, LPBYTE data, DWORD *size)
{
    assert(key == (HKEY)2 && !reserved && *size == sizeof(DWORD));
    assert(!memcmp(name, L"Current", sizeof(L"Current")));
    if (!query_error)
    {
        *value_type = type;
        memcpy(data, &current, sizeof(current));
        *size = length;
    }
    return query_error;
}
static LONG RegCloseKey(HKEY key) { assert(key == (HKEY)2); ++closes; return 0; }
static NTSTATUS NtInitializeRegistry(DWORD flag)
{
    accepted_flag = flag;
    ++calls;
    return boot_status;
}
""", extract("base/system/winlogon/winlogon.c", "static VOID\nWlAcceptBoot", "int\nWINAPI\nWinMain"), r"""
int main(void)
{
    WlAcceptBoot();
    assert(calls == 1 && accepted_flag == 3 && closes == 1 && !errors);
    current = 2;
    WlAcceptBoot();
    assert(calls == 2 && accepted_flag == 4 && closes == 2 && !errors);
    current = 999;
    WlAcceptBoot();
    assert(calls == 3 && accepted_flag == CM_BOOT_FLAG_MAX && closes == 3 && !errors);

    current = 0; WlAcceptBoot();
    current = 1000; WlAcceptBoot();
    current = 1; type = 1; WlAcceptBoot();
    type = REG_DWORD; length = 2; WlAcceptBoot();
    length = sizeof(DWORD); query_error = 5; WlAcceptBoot();
    assert(calls == 3 && closes == 8 && errors == 5);

    query_error = 0; open_error = 5; WlAcceptBoot();
    assert(calls == 3 && closes == 8 && errors == 6);

    open_error = 0; boot_status = -1; WlAcceptBoot();
    assert(calls == 4 && accepted_flag == 3 && closes == 9 && errors == 7);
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

run("CSRSS boot-only default hard-error registration", r"""
#include <assert.h>
#include <stdint.h>
typedef uint32_t ULONG;
typedef void VOID, *HANDLE;
typedef int NTSTATUS;
#define STATUS_ACCESS_DENIED (-1)
#define STATUS_SUCCESS 0
static ULONG SessionId;
static HANDLE CsrApiPort = (HANDLE)1;
static int registrations;
static NTSTATUS result;
static NTSTATUS NtSetDefaultHardErrorPort(HANDLE port)
{
    assert(port == CsrApiPort);
    ++registrations;
    return result;
}
""", extract("subsystems/csr/csrsrv/init.c", "static NTSTATUS\nCsrRegisterDefaultHardErrorPort", "/* PUBLIC FUNCTIONS"), r"""
int main(void)
{
    SessionId = 0;
    result = STATUS_ACCESS_DENIED;
    assert(CsrRegisterDefaultHardErrorPort() == result && registrations == 1);
    result = STATUS_SUCCESS;
    assert(CsrRegisterDefaultHardErrorPort() == result && registrations == 2);
    SessionId = 1;
    result = STATUS_ACCESS_DENIED;
    assert(CsrRegisterDefaultHardErrorPort() == STATUS_SUCCESS && registrations == 2);
    SessionId = 99;
    assert(CsrRegisterDefaultHardErrorPort() == STATUS_SUCCESS && registrations == 2);
    return 0;
}
""")

run("USERINIT bounded registry shell strings", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef int BOOL;
typedef uint32_t DWORD;
typedef wchar_t WCHAR, *PWSTR;
#define TRUE 1
#define FALSE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define UNICODE_NULL ((WCHAR)0)
""", extract("base/system/userinit/userinit.c", "static BOOL\nValidateShellValue", "static BOOL\nGetShell"), r"""
int main(void)
{
    WCHAR text[4] = { 'a', 'b', 'c', 'd' };
    assert(!ValidateShellValue(REG_SZ, sizeof(text), text, 4));
    assert(ValidateShellValue(REG_EXPAND_SZ, 3 * sizeof(WCHAR), text, 4));
    assert(text[3] == 0);
    assert(ValidateShellValue(REG_SZ, sizeof(text), text, 4));
    assert(!ValidateShellValue(REG_SZ, 3, text, 4));
    assert(!ValidateShellValue(REG_SZ, 10, text, 4));
    assert(!ValidateShellValue(3, sizeof(text), text, 4));
    assert(!ValidateShellValue(REG_SZ, 0, text, 4));
    text[0] = 0;
    assert(!ValidateShellValue(REG_SZ, sizeof(text), text, 4));
    return 0;
}
""")

run("WINLOGON quoted Userinit command list", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef wchar_t WCHAR, *PWSTR;
typedef uint32_t ULONG;
typedef int BOOL;
typedef void *PWLSESSION, *PVOID;
#define TRUE 1
#define FALSE 0
#define UNICODE_NULL ((WCHAR)0)
static unsigned count, fail_at;
static const WCHAR *expected[3];
static BOOL WlStartUserProcess(PWLSESSION session, PWSTR command, PVOID env)
{
    const WCHAR *want = expected[count];
    assert(session == (PWLSESSION)1 && env == (PVOID)2 && want);
    while (*want) assert(*command++ == *want++);
    assert(!*command);
    ++count;
    return count != fail_at;
}
""", extract("base/system/winlogon/credential.c", "static PWSTR\nWlScanUserinitCommand", "BOOL\nWlStartUserinit"), r"""
int main(void)
{
    WCHAR commands[] = L"  \"C:\\Program Files\\a,b.exe\" /x, ,\tuserinit.exe  ,";
    expected[0] = L"\"C:\\Program Files\\a,b.exe\" /x";
    expected[1] = L"userinit.exe";
    assert(WlRunUserinitCommands((PWLSESSION)1, commands, (PVOID)2) && count == 2);

    WCHAR malformed[] = L"userinit.exe,\"broken";
    count = 0;
    assert(!WlRunUserinitCommands((PWLSESSION)1, malformed, (PVOID)2) && !count);

    WCHAR empty[] = L" ,\t, ";
    assert(!WlRunUserinitCommands((PWLSESSION)1, empty, (PVOID)2) && !count);

    WCHAR escaped[] = L"userinit.exe \\\"literal\\\",second.exe";
    expected[0] = L"userinit.exe \\\"literal\\\"";
    expected[1] = L"second.exe";
    fail_at = 2;
    assert(!WlRunUserinitCommands((PWLSESSION)1, escaped, (PVOID)2) && count == 2);
    return 0;
}
""")

run("CMLIB registry value repair counter and bounds", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint32_t ULONG, *PULONG;
typedef uint16_t USHORT;
typedef int BOOLEAN;
#define TRUE 1
#define FALSE 0
#define _In_
#define _Out_
#define _Inout_
#define PAGED_CODE()
#define ASSERT assert
#define DPRINT1(...) ((void)0)
#define ASSERT_VALUE_BIG(h,s) ((void)(h), (void)(s))
#define FIELD_OFFSET(t,m) offsetof(t,m)
#define HCELL_NIL UINT32_MAX
typedef ULONG HCELL_INDEX, CM_CHECK_REGISTRY_STATUS;
typedef void *PHHIVE;
typedef struct { USHORT Signature, NameLength; ULONG DataLength, Data; uint16_t Name[1]; } CM_KEY_VALUE;
typedef union { struct { union { HCELL_INDEX KeyList[8]; CM_KEY_VALUE KeyValue; struct { struct { ULONG Count; HCELL_INDEX List; } ValueList; } KeyNode; } u; }; } CELL_DATA, *PCELL_DATA;
enum {
    CM_CHECK_REGISTRY_GOOD, CM_CHECK_REGISTRY_VALUE_CELL_NIL,
    CM_CHECK_REGISTRY_VALUE_CELL_UNALLOCATED, CM_CHECK_REGISTRY_VALUE_CELL_DATA_NOT_FOUND,
    CM_CHECK_REGISTRY_VALUE_CELL_SIZE_NOT_SANE, CM_CHECK_REGISTRY_CORRUPT_VALUE_DATA,
    CM_CHECK_REGISTRY_DATA_CELL_NOT_ALLOCATED, CM_CHECK_REGISTRY_BAD_KEY_VALUE_SIGNATURE,
    CM_CHECK_REGISTRY_VALUE_LIST_UNALLOCATED, CM_CHECK_REGISTRY_VALUE_LIST_DATA_NOT_FOUND,
    CM_CHECK_REGISTRY_VALUE_LIST_SIZE_NOT_SANE
};
#define CM_CHECK_REGISTRY_SUCCESS(s) ((s) == CM_CHECK_REGISTRY_GOOD)
#define CM_KEY_VALUE_SIGNATURE 0x6b76
static CELL_DATA list, value;
static ULONG value_size, count;
static BOOLEAN HvIsCellAllocated(PHHIVE h, HCELL_INDEX c) { (void)h; return c == 1 || c == 2; }
static PCELL_DATA HvGetCell(PHHIVE h, HCELL_INDEX c) { (void)h; return c == 1 ? &list : c == 2 ? &value : NULL; }
static ULONG HvGetCellSize(PHHIVE h, PCELL_DATA c) { (void)h; return c == &list ? sizeof(list.u.KeyList) : value_size; }
static BOOLEAN CmpIsKeyValueSmall(PULONG size, ULONG length) { *size = length & 0x7fffffffu; return length >> 31; }
static BOOLEAN CmpRepairValueListCount(PHHIVE h, HCELL_INDEX cell, ULONG index, PCELL_DATA data, BOOLEAN fix)
{
    (void)h; (void)cell;
    if (!fix) return FALSE;
    assert(index < count);
    memmove(&data->u.KeyList[index], &data->u.KeyList[index + 1], (--count - index) * sizeof(HCELL_INDEX));
    return TRUE;
}
""", extract("sdk/lib/cmlib/cmcheck.c", "static\nCM_CHECK_REGISTRY_STATUS\nCmpValidateValueListByCount", "/**\n * @brief\n * Validates the subkeys list"), r"""
int main(void)
{
    struct { ULONG removed, canary; } result = { 0, 0x12345678 };
    count = 3;
    list.u.KeyList[0] = HCELL_NIL;
    list.u.KeyList[1] = HCELL_NIL;
    list.u.KeyList[2] = 2;
    value.u.KeyValue.Signature = CM_KEY_VALUE_SIGNATURE;
    value.u.KeyValue.DataLength = 0x80000000u;
    value_size = sizeof(value.u.KeyValue);
    assert(CmpValidateValueListByCount(NULL, 3, count, &list, &result.removed, TRUE) == CM_CHECK_REGISTRY_GOOD);
    assert(result.removed == 2 && result.canary == 0x12345678 && count == 1 && list.u.KeyList[0] == 2);

    value_size = 2;
    assert(CmpValidateValueListByCount(NULL, 3, 1, &list, &result.removed, FALSE) == CM_CHECK_REGISTRY_VALUE_CELL_SIZE_NOT_SANE);
    CELL_DATA node = {0};
    node.u.KeyNode.ValueList.Count = 0x40000000u;
    node.u.KeyNode.ValueList.List = 1;
    assert(CmpValidateValueList(NULL, 3, &node, FALSE) == CM_CHECK_REGISTRY_VALUE_LIST_SIZE_NOT_SANE);
    return 0;
}
""")

run("CM bounded boot-driver group ordering", r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef wchar_t WCHAR, *PWCHAR;
typedef uint16_t USHORT;
typedef int BOOLEAN;
#define TRUE 1
#define FALSE 0
#define UNICODE_NULL ((WCHAR)0)
#define CODE_SEG(s)
#define _In_
#define _Inout_
typedef struct { USHORT Length, MaximumLength; PWCHAR Buffer; } UNICODE_STRING, *PCUNICODE_STRING;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { struct { LIST_ENTRY Link; } ListEntry; UNICODE_STRING Group; } BOOT_DRIVER_NODE, *PBOOT_DRIVER_NODE;
#define CONTAINING_RECORD(p,t,m) ((t*)((char*)(p) - offsetof(t,m)))
static void RemoveEntryList(PLIST_ENTRY p) { p->Blink->Flink=p->Flink; p->Flink->Blink=p->Blink; }
static void InsertHeadList(PLIST_ENTRY h, PLIST_ENTRY p) { p->Flink=h->Flink; p->Blink=h; h->Flink->Blink=p; h->Flink=p; }
static BOOLEAN RtlEqualUnicodeString(PCUNICODE_STRING a, PCUNICODE_STRING b, BOOLEAN insensitive)
{ (void)insensitive; return a->Length==b->Length && !memcmp(a->Buffer,b->Buffer,a->Length); }
""", extract("ntoskrnl/config/cmboot.c", "static\nBOOLEAN\nCmpDoSort(", "/**"), r"""
#define STR(s) {sizeof(s)-sizeof(WCHAR),sizeof(s),(PWCHAR)(s)}
int main(void)
{
    LIST_ENTRY head = {&head,&head};
    BOOT_DRIVER_NODE a = {.Group=STR(L"A")}, b = {.Group=STR(L"B")}, other = {.Group=STR(L"Other")};
    InsertHeadList(&head,&a.ListEntry.Link);
    InsertHeadList(&head,&b.ListEntry.Link);
    InsertHeadList(&head,&other.ListEntry.Link);
    WCHAR order[] = {L'A',0,L'B',0};
    UNICODE_STRING list = {sizeof(order),sizeof(order),order};
    assert(CmpDoSort(&head,&list));
    assert(head.Flink==&a.ListEntry.Link && a.ListEntry.Link.Flink==&b.ListEntry.Link);
    WCHAR single[] = {L'B'};
    list = (UNICODE_STRING){sizeof(single),sizeof(single),single};
    assert(CmpDoSort(&head,&list) && head.Flink==&b.ListEntry.Link);
    list = (UNICODE_STRING){0,0,NULL}; assert(CmpDoSort(&head,&list));
    list = (UNICODE_STRING){2,2,NULL}; assert(!CmpDoSort(&head,&list));
    list = (UNICODE_STRING){1,2,single}; assert(!CmpDoSort(&head,&list));
    return 0;
}
""")

run("CMLIB registry value data length validation", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef uint32_t ULONG, *PULONG, HCELL_INDEX, *PHCELL_INDEX;
typedef int32_t LONG;
typedef int BOOLEAN, *PBOOLEAN;
typedef void *PVOID, *PHHIVE;
typedef struct { ULONG Signature, DataLength, Data; } CM_KEY_VALUE, *PCM_KEY_VALUE;
#define IN
#define OUT
#define NTAPI
#define PAGED_CODE()
#define ASSERT assert
#define TRUE 1
#define FALSE 0
#define HCELL_NIL UINT32_MAX
#define CM_KEY_VALUE_SIGNATURE 0x6b76
static ULONG payload[2];
static unsigned gets, releases;
static LONG cell_size = sizeof(payload);
static BOOLEAN CmpIsKeyValueSmall(PULONG length, ULONG data)
{ *length=data&0x7fffffffu; return data>>31; }
static BOOLEAN CmpIsKeyValueBig(PHHIVE hive, ULONG n) { (void)hive; return n>16344; }
static BOOLEAN HvIsCellAllocated(PHHIVE hive, HCELL_INDEX c) { (void)hive; return c==1; }
static PVOID HvGetCell(PHHIVE hive, HCELL_INDEX c) { (void)hive; assert(c==1); ++gets; return payload; }
static LONG HvGetCellSize(PHHIVE hive, PVOID cell) { (void)hive; assert(cell==payload); return cell_size; }
static void HvReleaseCell(PHHIVE hive, HCELL_INDEX c) { (void)hive; assert(c==1); ++releases; }
""", extract("sdk/lib/cmlib/cmvalue.c", "BOOLEAN\nNTAPI\nCmpGetValueData(", "/*\n * NOTE: This function doesn't support"), r"""
int main(void)
{
    CM_KEY_VALUE value={CM_KEY_VALUE_SIGNATURE,0x80000004u,42};
    ULONG len; PVOID buf; BOOLEAN allocated; HCELL_INDEX release;
    assert(CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release));
    assert(len==4 && buf==&value.Data && !allocated && release==HCELL_NIL);
    value.DataLength=0x80000005u;
    assert(!CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && !buf);
    value.DataLength=0; value.Data=HCELL_NIL;
    assert(CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && !len);
    value.DataLength=8;
    assert(!CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && !gets);
    value.Data=1;
    assert(CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && buf==payload && release==1);
    value.DataLength=9;
    assert(!CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && !buf && releases==1);
    cell_size=-4; value.DataLength=8;
    assert(!CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && releases==2);
    value.DataLength=20000;
    assert(!CmpGetValueData(NULL,&value,&len,&buf,&allocated,&release) && gets==3);
    return 0;
}
""")

run("WINLOGON independent TCP/IP registry string lengths", r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef wchar_t WCHAR, *PWSTR;
typedef const WCHAR *PCWSTR;
typedef void VOID;
typedef int HKEY;
typedef unsigned char *LPBYTE;
#define REG_SZ 1u
#define ERROR_SUCCESS 0
#define MAXUSHORT UINT16_MAX
#define UNICODE_NULL ((WCHAR)0)
#define ERR(...) ((void)0)
#define HeapAlloc(h,f,n) malloc(n)
#define HeapFree(h,f,p) free(p)
static DWORD size, next_size, type=REG_SZ, next_type=REG_SZ, written;
static unsigned allocations, writes;
static WCHAR data[] = {L'a',L'b',L'c',0};
static LONG RegQueryValueExW(HKEY key, PCWSTR name, void *reserved, DWORD *outtype, LPBYTE out, DWORD *n)
{
    (void)key; (void)name; (void)reserved;
    if (!out) { *n=size; *outtype=type; return 0; }
    ++allocations;
    if (next_size<=*n && next_size<=sizeof(data)) memcpy(out,data,next_size);
    *n=next_size; *outtype=next_type; return 0;
}
static LONG RegSetValueExW(HKEY key, PCWSTR name, DWORD res, DWORD t, LPBYTE out, DWORD n)
{
    (void)key; (void)name; assert(!res && t==REG_SZ && n>=2);
    assert(((PWSTR)out)[n/sizeof(WCHAR)-1]==0);
    written=n; ++writes; return 0;
}
""", extract("base/system/winlogon/winlogon.c", "static VOID\nWlCopyTcpIpString", "static VOID\nUpdateTcpIpInformation"), r"""
int main(void)
{
    size=next_size=sizeof(data)-2;
    WlCopyTcpIpString(1,L"NV Hostname",L"Hostname");
    assert(writes==1 && written==sizeof(data));
    size=next_size=sizeof(data);
    WlCopyTcpIpString(1,L"NV Domain",L"Domain");
    assert(writes==2 && written==sizeof(data));
    next_size=size+2;
    WlCopyTcpIpString(1,L"NV Domain",L"Domain");
    assert(writes==2);
    size=3; WlCopyTcpIpString(1,L"NV Domain",L"Domain");
    assert(allocations==3);
    size=next_size=sizeof(data); next_type=4;
    WlCopyTcpIpString(1,L"NV Domain",L"Domain");
    assert(writes==2);
    return 0;
}
""")
