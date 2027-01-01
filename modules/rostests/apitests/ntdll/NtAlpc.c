/*
 * PROJECT:     RC95-OS API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Native ALPC inline transport regression tests
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "precomp.h"
#include <reactos/rc95wow64.h>

typedef struct _TEST_ALPC_MESSAGE
{
    PORT_MESSAGE Header;
    ULONG Value;
} TEST_ALPC_MESSAGE;

static NTSTATUS (NTAPI *pCreate)(PHANDLE, POBJECT_ATTRIBUTES, PALPC_PORT_ATTRIBUTES);
static NTSTATUS (NTAPI *pConnect)(PHANDLE, PUNICODE_STRING, POBJECT_ATTRIBUTES,
                                 PALPC_PORT_ATTRIBUTES, ULONG, PSID, PPORT_MESSAGE,
                                 PSIZE_T, PALPC_MESSAGE_ATTRIBUTES,
                                 PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER);
static NTSTATUS (NTAPI *pAccept)(PHANDLE, HANDLE, ULONG, POBJECT_ATTRIBUTES,
                                PALPC_PORT_ATTRIBUTES, PVOID, PPORT_MESSAGE,
                                PALPC_MESSAGE_ATTRIBUTES, BOOLEAN);
static NTSTATUS (NTAPI *pSendReceive)(HANDLE, ULONG, PPORT_MESSAGE,
                                     PALPC_MESSAGE_ATTRIBUTES, PPORT_MESSAGE, PSIZE_T,
                                     PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER);
static NTSTATUS (NTAPI *pDisconnect)(HANDLE, ULONG);
static NTSTATUS (NTAPI *pQuery)(HANDLE, ALPC_PORT_INFORMATION_CLASS, PVOID, ULONG, PULONG);

typedef struct _TEST_ALPC_ATTRIBUTES
{
    ALPC_MESSAGE_ATTRIBUTES Header;
    ALPC_CONTEXT_ATTR Context;
} TEST_ALPC_ATTRIBUTES;

static NTSTATUS (NTAPI *pCancel)(HANDLE, ULONG, PALPC_CONTEXT_ATTR);
static NTSTATUS (NTAPI *pSet)(HANDLE, ALPC_PORT_INFORMATION_CLASS, PVOID, ULONG);
static NTSTATUS (NTAPI *pCreateSection)(HANDLE, ULONG, HANDLE, SIZE_T, PALPC_HANDLE, PSIZE_T);
static NTSTATUS (NTAPI *pDeleteSection)(HANDLE, ULONG, ALPC_HANDLE);
static NTSTATUS (NTAPI *pCreateReserve)(HANDLE, ULONG, SIZE_T, PALPC_HANDLE);
static NTSTATUS (NTAPI *pDeleteReserve)(HANDLE, ULONG, ALPC_HANDLE);
static NTSTATUS (NTAPI *pOpenProcess)(PHANDLE, HANDLE, PPORT_MESSAGE, ULONG, ACCESS_MASK, POBJECT_ATTRIBUTES);
static NTSTATUS (NTAPI *pOpenThread)(PHANDLE, HANDLE, PPORT_MESSAGE, ULONG, ACCESS_MASK, POBJECT_ATTRIBUTES);
static NTSTATUS (NTAPI *pImpersonate)(HANDLE, PPORT_MESSAGE, ULONG);
static NTSTATUS (NTAPI *pQueryMessage)(HANDLE, PPORT_MESSAGE, ALPC_MESSAGE_INFORMATION_CLASS, PVOID, ULONG, PULONG);
static NTSTATUS (NTAPI *pInitAttributes)(ULONG, PALPC_MESSAGE_ATTRIBUTES, SIZE_T, PSIZE_T);

static VOID
InitContext(TEST_ALPC_ATTRIBUTES *Attributes)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Header.AllocatedAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
}

static UNICODE_STRING Name;
static ULONG ServerSid[(SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];

static VOID
InitPortAttributes(PALPC_PORT_ATTRIBUTES Attributes)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Flags = ALPC_PORFLG_WAITABLE_PORT | ALPC_PORFLG_ALLOW_IMPERSONATION;
    Attributes->SecurityQos.Length = sizeof(Attributes->SecurityQos);
    Attributes->SecurityQos.ImpersonationLevel = SecurityImpersonation;
    Attributes->SecurityQos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Attributes->SecurityQos.EffectiveOnly = TRUE;
}

static VOID
CheckImpersonation(HANDLE Port, PPORT_MESSAGE Message)
{
    HANDLE Token = NULL, NoToken = NULL;
    SECURITY_IMPERSONATION_LEVEL Level;
    ULONG Length;
    NTSTATUS Status;

    Status = pImpersonate(Port, Message, 0);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) return;
    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationToken(Token, TokenImpersonationLevel,
                                         &Level, sizeof(Level), &Length);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status)) ok_eq_ulong(Level, SecurityImpersonation);
        NtClose(Token);
    }
    Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                    &NoToken, sizeof(NoToken));
    ok_hex(Status, STATUS_SUCCESS);
}

static const ULONG Magic = 0x52433935;

static VOID
InitMessage(TEST_ALPC_MESSAGE *Message, ULONG Value)
{
    RtlZeroMemory(Message, sizeof(*Message));
    Message->Header.u1.s1.DataLength = sizeof(ULONG);
    Message->Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE) + sizeof(ULONG);
    Message->Value = Value;
}

static DWORD WINAPI
ClientThread(PVOID Parameter)
{
    NTSTATUS Status;
    HANDLE Client = NULL;
    ALPC_HANDLE Reserve = NULL;
    TEST_ALPC_MESSAGE Message, Reply;
    TEST_ALPC_ATTRIBUTES Context;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    LARGE_INTEGER Timeout, Poll;
    SIZE_T Size;

    Timeout.QuadPart = -50000000;
    InitMessage(&Message, Magic);
    Size = sizeof(Message);
    InitPortAttributes(&PortAttributes);
    Status = pConnect(&Client, &Name, NULL, Parameter ? &PortAttributes : NULL, 0, ServerSid, &Message.Header, &Size,
                      NULL, NULL, &Timeout);
    if (!Parameter)
    {
        ok_hex(Status, STATUS_PORT_CONNECTION_REFUSED);
        if (Client) NtClose(Client);
        return 0;
    }
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) return 1;
    ok_eq_ulong(Message.Value, Magic + 1);

    /* A reserved packet remains reusable after the receive consumes it. */
    if (pCreateReserve && pDeleteReserve)
    {
        Status = pCreateReserve(Client, 0, sizeof(Message), &Reserve);
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status)) Reserve = NULL;
        else
        {
            RC95_ALPC_RESOURCE_INFORMATION Info;
            ULONG Returned;
            Status = pQuery(Client, (ALPC_PORT_INFORMATION_CLASS)RC95_ALPC_RESOURCE_INFORMATION_CLASS,
                            &Info, sizeof(Info), &Returned);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok_eq_ulong(Returned, sizeof(Info));
                ok_eq_ulong(Info.Reservations, 1);
                ok_eq_ulong(Info.ReservedNativeBytes, sizeof(Message));
            }
        }
    }

    /* Synchronous reply routed through the connection/listener handle. */
    InitMessage(&Message, Magic + 2);
    Size = sizeof(PORT_MESSAGE);
    if (Reserve) Message.Header.MessageId = PtrToUlong(Reserve);
    Status = pSendReceive(Client, ALPC_MSGFLG_SYNC_REQUEST |
                          (Reserve ? RC95_ALPC_MSGFLG_USE_RESERVE : 0), &Message.Header, NULL,
                          &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(Size, sizeof(Reply));
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 3);

    /* The server queued and cancelled datagrams while this thread was
     * blocked on its synchronous request. Neither data nor readiness remains. */
    Poll.QuadPart = 0;
    ok_hex(NtWaitForSingleObject(Client, FALSE, &Poll), STATUS_TIMEOUT);
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Poll);
    ok_hex(Status, STATUS_TIMEOUT);

    /* Async requests do not block until a reply is received. */
    InitMessage(&Message, Magic + 6);
    Message.Header.u2.s2.Type = LPC_REQUEST;
    InitContext(&Context);
    Status = pSendReceive(Client, 0, &Message.Header, &Context.Header,
                          NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Context.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context.Context.MessageId != 0, "Missing sender context\n");
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 7);

    /* The receiver cancels a delivered synchronous request explicitly. */
    InitMessage(&Message, Magic + 8);
    Size = sizeof(Reply);
    Status = pSendReceive(Client, ALPC_MSGFLG_SYNC_REQUEST, &Message.Header, NULL,
                          &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_CANCELLED);

    /* A datagram is delivered to the server communication endpoint. */
    InitMessage(&Message, Magic + 4);
    if (Reserve) Message.Header.MessageId = PtrToUlong(Reserve);
    Status = pSendReceive(Client, Reserve ? RC95_ALPC_MSGFLG_USE_RESERVE : 0,
                          &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (Reserve)
    {
        /* Delete even if the peer has not yet consumed the datagram. */
        ok_hex(pDeleteReserve(Client, 0, Reserve), STATUS_SUCCESS);
        ok_hex(pDeleteReserve(Client, 0, Reserve), STATUS_INVALID_HANDLE);
        {
            RC95_ALPC_RESOURCE_INFORMATION Info;
            ULONG Returned;
            Status = pQuery(Client, (ALPC_PORT_INFORMATION_CLASS)RC95_ALPC_RESOURCE_INFORMATION_CLASS,
                            &Info, sizeof(Info), &Returned);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok_eq_ulong(Info.Reservations, 0);
                ok(Info.RetiredReservations <= 1, "Unexpected retired count %lu\n", Info.RetiredReservations);
                ok_eq_ulong(Info.ReservedNativeBytes, Info.RetiredReservations * sizeof(Message));
            }
        }
    }

    /* A second synchronous request is deliberately never answered. */
    InitMessage(&Message, Magic + 5);
    Timeout.QuadPart = -2000000;
    Size = sizeof(Reply);
    Status = pSendReceive(Client, ALPC_MSGFLG_SYNC_REQUEST, &Message.Header, NULL,
                          &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_TIMEOUT);

    /* The client exits only after the server disconnects, waking this wait. */
    Timeout.QuadPart = -50000000;
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_PORT_DISCONNECTED);
    if (Status == STATUS_PORT_DISCONNECTED)
    {
        ALPC_HANDLE SectionId = NULL;
        Status = pCreateSection(Client, 0, NULL, 4096, &SectionId, &Size);
        ok_hex(Status, STATUS_PORT_DISCONNECTED);
        if (Status == STATUS_SUCCESS) pDeleteSection(Client, 0, SectionId);
        Status = pSet(Client, AlpcPortInformation, &PortAttributes, sizeof(PortAttributes));
        ok_hex(Status, STATUS_PORT_DISCONNECTED);
        Status = pImpersonate(Client, &Message.Header, 0);
        ok_hex(Status, STATUS_PORT_DISCONNECTED);
    }
    NtClose(Client);
    return 0;
}

START_TEST(NtAlpc)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    OBJECT_ATTRIBUTES Attributes;
    ALPC_PORT_ATTRIBUTES PortAttributes, BadAttributes;
    ALPC_MESSAGE_ATTRIBUTES Unsupported;
    ALPC_BASIC_INFORMATION Basic;
    TEST_ALPC_ATTRIBUTES MessageAttributes;
    ALPC_PORT_ASSOCIATE_COMPLETION_PORT Association;
    ALPC_HANDLE SectionId = NULL;
    HANDLE OtherPort = NULL, Completion = NULL, Sender = NULL, Token = NULL;
    ULONG_PTR UserBuffer[(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR)];
    SID WrongSid;
    SID_IDENTIFIER_AUTHORITY NullAuthority = SECURITY_NULL_SID_AUTHORITY;
    ULONG SenderSid[(SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    LUID ModifiedId;
    DWORD CompletionBytes;
    ULONG_PTR CompletionKey;
    LPOVERLAPPED CompletionOverlapped;
    WCHAR PortName[100];
    HANDLE Listener = NULL, Server = NULL, Thread = NULL;
    NTSTATUS Status;
    LARGE_INTEGER Timeout, Poll;
    TEST_ALPC_MESSAGE Message, Datagram;
    SIZE_T Size;
    ULONG Returned;
    PVOID Context = (PVOID)(ULONG_PTR)0x1234;
    HANDLE CompetingThread = NULL;
    BOOL CompletionReady = FALSE;
    ULONG Index;

    pCreate = (void *)GetProcAddress(Ntdll, "NtAlpcCreatePort");
    pConnect = (void *)GetProcAddress(Ntdll, "NtAlpcConnectPort");
    pAccept = (void *)GetProcAddress(Ntdll, "NtAlpcAcceptConnectPort");
    pSendReceive = (void *)GetProcAddress(Ntdll, "NtAlpcSendWaitReceivePort");
    pDisconnect = (void *)GetProcAddress(Ntdll, "NtAlpcDisconnectPort");
    pQuery = (void *)GetProcAddress(Ntdll, "NtAlpcQueryInformation");
    pCancel = (void *)GetProcAddress(Ntdll, "NtAlpcCancelMessage");
    pSet = (void *)GetProcAddress(Ntdll, "NtAlpcSetInformation");
    pCreateSection = (void *)GetProcAddress(Ntdll, "NtAlpcCreatePortSection");
    pDeleteSection = (void *)GetProcAddress(Ntdll, "NtAlpcDeletePortSection");
    pCreateReserve = (void *)GetProcAddress(Ntdll, "NtAlpcCreateResourceReserve");
    pDeleteReserve = (void *)GetProcAddress(Ntdll, "NtAlpcDeleteResourceReserve");
    pOpenProcess = (void *)GetProcAddress(Ntdll, "NtAlpcOpenSenderProcess");
    pOpenThread = (void *)GetProcAddress(Ntdll, "NtAlpcOpenSenderThread");
    pImpersonate = (void *)GetProcAddress(Ntdll, "NtAlpcImpersonateClientOfPort");
    pQueryMessage = (void *)GetProcAddress(Ntdll, "NtAlpcQueryInformationMessage");
    pInitAttributes = (void *)GetProcAddress(Ntdll, "AlpcInitializeMessageAttribute");
    if (!pCreate || !pConnect || !pAccept || !pSendReceive || !pDisconnect || !pQuery ||
        !pCancel || !pSet || !pCreateSection || !pDeleteSection || !pOpenProcess ||
        !pOpenThread || !pInitAttributes || !pQueryMessage || !pImpersonate)
    {
        skip("Native ALPC exports unavailable\n");
        return;
    }

    ok_eq_ulong(sizeof(ALPC_MESSAGE_ATTRIBUTES), 8);
#ifdef _WIN64
    ok_eq_ulong(sizeof(ALPC_PORT_ATTRIBUTES), 0x48);
    ok_eq_ulong(sizeof(ALPC_CONTEXT_ATTR), 0x20);
#else
    ok_eq_ulong(sizeof(ALPC_PORT_ATTRIBUTES), 0x2c);
    ok_eq_ulong(sizeof(ALPC_CONTEXT_ATTR), 0x14);
#endif

    StringCchPrintfW(PortName, _countof(PortName), L"\\NtAlpcTest-%lu-%lu",
                     GetCurrentProcessId(), GetCurrentThreadId());
    RtlInitUnicodeString(&Name, PortName);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return;
    Status = NtQueryInformationToken(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &Returned);
    NtClose(Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return;
    Status = RtlCopySid(sizeof(ServerSid), ServerSid, ((PTOKEN_USER)UserBuffer)->User.Sid);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return;

    InitPortAttributes(&PortAttributes);
    PortAttributes.MaxMessageLength = 512;
    Status = pCreate(&Listener, &Attributes, &PortAttributes);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) return;

    Status = pInitAttributes(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, NULL, 0, &Size);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(Size, sizeof(MessageAttributes));
    Status = pInitAttributes(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, &MessageAttributes.Header,
                             sizeof(MessageAttributes), &Size);
    ok_hex(Status, STATUS_SUCCESS);

    Status = pSet(Listener, AlpcPortInformation, &PortAttributes, sizeof(PortAttributes));
    ok_hex(Status, STATUS_SUCCESS);
    Returned = 0;
    Status = pQuery(Listener, AlpcPortInformation, NULL, 0, &Returned);
    ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);
    ok_eq_ulong(Returned, sizeof(BadAttributes));
    RtlZeroMemory(&BadAttributes, sizeof(BadAttributes));
    Status = pQuery(Listener, AlpcPortInformation, &BadAttributes, sizeof(BadAttributes), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_ulong(BadAttributes.Flags, PortAttributes.Flags);
        ok_eq_ulong(BadAttributes.MaxMessageLength, 512);
        ok_eq_ulong(BadAttributes.SecurityQos.ImpersonationLevel,
                    PortAttributes.SecurityQos.ImpersonationLevel);
        ok(BadAttributes.MaxSectionSize <= BadAttributes.MaxTotalSectionSize,
           "Inconsistent effective section limits\n");
        ok_hex(pSet(Listener, AlpcPortInformation, &BadAttributes, sizeof(BadAttributes)), STATUS_SUCCESS);
    }
    BadAttributes = PortAttributes;
    BadAttributes.Flags &= ~ALPC_PORFLG_WAITABLE_PORT;
    ok_hex(pSet(Listener, AlpcPortInformation, &BadAttributes, sizeof(BadAttributes)),
           STATUS_INVALID_PARAMETER);
    BadAttributes = PortAttributes;
    BadAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    ok_hex(pCreate(&OtherPort, NULL, &BadAttributes), STATUS_NOT_SUPPORTED);
    if (OtherPort) { NtClose(OtherPort); OtherPort = NULL; }
    BadAttributes.SecurityQos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    BadAttributes.SecurityQos.ImpersonationLevel = (SECURITY_IMPERSONATION_LEVEL)-1;
    ok_hex(pCreate(&OtherPort, NULL, &BadAttributes), STATUS_INVALID_PARAMETER);
    if (OtherPort) { NtClose(OtherPort); OtherPort = NULL; }
    Status = pCreateSection(Listener, 0, NULL, 4096, &SectionId, &Size);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        ok(Size >= 4096, "Section too small: %lu\n", (ULONG)Size);
        Status = pCreate(&OtherPort, NULL, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS)
        {
            ok_hex(pDeleteSection(OtherPort, 0, SectionId), STATUS_INVALID_HANDLE);
            Poll.QuadPart = 0;
            ok_hex(NtWaitForSingleObject(OtherPort, FALSE, &Poll), STATUS_ACCESS_DENIED);
            NtClose(OtherPort);
            OtherPort = NULL;
        }
        ok_hex(pDeleteSection(Listener, 0, SectionId), STATUS_SUCCESS);
        ok_hex(pDeleteSection(Listener, 0, SectionId), STATUS_INVALID_HANDLE);
        SectionId = NULL;
    }

    Timeout.QuadPart = -50000000;
    Poll.QuadPart = 0;
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_TIMEOUT);
    {
        HANDLE Rejected = NULL;
        Status = RtlInitializeSid(&WrongSid, &NullAuthority, 1);
        ok_hex(Status, STATUS_SUCCESS);
        *RtlSubAuthoritySid(&WrongSid, 0) = 0;
        Status = pConnect(&Rejected, &Name, NULL, NULL, 0, &WrongSid, NULL, NULL,
                          NULL, NULL, &Poll);
        ok_hex(Status, STATUS_SERVER_SID_MISMATCH);
        if (Rejected) { NtClose(Rejected); Rejected = NULL; }
        WrongSid.Revision = 0;
        Status = pConnect(&Rejected, &Name, NULL, NULL, 0, &WrongSid, NULL, NULL,
                          NULL, NULL, &Poll);
        ok_hex(Status, STATUS_INVALID_SID);
        if (Rejected) NtClose(Rejected);
    }
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Poll);
    ok_hex(Status, STATUS_TIMEOUT);

    /* A connection buffer shorter than its header cannot be captured, and
     * an unsupported out-of-line descriptor must never enter the queue. */
    {
        HANDLE Rejected = NULL;
        InitMessage(&Message, Magic);
        Size = sizeof(PORT_MESSAGE) - 1;
        Status = pConnect(&Rejected, &Name, NULL, NULL, 0, ServerSid,
                          &Message.Header, &Size, NULL, NULL, &Poll);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        if (Rejected) { NtClose(Rejected); Rejected = NULL; }
        Size = sizeof(Message);
        Message.Header.u2.s2.DataInfoOffset = 1;
        Status = pConnect(&Rejected, &Name, NULL, NULL, 0, ServerSid,
                          &Message.Header, &Size, NULL, NULL, &Poll);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        if (Rejected) NtClose(Rejected);
        ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_TIMEOUT);
    }

    /* A timed-out connect removes its undelivered listener packet. */
    {
        HANDLE TimedOut = NULL;
        Status = pConnect(&TimedOut, &Name, NULL, NULL, 0, ServerSid, NULL, NULL,
                          NULL, NULL, &Poll);
        ok_hex(Status, STATUS_TIMEOUT);
        if (TimedOut) NtClose(TimedOut);
        ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_TIMEOUT);
        Size = sizeof(Message);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Poll);
        ok_hex(Status, STATUS_TIMEOUT);
    }

    RtlZeroMemory(&Unsupported, sizeof(Unsupported));
    Unsupported.AllocatedAttributes = Unsupported.ValidAttributes = 0x10000000;
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, &Unsupported, &Poll);
    ok_hex(Status, STATUS_NOT_SUPPORTED);

    Completion = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    ok(Completion != NULL, "Unable to create completion port\n");
    if (Completion)
    {
        Association.CompletionKey = Context;
        Association.CompletionPort = Completion;
        Status = pSet(Listener, AlpcAssociateCompletionPortInformation, &Association,
                      sizeof(Association));
        ok_hex(Status, STATUS_SUCCESS);
    }
    Thread = CreateThread(NULL, 0, ClientThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (!Thread) goto Cleanup;
    if (Completion)
    {
        CompletionReady = GetQueuedCompletionStatus(Completion, &CompletionBytes, &CompletionKey,
                                                    &CompletionOverlapped, 5000);
        ok(CompletionReady, "No ALPC completion notification\n");
        if (CompletionReady)
            ok(CompletionKey == (ULONG_PTR)Context, "Unexpected completion key\n");
    }
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic);
    ok_hex(pImpersonate(Listener, &Message.Header, 0), STATUS_ACCESS_DENIED);
    Status = pAccept(&Server, Listener, 0, NULL, NULL, NULL, &Message.Header, NULL, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(WaitForSingleObject(Thread, 6000), WAIT_OBJECT_0);
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_TIMEOUT);
    CloseHandle(Thread);
    Thread = NULL;

    Thread = CreateThread(NULL, 0, ClientThread, Context, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (!Thread) goto Cleanup;

    /* A waitable port stays signaled until the queued message is consumed. */
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Timeout), STATUS_SUCCESS);
    Size = sizeof(PORT_MESSAGE);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(Size, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_SUCCESS);
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic);
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Poll), STATUS_TIMEOUT);
    CheckImpersonation(Listener, &Message.Header);
    Message.Value++;
    Status = pAccept(&Server, Listener, 0, NULL, &PortAttributes, Context, &Message.Header, NULL, TRUE);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    Status = pQuery(Server, AlpcBasicInformation, &Basic, sizeof(Basic), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        ok_eq_ulong(Returned, sizeof(Basic));
        ok_eq_ulong(Basic.Flags, PortAttributes.Flags);
        ok(Basic.PortContext == Context, "Unexpected port context %p\n", Basic.PortContext);
    }

    /* Use the completion notifications to ensure an accepted request and a
     * new connection are both queued before testing listener arbitration.
     * The first refused connection's notification was consumed above. */
    if (CompletionReady)
    {
        CompetingThread = CreateThread(NULL, 0, ClientThread, NULL, 0, NULL);
        ok(CompetingThread != NULL, "CreateThread failed\n");
        if (CompetingThread)
        {
            for (Index = 0; Index < 3; Index++)
            {
                BOOL Notified = GetQueuedCompletionStatus(Completion, &CompletionBytes,
                    &CompletionKey, &CompletionOverlapped, 1000);
                ok(Notified, "Missing competing listener completion %lu\n", Index);
                if (!Notified) goto Cleanup;
            }
        }
    }
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Header.u2.s2.Type, LPC_REQUEST);
    if (Message.Header.u2.s2.Type != LPC_REQUEST) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic + 2);
    if (CompetingThread)
    {
        HANDLE Rejected = NULL;
        Size = sizeof(Datagram);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Datagram.Header, &Size, NULL, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS) goto Cleanup;
        ok_eq_ulong(Datagram.Header.u2.s2.Type, LPC_CONNECTION_REQUEST);
        Status = pAccept(&Rejected, Listener, 0, NULL, NULL, NULL, &Datagram.Header, NULL, FALSE);
        ok_hex(Status, STATUS_SUCCESS);
        if (Rejected) NtClose(Rejected);
        if (Status != STATUS_SUCCESS) goto Cleanup;
        ok_eq_ulong(WaitForSingleObject(CompetingThread, 6000), WAIT_OBJECT_0);
        CloseHandle(CompetingThread);
        CompetingThread = NULL;
    }
    CheckImpersonation(Listener, &Message.Header);
    CheckImpersonation(Server, &Message.Header);
    {
        PORT_MESSAGE Forged = Message.Header;
        Forged.MessageId++;
        ok_hex(pImpersonate(Listener, &Forged, 0), STATUS_ACCESS_DENIED);
        ok_hex(pImpersonate(Listener, &Message.Header, 1), STATUS_NOT_SUPPORTED);
    }
    Status = pOpenProcess(&Sender, Listener, &Message.Header, 0, PROCESS_QUERY_INFORMATION, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) NtClose(Sender);
    Sender = NULL;
    Status = pOpenThread(&Sender, Listener, &Message.Header, 0, THREAD_QUERY_INFORMATION, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) NtClose(Sender);
    Sender = NULL;
    Status = pQueryMessage(Listener, &Message.Header, AlpcMessageSidInformation,
                           NULL, 0, &Returned);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    Status = pQueryMessage(Listener, &Message.Header, AlpcMessageSidInformation,
                           SenderSid, sizeof(SenderSid), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) ok(RtlValidSid(SenderSid), "Invalid sender SID\n");
    Status = pQueryMessage(Listener, &Message.Header, AlpcMessageTokenModifiedIdInformation,
                           &ModifiedId, sizeof(ModifiedId), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status)) ok_eq_ulong(Returned, sizeof(ModifiedId));
    /* The client is still blocked waiting for its synchronous reply. Its
     * inbound datagrams therefore cannot be dequeued before cancellation. */
    for (Index = 0; Index < 2; Index++)
    {
        ALPC_CONTEXT_ATTR Forged;
        InitMessage(&Datagram, Magic + 100 + Index);
        InitContext(&MessageAttributes);
        Status = pSendReceive(Server, 0, &Datagram.Header, &MessageAttributes.Header,
                              NULL, NULL, NULL, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS) goto Cleanup;
        ok_eq_ulong(MessageAttributes.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
        Forged = MessageAttributes.Context;
        Forged.Sequence++;
        ok_hex(pCancel(Server, 0, &Forged), STATUS_INVALID_PARAMETER);
        Status = pCancel(Index ? Listener : Server,
                         Index ? ALPC_CANCELFLG_TRY_CANCEL : 0, &MessageAttributes.Context);
        ok_hex(Status, STATUS_SUCCESS);
        ok_hex(pCancel(Server, 0, &MessageAttributes.Context), STATUS_NOT_FOUND);
    }

    Message.Value++;
    InitContext(&MessageAttributes);
    Status = pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header,
                          &MessageAttributes.Header, NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        ok_eq_ulong(MessageAttributes.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
        ok(MessageAttributes.Context.PortContext == Context, "Missing routed reply context\n");
        ok_eq_ulong(MessageAttributes.Context.MessageId, Message.Header.MessageId);
    }

    InitContext(&MessageAttributes);
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                          &MessageAttributes.Header, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic + 6);
    CheckImpersonation(Listener, &Message.Header);
    ok_eq_ulong(MessageAttributes.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(MessageAttributes.Context.PortContext == Context, "Incorrect communication context\n");
    ok_eq_ulong(MessageAttributes.Context.MessageId, Message.Header.MessageId);
    Message.Value++;
    Status = pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                          NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);

    InitContext(&MessageAttributes);
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                          &MessageAttributes.Header, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic + 8);
    {
        PORT_MESSAGE Forged = Message.Header;
        Forged.ClientId.UniqueThread = NULL;
        ok_hex(pSendReceive(Listener, ALPC_MSGFLG_RELEASE_MESSAGE, &Forged,
                            NULL, NULL, NULL, NULL, NULL), STATUS_REPLY_MESSAGE_MISMATCH);
    }
    Status = pSendReceive(Listener, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header,
                          NULL, NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(pSendReceive(Listener, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header,
                        NULL, NULL, NULL, NULL, NULL), STATUS_REPLY_MESSAGE_MISMATCH);
    ok_hex(pCancel(Listener, 0, &MessageAttributes.Context), STATUS_NOT_FOUND);
    ok_hex(pImpersonate(Listener, &Message.Header, 0), STATUS_ACCESS_DENIED);
    Status = pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                          NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_REPLY_MESSAGE_MISMATCH);

    Size = sizeof(Message);
    Status = pSendReceive(Server, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic + 4);

    Size = sizeof(Message);
    Status = pSendReceive(Server, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Value, Magic + 5);
    Sleep(350);
    ok_hex(pImpersonate(Server, &Message.Header, 0), STATUS_ACCESS_DENIED);
    Status = pSendReceive(Server, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                          NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_REPLY_MESSAGE_MISMATCH);

Cleanup:
    if (Server)
    {
        Status = pDisconnect(Server, 0);
        ok_hex(Status, STATUS_SUCCESS);
        ok_hex(NtWaitForSingleObject(Server, FALSE, &Poll), STATUS_SUCCESS);
        NtClose(Server);
    }
    if (Listener)
    {
        pDisconnect(Listener, 0);
        NtClose(Listener);
    }
    if (Completion) CloseHandle(Completion);
    if (CompetingThread)
    {
        ok_eq_ulong(WaitForSingleObject(CompetingThread, 6000), WAIT_OBJECT_0);
        CloseHandle(CompetingThread);
    }
    if (Thread)
    {
        ok_eq_ulong(WaitForSingleObject(Thread, 6000), WAIT_OBJECT_0);
        CloseHandle(Thread);
    }
}
