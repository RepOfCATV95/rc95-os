/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Host regression tests for the private WOW64 thunk layouts
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <reactos/rc95wow64.h>
#include "../syscall.h"
#include "../imports.h"

_Static_assert(sizeof(RC95_WOW64_MESSAGE32) == 24, "guest header");
_Static_assert(sizeof(RC95_WOW64_MESSAGE64) == 40, "native header");
_Static_assert(offsetof(RC95_WOW64_MESSAGE64, ProcessId) == 8, "native client ID");
_Static_assert(offsetof(RC95_WOW64_MESSAGE64, ViewOrCallback) == 32, "native view");
_Static_assert(sizeof(RC95_WOW64_ATTRIBUTES32) == 28, "attributes");
_Static_assert(sizeof(RC95_WOW64_OBJECT32) == 24, "object");
_Static_assert(sizeof(RC95_WOW64_PORT32) == 44, "port");

/* Test every ALPC service, including the new ABI-16 extensions, against
 * the same ordinal table used to assemble native and guest NTDLL stubs. */
static void TestAlpcServiceRoutes(void)
{
    static const struct {
        const char *Name;
        unsigned Ordinal, ArgumentCount;
    } Services[] = {
#define SVC_(name, arguments) {"Nt" #name, WowX86Nt##name, arguments},
#include "../../../../ntoskrnl/include/sysfuncs.h"
#undef SVC_
    };
    unsigned count = 0;
    size_t i, j;
    for (i = 0; i < sizeof(Services) / sizeof(Services[0]); ++i)
    {
        unsigned operation, matches = 0;
        const char *name = Services[i].Name;
        if (strncmp(name, "NtAlpc", 6) && strncmp(name, "NtRc95Alpc", 10))
            continue;
        operation = WowX86Service(Services[i].Ordinal);
        assert(operation && Rc95Wow64ArgumentCount(operation) == Services[i].ArgumentCount);
        for (j = 0; j < WOW_IMPORT_COUNT; ++j)
        {
            if (!strcmp(WowImports[j].Module, "ntdll.dll") &&
                !strcmp(WowImports[j].Name, name))
            {
                assert(WowImports[j].Operation == operation);
                ++matches;
            }
        }
        assert(matches == 1);
        ++count;
    }
    assert(count >= 40);
}

int main(void)
{
    RC95_WOW64_MESSAGE32 Guest = {0}, Roundtrip;
    RC95_WOW64_MESSAGE64 Native;
    uint32_t Required;
    unsigned Data, Padding;

    TestAlpcServiceRoutes();

    {
        RC95_ALPC_QUEUE_INFORMATION q = {0, 0, RC95_ALPC_QUEUE_MESSAGES, RC95_ALPC_QUEUE_BYTES};
        assert(sizeof(q) == 16);
        assert(Rc95AlpcQueueValidLimits(&q, 0));
        assert(Rc95AlpcQueueCanCharge(&q, RC95_ALPC_QUEUE_BYTES));
        assert(!Rc95AlpcQueueCanCharge(&q, SIZE_MAX));
        q.QueuedMessages = q.MessageLimit;
        assert(!Rc95AlpcQueueCanCharge(&q, 1));
        q.QueuedMessages = 1;
        q.QueuedNativeBytes = q.NativeByteLimit;
        assert(!Rc95AlpcQueueCanCharge(&q, 1));
        q.QueuedNativeBytes++;
        assert(!Rc95AlpcQueueCanCharge(&q, 0));
        assert(!Rc95AlpcQueueValidLimits(&q, 1));
        q.QueuedMessages = q.QueuedNativeBytes = 0;
        q.MessageLimit = RC95_ALPC_LISTENER_MESSAGES;
        q.NativeByteLimit = RC95_ALPC_LISTENER_BYTES;
        assert(Rc95AlpcQueueValidLimits(&q, 1));
        assert(!Rc95AlpcQueueValidLimits(&q, 0));
        q.MessageLimit = 0;
        assert(!Rc95AlpcQueueValidLimits(&q, 1));
    }
    assert(Rc95Wow64Handle(0xffffffffu) == UINT64_MAX);
    assert(Rc95Wow64Handle(0xfffffffeu) == UINT64_MAX - 1);
    assert(Rc95Wow64Handle(0x1234u) == 0x1234u);
    assert(Rc95Wow64GuestRange(1, RC95_WOW64_USER_LIMIT));
    assert(Rc95Wow64GuestRange(RC95_WOW64_USER_LIMIT, 1));
    assert(!Rc95Wow64GuestRange(RC95_WOW64_USER_LIMIT, 2));
    assert(!Rc95Wow64GuestRange(0xffffffffu, 1));
    assert(!Rc95Wow64GuestRange(1, SIZE_MAX));
    assert(!Rc95Wow64GuestRange(0, 1));
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcConnect) == 11);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcSendReceive) == 8);
    assert(!Rc95Wow64ArgumentCount(UINT32_MAX));
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AllocateMemory) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCreateSection) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCreateReserve) == 4);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcDeleteReserve) == 3);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64GetLastError) == 0);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CreateThread) == 6);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueueUserApc) == 3);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SleepEx) == 2);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64WinReadFile) == 5);
    assert(WowX86Service(WowX86NtClose) == Rc95Wow64Close);
    assert(WowX86Service(WowX86NtAlpcCreateResourceReserve) == Rc95Wow64AlpcCreateReserve);
    assert(WowX86Service(WowX86NtContinue) == 0);
    assert(WowX86Service(UINT32_MAX) == 0);
    assert(WowImportOffset(WOW_IMPORT_COUNT) <= WOW_GATE_CODE_SIZE);
    assert(Rc95Wow64LastOperation >= 128);
    assert(WowImportOffset(WOW_IMPORT_COUNT) > 4096);
    assert(RC95_WOW64_ABI_VERSION == 16);
    assert(sizeof(RC95_WOW64_SECTION_BASIC32) == 16);
    assert(sizeof(RC95_ALPC_PORT_SECTION_INFO) == 16);
    assert(Rc95Wow64AlpcQueryPortSection == Rc95Wow64WinGetFileSizeEx + 1);
    assert(WowX86Service(WowX86NtRc95AlpcQueryPortSection) == Rc95Wow64AlpcQueryPortSection);
    assert(WowX86Service(WowX86NtRc95AlpcCloseCompletionList) == Rc95Wow64AlpcCloseCompletionList);
    assert(WowX86Service(WowX86NtRc95AlpcMapSectionView) == Rc95Wow64AlpcMapSectionView);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcMapSectionView) == 5);
    assert(WowX86Service(WowX86NtRc95AlpcQuerySectionView) == Rc95Wow64AlpcQuerySectionView);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcQuerySectionView) == 3);
    assert(WowX86Service(WowX86NtRc95AlpcDeleteSectionView) == Rc95Wow64AlpcDeleteSectionView);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcDeleteSectionView) == 2);
    assert(sizeof(RC95_ALPC_VIEW_INFORMATION) == 24);
    assert(WowX86Service(WowX86NtRc95AlpcCreateSecurityContext) == Rc95Wow64AlpcCreateSecurityContext);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCreateSecurityContext) == 2);
    assert(WowX86Service(WowX86NtRc95AlpcQuerySecurityContext) == Rc95Wow64AlpcQuerySecurityContext);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcQuerySecurityContext) == 3);
    assert(WowX86Service(WowX86NtRc95AlpcRevokeSecurityContext) == Rc95Wow64AlpcRevokeSecurityContext);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcRevokeSecurityContext) == 2);
    assert(WowX86Service(WowX86NtRc95AlpcDeleteSecurityContext) == Rc95Wow64AlpcDeleteSecurityContext);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcDeleteSecurityContext) == 2);
    assert(WowX86Service(WowX86NtRc95AlpcSendWithSecurity) == Rc95Wow64AlpcSendWithSecurity);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcSendWithSecurity) == 9);
    assert(sizeof(RC95_ALPC_SECURITY_CONTEXT_INFO) == 16);
    assert(sizeof(RC95_ALPC_ACCEPTED_SECTION_INFO) == 16);
    assert(WowX86Service(WowX86NtRc95AlpcAcceptSectionGrant) == Rc95Wow64AlpcAcceptSectionGrant);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcAcceptSectionGrant) == 4);
    assert(WowX86Service(WowX86NtSignalAndWaitForSingleObject) == Rc95Wow64SignalAndWait);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SignalAndWait) == 4);
    assert(WowX86Service(WowX86NtQuerySystemTime) == Rc95Wow64QuerySystemTime);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QuerySystemTime) == 1);
    assert(WowX86Service(WowX86NtQueryPerformanceCounter) == Rc95Wow64QueryPerformanceCounter);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueryPerformanceCounter) == 2);
    assert(WowX86Service(WowX86NtQueryTimerResolution) == Rc95Wow64QueryTimerResolution);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueryTimerResolution) == 3);
    assert(WowX86Service(WowX86NtSetTimerResolution) == Rc95Wow64SetTimerResolution);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SetTimerResolution) == 3);
    assert(WowX86Service(WowX86NtYieldExecution) == Rc95Wow64YieldExecution);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64YieldExecution) == 0);
    assert(WowX86Service(WowX86NtCreateMutant) == Rc95Wow64CreateMutant);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CreateMutant) == 4);
    assert(WowX86Service(WowX86NtOpenMutant) == Rc95Wow64OpenMutant);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64OpenMutant) == 3);
    assert(WowX86Service(WowX86NtQueryMutant) == Rc95Wow64QueryMutant);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueryMutant) == 5);
    assert(WowX86Service(WowX86NtReleaseMutant) == Rc95Wow64ReleaseMutant);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64ReleaseMutant) == 2);
    assert(WowX86Service(WowX86NtCreateTimer) == Rc95Wow64CreateTimer);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CreateTimer) == 4);
    assert(WowX86Service(WowX86NtOpenTimer) == Rc95Wow64OpenTimer);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64OpenTimer) == 3);
    assert(WowX86Service(WowX86NtQueryTimer) == Rc95Wow64QueryTimer);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QueryTimer) == 5);
    assert(WowX86Service(WowX86NtSetTimer) == Rc95Wow64SetTimer);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SetTimer) == 7);
    assert(WowX86Service(WowX86NtCancelTimer) == Rc95Wow64CancelTimer);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CancelTimer) == 2);
    assert(sizeof(RC95_WOW64_MUTANT_BASIC32) == 8);
    assert(sizeof(RC95_WOW64_TIMER_BASIC32) == 16);
    assert(offsetof(RC95_WOW64_TIMER_BASIC32, SignalState) == 8);
    assert(WowX86Service(WowX86NtRc95AlpcRevokeRequestCapabilities) == Rc95Wow64AlpcRevokeRequestCapabilities);
    assert(WowX86Service(WowX86NtQuerySection) == Rc95Wow64QuerySection);
    assert(WowX86Service(WowX86NtLockVirtualMemory) == Rc95Wow64LockVirtualMemory);
    assert(WowX86Service(WowX86NtSetContextThread) == Rc95Wow64SetContextThread);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcCloseCompletionList) == 1);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64QuerySection) == 5);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64WinVirtualAlloc) == 4);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64GetDesktopWindow) == 0);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64GetCursorPos) == 1);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64SetPixel) == 4);
    assert(Rc95Wow64Win32Operation(Rc95Wow64WinVirtualAlloc));
    assert(Rc95Wow64Win32Operation(Rc95Wow64GetDesktopWindow));
    assert(!Rc95Wow64Win32Operation(Rc95Wow64SetContextThread));
    assert(sizeof(RC95_WOW64_THREAD_BASIC32) == 28);
    assert(sizeof(RC95_WOW64_CLIENT_ID32) == 8);
    assert(sizeof(RC95_ALPC_COMPLETION_LIST) == 536);
    assert(Rc95AlpcCompletionGenerationValid(2, 2));
    assert(!Rc95AlpcCompletionGenerationValid(1, 1));
    assert(!Rc95AlpcCompletionGenerationValid(2, 4));
    assert(WowX86Service(WowX86NtRc95AlpcOpenCompletionList) == Rc95Wow64AlpcOpenCompletionList);
    assert(WowX86Service(WowX86NtQueryInformationThread) == Rc95Wow64QueryInformationThread);
    assert(WowX86Service(WowX86NtOpenProcess) == Rc95Wow64OpenProcess);
    assert(WowX86Service(WowX86NtOpenThread) == Rc95Wow64OpenThread);
    assert(Rc95Wow64Win32Operation(Rc95Wow64WinOpenProcess));
    assert(Rc95Wow64Win32Operation(Rc95Wow64WinGetFileSizeEx));
    assert(!Rc95Wow64Win32Operation(Rc95Wow64QueryInformationThread));
    assert(Rc95Wow64ArgumentCount(Rc95Wow64WinDuplicateHandle) == 7);
    assert(Rc95Wow64Win32Operation(Rc95Wow64WinDuplicateHandle));
    assert(WowX86Service(WowX86NtDuplicateObject) == Rc95Wow64DuplicateObject);
    assert(Rc95Wow64Win32Operation(Rc95Wow64FlsFree));
    assert(!Rc95Wow64Win32Operation(Rc95Wow64CreateEvent));
    assert(!Rc95Wow64Win32Operation(Rc95Wow64RemoveIoCompletion));
    assert(WowX86Service(WowX86NtCreateEvent) == Rc95Wow64CreateEvent);
    assert(WowX86Service(WowX86NtWaitForMultipleObjects) == Rc95Wow64WaitMultiple);
    assert(WowX86Service(WowX86NtWaitForMultipleObjects32) == Rc95Wow64WaitMultiple);
    assert(WowX86Service(WowX86NtRemoveIoCompletion) == Rc95Wow64RemoveIoCompletion);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64CreateEvent) == 5);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64RemoveIoCompletion) == 5);
    {
        RC95_ALPC_REQUEST_INFORMATION requests = {0, RC95_ALPC_REQUEST_LIMIT};
        assert(sizeof(requests) == 8);
        assert(Rc95AlpcRequestValidLimit(&requests, 0));
        assert(Rc95AlpcRequestCanCharge(&requests));
        requests.OutstandingRequests = requests.RequestLimit;
        assert(!Rc95AlpcRequestCanCharge(&requests));
        assert(!Rc95AlpcRequestValidLimit(&requests, 1));
        requests.OutstandingRequests = 0;
        requests.RequestLimit = RC95_ALPC_LISTENER_REQUEST_LIMIT;
        assert(Rc95AlpcRequestValidLimit(&requests, 1));
        assert(!Rc95AlpcRequestValidLimit(&requests, 0));
        requests.RequestLimit = 0;
        assert(!Rc95AlpcRequestValidLimit(&requests, 1));
    }
    {
        uint32_t address;
        RC95_ALPC_REPLY_INFORMATION replies = {0, 0, RC95_ALPC_REPLY_BYTES};
        assert(Rc95Wow64DecodeIosb(0x10003, &address) && address == 0x10000);
        assert(!Rc95Wow64DecodeIosb(0x10001, &address));
        assert(!Rc95Wow64DecodeIosb(0x100000003ULL, &address));
        assert(!Rc95Wow64DecodeIosb(RC95_WOW64_USER_LIMIT, &address));
        assert(!Rc95Wow64DecodeIosb(3, &address));
        assert(sizeof(replies) == 12 && sizeof(RC95_ALPC_MESSAGE_STATE) == 20);
        assert(Rc95AlpcReplyValidLimit(&replies, 0));
        assert(Rc95AlpcReplyCanCharge(&replies, RC95_ALPC_REPLY_BYTES));
        replies.RetainedReplies = 1; replies.RetainedNativeBytes = RC95_ALPC_REPLY_BYTES - 40;
        assert(Rc95AlpcReplyCanCharge(&replies, 40));
        assert(!Rc95AlpcReplyCanCharge(&replies, 41));
        assert(!Rc95AlpcReplyCanCharge(&replies, SIZE_MAX));
        assert(!Rc95AlpcReplyValidLimit(&replies, 1));
        replies.RetainedNativeBytes = replies.RetainedReplies = 0;
        replies.NativeByteLimit = RC95_ALPC_LISTENER_REPLY_BYTES;
        assert(Rc95AlpcReplyValidLimit(&replies, 1) && !Rc95AlpcReplyValidLimit(&replies, 0));
        assert(WowX86Service(WowX86NtQueueApcThread) == Rc95Wow64QueueApcThread);
        assert(WowX86Service(WowX86NtTestAlert) == Rc95Wow64TestAlert);
        assert(WowX86Service(WowX86NtSetInformationFile) == Rc95Wow64SetInformationFile);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64QueueApcThread) == 5);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64TestAlert) == 0);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64SetInformationFile) == 5);
    }
    {
        uint8_t code[WOW_GATE_SEH32 - WOW_GATE_APC32 + 1];
        memset(code, 0xab, sizeof(code));
        WowApcHelperEx(code, 0xc0, 0);
        assert(code[sizeof(code)-1] == 0xab);
        WowApcHelper(code, 0xc0);
        assert(code[sizeof(code)-1] == 0xab);
    }
    {
        RC95_ALPC_SECTION_INFORMATION sections = {0, 0, RC95_ALPC_SECTION_COUNT, RC95_ALPC_SECTION_CAPACITY};
        RC95_ALPC_GRANT_INFORMATION grant = {RC95_ALPC_GRANT_OFFERED, 3, RC95_ALPC_GRANT_EVENT};
        uint32_t address;
        assert(sizeof(sections) == 16 && sizeof(grant) == 12);
        assert(Rc95AlpcSectionValidLimit(&sections, 0));
        assert(Rc95AlpcSectionCanCharge(&sections, RC95_ALPC_SECTION_CAPACITY));
        sections.RegisteredBytes = RC95_ALPC_SECTION_CAPACITY - 4096;
        assert(Rc95AlpcSectionCanCharge(&sections, 4096));
        assert(!Rc95AlpcSectionCanCharge(&sections, 4097));
        assert(!Rc95AlpcSectionCanCharge(&sections, SIZE_MAX));
        sections.RegisteredSections = RC95_ALPC_SECTION_COUNT;
        assert(!Rc95AlpcSectionCanCharge(&sections, 1));
        sections.RegisteredSections = sections.RegisteredBytes = 0;
        sections.SectionLimit = RC95_ALPC_LISTENER_SECTION_COUNT;
        assert(Rc95AlpcSectionValidLimit(&sections, 1) && !Rc95AlpcSectionValidLimit(&sections, 0));
        assert(Rc95AlpcGrantCanClaim(&grant, 1) && !Rc95AlpcGrantCanClaim(&grant, 4));
        assert(!Rc95AlpcGrantCanClaim(&grant, 0));
        grant.State = RC95_ALPC_GRANT_CLAIMED;
        assert(!Rc95AlpcGrantCanClaim(&grant, 1));
        assert(Rc95Wow64DecodeIosb(0x10002, &address) && address == 0x10000);
        assert(Rc95Wow64ControlValid(0x10000, 0x222000, 0x20000, 4, 0x20000, 4));
        assert(Rc95Wow64ControlValid(0x10000, 0x222001, 0x20000, 4, 0x20000, 4));
        assert(Rc95Wow64ControlValid(0x10000, 0x222002, 0x20000, 4, 0x20000, 4));
        assert(!Rc95Wow64ControlValid(0x10000, 0x222003, 0x20000, 4, 0x20000, 4));
        assert(!Rc95Wow64ControlValid(0x10000, 0x222000, 0x10004, 4, 0x20000, 4));
        assert(!Rc95Wow64ControlValid(0x10000, 0x222000, 0, 0, RC95_WOW64_USER_LIMIT, 2));
        assert(!Rc95Wow64ControlValid(0x10000, 0x222000, 0x20000, RC95_WOW64_CONTROL_LIMIT+1, 0, 0));
        assert(WowX86Service(WowX86NtDeviceIoControlFile) == Rc95Wow64DeviceIoControl);
        assert(WowX86Service(WowX86NtCancelIoFileEx) == Rc95Wow64CancelIoFileEx);
        assert(WowX86Service(WowX86NtRc95AlpcRedeemHandle) == Rc95Wow64AlpcRedeemHandle);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64DeviceIoControl) == 10);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64FsControl) == 10);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcRevokeHandle) == 2);
    }
    assert(Rc95Wow64ArgumentCount(Rc95Wow64FlsAlloc) == 1);
    assert(Rc95Wow64ArgumentCount(Rc95Wow64FlsFree) == 2);
    {
        RC95_ALPC_COMPLETION_LOG log = {0};
        RC95_ALPC_COMPLETION_RECORD records[RC95_ALPC_COMPLETION_LIMIT];
        unsigned i;
        assert(sizeof(RC95_ALPC_COMPLETION_SNAPSHOT) == 528);
        assert(sizeof(RC95_ALPC_COMPLETION_INFORMATION) == 32);
        assert(!Rc95AlpcCompletionAck(&log, 1));
        for (i = 0; i < RC95_ALPC_COMPLETION_LIMIT; ++i)
            Rc95AlpcCompletionPush(&log, i+10, 1, 44);
        assert(log.Count == RC95_ALPC_COMPLETION_LIMIT && !log.Dropped);
        Rc95AlpcCompletionPush(&log, 99, 2, 44);
        assert(log.Dropped == 1 && log.Records[log.First].Sequence == 1);
        assert(!Rc95AlpcCompletionAck(&log, 2));
        assert(Rc95AlpcCompletionAck(&log, 1));
        assert(!Rc95AlpcCompletionAck(&log, 1));
        Rc95AlpcCompletionPush(&log, 99, 2, 44);
        assert(log.Count == RC95_ALPC_COMPLETION_LIMIT && log.Records[0].Sequence == RC95_ALPC_COMPLETION_LIMIT+1);
        assert(Rc95AlpcCompletionCopy(&log, records, 2) == 2);
        assert(records[0].Sequence == 2 && records[1].Sequence == 3);
        assert(!Rc95AlpcCompletionAckRange(&log, 3, 2));
        assert(!Rc95AlpcCompletionAckRange(&log, 2, 0));
        assert(!Rc95AlpcCompletionAckRange(&log, 2, RC95_ALPC_COMPLETION_LIMIT+1));
        assert(Rc95AlpcCompletionCopy(&log, records, RC95_ALPC_COMPLETION_LIMIT) == RC95_ALPC_COMPLETION_LIMIT);
        assert(records[RC95_ALPC_COMPLETION_LIMIT-1].Sequence == RC95_ALPC_COMPLETION_LIMIT+1);
        assert(Rc95AlpcCompletionAckRange(&log, 2, 2));
        for (i = 4; i <= RC95_ALPC_COMPLETION_LIMIT+1; ++i)
            assert(Rc95AlpcCompletionAck(&log, i));
        assert(!log.Count);
        log.LastSequence = UINT32_MAX; log.Dropped = UINT32_MAX-1;
        Rc95AlpcCompletionPush(&log, 99, 2, 44);
        Rc95AlpcCompletionPush(&log, 99, 2, 44);
        assert(!log.Count && log.Dropped == UINT32_MAX);
        assert(WowX86Service(WowX86NtRc95AlpcOfferSection) == Rc95Wow64AlpcOfferSection);
        assert(WowX86Service(WowX86NtRc95AlpcAckCompletion) == Rc95Wow64AlpcAckCompletion);
        assert(WowX86Service(WowX86NtRc95AlpcSendWithGrant) == Rc95Wow64AlpcSendWithGrant);
        assert(WowX86Service(WowX86NtRc95AlpcQueryCompletions) == Rc95Wow64AlpcQueryCompletions);
        assert(WowX86Service(WowX86NtRc95AlpcCreateCompletionSnapshot) == Rc95Wow64AlpcCreateCompletionSnapshot);
        assert(WowX86Service(WowX86NtQueryDirectoryFile) == Rc95Wow64QueryDirectoryFile);
        assert(WowX86Service(WowX86NtQueryKey) == Rc95Wow64QueryKey);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64AlpcSendWithGrant) == 11);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64QueryDirectoryFile) == 11);
        assert(Rc95Wow64ArgumentCount(Rc95Wow64EnumerateValueKey) == 6);
    }
    {
        uint8_t code[WOW_GATE_SIZE - WOW_GATE_FLS32 + 1];
        memset(code, 0xcc, sizeof(code));
        WowFlsFreeHelper(code, 0xc0, 1);
        assert(code[sizeof(code)-1] == 0xcc);
        WowFlsFreeHelper(code, 0xc0, 0);
        assert(code[sizeof(code)-1] == 0xcc);
    }
    {
        uint8_t code[WOW_GATE_CODE_SIZE];
        uint32_t displacement;
        uint8_t *stub = code + 4096;
        WowImportStubAt(stub, 0xc0, Rc95Wow64TestAlert, 1, code);
        /* 9 bytes of arguments, 7-byte FS call, 3-byte stack adjust,
         * 5-byte cmp, 2-byte conditional branch, then rel32 call. */
        assert(stub[26] == 0xe8);
        memcpy(&displacement, stub + 27, sizeof(displacement));
        assert((uint32_t)(4096 + 31) + displacement == WOW_GATE_APC32);
    }
    /* Each descriptor uses a byte-sized signed immediate and a valid slot
     * count; special FS-relative alertable veneers stay inside their slot. */
    {
        uint8_t code[WOW_IMPORT_STUB_SIZE + 1];
        unsigned i;
        for (i = 0; i < WOW_IMPORT_COUNT; ++i)
        {
            memset(code, 0xab, sizeof(code));
            assert(WowImports[i].Operation <= Rc95Wow64LastOperation);
            assert(Rc95Wow64ArgumentCount(WowImports[i].Operation) <= RC95_WOW64_MAX_ARGS);
            WowImportStubEx(code, 0xc0, WowImports[i].Operation, 1);
            assert(code[WowImportLength(WowImports[i].Operation, 1)] == 0xab);
            if (WowImports[i].Operation > 127)
            {
                assert(code[7] == 0x68 && code[8] == (uint8_t)WowImports[i].Operation &&
                       code[9] == 0 && code[10] == 0 && code[11] == 0);
            }
            assert(WowImportOffset(i + 1) - WowImportOffset(i) == WowImportLength(WowImports[i].Operation, 1));
        }
    }
    assert(Rc95Wow64RoundedRange(0, 4096, 4096));
    assert(Rc95Wow64RoundedRange(RC95_WOW64_USER_LIMIT, 1, 4096));
    assert(!Rc95Wow64RoundedRange(RC95_WOW64_USER_LIMIT, 2, 4096));
    assert(!Rc95Wow64RoundedRange(0, UINT32_MAX, 4096));
    assert(!Rc95Wow64RoundedRange(0, 1, 3));
    assert(Rc95Wow64Disjoint(1, 4, 5, 4));
    assert(!Rc95Wow64Disjoint(1, 4, 4, 4));
    assert(!Rc95Wow64Disjoint(1, SIZE_MAX, 5, 4));

    Guest.Type = 1;
    Guest.ProcessId = 0x11223344;
    Guest.ThreadId = 0x88776655;
    Guest.MessageId = 0x10203040;
    Guest.ViewOrCallback = 0x12345678;
    /* Exercise every supported data length and every allowed padding size. */
    for (Data = 0; Data < RC95_WOW64_ALPC_LIMIT; ++Data)
    {
        for (Padding = 0; Padding <= 8; ++Padding)
        {
            Guest.DataLength = (uint16_t)Data;
            Guest.TotalLength = (uint16_t)(sizeof(Guest) + Data + Padding);
            if (sizeof(Native) + Data + Padding > RC95_WOW64_ALPC_LIMIT || Padding == 8)
            {
                assert(!Rc95Wow64WidenMessage(&Guest, Guest.TotalLength, &Native));
                continue;
            }
            assert(Rc95Wow64WidenMessage(&Guest, Guest.TotalLength, &Native));
            assert(Native.TotalLength == sizeof(Native) + Data + Padding);
            assert(Native.Reserved == 0);
            assert(Native.ProcessId == Guest.ProcessId && Native.ThreadId == Guest.ThreadId);
            assert(Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
            assert(Roundtrip.TotalLength == Guest.TotalLength && Roundtrip.DataLength == Data);
            assert(Roundtrip.MessageId == Guest.MessageId && Roundtrip.Type == Guest.Type);
            assert(Roundtrip.ViewOrCallback == Guest.ViewOrCallback);
            assert(Rc95Wow64GuestRequired(Native.TotalLength, &Required));
            assert(Required == Guest.TotalLength);
            assert(Rc95Wow64NativeCapacity(Required) == Native.TotalLength);
        }
    }

    Guest.DataLength = 1;
    Guest.TotalLength = sizeof(Guest);
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest), &Native));
    Guest.TotalLength = sizeof(Guest) + 1;
    Guest.DataInfoOffset = 1;
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest) + 1, &Native));
    Guest.DataInfoOffset = 0;
    assert(!Rc95Wow64WidenMessage(&Guest, sizeof(Guest), &Native));
    assert(Rc95Wow64WidenMessage(&Guest, sizeof(Guest) + 1, &Native));
    Native.ProcessId = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    Native.ProcessId = 1;
    Native.ThreadId = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    Native.ThreadId = 1;
    Native.ViewOrCallback = UINT64_C(0x100000000);
    assert(!Rc95Wow64NarrowMessage(&Native, Native.TotalLength, &Roundtrip));
    assert(!Rc95Wow64GuestRequired(sizeof(Native) - 1, &Required));
    assert(!Rc95Wow64GuestRequired(RC95_WOW64_ALPC_LIMIT + 1, &Required));
    assert(Rc95Wow64NativeCapacity(0) == 0);
    assert(Rc95Wow64NativeCapacity(sizeof(Guest) - 1) == 0);
    assert(Rc95Wow64NativeCapacity(SIZE_MAX) == RC95_WOW64_ALPC_LIMIT);
    assert(Rc95Wow64ValidAttributes(RC95_WOW64_CONTEXT_ATTRIBUTE, 0));
    assert(Rc95Wow64ValidAttributes(RC95_WOW64_CONTEXT_ATTRIBUTE, RC95_WOW64_CONTEXT_ATTRIBUTE));
    assert(!Rc95Wow64ValidAttributes(0, RC95_WOW64_CONTEXT_ATTRIBUTE));
    assert(!Rc95Wow64ValidAttributes(1, 0));
    puts("WOW64 layout, argument, range and ALPC length tests passed");
    return 0;
}
