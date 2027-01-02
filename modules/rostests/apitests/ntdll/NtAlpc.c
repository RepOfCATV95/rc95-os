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
static NTSTATUS (NTAPI *pOpenSection)(HANDLE, ALPC_HANDLE, ACCESS_MASK, PHANDLE);
static NTSTATUS (NTAPI *pOffer)(HANDLE, PALPC_CONTEXT_ATTR, HANDLE, ACCESS_MASK);
static NTSTATUS (NTAPI *pRedeem)(HANDLE, PPORT_MESSAGE, ACCESS_MASK, PHANDLE);
static NTSTATUS (NTAPI *pRevoke)(HANDLE, PALPC_CONTEXT_ATTR);
static NTSTATUS (NTAPI *pOfferSection)(HANDLE, PALPC_CONTEXT_ATTR, ALPC_HANDLE, ACCESS_MASK);
static NTSTATUS (NTAPI *pRevokeSecurity)(HANDLE, PALPC_CONTEXT_ATTR);
static NTSTATUS (NTAPI *pAckCompletion)(HANDLE, ULONG);
static NTSTATUS (NTAPI *pSendGrant)(HANDLE, ULONG, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES,
    PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER, HANDLE, ACCESS_MASK, ULONG);
static NTSTATUS (NTAPI *pQueryCompletions)(HANDLE, PVOID, ULONG, PULONG);
static NTSTATUS (NTAPI *pAckCompletions)(HANDLE, ULONG, ULONG);
static NTSTATUS (NTAPI *pSnapshot)(HANDLE, PHANDLE);
static NTSTATUS (NTAPI *pOpenList)(HANDLE, PHANDLE);
static NTSTATUS (NTAPI *pQueryPortSection)(HANDLE, ALPC_HANDLE, PVOID);
static NTSTATUS (NTAPI *pMapSectionView)(HANDLE, ALPC_HANDLE, ULONG, ULONG, PVOID);
static NTSTATUS (NTAPI *pQuerySectionView)(HANDLE, ULONG, PVOID);
static NTSTATUS (NTAPI *pDeleteSectionView)(HANDLE, ULONG);
static NTSTATUS (NTAPI *pCreateSecurityContext)(HANDLE, PULONG);
static NTSTATUS (NTAPI *pQuerySecurityContext)(HANDLE, ULONG, PVOID);
static NTSTATUS (NTAPI *pRevokeSecurityContext)(HANDLE, ULONG);
static NTSTATUS (NTAPI *pDeleteSecurityContext)(HANDLE, ULONG);
static NTSTATUS (NTAPI *pSendSecurity)(HANDLE, ULONG, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES,
    PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER, ULONG);
static NTSTATUS (NTAPI *pAcceptSectionGrant)(HANDLE, PPORT_MESSAGE, ULONG, PVOID);
static NTSTATUS (NTAPI *pRevokeCapabilities)(HANDLE, PALPC_CONTEXT_ATTR, ULONG);
static NTSTATUS (NTAPI *pCloseList)(HANDLE);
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
static HANDLE RequestDelivered, RequestChecked;
static BOOLEAN TestGrants;
static ULONG ServerSid[(SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];

static VOID
InitPortAttributes(PALPC_PORT_ATTRIBUTES Attributes)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Flags = ALPC_PORFLG_WAITABLE_PORT | ALPC_PORFLG_ALLOW_IMPERSONATION;
    if (TestGrants) Attributes->Flags |= RC95_ALPC_PORTFLG_HANDLE_GRANTS;
    if (pAckCompletion) Attributes->Flags |= RC95_ALPC_PORTFLG_COMPLETION_LOG;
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

static VOID
CheckQueue(HANDLE Port, ULONG Count, ULONG Bytes)
{
    RC95_ALPC_QUEUE_INFORMATION Info;
    ULONG Returned = 0;
    NTSTATUS Status = pQuery(Port, Rc95AlpcQueueInformation, &Info, sizeof(Info), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_ulong(Returned, sizeof(Info));
        ok_eq_ulong(Info.QueuedMessages, Count);
        ok_eq_ulong(Info.QueuedNativeBytes, Bytes);
    }
}

static VOID
CheckRequests(HANDLE Port, ULONG Count)
{
    RC95_ALPC_REQUEST_INFORMATION Info;
    ULONG Returned = 0;
    NTSTATUS Status = pQuery(Port, Rc95AlpcRequestInformation, &Info, sizeof(Info), &Returned);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_ulong(Returned, sizeof(Info));
        ok_eq_ulong(Info.OutstandingRequests, Count);
    }
}

typedef struct _TEST_SECURITY_SEND
{
    HANDLE Port;
    ULONG Id;
} TEST_SECURITY_SEND;

static DWORD WINAPI
ForeignSecurityThread(PVOID Parameter)
{
    TEST_SECURITY_SEND *Test = Parameter;
    TEST_ALPC_MESSAGE Message;
    InitMessage(&Message, Magic + 99);
    Message.Header.u2.s2.Type = LPC_REQUEST;
    return (DWORD)pSendSecurity(Test->Port, 0, &Message.Header, NULL, NULL, NULL,
                                NULL, NULL, Test->Id);
}

static BOOLEAN
TestSecurityContexts(VOID)
{
    return pCreateSecurityContext && pQuerySecurityContext && pRevokeSecurityContext &&
           pDeleteSecurityContext && pSendSecurity && RequestChecked;
}

static BOOLEAN
TestAcceptSection(VOID)
{
    return pAcceptSectionGrant && pMapSectionView && pDeleteSectionView;
}

static DWORD WINAPI
ClientThread(PVOID Parameter)
{
    NTSTATUS Status;
    HANDLE Client = NULL, GrantEvent = NULL;
    ALPC_HANDLE Reserve = NULL, DisconnectSection = NULL;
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
    {
        RC95_ALPC_QUEUE_INFORMATION Queue = {0, 0, 1, 4096};
        RC95_ALPC_REQUEST_INFORMATION Requests = {0, 2};
        ok_hex(pSet(Client, Rc95AlpcQueueInformation, &Queue, sizeof(Queue)), STATUS_SUCCESS);
        ok_hex(pSet(Client, Rc95AlpcRequestInformation, &Requests, sizeof(Requests)), STATUS_SUCCESS);
    }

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
    ok_eq_ulong(Size, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    CheckQueue(Client, 1, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 3);
    CheckQueue(Client, 0, 0);
    CheckRequests(Client, 0);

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
    if (TestGrants && pSendGrant)
    {
        GrantEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        ok(GrantEvent != NULL, "Grant event allocation failed\n");
        /* Invalid policy must not enqueue anything. The subsequent valid
         * request must carry its grant before any receiver can dequeue it. */
        ok_hex(pSendGrant(Client, 0, &Message.Header, &Context.Header, NULL, NULL,
                          NULL, NULL, GrantEvent, EVENT_MODIFY_STATE, 4), STATUS_INVALID_PARAMETER);
        Status = pSendGrant(Client, 0, &Message.Header, &Context.Header, NULL, NULL,
                            NULL, NULL, GrantEvent, GrantEvent ? EVENT_MODIFY_STATE : 0,
                            RC95_ALPC_SEND_NO_IMPERSONATION);
    }
    else
        Status = pSendReceive(Client, 0, &Message.Header, &Context.Header,
                              NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Context.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context.Context.MessageId != 0, "Missing sender context\n");
    if (RequestDelivered && RequestChecked)
    {
        DWORD Wait = WaitForSingleObject(RequestDelivered, 5000);
        ok_eq_ulong(Wait, WAIT_OBJECT_0);
        if (Wait == WAIT_OBJECT_0)
        {
            CheckRequests(Client, 1);
            if (TestGrants)
            {
                if (!pSendGrant)
                {
                    GrantEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
                    ok(GrantEvent != NULL, "Grant event allocation failed\n");
                    if (GrantEvent)
                        ok_hex(pOffer(Client, &Context.Context, GrantEvent, EVENT_MODIFY_STATE), STATUS_SUCCESS);
                }
                if (GrantEvent)
                    ok_hex(pOffer(Client, &Context.Context, GrantEvent, EVENT_MODIFY_STATE), STATUS_ALREADY_REGISTERED);
            }
            /* Listener quota is one, endpoint quota two, and the server
             * has already dequeued the request. Only the retained waiter
             * should prevent another async request. */
            InitMessage(&Message, Magic + 60);
            Message.Header.u2.s2.Type = LPC_REQUEST;
            ok_hex(pSendReceive(Client, 0, &Message.Header, NULL, NULL, NULL, NULL, NULL),
                   STATUS_QUOTA_EXCEEDED);
        }
        SetEvent(RequestChecked);
    }
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 7);
    if (GrantEvent)
    {
        ok_eq_ulong(WaitForSingleObject(GrantEvent, 0), WAIT_OBJECT_0);
        ok_hex(pRevoke(Client, &Context.Context), STATUS_NOT_FOUND);
        CloseHandle(GrantEvent);
    }
    CheckRequests(Client, 0);

    if (TestGrants && pOfferSection && pRevokeSecurity && pOpenSection && RequestChecked)
    {
        ALPC_HANDLE SectionId = NULL;
        HANDLE Section = NULL;
        PVOID View = NULL;
        SIZE_T ViewSize = 4096;
        Status = pCreateSection(Client, 0, NULL, 4096, &SectionId, &Size);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = pOpenSection(Client, SectionId, SECTION_MAP_READ | SECTION_MAP_WRITE, &Section);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                Status = NtMapViewOfSection(Section, NtCurrentProcess(), &View, 0, 0, NULL,
                                            &ViewSize, ViewUnmap, 0, PAGE_READWRITE);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    *(ULONG *)View = Magic + 61;
                    NtUnmapViewOfSection(NtCurrentProcess(), View);
                }
                NtClose(Section);
            }
        }
        InitMessage(&Message, Magic + 61);
        Message.Header.u2.s2.Type = LPC_REQUEST;
        InitContext(&Context);
        if (pSendGrant && SectionId)
            Status = pSendGrant(Client, 0, &Message.Header, &Context.Header, NULL, NULL, NULL,
                                NULL, SectionId, SECTION_MAP_READ | (TestAcceptSection() ? SECTION_QUERY : 0), RC95_ALPC_SEND_SECTION_GRANT);
        else
            Status = pSendReceive(Client, 0, &Message.Header, &Context.Header, NULL, NULL, NULL, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS)
        {
            if (SectionId)
                ok_hex(pOfferSection(Client, &Context.Context, SectionId, SECTION_MAP_READ | (TestAcceptSection() ? SECTION_QUERY : 0)),
                       pSendGrant ? STATUS_ALREADY_REGISTERED : STATUS_SUCCESS);
            if (pRevokeCapabilities)
            {
                ok_hex(pRevokeCapabilities(Client, &Context.Context, 0), STATUS_INVALID_PARAMETER);
                ok_hex(pRevokeCapabilities(Client, &Context.Context, RC95_ALPC_REVOKE_IMPERSONATION), STATUS_SUCCESS);
                ok_hex(pRevokeCapabilities(Client, &Context.Context, RC95_ALPC_REVOKE_IMPERSONATION), STATUS_NOT_FOUND);
            }
            else ok_hex(pRevokeSecurity(Client, &Context.Context), STATUS_SUCCESS);
            ok_hex(pRevokeSecurity(Client, &Context.Context), STATUS_NOT_FOUND);
        }
        /* The retained grant owns its object independently of registration. */
        if (SectionId) ok_hex(pDeleteSection(Client, 0, SectionId), STATUS_SUCCESS);
        SetEvent(RequestChecked);
        Size = sizeof(Reply);
        Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 62);
    }

    if (TestGrants && pRevokeCapabilities && pSendGrant && RequestChecked)
    {
        HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        ResetEvent(RequestChecked);
        ok(Event != NULL, "Failed to allocate revocation test event\n");
        InitMessage(&Message, Magic + 63);
        Message.Header.u2.s2.Type = LPC_REQUEST;
        InitContext(&Context);
        Status = pSendGrant(Client, 0, &Message.Header, &Context.Header, NULL, NULL, NULL,
                            NULL, Event, Event ? EVENT_MODIFY_STATE : 0, 0);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_hex(pRevokeCapabilities(Client, &Context.Context, RC95_ALPC_REVOKE_MASK), STATUS_SUCCESS);
            ok_hex(pRevokeCapabilities(Client, &Context.Context, RC95_ALPC_REVOKE_MASK), STATUS_NOT_FOUND);
        }
        SetEvent(RequestChecked);
        Size = sizeof(Reply);
        Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS) ok_eq_ulong(Reply.Value, Magic + 64);
        if (Event)
        {
            ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_TIMEOUT);
            CloseHandle(Event);
        }
    }

    if (TestSecurityContexts())
    {
        RC95_ALPC_SECURITY_CONTEXT_INFO Info;
        ULONG Id = 0, Extra[RC95_ALPC_SECURITY_PORT_LIMIT - 1], Count = 0, Excess = 0;
        static TEST_SECURITY_SEND Foreign;
        HANDLE Thread;
        DWORD Result;
        Status = pCreateSecurityContext(Client, &Id);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            /* Quota includes revoked records until explicit deletion. */
            for (Count = 0; Count < ARRAYSIZE(Extra); ++Count)
            {
                Status = pCreateSecurityContext(Client, &Extra[Count]);
                ok_hex(Status, STATUS_SUCCESS);
                if (!NT_SUCCESS(Status)) break;
            }
            if (Count == ARRAYSIZE(Extra))
            {
                ok_hex(pCreateSecurityContext(Client, &Excess), STATUS_QUOTA_EXCEEDED);
                if (Excess) pDeleteSecurityContext(Client, Excess);
            }
            while (Count) ok_hex(pDeleteSecurityContext(Client, Extra[--Count]), STATUS_SUCCESS);
            Foreign.Port = Client; Foreign.Id = Id;
            Thread = CreateThread(NULL, 0, ForeignSecurityThread, &Foreign, 0, NULL);
            ok(Thread != NULL, "Security sender test thread creation failed\n");
            if (Thread)
            {
                ok_eq_ulong(WaitForSingleObject(Thread, 5000), WAIT_OBJECT_0);
                if (GetExitCodeThread(Thread, &Result)) ok_hex(Result, STATUS_ACCESS_DENIED);
                CloseHandle(Thread);
            }
            Status = RtlImpersonateSelf(SecurityImpersonation);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                HANDLE NoToken = NULL;
                InitMessage(&Message, Magic + 99);
                Message.Header.u2.s2.Type = LPC_REQUEST;
                ok_hex(pSendSecurity(Client, 0, &Message.Header, NULL, NULL, NULL,
                                     NULL, NULL, Id), STATUS_ACCESS_DENIED);
                ok_hex(NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                             &NoToken, sizeof(NoToken)), STATUS_SUCCESS);
            }
            ok_hex(pQuerySecurityContext(Client, Id, &Info), STATUS_SUCCESS);
            ok_eq_ulong(Info.State, RC95_ALPC_SECURITY_ACTIVE);
        }
        InitMessage(&Message, Magic + 65);
        Message.Header.u2.s2.Type = LPC_REQUEST;
        InitContext(&Context);
        Status = Id ? pSendSecurity(Client, 0, &Message.Header, &Context.Header, NULL, NULL,
                                     NULL, NULL, Id) : STATUS_UNSUCCESSFUL;
        ok_hex(Status, STATUS_SUCCESS);
        /* Fallback datagram/request keeps the counterpart from hanging
         * indefinitely when a target implementation is broken. */
        if (!NT_SUCCESS(Status)) pSendReceive(Client, 0, &Message.Header, &Context.Header,
                                               NULL, NULL, NULL, NULL);
        Size = sizeof(Reply);
        Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status)) ok_eq_ulong(Reply.Value, Magic + 66);
        if (Id)
        {
            ok_hex(pQuerySecurityContext(Client, Id, &Info), STATUS_SUCCESS);
            ok_eq_ulong(Info.OutstandingRequests, 0);
        }
        ResetEvent(RequestChecked);
        InitMessage(&Message, Magic + 67);
        Message.Header.u2.s2.Type = LPC_REQUEST;
        InitContext(&Context);
        Status = Id ? pSendSecurity(Client, 0, &Message.Header, &Context.Header, NULL, NULL,
                                     NULL, NULL, Id) : STATUS_UNSUCCESSFUL;
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status)) pSendReceive(Client, 0, &Message.Header, &Context.Header,
                                               NULL, NULL, NULL, NULL);
        if (Id)
        {
            ok_hex(pRevokeSecurityContext(Client, Id), STATUS_SUCCESS);
            ok_hex(pRevokeSecurityContext(Client, Id), STATUS_NOT_FOUND);
            ok_hex(pQuerySecurityContext(Client, Id, &Info), STATUS_SUCCESS);
            ok_eq_ulong(Info.State, RC95_ALPC_SECURITY_REVOKED);
            ok_eq_ulong(Info.OutstandingRequests, 0);
            ok_hex(pSendSecurity(Client, 0, &Message.Header, NULL, NULL, NULL,
                                 NULL, NULL, Id), STATUS_ACCESS_DENIED);
            ok_hex(pDeleteSecurityContext(Client, Id), STATUS_SUCCESS);
            ok_hex(pQuerySecurityContext(Client, Id, &Info), STATUS_INVALID_HANDLE);
        }
        SetEvent(RequestChecked);
        Size = sizeof(Reply);
        Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status)) ok_eq_ulong(Reply.Value, Magic + 68);
    }

    /* The receiver cancels a delivered synchronous request explicitly. */
    InitMessage(&Message, Magic + 8);
    Size = sizeof(Reply);
    Status = pSendReceive(Client, ALPC_MSGFLG_SYNC_REQUEST, &Message.Header, NULL,
                          &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_CANCELLED);
    CheckRequests(Client, 0);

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
    CheckRequests(Client, 0);

    if (pOfferSection)
    {
        Size = 0;
        ok_hex(pCreateSection(Client, 0, NULL, 4096, &DisconnectSection, &Size), STATUS_SUCCESS);
    }
    /* The client exits only after the server disconnects, waking this wait. */
    Timeout.QuadPart = -50000000;
    Size = sizeof(Reply);
    Status = pSendReceive(Client, 0, NULL, NULL, &Reply.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_PORT_DISCONNECTED);
    if (Status == STATUS_PORT_DISCONNECTED)
    {
        ALPC_HANDLE SectionId = NULL;
        if (DisconnectSection)
        {
            RC95_ALPC_SECTION_INFORMATION Accounting;
            ULONG SectionReturned;
            ok_hex(pQuery(Client, Rc95AlpcSectionInformation, &Accounting, sizeof(Accounting),
                          &SectionReturned), STATUS_SUCCESS);
            ok_eq_ulong(Accounting.RegisteredSections, 0);
            ok_eq_ulong(Accounting.RegisteredBytes, 0);
        }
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
    PVOID LiveView = NULL;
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
    pOpenSection = (void *)GetProcAddress(Ntdll, "NtRc95AlpcOpenPortSection");
    pOffer = (void *)GetProcAddress(Ntdll, "NtRc95AlpcOfferHandle");
    pRedeem = (void *)GetProcAddress(Ntdll, "NtRc95AlpcRedeemHandle");
    pRevoke = (void *)GetProcAddress(Ntdll, "NtRc95AlpcRevokeHandle");
    TestGrants = pOffer && pRedeem && pRevoke;
    pOfferSection = (void *)GetProcAddress(Ntdll, "NtRc95AlpcOfferSection");
    pRevokeSecurity = (void *)GetProcAddress(Ntdll, "NtRc95AlpcRevokeSecurity");
    pAckCompletion = (void *)GetProcAddress(Ntdll, "NtRc95AlpcAckCompletion");
    pSendGrant = (void *)GetProcAddress(Ntdll, "NtRc95AlpcSendWithGrant");
    pQueryCompletions = (void *)GetProcAddress(Ntdll, "NtRc95AlpcQueryCompletions");
    pAckCompletions = (void *)GetProcAddress(Ntdll, "NtRc95AlpcAckCompletions");
    pSnapshot = (void *)GetProcAddress(Ntdll, "NtRc95AlpcCreateCompletionSnapshot");
    pOpenList = (void *)GetProcAddress(Ntdll, "NtRc95AlpcOpenCompletionList");
    pQueryPortSection = (void *)GetProcAddress(Ntdll, "NtRc95AlpcQueryPortSection");
    pMapSectionView = (void *)GetProcAddress(Ntdll, "NtRc95AlpcMapSectionView");
    pQuerySectionView = (void *)GetProcAddress(Ntdll, "NtRc95AlpcQuerySectionView");
    pDeleteSectionView = (void *)GetProcAddress(Ntdll, "NtRc95AlpcDeleteSectionView");
    pCreateSecurityContext = (void *)GetProcAddress(Ntdll, "NtRc95AlpcCreateSecurityContext");
    pQuerySecurityContext = (void *)GetProcAddress(Ntdll, "NtRc95AlpcQuerySecurityContext");
    pRevokeSecurityContext = (void *)GetProcAddress(Ntdll, "NtRc95AlpcRevokeSecurityContext");
    pDeleteSecurityContext = (void *)GetProcAddress(Ntdll, "NtRc95AlpcDeleteSecurityContext");
    pSendSecurity = (void *)GetProcAddress(Ntdll, "NtRc95AlpcSendWithSecurity");
    pAcceptSectionGrant = (void *)GetProcAddress(Ntdll, "NtRc95AlpcAcceptSectionGrant");
    pRevokeCapabilities = (void *)GetProcAddress(Ntdll, "NtRc95AlpcRevokeRequestCapabilities");
    pCloseList = (void *)GetProcAddress(Ntdll, "NtRc95AlpcCloseCompletionList");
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
    {
        RC95_ALPC_REQUEST_INFORMATION Requests = {0, 1};
        ok_hex(pSet(Listener, Rc95AlpcRequestInformation, &Requests, sizeof(Requests)), STATUS_SUCCESS);
        CheckRequests(Listener, 0);
        RequestDelivered = CreateEventW(NULL, FALSE, FALSE, NULL);
        RequestChecked = CreateEventW(NULL, FALSE, FALSE, NULL);
        ok(RequestDelivered && RequestChecked, "Request quota test events unavailable\n");
    }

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
        if (pOpenSection)
        {
            HANDLE Section = NULL;
            RC95_ALPC_SECTION_INFORMATION Accounting, Limit = {0, 0, 1, 4096};
            ULONG SectionReturned;
            ALPC_HANDLE Excess = NULL;
            SIZE_T ExcessSize;
            PVOID Base = NULL;
            SIZE_T View = 4096;
            ok_hex(pQuery(Listener, Rc95AlpcSectionInformation, &Accounting, sizeof(Accounting),
                          &SectionReturned), STATUS_SUCCESS);
            ok_eq_ulong(Accounting.RegisteredSections, 1);
            ok_eq_ulong(Accounting.RegisteredBytes, Size);
            ok_hex(pSet(Listener, Rc95AlpcSectionInformation, &Limit, sizeof(Limit)), STATUS_SUCCESS);
            ok_hex(pCreateSection(Listener, 0, NULL, 4096, &Excess, &ExcessSize), STATUS_QUOTA_EXCEEDED);
            Limit.SectionLimit = RC95_ALPC_LISTENER_SECTION_COUNT;
            Limit.ByteLimit = RC95_ALPC_LISTENER_SECTION_CAPACITY;
            ok_hex(pSet(Listener, Rc95AlpcSectionInformation, &Limit, sizeof(Limit)), STATUS_SUCCESS);
            ok_hex(pOpenSection(Listener, SectionId, SECTION_MAP_EXECUTE, &Section), STATUS_ACCESS_DENIED);
            Status = pOpenSection(Listener, SectionId, SECTION_MAP_READ | SECTION_MAP_WRITE, &Section);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL,
                                            &View, ViewUnmap, 0, PAGE_READWRITE);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    *(volatile ULONG *)Base = Magic;
                    ok_eq_ulong(*(volatile ULONG *)Base, Magic);
                    NtUnmapViewOfSection(NtCurrentProcess(), Base);
                }
                NtClose(Section);
            }
        }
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
        if (pOpenSection)
        {
            RC95_ALPC_SECTION_INFORMATION Accounting;
            HANDLE Section = NULL;
            ULONG SectionReturned;
            ok_hex(pOpenSection(Listener, SectionId, SECTION_MAP_READ, &Section), STATUS_INVALID_HANDLE);
            ok_hex(pQuery(Listener, Rc95AlpcSectionInformation, &Accounting, sizeof(Accounting),
                          &SectionReturned), STATUS_SUCCESS);
            ok_eq_ulong(Accounting.RegisteredSections, 0);
            ok_eq_ulong(Accounting.RegisteredBytes, 0);
        }
        SectionId = NULL;
    }
    if (pMapSectionView && pQuerySectionView && pDeleteSectionView && pOpenSection)
    {
        RC95_ALPC_VIEW_INFORMATION Info, Queried;
        ALPC_HANDLE ManagedId = NULL;
        HANDLE Section = NULL;
        SIZE_T Actual, ViewSize;
        PVOID Base, Replacement, ProtectBase;
        ULONG OldProtect;
        Status = pCreateSection(Listener, 0, NULL, 4096, &ManagedId, &Actual);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok_hex(pMapSectionView(Listener, ManagedId, PAGE_EXECUTE_READ, 0, &Info),
                   STATUS_INVALID_PARAMETER);
            ok_hex(pMapSectionView(Listener, ManagedId, PAGE_READWRITE, (ULONG)Actual + 1, &Info),
                   STATUS_INVALID_VIEW_SIZE);
            Status = pMapSectionView(Listener, ManagedId, PAGE_READWRITE, 0, &Info);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                Base = UlongToPtr(Info.Base);
                ok(Info.Id && Info.SectionId == HandleToUlong(ManagedId) &&
                   Rc95Wow64GuestRange(Info.Base, Info.Size), "Invalid managed view\n");
                ok_hex(pQuerySectionView(Listener, Info.Id, &Queried), STATUS_SUCCESS);
                ok(!memcmp(&Info, &Queried, sizeof(Info)), "View metadata differs\n");
                *(volatile ULONG*)Base = Magic;
                ProtectBase = Base;
                ViewSize = Info.Size;
                Status = NtProtectVirtualMemory(NtCurrentProcess(), &ProtectBase, &ViewSize,
                                                PAGE_EXECUTE_READWRITE, &OldProtect);
                ok(!NT_SUCCESS(Status), "Managed view protection changed: %lx\n", Status);
                ok_hex(NtUnmapViewOfSection(NtCurrentProcess(), Base), STATUS_SUCCESS);
                ok_hex(pQuerySectionView(Listener, Info.Id, &Queried), STATUS_NOT_MAPPED_VIEW);
                Status = pOpenSection(Listener, ManagedId, SECTION_MAP_READ | SECTION_MAP_WRITE, &Section);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    /* Deliberately reuse the same address AND section object.
                     * A stale managed identity must not remove the new VAD. */
                    Replacement = Base;
                    ViewSize = Info.Size;
                    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Replacement, 0, 0,
                                                NULL, &ViewSize, ViewUnmap, 0, PAGE_READWRITE);
                    ok_hex(Status, STATUS_SUCCESS);
                    ok_hex(pDeleteSectionView(Listener, Info.Id), STATUS_SUCCESS);
                    if (NT_SUCCESS(Status))
                    {
                        MEMORY_BASIC_INFORMATION Basic;
                        Status = NtQueryVirtualMemory(NtCurrentProcess(), Replacement,
                                                      MemoryBasicInformation, &Basic, sizeof(Basic), NULL);
                        ok_hex(Status, STATUS_SUCCESS);
                        if (NT_SUCCESS(Status))
                            ok_eq_ulong(Basic.State, MEM_COMMIT);
                        NtUnmapViewOfSection(NtCurrentProcess(), Replacement);
                    }
                    NtClose(Section);
                }
                else pDeleteSectionView(Listener, Info.Id);
                ok_hex(pQuerySectionView(Listener, Info.Id, &Queried), STATUS_INVALID_HANDLE);
            }
            Status = pMapSectionView(Listener, ManagedId, PAGE_READONLY, 4096, &Info);
            ok_hex(Status, STATUS_SUCCESS);
            ok_hex(pDeleteSection(Listener, 0, ManagedId), STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ULONG Attempt;
                MEMORY_BASIC_INFORMATION Basic;
                LARGE_INTEGER Delay;
                Delay.QuadPart = -100000; /* 10ms */
                ok_hex(pQuerySectionView(Listener, Info.Id, &Queried), STATUS_INVALID_HANDLE);
                for (Attempt = 0; Attempt < 200; ++Attempt)
                {
                    Status = NtQueryVirtualMemory(NtCurrentProcess(), UlongToPtr(Info.Base),
                                                  MemoryBasicInformation, &Basic, sizeof(Basic), NULL);
                    if (NT_SUCCESS(Status) && Basic.State == MEM_FREE) break;
                    NtDelayExecution(FALSE, &Delay);
                }
                ok(Attempt < 200, "Retirement worker did not release managed view\n");
            }
        }
    }
    if (pQueryPortSection && pOpenSection)
    {
        RC95_ALPC_PORT_SECTION_INFO Info;
        HANDLE ReadOnly = NULL, Writer = NULL, Imported = NULL;
        LARGE_INTEGER SectionSize;
        ALPC_HANDLE ReadId = NULL;
        SIZE_T Actual;
        SectionSize.QuadPart = 4096;
        Status = NtCreateSection(&Writer, SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE,
                                  NULL, &SectionSize, PAGE_READWRITE, SEC_COMMIT, NULL);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = NtDuplicateObject(NtCurrentProcess(), Writer, NtCurrentProcess(), &Imported,
                                       SECTION_QUERY | SECTION_MAP_READ, 0, 0);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok_hex(pCreateSection(Listener, 0, Imported, 4096, &ReadId, &Actual), STATUS_ACCESS_DENIED);
                Status = pCreateSection(Listener, RC95_ALPC_SECTION_READ_ONLY, Imported, 4096, &ReadId, &Actual);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    ok_hex(pQueryPortSection(Listener, ReadId, &Info), STATUS_SUCCESS);
                    ok_eq_ulong(Info.Size, Actual);
                    ok_eq_ulong(Info.Access, SECTION_QUERY | SECTION_MAP_READ);
                    ok_eq_ulong(Info.Flags, RC95_ALPC_SECTION_READ_ONLY);
                    ok_hex(pOpenSection(Listener, ReadId, SECTION_MAP_WRITE, &ReadOnly), STATUS_ACCESS_DENIED);
                    ok_hex(pOpenSection(Listener, ReadId, SECTION_MAP_READ, &ReadOnly), STATUS_SUCCESS);
                    if (ReadOnly) NtClose(ReadOnly);
                    ok_hex(pDeleteSection(Listener, 0, ReadId), STATUS_SUCCESS);
                    ok_hex(pQueryPortSection(Listener, ReadId, &Info), STATUS_INVALID_HANDLE);
                }
                NtClose(Imported);
            }
            NtClose(Writer);
        }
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
    CheckQueue(Listener, 1, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    Size = sizeof(PORT_MESSAGE);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(Size, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    CheckQueue(Listener, 1, sizeof(PORT_MESSAGE) + sizeof(ULONG));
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
    ok_hex(NtWaitForSingleObject(Listener, FALSE, &Timeout), STATUS_SUCCESS);
    CheckQueue(Server, 1, sizeof(PORT_MESSAGE) + sizeof(ULONG));
    CheckQueue(Listener, CompetingThread ? 2 : 1,
               (CompetingThread ? 2 : 1) * (sizeof(PORT_MESSAGE) + sizeof(ULONG)));
    if (CompetingThread)
    {
        RC95_ALPC_QUEUE_INFORMATION Queue = {0, 0, 1, 4096};
        ok_hex(pSet(Listener, Rc95AlpcQueueInformation, &Queue, sizeof(Queue)), STATUS_DEVICE_BUSY);
    }
    Size = sizeof(Message);
    Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size, NULL, &Timeout);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS) goto Cleanup;
    ok_eq_ulong(Message.Header.u2.s2.Type, LPC_REQUEST);
    CheckQueue(Server, 0, 0);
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
        /* The client set a one-message receive quota before its sync
         * request. A second datagram cannot be queued until cancellation. */
        ok_hex(pSendReceive(Server, 0, &Datagram.Header, NULL, NULL, NULL, NULL, NULL),
               STATUS_QUOTA_EXCEEDED);
        Forged = MessageAttributes.Context;
        Forged.Sequence++;
        ok_hex(pCancel(Server, 0, &Forged), STATUS_INVALID_PARAMETER);
        Status = pCancel(Index ? Listener : Server,
                         Index ? ALPC_CANCELFLG_TRY_CANCEL : 0, &MessageAttributes.Context);
        ok_hex(Status, STATUS_SUCCESS);
        ok_hex(pCancel(Server, 0, &MessageAttributes.Context), STATUS_NOT_FOUND);
    }

    {
        RC95_ALPC_REPLY_INFORMATION Replies = {0, 0, sizeof(PORT_MESSAGE)};
        RC95_ALPC_MESSAGE_STATE State;
        PORT_MESSAGE Forged = Message.Header;
        ULONG ReplyReturned;
        ok_hex(pQueryMessage(Listener, &Message.Header, Rc95AlpcMessageStateInformation,
                             &State, sizeof(State), &ReplyReturned), STATUS_SUCCESS);
        ok_eq_ulong(State.State, RC95_ALPC_REQUEST_DELIVERED);
        ok_eq_ulong(State.Status, STATUS_PENDING);
        ok_eq_ulong(State.Flags, 0);
        Forged.ClientId.UniqueThread = NULL;
        ok_hex(pQueryMessage(Listener, &Forged, Rc95AlpcMessageStateInformation,
                             &State, sizeof(State), &ReplyReturned), STATUS_NOT_FOUND);
        /* The first reply exceeds the storage limit, but the same
         * outstanding delivered request remains eligible for retry. */
        ok_hex(pSet(Listener, Rc95AlpcReplyInformation, &Replies, sizeof(Replies)), STATUS_SUCCESS);
        ok_hex(pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header,
                            NULL, NULL, NULL, NULL, NULL), STATUS_QUOTA_EXCEEDED);
        ok_hex(pQuery(Listener, Rc95AlpcReplyInformation, &Replies, sizeof(Replies), &ReplyReturned), STATUS_SUCCESS);
        ok_eq_ulong(Replies.RetainedReplies, 0);
        ok_eq_ulong(Replies.RetainedNativeBytes, 0);
        Replies.NativeByteLimit = RC95_ALPC_LISTENER_REPLY_BYTES;
        ok_hex(pSet(Listener, Rc95AlpcReplyInformation, &Replies, sizeof(Replies)), STATUS_SUCCESS);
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
    CheckQueue(Listener, 0, 0);
    CheckRequests(Listener, 1);
    {
        RC95_ALPC_MESSAGE_STATE State;
        ULONG StateReturned;
        ok_hex(pQueryMessage(Listener, &Message.Header, Rc95AlpcMessageStateInformation,
                             NULL, 0, &StateReturned), STATUS_BUFFER_TOO_SMALL);
        ok_eq_ulong(StateReturned, sizeof(State));
        ok_hex(pQueryMessage(Server, &Message.Header, Rc95AlpcMessageStateInformation,
                             &State, sizeof(State), &StateReturned), STATUS_SUCCESS);
        ok_eq_ulong(State.State, RC95_ALPC_REQUEST_DELIVERED);
        ok_eq_ulong(State.Flags, RC95_ALPC_REQUEST_ASYNC);
    }
    if (RequestDelivered && RequestChecked)
    {
        if (TestGrants && pSendGrant)
        {
            RC95_ALPC_GRANT_INFORMATION Grant;
            ULONG GrantReturned;
            /* This precedes the sender's delivered notification, so a
             * post-submission offer could not satisfy this assertion. */
            ok_hex(pQueryMessage(Server, &Message.Header, Rc95AlpcMessageGrantInformation,
                                 &Grant, sizeof(Grant), &GrantReturned), STATUS_SUCCESS);
            ok_eq_ulong(Grant.State, RC95_ALPC_GRANT_OFFERED);
            ok_eq_ulong(Grant.Kind, RC95_ALPC_GRANT_EVENT);
        }
        SetEvent(RequestDelivered);
        ok_eq_ulong(WaitForSingleObject(RequestChecked, 5000), WAIT_OBJECT_0);
        if (TestGrants)
        {
            RC95_ALPC_GRANT_INFORMATION Grant;
            ULONG GrantReturned;
            HANDLE Event = NULL;
            PORT_MESSAGE Forged = Message.Header;
            Forged.ClientId.UniqueThread = NULL;
            ok_hex(pQueryMessage(Listener, &Message.Header, Rc95AlpcMessageGrantInformation,
                                 &Grant, sizeof(Grant), &GrantReturned), STATUS_SUCCESS);
            ok_eq_ulong(Grant.State, RC95_ALPC_GRANT_OFFERED);
            ok_eq_ulong(Grant.Kind, RC95_ALPC_GRANT_EVENT);
            ok_hex(pRedeem(Server, &Forged, EVENT_MODIFY_STATE, &Event), STATUS_NOT_FOUND);
            ok_hex(pRedeem(Server, &Message.Header, EVENT_ALL_ACCESS, &Event), STATUS_ACCESS_DENIED);
            Status = pRedeem(Server, &Message.Header, EVENT_MODIFY_STATE, &Event);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok_hex(NtSetEvent(Event, NULL), STATUS_SUCCESS);
                NtClose(Event);
                Event = NULL;
            }
            ok_hex(pRedeem(Listener, &Message.Header, EVENT_MODIFY_STATE, &Event), STATUS_NOT_FOUND);
            ok_hex(pQueryMessage(Server, &Message.Header, Rc95AlpcMessageGrantInformation,
                                 &Grant, sizeof(Grant), &GrantReturned), STATUS_SUCCESS);
            ok_eq_ulong(Grant.State, RC95_ALPC_GRANT_CLAIMED);
        }
    }
    if (TestGrants && pSendGrant)
    {
        HANDLE NoToken = NULL;
        Status = pImpersonate(Listener, &Message.Header, 0);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status)) NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                                      &NoToken, sizeof(NoToken));
    }
    else CheckImpersonation(Listener, &Message.Header);
    ok_eq_ulong(MessageAttributes.Header.ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(MessageAttributes.Context.PortContext == Context, "Incorrect communication context\n");
    ok_eq_ulong(MessageAttributes.Context.MessageId, Message.Header.MessageId);
    Message.Value++;
    Status = pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                          NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);

    if (pAckCompletion)
    {
        RC95_ALPC_COMPLETION_INFORMATION Notification, Again;
        ULONG ReturnedBytes;
        Status = pQuery(Listener, Rc95AlpcCompletionInformation, &Notification,
                        sizeof(Notification), &ReturnedBytes);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status) && Notification.Count)
        {
            ok_eq_ulong(ReturnedBytes, sizeof(Notification));
            ok(Notification.Head.Sequence != 0, "Zero journal sequence\n");
            ok_hex(pQuery(Listener, Rc95AlpcCompletionInformation, &Again,
                          sizeof(Again), NULL), STATUS_SUCCESS);
            ok_eq_ulong(Again.Head.Sequence, Notification.Head.Sequence);
            if (pOpenList)
            {
                HANDLE LiveSection = NULL, AgainSection = NULL;
                SIZE_T LiveSize = 4096;
                Status = pOpenList(Listener, &LiveSection);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    Status = pOpenList(Listener, &AgainSection);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status)) NtClose(AgainSection);
                    Status = NtMapViewOfSection(LiveSection, NtCurrentProcess(), &LiveView,
                                                0, 0, NULL, &LiveSize, ViewUnmap, 0, PAGE_READWRITE);
                    ok(Status == STATUS_ACCESS_DENIED || Status == STATUS_SECTION_PROTECTION,
                       "Unexpected writable map status %lx\n", Status);
                    if (NT_SUCCESS(Status)) NtUnmapViewOfSection(NtCurrentProcess(), LiveView);
                    LiveView = NULL;
                    LiveSize = 4096;
                    Status = NtMapViewOfSection(LiveSection, NtCurrentProcess(), &LiveView,
                                                0, 0, NULL, &LiveSize, ViewUnmap, 0, PAGE_READONLY);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status))
                    {
                        PVOID Protect = LiveView;
                        SIZE_T ProtectSize = 4096;
                        ULONG Old;
                        RC95_ALPC_COMPLETION_LIST *Live = LiveView;
                        ok_eq_ulong(Live->Version, RC95_ALPC_COMPLETION_LIST_VERSION);
                        ok_eq_ulong(Live->Limit, RC95_ALPC_COMPLETION_LIMIT);
                        ok_hex(NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &ProtectSize,
                                                      PAGE_READWRITE, &Old), STATUS_INVALID_PAGE_PROTECTION);
                    }
                    else LiveView = NULL;
                    NtClose(LiveSection);
                }
            }
            if (pQueryCompletions && pAckCompletions && pSnapshot)
            {
                RC95_ALPC_COMPLETION_RECORD Records[RC95_ALPC_COMPLETION_LIMIT];
                RC95_ALPC_COMPLETION_SNAPSHOT *Snapshot;
                HANDLE Section = NULL;
                PVOID Base = NULL;
                SIZE_T ViewSize = 4096;
                ULONG Count = 0;
                ok_hex(pQueryCompletions(Listener, Records, 0, &Count), STATUS_INVALID_PARAMETER);
                ok_hex(pQueryCompletions(Listener, Records, 2, (PULONG)Records), STATUS_INVALID_PARAMETER);
                ok_hex(pQueryCompletions(Listener, Records, 2, &Count), STATUS_SUCCESS);
                ok(Count && Count <= 2, "Unexpected record count %lu\n", Count);
                if (Count) ok_eq_ulong(Records[0].Sequence, Notification.Head.Sequence);
                Status = pSnapshot(Listener, &Section);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL,
                                                &ViewSize, ViewUnmap, 0, PAGE_READWRITE);
                    ok_hex(Status, STATUS_ACCESS_DENIED);
                    if (NT_SUCCESS(Status)) NtUnmapViewOfSection(NtCurrentProcess(), Base);
                    Base = NULL;
                    ViewSize = 4096;
                    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL,
                                                &ViewSize, ViewUnmap, 0, PAGE_READONLY);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status))
                    {
                        Snapshot = Base;
                        ok_eq_ulong(Snapshot->Version, RC95_ALPC_COMPLETION_SNAPSHOT_VERSION);
                        ok_eq_ulong(Snapshot->Limit, RC95_ALPC_COMPLETION_LIMIT);
                        ok(Snapshot->Count >= Count, "Snapshot count is too small\n");
                        ok_eq_ulong(Snapshot->Records[0].Sequence, Notification.Head.Sequence);
                        if (Count)
                        {
                            ULONG Generation = LiveView ?
                                ((volatile RC95_ALPC_COMPLETION_LIST *)LiveView)->Generation : 0;
                            ok_hex(pAckCompletions(Listener, Notification.Head.Sequence + 1, Count), STATUS_NOT_FOUND);
                            ok_hex(pAckCompletions(Listener, Notification.Head.Sequence, Count), STATUS_SUCCESS);
                            if (LiveView)
                                ok(((volatile RC95_ALPC_COMPLETION_LIST *)LiveView)->Generation != Generation,
                                   "Live mirror did not publish acknowledgement\n");
                            ok_hex(pAckCompletions(Listener, Notification.Head.Sequence, Count), STATUS_NOT_FOUND);
                            /* The mapped snapshot must remain unchanged after acknowledgement. */
                            ok_eq_ulong(Snapshot->Records[0].Sequence, Notification.Head.Sequence);
                        }
                        NtUnmapViewOfSection(NtCurrentProcess(), Base);
                    }
                    NtClose(Section);
                }
            }
            else
            {
                ok_hex(pAckCompletion(Listener, Notification.Head.Sequence + 1), STATUS_NOT_FOUND);
                ok_hex(pAckCompletion(Listener, Notification.Head.Sequence), STATUS_SUCCESS);
                ok_hex(pAckCompletion(Listener, Notification.Head.Sequence), STATUS_NOT_FOUND);
            }
        }
        else ok(0, "Missing completion notification\n");
    }
    if (pCloseList && LiveView)
    {
        RC95_ALPC_COMPLETION_LIST *OldMirror = LiveView;
        HANDLE NewSection = NULL;
        SIZE_T NewSize = 4096;
        ULONG Frozen;
        ok_hex(pCloseList(Listener), STATUS_SUCCESS);
        ok_eq_ulong(OldMirror->Flags, RC95_ALPC_COMPLETION_LIST_CLOSED);
        Frozen = OldMirror->Generation;
        ok_hex(pCloseList(Listener), STATUS_NOT_FOUND);
        Status = pOpenList(Listener, &NewSection);
        ok_hex(Status, STATUS_SUCCESS);
        LiveView = NULL;
        if (NT_SUCCESS(Status))
        {
            Status = NtMapViewOfSection(NewSection, NtCurrentProcess(), &LiveView,
                                        0, 0, NULL, &NewSize, ViewUnmap, 0, PAGE_READONLY);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
                ok_eq_ulong(((RC95_ALPC_COMPLETION_LIST *)LiveView)->Flags, 0);
            else LiveView = NULL;
            NtClose(NewSection);
        }
        ok_eq_ulong(OldMirror->Generation, Frozen);
        ok_eq_ulong(OldMirror->Flags, RC95_ALPC_COMPLETION_LIST_CLOSED);
        NtUnmapViewOfSection(NtCurrentProcess(), OldMirror);
    }
    if (TestGrants && pOfferSection && pRevokeSecurity && pOpenSection && RequestChecked)
    {
        HANDLE Section = NULL, NoToken = NULL;
        PVOID View = NULL;
        SIZE_T ViewSize = 4096;
        InitContext(&MessageAttributes);
        Size = sizeof(Message);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                              &MessageAttributes.Header, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS) goto Cleanup;
        ok_eq_ulong(Message.Value, Magic + 61);
        ok_eq_ulong(WaitForSingleObject(RequestChecked, 5000), WAIT_OBJECT_0);
        Status = pImpersonate(Listener, &Message.Header, 0);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status)) NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                                      &NoToken, sizeof(NoToken));
        ok_hex(pRedeem(Server, &Message.Header, SECTION_MAP_WRITE, &Section), STATUS_ACCESS_DENIED);
        if (TestAcceptSection())
        {
            RC95_ALPC_ACCEPTED_SECTION_INFO Accepted;
            RC95_ALPC_VIEW_INFORMATION Managed;
            ok_hex(pAcceptSectionGrant(Listener, &Message.Header, RC95_ALPC_SECTION_READ_ONLY, &Accepted),
                   STATUS_ACCESS_DENIED);
            ok_hex(pAcceptSectionGrant(Server, &Message.Header, 0, &Accepted), STATUS_ACCESS_DENIED);
            Status = pAcceptSectionGrant(Server, &Message.Header, RC95_ALPC_SECTION_READ_ONLY, &Accepted);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ALPC_HANDLE Id = UlongToHandle(Accepted.Id);
                ok_eq_ulong(Accepted.Access, SECTION_QUERY | SECTION_MAP_READ);
                ok_hex(pRedeem(Server, &Message.Header, SECTION_MAP_READ, &Section), STATUS_NOT_FOUND);
                ok_hex(pMapSectionView(Server, Id, PAGE_READWRITE, 0, &Managed), STATUS_ACCESS_DENIED);
                Status = pMapSectionView(Server, Id, PAGE_READONLY, 0, &Managed);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    ok_eq_ulong(*(volatile ULONG*)UlongToPtr(Managed.Base), Magic + 61);
                    ok_hex(pDeleteSectionView(Server, Managed.Id), STATUS_SUCCESS);
                }
                ok_hex(pDeleteSection(Server, 0, Id), STATUS_SUCCESS);
            }
        }
        else
        {
            Status = pRedeem(Server, &Message.Header, SECTION_MAP_READ, &Section);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                Status = NtMapViewOfSection(Section, NtCurrentProcess(), &View, 0, 0, NULL,
                                            &ViewSize, ViewUnmap, 0, PAGE_READONLY);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                {
                    ok_eq_ulong(*(ULONG *)View, Magic + 61);
                    NtUnmapViewOfSection(NtCurrentProcess(), View);
                }
                NtClose(Section);
            }
        }
        Message.Value++;
        ok_hex(pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                            NULL, NULL, NULL, NULL), STATUS_SUCCESS);
    }

    if (TestGrants && pRevokeCapabilities && pSendGrant && RequestChecked)
    {
        HANDLE Granted = NULL, NoToken = NULL;
        InitContext(&MessageAttributes);
        Size = sizeof(Message);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                              &MessageAttributes.Header, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS) goto Cleanup;
        ok_eq_ulong(Message.Value, Magic + 63);
        ok_eq_ulong(WaitForSingleObject(RequestChecked, 5000), WAIT_OBJECT_0);
        ok_hex(pRedeem(Server, &Message.Header, EVENT_MODIFY_STATE, &Granted), STATUS_NOT_FOUND);
        if (Granted) NtClose(Granted);
        Status = pImpersonate(Listener, &Message.Header, 0);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status)) NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                                        &NoToken, sizeof(NoToken));
        Message.Value++;
        ok_hex(pSendReceive(Listener, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                            NULL, NULL, NULL, NULL), STATUS_SUCCESS);
    }

    if (TestSecurityContexts())
    {
        ULONG InvalidId = 0;
        HANDLE NoToken = NULL;
        ok_hex(pCreateSecurityContext(Listener, &InvalidId), STATUS_ACCESS_DENIED);
        ok_hex(pCreateSecurityContext(Server, &InvalidId), STATUS_ACCESS_DENIED);
        InitContext(&MessageAttributes);
        Size = sizeof(Message);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                              &MessageAttributes.Header, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status)) goto Cleanup;
        ok_eq_ulong(Message.Value, Magic + 65);
        CheckImpersonation(Server, &Message.Header);
        Message.Value++;
        ok_hex(pSendReceive(Server, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                            NULL, NULL, NULL, NULL), STATUS_SUCCESS);
        InitContext(&MessageAttributes);
        Size = sizeof(Message);
        Status = pSendReceive(Listener, 0, NULL, NULL, &Message.Header, &Size,
                              &MessageAttributes.Header, &Timeout);
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status)) goto Cleanup;
        ok_eq_ulong(Message.Value, Magic + 67);
        ok_eq_ulong(WaitForSingleObject(RequestChecked, 5000), WAIT_OBJECT_0);
        Status = pImpersonate(Server, &Message.Header, 0);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        if (NT_SUCCESS(Status)) NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken,
                                                        &NoToken, sizeof(NoToken));
        Message.Value++;
        ok_hex(pSendReceive(Server, ALPC_MSGFLG_REPLY_MESSAGE, &Message.Header, NULL,
                            NULL, NULL, NULL, NULL), STATUS_SUCCESS);
    }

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
    if (RequestDelivered) SetEvent(RequestDelivered);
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
    if (LiveView)
    {
        RC95_ALPC_COMPLETION_LIST *Live = LiveView;
        ok_eq_ulong(Live->Flags, RC95_ALPC_COMPLETION_LIST_CLOSED);
        ok_eq_ulong(Live->Count, 0);
        ok(!(Live->Generation & 1), "Unstable frozen mirror\n");
        ok_hex(NtUnmapViewOfSection(NtCurrentProcess(), LiveView), STATUS_SUCCESS);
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
    if (RequestDelivered) CloseHandle(RequestDelivered);
    if (RequestChecked) CloseHandle(RequestChecked);
    RequestDelivered = RequestChecked = NULL;
}
