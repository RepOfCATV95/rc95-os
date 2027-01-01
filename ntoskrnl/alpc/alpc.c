/*
 * PROJECT:     RC95-OS Kernel
 * PURPOSE:     Native ALPC inline-message transport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntoskrnl.h>
#include <ndk/alpcfuncs.h>
#include <reactos/rc95wow64.h>

#define ALPC_TAG 'cplA'
/* Conservative inline transport limits; no section or handle attributes yet. */
#define ALPC_INLINE_LIMIT RC95_ALPC_INLINE_LIMIT
C_ASSERT(ALPC_INLINE_LIMIT == RC95_WOW64_ALPC_LIMIT);
#define ALPC_QUEUE_LIMIT 64
#define ALPC_CONNECTION_LIMIT 128
#define ALPC_QUEUE_BYTES (256 * 1024)
#define ALPC_SECTION_LIMIT 16
#define ALPC_RESERVE_LIMIT 16
#define ALPC_RESERVE_BYTES (256 * 1024)
#define ALPC_SECTION_BYTES (16 * 1024 * 1024)
#define ALPC_INLINE_ACCESS (STANDARD_RIGHTS_REQUIRED | PORT_CONNECT)
#define ALPC_SUPPORTED_PORT_FLAGS (ALPC_PORFLG_WAITABLE_PORT | ALPC_PORFLG_ALLOW_IMPERSONATION)
#define ALPC_SID_WORDS ((SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG))
#define ALPC_WAIT_FLAGS (ALPC_MSGFLG_WAIT_USER_MODE | ALPC_MSGFLG_WAIT_ALERTABLE)

typedef struct _ALPC_CHANNEL ALPC_CHANNEL, *PALPC_CHANNEL;
typedef struct _RC95_ALPC_PORT RC95_ALPC_PORT, *PRC95_ALPC_PORT;

typedef struct _ALPC_RESERVE ALPC_RESERVE, *PALPC_RESERVE;

typedef struct _ALPC_PACKET
{
    LIST_ENTRY Link;
    PALPC_CHANNEL Connection;
    PALPC_RESERVE Reserve;
    PORT_MESSAGE Message;
} ALPC_PACKET, *PALPC_PACKET;

struct _ALPC_RESERVE
{
    LIST_ENTRY Link;
    ALPC_HANDLE Id;
    SIZE_T Size;
    volatile LONG References, InUse;
    BOOLEAN Deleted;
    PALPC_PACKET Packet;
};

typedef struct _ALPC_SECTION_RESOURCE
{
    LIST_ENTRY Link;
    ALPC_HANDLE Handle;
    PVOID Section;
    SIZE_T Size;
} ALPC_SECTION_RESOURCE, *PALPC_SECTION_RESOURCE;

typedef struct _ALPC_QUEUE
{
    LIST_ENTRY List;
    KEVENT Event;
    ULONG Count;
    SIZE_T Bytes;
} ALPC_QUEUE, *PALPC_QUEUE;

typedef struct _ALPC_WAITER
{
    LIST_ENTRY Link;
    KEVENT Event;
    ULONG Id;
    ULONG Side;
    BOOLEAN Async;
    BOOLEAN Delivered;
    CLIENT_ID ClientId;
    PEPROCESS SenderProcess;
    PETHREAD SenderThread;
    PACCESS_TOKEN SenderToken;
    SECURITY_CLIENT_CONTEXT Security;
    NTSTATUS Status;
    PALPC_PACKET Reply;
} ALPC_WAITER, *PALPC_WAITER;

struct _ALPC_CHANNEL
{
    LONG References;
    LIST_ENTRY ConnectLink;
    LIST_ENTRY AcceptedLink;
    PRC95_ALPC_PORT Listener;
    BOOLEAN Accepted;
    KEVENT ConnectEvent;
    NTSTATUS ConnectStatus;
    BOOLEAN Pending;
    BOOLEAN Delivered;
    BOOLEAN Disconnected;
    ULONG ConnectId;
    CLIENT_ID ClientId;
    PEPROCESS ConnectProcess;
    PETHREAD ConnectThread;
    PACCESS_TOKEN ConnectToken;
    SECURITY_CLIENT_CONTEXT ConnectSecurity;
    PALPC_PACKET ConnectPacket;
    PALPC_PACKET ConnectReply;
    ALPC_QUEUE Queues[2];
    LIST_ENTRY Waiters;
    ULONG WaiterCount;
    SIZE_T Limit[2];
    PRC95_ALPC_PORT Endpoints[2];
    PVOID ServerContext;
    KPROCESSOR_MODE ServerContextMode;
};

struct _RC95_ALPC_PORT
{
    /* The object manager uses offset zero as the dispatcher object. */
    KEVENT AggregateEvent;
    ULONG Flags;
    SECURITY_QUALITY_OF_SERVICE SecurityQos;
    ULONG OwnerSid[ALPC_SID_WORDS];
    BOOLEAN Listener;
    BOOLEAN Closed;
    BOOLEAN PreferAccepted;
    ULONG Side;
    SIZE_T MaxLength;
    PVOID Context;
    KPROCESSOR_MODE ContextMode;
    ULONG Sequence;
    ALPC_QUEUE Queue;
    LIST_ENTRY Connections;
    LIST_ENTRY AcceptedChannels;
    ULONG ConnectionCount;
    ULONG AcceptedCount;
    PALPC_CHANNEL Channel;
    PVOID CompletionObject;
    PVOID CompletionKey;
    LIST_ENTRY Reserves;
    ULONG ReserveCount;
    SIZE_T ReserveBytes;
    LIST_ENTRY Sections;
    ULONG SectionCount;
    SIZE_T SectionBytes;
    SIZE_T MaxSectionSize;
    SIZE_T MaxTotalSectionSize;
};

C_ASSERT(FIELD_OFFSET(RC95_ALPC_PORT, AggregateEvent) == 0);

static POBJECT_TYPE AlpcPortType;
static KGUARDED_MUTEX AlpcLock;
static volatile LONG AlpcMessageId;

static VOID
AlpcInitQueue(PALPC_QUEUE Queue)
{
    InitializeListHead(&Queue->List);
    KeInitializeEvent(&Queue->Event, NotificationEvent, FALSE);
    Queue->Count = 0;
    Queue->Bytes = 0;
}

static ULONG
AlpcNextId(VOID)
{
    ULONG Previous, Next;
    do
    {
        Previous = (ULONG)InterlockedCompareExchange(&AlpcMessageId, 0, 0);
        if (Previous == MAXULONG) return 0;
        Next = Previous + 1;
    } while ((ULONG)InterlockedCompareExchange(&AlpcMessageId, (LONG)Next,
                                                (LONG)Previous) != Previous);
    return Next;
}

static SIZE_T
AlpcPacketLength(PALPC_PACKET Packet)
{
    return (USHORT)Packet->Message.u1.s1.TotalLength;
}

static VOID
AlpcDereferenceReserve(PALPC_RESERVE Reserve)
{
    if (InterlockedDecrement(&Reserve->References) == 0)
    {
        ExFreePoolWithTag(Reserve->Packet, ALPC_TAG);
        ExFreePoolWithTag(Reserve, ALPC_TAG);
    }
}

static VOID
AlpcFreePacket(PALPC_PACKET Packet)
{
    PALPC_RESERVE Reserve;
    if (!Packet) return;
    Reserve = Packet->Reserve;
    if (!Reserve) ExFreePoolWithTag(Packet, ALPC_TAG);
    else
    {
        /* May be called inside or outside AlpcLock, including after port
         * teardown. The in-flight reference pins the separate reservation. */
        InterlockedExchange(&Reserve->InUse, 0);
        AlpcDereferenceReserve(Reserve);
    }
}

/* AlpcLock held. A deleted reservation remains charged while a
 * packet owns it. Reap completed tombstones before allocating/querying;
 * the in-flight reference independently protects the allocation. */
static VOID
AlpcReapReservesLocked(PRC95_ALPC_PORT Port)
{
    PLIST_ENTRY Link = Port->Reserves.Flink, Next;
    PALPC_RESERVE Reserve;
    while (Link != &Port->Reserves)
    {
        Next = Link->Flink;
        Reserve = CONTAINING_RECORD(Link, ALPC_RESERVE, Link);
        if (Reserve->Deleted && !InterlockedCompareExchange(&Reserve->InUse, 0, 0))
        {
            RemoveEntryList(Link);
            Port->ReserveCount--;
            Port->ReserveBytes -= Reserve->Size;
            AlpcDereferenceReserve(Reserve);
        }
        Link = Next;
    }
}

static NTSTATUS
AlpcTakeReserve(PRC95_ALPC_PORT Port, ULONG Id, SIZE_T Length, PALPC_PACKET *Packet)
{
    PLIST_ENTRY Link;
    PALPC_RESERVE Reserve;
    NTSTATUS Status = STATUS_INVALID_HANDLE;
    KeAcquireGuardedMutex(&AlpcLock);
    if (Port->Closed) Status = STATUS_PORT_DISCONNECTED;
    else
    {
        for (Link = Port->Reserves.Flink; Link != &Port->Reserves; Link = Link->Flink)
        {
            Reserve = CONTAINING_RECORD(Link, ALPC_RESERVE, Link);
            if (Reserve->Deleted || Reserve->Id != UlongToHandle(Id)) continue;
            if (Length > Reserve->Size) Status = STATUS_BUFFER_TOO_SMALL;
            else if (InterlockedCompareExchange(&Reserve->InUse, 1, 0))
                Status = STATUS_DEVICE_BUSY;
            else
            {
                InterlockedIncrement(&Reserve->References);
                *Packet = Reserve->Packet;
                Status = STATUS_SUCCESS;
            }
            break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    return Status;
}

/* All queue and channel transitions take AlpcLock. No user memory or
 * dispatcher waits occur under it. Completion posting is nonblocking. */
static NTSTATUS
AlpcEnqueue(PALPC_QUEUE Queue, PALPC_PACKET Packet, PRC95_ALPC_PORT Notify)
{
    SIZE_T Length = AlpcPacketLength(Packet);
    NTSTATUS Status;
    if (Queue->Count >= ALPC_QUEUE_LIMIT ||
        Length > ALPC_QUEUE_BYTES - Queue->Bytes)
        return STATUS_QUOTA_EXCEEDED;

    /* The referenced completion object cannot disappear until its port
     * is deleted. If posting fails, leave the message unqueued. */
    if (Notify && Notify->CompletionObject)
    {
        Status = IoSetIoCompletion(Notify->CompletionObject, Notify->CompletionKey,
                                   NULL, STATUS_SUCCESS, Length, FALSE);
        if (!NT_SUCCESS(Status)) return Status;
    }
    InsertTailList(&Queue->List, &Packet->Link);
    Queue->Count++;
    Queue->Bytes += Length;
    KeSetEvent(&Queue->Event, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static VOID
AlpcUnlink(PALPC_QUEUE Queue, PALPC_PACKET Packet)
{
    ASSERT(Queue->Count != 0 && Queue->Bytes >= AlpcPacketLength(Packet));
    RemoveEntryList(&Packet->Link);
    Queue->Count--;
    Queue->Bytes -= AlpcPacketLength(Packet);
    if (!Queue->Count) KeClearEvent(&Queue->Event);
}

static VOID
AlpcDrain(PALPC_QUEUE Queue)
{
    PALPC_PACKET Packet;
    while (!IsListEmpty(&Queue->List))
    {
        Packet = CONTAINING_RECORD(Queue->List.Flink, ALPC_PACKET, Link);
        AlpcUnlink(Queue, Packet);
        AlpcFreePacket(Packet);
    }
    KeClearEvent(&Queue->Event);
}

static PACCESS_TOKEN
AlpcReferenceSenderToken(VOID)
{
    BOOLEAN CopyOnOpen, EffectiveOnly;
    SECURITY_IMPERSONATION_LEVEL Level;
    PACCESS_TOKEN Token;

    Token = PsReferenceImpersonationToken(PsGetCurrentThread(), &CopyOnOpen,
                                          &EffectiveOnly, &Level);
    if (Token && Level == SecurityAnonymous)
    {
        ObDereferenceObject(Token);
        return NULL;
    }
    if (!Token) Token = PsReferencePrimaryToken(PsGetCurrentProcess());
    return Token;
}

static BOOLEAN
AlpcPortDisconnectedLocked(PRC95_ALPC_PORT Port)
{
    return Port->Closed || (!Port->Listener &&
           (!Port->Channel || Port->Channel->Disconnected));
}

/* Keep readiness level-triggered, including cancellation and listener
 * multiplexing. All callers hold AlpcLock; the object event lives at offset
 * zero and is distinct from the internal per-channel receive event. */
static VOID
AlpcRefreshPortSignalLocked(PRC95_ALPC_PORT Port)
{
    BOOLEAN Ready;
    PLIST_ENTRY Link;
    PALPC_CHANNEL Channel;

    if (!Port) return;
    Ready = Port->Closed;
    if (!Ready && Port->Listener)
    {
        Ready = Port->Queue.Count != 0;
        for (Link = Port->AcceptedChannels.Flink;
             !Ready && Link != &Port->AcceptedChannels; Link = Link->Flink)
        {
            Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink);
            Ready = Channel->Queues[1].Count != 0;
        }
    }
    else if (!Ready && Port->Channel)
        Ready = Port->Channel->Disconnected ||
                Port->Channel->Queues[Port->Side].Count != 0;
    if (Ready) KeSetEvent(&Port->AggregateEvent, IO_NO_INCREMENT, FALSE);
    else KeClearEvent(&Port->AggregateEvent);
}

static VOID
AlpcRefreshChannelSignalsLocked(PALPC_CHANNEL Channel)
{
    AlpcRefreshPortSignalLocked(Channel->Endpoints[0]);
    AlpcRefreshPortSignalLocked(Channel->Endpoints[1]);
    AlpcRefreshPortSignalLocked(Channel->Listener);
}

/* Only an explicitly opted-in client can offer a static, local
 * impersonation snapshot. Never use a receiver-supplied token or QoS. */
static NTSTATUS
AlpcCaptureClientSecurity(PRC95_ALPC_PORT Port, PSECURITY_CLIENT_CONTEXT Security)
{
    SECURITY_QUALITY_OF_SERVICE Qos;

    if (Port->Listener || Port->Side != 0 ||
        !(Port->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION) ||
        Port->SecurityQos.ImpersonationLevel != SecurityImpersonation)
        return STATUS_SUCCESS;
    Qos = Port->SecurityQos;
    /* Never expand an effective-only impersonation into full privileges. */
    Qos.EffectiveOnly = TRUE;
    return SeCreateClientSecurity(PsGetCurrentThread(), &Qos, FALSE, Security);
}

static VOID
AlpcFreeWaiter(PALPC_WAITER Waiter)
{
    if (Waiter->Security.ClientToken)
        ObDereferenceObjectDeferDelete(Waiter->Security.ClientToken);
    if (Waiter->SenderToken) ObDereferenceObjectDeferDelete(Waiter->SenderToken);
    if (Waiter->SenderThread) ObDereferenceObjectDeferDelete(Waiter->SenderThread);
    if (Waiter->SenderProcess) ObDereferenceObjectDeferDelete(Waiter->SenderProcess);
    ExFreePoolWithTag(Waiter, ALPC_TAG);
}

static VOID
AlpcFreeSection(PALPC_SECTION_RESOURCE Resource)
{
    if (Resource->Section) ObDereferenceObjectDeferDelete(Resource->Section);
    ExFreePoolWithTag(Resource, ALPC_TAG);
}

static VOID
AlpcFinishConnect(PRC95_ALPC_PORT Listener, PALPC_CHANNEL Channel, NTSTATUS Status)
{
    ASSERT(Channel->Pending);
    if (Channel->ConnectPacket)
    {
        AlpcUnlink(&Listener->Queue, Channel->ConnectPacket);
        AlpcFreePacket(Channel->ConnectPacket);
        Channel->ConnectPacket = NULL;
    }
    RemoveEntryList(&Channel->ConnectLink);
    Listener->ConnectionCount--;
    Channel->Pending = FALSE;
    if (Channel->ConnectSecurity.ClientToken)
    {
        ObDereferenceObjectDeferDelete(Channel->ConnectSecurity.ClientToken);
        Channel->ConnectSecurity.ClientToken = NULL;
    }
    if (Channel->ConnectToken)
    {
        ObDereferenceObjectDeferDelete(Channel->ConnectToken);
        Channel->ConnectToken = NULL;
    }
    if (Channel->ConnectThread)
    {
        ObDereferenceObjectDeferDelete(Channel->ConnectThread);
        Channel->ConnectThread = NULL;
    }
    if (Channel->ConnectProcess)
    {
        ObDereferenceObjectDeferDelete(Channel->ConnectProcess);
        Channel->ConnectProcess = NULL;
    }
    Channel->ConnectStatus = Status;
    AlpcRefreshChannelSignalsLocked(Channel);
    KeSetEvent(&Channel->ConnectEvent, IO_NO_INCREMENT, FALSE);
}

static VOID
AlpcRemoveWaiter(PALPC_CHANNEL Channel, PALPC_WAITER Waiter)
{
    RemoveEntryList(&Waiter->Link);
    Channel->WaiterCount--;
}

static VOID
AlpcCancelWaiterLocked(PALPC_CHANNEL Channel, PALPC_WAITER Waiter, NTSTATUS Status)
{
    PALPC_QUEUE Queue = &Channel->Queues[1 - Waiter->Side];
    PLIST_ENTRY Link;
    PALPC_PACKET Packet;

    if (Waiter->Status != STATUS_PENDING) return;
    if (!Waiter->Delivered)
    {
        for (Link = Queue->List.Flink; Link != &Queue->List; Link = Link->Flink)
        {
            Packet = CONTAINING_RECORD(Link, ALPC_PACKET, Link);
            if (Packet->Message.MessageId == Waiter->Id)
            {
                AlpcUnlink(Queue, Packet);
                AlpcFreePacket(Packet);
                break;
            }
        }
    }
    Waiter->Status = Status;
    if (Waiter->Async)
    {
        AlpcRemoveWaiter(Channel, Waiter);
        AlpcFreeWaiter(Waiter);
    }
    else KeSetEvent(&Waiter->Event, IO_NO_INCREMENT, FALSE);
    AlpcRefreshChannelSignalsLocked(Channel);
}

/* One-way sends publish a context too. Cancel only a still-queued datagram,
 * never a completed reply or a message already delivered. */
static NTSTATUS
AlpcCancelQueuedDatagramLocked(PALPC_CHANNEL Channel, ULONG Id)
{
    PALPC_QUEUE Queue;
    PALPC_PACKET Packet;
    PLIST_ENTRY Link;
    ULONG Side;

    for (Side = 0; Side != RTL_NUMBER_OF(Channel->Queues); Side++)
    {
        Queue = &Channel->Queues[Side];
        for (Link = Queue->List.Flink; Link != &Queue->List; Link = Link->Flink)
        {
            Packet = CONTAINING_RECORD(Link, ALPC_PACKET, Link);
            if (Packet->Message.MessageId == Id &&
                Packet->Message.u2.s2.Type == LPC_DATAGRAM)
            {
                AlpcUnlink(Queue, Packet);
                AlpcFreePacket(Packet);
                AlpcRefreshChannelSignalsLocked(Channel);
                return STATUS_SUCCESS;
            }
        }
    }
    return STATUS_NOT_FOUND;
}

static VOID
AlpcDisconnectChannel(PALPC_CHANNEL Channel)
{
    PLIST_ENTRY Link, Next;
    PALPC_WAITER Waiter;
    if (Channel->Disconnected) return;
    Channel->Disconnected = TRUE;
    if (Channel->Pending)
        AlpcFinishConnect(Channel->Listener, Channel, STATUS_PORT_DISCONNECTED);
    if (Channel->Accepted)
    {
        RemoveEntryList(&Channel->AcceptedLink);
        Channel->Accepted = FALSE;
        Channel->Listener->AcceptedCount--;
    }
    AlpcDrain(&Channel->Queues[0]);
    AlpcDrain(&Channel->Queues[1]);
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Next)
    {
        Next = Link->Flink;
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        AlpcCancelWaiterLocked(Channel, Waiter, STATUS_PORT_DISCONNECTED);
    }
    AlpcRefreshChannelSignalsLocked(Channel);
}

static VOID
AlpcCloseLocked(PRC95_ALPC_PORT Port)
{
    PALPC_CHANNEL Channel;
    PALPC_SECTION_RESOURCE Resource;

    if (Port->Closed) return;
    Port->Closed = TRUE;
    while (!IsListEmpty(&Port->Reserves))
    {
        PLIST_ENTRY Link = RemoveHeadList(&Port->Reserves);
        PALPC_RESERVE Reserve = CONTAINING_RECORD(Link, ALPC_RESERVE, Link);
        AlpcDereferenceReserve(Reserve);
    }
    Port->ReserveCount = 0;
    Port->ReserveBytes = 0;
    while (!IsListEmpty(&Port->Sections))
    {
        Resource = CONTAINING_RECORD(Port->Sections.Flink, ALPC_SECTION_RESOURCE, Link);
        RemoveEntryList(&Resource->Link);
        AlpcFreeSection(Resource);
    }
    Port->SectionCount = 0;
    Port->SectionBytes = 0;
    if (Port->Listener)
    {
        while (!IsListEmpty(&Port->Connections))
        {
            Channel = CONTAINING_RECORD(Port->Connections.Flink, ALPC_CHANNEL, ConnectLink);
            AlpcDisconnectChannel(Channel);
        }
        while (!IsListEmpty(&Port->AcceptedChannels))
        {
            Channel = CONTAINING_RECORD(Port->AcceptedChannels.Flink, ALPC_CHANNEL, AcceptedLink);
            AlpcDisconnectChannel(Channel);
        }
        AlpcDrain(&Port->Queue);
        KeSetEvent(&Port->AggregateEvent, IO_NO_INCREMENT, FALSE);
    }
    else if (Port->Channel)
    {
        AlpcDisconnectChannel(Port->Channel);
        Port->Channel->Endpoints[Port->Side] = NULL;
    }
    AlpcRefreshPortSignalLocked(Port);
}

static VOID
AlpcReleaseChannel(PALPC_CHANNEL Channel)
{
    if (Channel && InterlockedDecrement(&Channel->References) == 0)
    {
        ASSERT(!Channel->Pending && !Channel->Accepted);
        ASSERT(IsListEmpty(&Channel->Waiters));
        ASSERT(IsListEmpty(&Channel->Queues[0].List));
        ASSERT(IsListEmpty(&Channel->Queues[1].List));
        AlpcFreePacket(Channel->ConnectReply);
        if (Channel->ConnectSecurity.ClientToken)
            ObDereferenceObject(Channel->ConnectSecurity.ClientToken);
        if (Channel->ConnectToken) ObDereferenceObject(Channel->ConnectToken);
        if (Channel->ConnectThread) ObDereferenceObject(Channel->ConnectThread);
        if (Channel->ConnectProcess) ObDereferenceObject(Channel->ConnectProcess);
        if (Channel->Listener) ObDereferenceObject(Channel->Listener);
        ExFreePoolWithTag(Channel, ALPC_TAG);
    }
}

static VOID NTAPI
AlpcClosePort(PEPROCESS Process, PVOID Object, ACCESS_MASK Access,
              ULONG_PTR ProcessHandles, ULONG_PTR SystemHandles)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Access);
    UNREFERENCED_PARAMETER(ProcessHandles);
    /* RC95 ObpDecrementHandleCount passes the pre-decrement count. */
    if (SystemHandles <= 1)
    {
        KeAcquireGuardedMutex(&AlpcLock);
        AlpcCloseLocked(Object);
        KeReleaseGuardedMutex(&AlpcLock);
    }
}

static VOID NTAPI
AlpcDeletePort(PVOID Object)
{
    PRC95_ALPC_PORT Port = Object;
    KeAcquireGuardedMutex(&AlpcLock);
    AlpcCloseLocked(Port);
    KeReleaseGuardedMutex(&AlpcLock);
    AlpcReleaseChannel(Port->Channel);
    if (Port->CompletionObject) ObDereferenceObject(Port->CompletionObject);
}

BOOLEAN NTAPI
AlpcInitSystem(VOID)
{
    OBJECT_TYPE_INITIALIZER Type;
    UNICODE_STRING Name;
    RtlZeroMemory(&Type, sizeof(Type));
    KeInitializeGuardedMutex(&AlpcLock);
    RtlInitUnicodeString(&Name, L"ALPC Port");
    Type.Length = sizeof(Type);
    Type.PoolType = NonPagedPool;
    Type.DefaultNonPagedPoolCharge = sizeof(RC95_ALPC_PORT);
    Type.ValidAccessMask = ALPC_INLINE_ACCESS | SYNCHRONIZE;
    Type.GenericMapping.GenericRead = STANDARD_RIGHTS_READ | PORT_CONNECT;
    Type.GenericMapping.GenericWrite = STANDARD_RIGHTS_WRITE | PORT_CONNECT;
    Type.GenericMapping.GenericExecute = STANDARD_RIGHTS_EXECUTE | PORT_CONNECT;
    Type.GenericMapping.GenericAll = ALPC_INLINE_ACCESS | SYNCHRONIZE;
    Type.UseDefaultObject = FALSE;
    Type.SecurityRequired = TRUE;
    Type.InvalidAttributes = OBJ_OPENIF | OBJ_PERMANENT;
    Type.CloseProcedure = AlpcClosePort;
    Type.DeleteProcedure = AlpcDeletePort;
    return NT_SUCCESS(ObCreateObjectType(&Name, &Type, NULL, &AlpcPortType));
}

static NTSTATUS
AlpcCaptureAttributes(PALPC_PORT_ATTRIBUTES Attributes, KPROCESSOR_MODE Mode,
                      PSIZE_T Limit, PSIZE_T SectionLimit, PSIZE_T TotalLimit,
                      PULONG PortFlags, PSECURITY_QUALITY_OF_SERVICE Qos)
{
    ALPC_PORT_ATTRIBUTES Value;
    *Limit = ALPC_INLINE_LIMIT;
    *SectionLimit = *TotalLimit = ALPC_SECTION_BYTES;
    *PortFlags = 0;
    RtlZeroMemory(Qos, sizeof(*Qos));
    Qos->Length = sizeof(*Qos);
    Qos->ImpersonationLevel = SecurityIdentification;
    Qos->ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos->EffectiveOnly = TRUE;
    if (!Attributes) return STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(Attributes, sizeof(Value), sizeof(PVOID));
        Value = *Attributes;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    /* Fail closed for features not implemented by the inline transport. */
    if ((Value.Flags & ~ALPC_SUPPORTED_PORT_FLAGS) || Value.DupObjectTypes || Value.MaxViewSize)
        return STATUS_NOT_SUPPORTED;

#ifdef _WIN64
    if (Value.Reserved) return STATUS_INVALID_PARAMETER;
#endif
    if (Value.SecurityQos.Length)
    {
        if (Value.SecurityQos.Length != sizeof(SECURITY_QUALITY_OF_SERVICE) ||
            (ULONG)Value.SecurityQos.ImpersonationLevel > SecurityDelegation ||
            Value.SecurityQos.ContextTrackingMode > SECURITY_DYNAMIC_TRACKING ||
            Value.SecurityQos.EffectiveOnly > TRUE)
            return STATUS_INVALID_PARAMETER;
        *Qos = Value.SecurityQos;
    }
    else if (Value.SecurityQos.ImpersonationLevel || Value.SecurityQos.ContextTrackingMode ||
             Value.SecurityQos.EffectiveOnly)
        return STATUS_INVALID_PARAMETER;
    if ((Value.Flags & ALPC_PORFLG_ALLOW_IMPERSONATION) &&
        (Qos->ContextTrackingMode != SECURITY_STATIC_TRACKING ||
         Qos->ImpersonationLevel == SecurityDelegation))
        return STATUS_NOT_SUPPORTED;
    *PortFlags = Value.Flags;
    if (Value.MaxMessageLength)
    {
        if (Value.MaxMessageLength < sizeof(PORT_MESSAGE) ||
            Value.MaxMessageLength > ALPC_INLINE_LIMIT)
            return STATUS_INVALID_PARAMETER;
        *Limit = Value.MaxMessageLength;
    }
    if (Value.MaxSectionSize > ALPC_SECTION_BYTES ||
        Value.MaxTotalSectionSize > ALPC_SECTION_BYTES)
        return STATUS_INVALID_PARAMETER;
    if (Value.MaxSectionSize) *SectionLimit = Value.MaxSectionSize;
    if (Value.MaxTotalSectionSize) *TotalLimit = Value.MaxTotalSectionSize;
    if (*SectionLimit > *TotalLimit) *SectionLimit = *TotalLimit;
    /* Other per-port configurable accounting is not implemented yet. */
    if (Value.MemoryBandwidth || Value.MaxPoolUsage)
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

typedef struct _ALPC_CAPTURED_ATTRIBUTES
{
    PALPC_MESSAGE_ATTRIBUTES Buffer;
    ULONG Allocated;
} ALPC_CAPTURED_ATTRIBUTES, *PALPC_CAPTURED_ATTRIBUTES;

static NTSTATUS
AlpcCaptureMessageAttributes(PALPC_MESSAGE_ATTRIBUTES Attributes,
                             KPROCESSOR_MODE Mode, BOOLEAN Output,
                             PALPC_CAPTURED_ATTRIBUTES Captured)
{
    ALPC_MESSAGE_ATTRIBUTES Value;
    SIZE_T Size;

    Captured->Buffer = NULL;
    Captured->Allocated = 0;
    if (!Attributes) return STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(Attributes, sizeof(Value), sizeof(PVOID));
        Value = *Attributes;
        if (Value.AllocatedAttributes & ~ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
            _SEH2_YIELD(return STATUS_NOT_SUPPORTED);
        if (Value.ValidAttributes & ~Value.AllocatedAttributes)
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
        Size = sizeof(Value) + ((Value.AllocatedAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE) ?
                               sizeof(ALPC_CONTEXT_ATTR) : 0);
        if (Mode != KernelMode)
        {
            ProbeForRead(Attributes, Size, sizeof(PVOID));
            if (Output) ProbeForWrite(Attributes, Size, sizeof(PVOID));
        }
        Captured->Buffer = Attributes;
        Captured->Allocated = Value.AllocatedAttributes;
        if (Output) Attributes->ValidAttributes = 0;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

/* Context values are identifiers scoped to an already access-checked port.
 * Never disclose a kernel address or treat a supplied context as a pointer. */
static VOID
AlpcMakeContext(PALPC_CHANNEL Channel, ULONG Side, ULONG Id,
                KPROCESSOR_MODE Mode, PALPC_CONTEXT_ATTR Context)
{
    RtlZeroMemory(Context, sizeof(*Context));
    if (Channel && Side == 1 &&
        (Mode == KernelMode || Channel->ServerContextMode == UserMode))
        Context->PortContext = Channel->ServerContext;
    Context->MessageContext = UlongToPtr(Id);
    Context->Sequence = Id;
    Context->MessageId = Id;
}

static NTSTATUS
AlpcPublishContext(PALPC_CAPTURED_ATTRIBUTES Captured, PALPC_CONTEXT_ATTR Context)
{
    if (!Captured->Buffer || !(Captured->Allocated & ALPC_MESSAGE_CONTEXT_ATTRIBUTE))
        return STATUS_SUCCESS;
    _SEH2_TRY
    {
        RtlCopyMemory(Captured->Buffer + 1, Context, sizeof(*Context));
        Captured->Buffer->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcCapturePacket(PPORT_MESSAGE Message, KPROCESSOR_MODE Mode,
                  SIZE_T Limit, PRC95_ALPC_PORT ReservePort, PALPC_PACKET *Result)
{
    PORT_MESSAGE Header;
    PALPC_PACKET Packet = NULL;
    SIZE_T Length, DataLength;
    NTSTATUS Status = STATUS_SUCCESS;
    *Result = NULL;
    /* Connect supplies an explicit buffer capacity; do not read a header
     * when that capacity cannot even hold it. */
    if (Limit < sizeof(Header)) return STATUS_INVALID_PARAMETER;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForRead(Message, sizeof(Header), sizeof(ULONG));
        Header = *Message;
        Length = (USHORT)Header.u1.s1.TotalLength;
        DataLength = (USHORT)Header.u1.s1.DataLength;
        if (!Rc95AlpcValidInlineLengths(sizeof(Header), Length, DataLength,
                                       (USHORT)Header.u2.s2.DataInfoOffset, Limit))
        {
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
        }
        if (ReservePort)
        {
            Status = AlpcTakeReserve(ReservePort, Header.MessageId, Length, &Packet);
            if (!NT_SUCCESS(Status)) _SEH2_YIELD(return Status);
        }
        else
        {
            Packet = ExAllocatePoolWithTag(NonPagedPool,
                                          FIELD_OFFSET(ALPC_PACKET, Message) + Length, ALPC_TAG);
            if (!Packet) _SEH2_YIELD(return STATUS_INSUFFICIENT_RESOURCES);
            Packet->Reserve = NULL;
        }
        Packet->Connection = NULL;
        RtlZeroMemory(&Packet->Message, sizeof(Packet->Message));
        Packet->Message.u1.Length = Header.u1.Length;
        Packet->Message.u2.ZeroInit = Header.u2.ZeroInit;
        Packet->Message.ClientId = Header.ClientId;
        Packet->Message.MessageId = Header.MessageId;
        Packet->Message.ClientViewSize = Header.ClientViewSize;
        if (Mode != KernelMode)
            ProbeForRead((PUCHAR)Message + sizeof(Header), DataLength, 1);
        RtlCopyMemory((PUCHAR)&Packet->Message + sizeof(Header),
                      (PUCHAR)Message + sizeof(Header), DataLength);
        RtlZeroMemory((PUCHAR)&Packet->Message + sizeof(Header) + DataLength,
                      Length - sizeof(Header) - DataLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) AlpcFreePacket(Packet);
    else *Result = Packet;
    return Status;
}

static VOID
AlpcStampPacket(PALPC_PACKET Packet, CSHORT Type, ULONG Id)
{
    Packet->Message.u2.ZeroInit = 0;
    Packet->Message.u2.s2.Type = Type;
    Packet->Message.ClientId.UniqueProcess = PsGetCurrentProcessId();
    Packet->Message.ClientId.UniqueThread = PsGetCurrentThreadId();
    Packet->Message.MessageId = Id;
    Packet->Message.ClientViewSize = 0;
}

static BOOLEAN
AlpcSameClient(PCLIENT_ID A, PCLIENT_ID B)
{
    return A->UniqueProcess == B->UniqueProcess && A->UniqueThread == B->UniqueThread;
}

typedef struct _ALPC_DEADLINE
{
    BOOLEAN Relative;
    ULONGLONG Due;
    LARGE_INTEGER Absolute;
} ALPC_DEADLINE, *PALPC_DEADLINE;

static NTSTATUS
AlpcCaptureWait(PLARGE_INTEGER Timeout, KPROCESSOR_MODE Mode, PALPC_DEADLINE Deadline)
{
    ULONGLONG Now, Interval;
    Deadline->Relative = FALSE;
    _SEH2_TRY
    {
        if (Timeout)
        {
            if (Mode != KernelMode) ProbeForRead(Timeout, sizeof(*Timeout), sizeof(ULONG));
            Deadline->Absolute = *Timeout;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (Timeout && Deadline->Absolute.QuadPart < 0)
    {
        Deadline->Relative = TRUE;
        Now = KeQueryInterruptTime();
        Interval = (ULONGLONG)(-(Deadline->Absolute.QuadPart + 1)) + 1;
        Deadline->Due = Interval > (~(ULONGLONG)0) - Now ?
                        ~(ULONGLONG)0 : Now + Interval;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcWait(PKEVENT Event, KPROCESSOR_MODE Mode, ULONG Flags, PALPC_DEADLINE Deadline)
{
    LARGE_INTEGER Remaining;
    ULONGLONG Now, Interval;
    PLARGE_INTEGER Timeout = NULL;
    if (Deadline)
    {
        if (Deadline->Relative)
        {
            Now = KeQueryInterruptTime();
            Interval = Deadline->Due > Now ? Deadline->Due - Now : 0;
            Remaining.QuadPart = -(LONGLONG)min(Interval, (ULONGLONG)MAXLONGLONG);
            Timeout = &Remaining;
        }
        else Timeout = &Deadline->Absolute;
    }
    if (Flags & ALPC_MSGFLG_WAIT_USER_MODE) Mode = UserMode;
    return KeWaitForSingleObject(Event, Executive, Mode,
                                 !!(Flags & ALPC_MSGFLG_WAIT_ALERTABLE), Timeout);
}

static NTSTATUS
AlpcCaptureReceive(PPORT_MESSAGE Message, PSIZE_T BufferLength,
                   KPROCESSOR_MODE Mode, PSIZE_T Capacity)
{
    *Capacity = 0;
    if (!Message || !BufferLength) return STATUS_INVALID_PARAMETER;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForWrite(BufferLength, sizeof(SIZE_T), sizeof(SIZE_T));
        *Capacity = *BufferLength;
        if (Mode != KernelMode)
            ProbeForWrite(Message, min(*Capacity, (SIZE_T)ALPC_INLINE_LIMIT), sizeof(ULONG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcCopyOut(PPORT_MESSAGE Message, PSIZE_T BufferLength, SIZE_T Capacity,
             PALPC_PACKET Packet, SIZE_T RequiredLength)
{
    NTSTATUS Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (RequiredLength <= Capacity && Packet)
            RtlCopyMemory(Message, &Packet->Message, RequiredLength);
        *BufferLength = RequiredLength;
        if (RequiredLength > Capacity) Status = STATUS_BUFFER_TOO_SMALL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

/* Copy only the bounded SID length, and verify the second capture still
 * has the same header. A racing user can never enlarge the kernel read. */
static NTSTATUS
AlpcCaptureSid(PSID Sid, KPROCESSOR_MODE Mode, PULONG Buffer)
{
    SID Header;
    ULONG Length;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForRead(Sid, FIELD_OFFSET(SID, SubAuthority), 1);
        RtlCopyMemory(&Header, Sid, FIELD_OFFSET(SID, SubAuthority));
        if (Header.Revision != SID_REVISION ||
            Header.SubAuthorityCount > SID_MAX_SUB_AUTHORITIES)
            _SEH2_YIELD(return STATUS_INVALID_SID);
        Length = FIELD_OFFSET(SID, SubAuthority) + Header.SubAuthorityCount * sizeof(ULONG);
        if (Mode != KernelMode) ProbeForRead(Sid, Length, 1);
        RtlCopyMemory(Buffer, Sid, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (((SID*)Buffer)->Revision != Header.Revision ||
        ((SID*)Buffer)->SubAuthorityCount != Header.SubAuthorityCount ||
        !RtlValidSid(Buffer))
        return STATUS_INVALID_SID;
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcCreateObject(BOOLEAN Listener, POBJECT_ATTRIBUTES Attributes,
                  SIZE_T Limit, SIZE_T SectionLimit, SIZE_T TotalLimit,
                  ULONG PortFlags, PSECURITY_QUALITY_OF_SERVICE Qos,
                  PVOID Context, KPROCESSOR_MODE Mode,
                  PHANDLE Handle, PRC95_ALPC_PORT *Result)
{
    NTSTATUS Status;
    PRC95_ALPC_PORT Port;
    OBJECT_ATTRIBUTES Captured;
    PACCESS_TOKEN Token;
    PTOKEN_USER User;
    *Result = NULL;
    if (Attributes)
    {
        _SEH2_TRY
        {
            if (Mode != KernelMode)
                ProbeForRead(Attributes, sizeof(Captured), sizeof(PVOID));
            Captured = *Attributes;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
        if (Captured.Length != sizeof(Captured) ||
            (Captured.Attributes & (OBJ_OPENIF | OBJ_PERMANENT)) ||
            (!Listener && (Captured.ObjectName || Captured.RootDirectory)))
            return STATUS_INVALID_PARAMETER;
        /* Preserve the caller's security descriptor and kernel-handle
         * attributes; ObCreateObject captures the original attributes. */
    }
    Status = ObCreateObject(Mode, AlpcPortType, Attributes, Mode, NULL,
                            sizeof(*Port), 0, 0, (PVOID*)&Port);
    if (!NT_SUCCESS(Status)) return Status;

    RtlZeroMemory(Port, sizeof(*Port));
    Port->Listener = Listener;
    Port->Flags = PortFlags;
    Port->SecurityQos = *Qos;
    Port->MaxLength = Limit;
    Port->MaxSectionSize = SectionLimit;
    Port->MaxTotalSectionSize = TotalLimit;
    Port->Context = Context;
    Port->ContextMode = Mode;
    AlpcInitQueue(&Port->Queue);
    KeInitializeEvent(&Port->AggregateEvent, NotificationEvent, FALSE);
    InitializeListHead(&Port->Connections);
    InitializeListHead(&Port->AcceptedChannels);
    InitializeListHead(&Port->Sections);
    InitializeListHead(&Port->Reserves);
    if (Listener)
    {
        /* Bind named-server identity to the creator's primary token,
         * not the caller-controlled security descriptor or thread token. */
        Token = PsReferencePrimaryToken(PsGetCurrentProcess());
        Status = SeQueryInformationToken(Token, TokenUser, (PVOID*)&User);
        ObDereferenceObject(Token);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcCaptureSid(User->User.Sid, KernelMode, Port->OwnerSid);
            ExFreePool(User);
        }
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Port);
            return Status;
        }
    }

    /* Keep one operation-owned reference; ObInsertObject consumes its own. */
    ObReferenceObject(Port);
    Status = ObInsertObject(Port, NULL, ALPC_INLINE_ACCESS |
                            ((PortFlags & ALPC_PORFLG_WAITABLE_PORT) ? SYNCHRONIZE : 0),
                            0, NULL, Handle);
    if (Status == STATUS_OBJECT_NAME_EXISTS)
    {
        /* A concurrent change to user attributes must not turn creation
         * into opening a different port object. */
        ObCloseHandle(*Handle, Mode);
        *Handle = NULL;
        Status = STATUS_OBJECT_NAME_COLLISION;
    }
    if (NT_SUCCESS(Status)) *Result = Port;
    else ObDereferenceObject(Port);
    return Status;
}

static NTSTATUS
AlpcProbeHandle(PHANDLE Handle, KPROCESSOR_MODE Mode)
{
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForWrite(Handle, sizeof(HANDLE), sizeof(HANDLE));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcReturnHandle(PHANDLE Output, HANDLE Handle)
{
    _SEH2_TRY { *Output = Handle; }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
NtAlpcCreatePort(PHANDLE PortHandle, POBJECT_ATTRIBUTES ObjectAttributes,
                 PALPC_PORT_ATTRIBUTES PortAttributes)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    NTSTATUS Status;
    SIZE_T Limit, SectionLimit, TotalLimit;
    ULONG PortFlags;
    SECURITY_QUALITY_OF_SERVICE Qos;
    HANDLE Handle;
    PRC95_ALPC_PORT Port;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    Status = AlpcProbeHandle(PortHandle, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureAttributes(PortAttributes, Mode, &Limit, &SectionLimit,
                                   &TotalLimit, &PortFlags, &Qos);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCreateObject(TRUE, ObjectAttributes, Limit, SectionLimit, TotalLimit,
                               PortFlags, &Qos, NULL, Mode, &Handle, &Port);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcReturnHandle(PortHandle, Handle);
    if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, Mode);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcConnectPort(PHANDLE PortHandle, PUNICODE_STRING PortName,
                  POBJECT_ATTRIBUTES ObjectAttributes, PALPC_PORT_ATTRIBUTES PortAttributes,
                  ULONG Flags, PSID RequiredServerSid, PPORT_MESSAGE ConnectionMessage,
                  PSIZE_T BufferLength, PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
                  PALPC_MESSAGE_ATTRIBUTES InMessageAttributes, PLARGE_INTEGER Timeout)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    NTSTATUS Status, PublishStatus;
    SIZE_T Limit, SectionLimit, TotalLimit, Capacity = 0;
    ULONG PortFlags, ServerSid[ALPC_SID_WORDS];
    SECURITY_QUALITY_OF_SERVICE Qos;
    ALPC_DEADLINE Deadline;
    HANDLE Handle = NULL;
    PRC95_ALPC_PORT Listener = NULL, Client = NULL;
    PALPC_CHANNEL Channel = NULL;
    PALPC_PACKET Packet = NULL;
    PORT_MESSAGE Empty;
    ULONG Id;
    ALPC_CAPTURED_ATTRIBUTES SendAttributes, ReceiveAttributes;
    ALPC_CONTEXT_ATTR Context;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags & ~ALPC_WAIT_FLAGS) return STATUS_NOT_SUPPORTED;
    if (RequiredServerSid)
    {
        Status = AlpcCaptureSid(RequiredServerSid, Mode, ServerSid);
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = AlpcProbeHandle(PortHandle, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureAttributes(PortAttributes, Mode, &Limit, &SectionLimit,
                                   &TotalLimit, &PortFlags, &Qos);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureMessageAttributes(OutMessageAttributes, Mode, TRUE, &SendAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureMessageAttributes(InMessageAttributes, Mode, TRUE, &ReceiveAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureWait(Timeout, Mode, &Deadline);
    if (!NT_SUCCESS(Status)) return Status;
    if (ConnectionMessage)
    {
        Status = AlpcCaptureReceive(ConnectionMessage, BufferLength, Mode, &Capacity);
        if (!NT_SUCCESS(Status)) return Status;
        Status = AlpcCapturePacket(ConnectionMessage, Mode, min(Limit, Capacity), NULL, &Packet);
    }
    else
    {
        if (BufferLength) return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(&Empty, sizeof(Empty));
        Empty.u1.s1.TotalLength = sizeof(Empty);
        Status = AlpcCapturePacket(&Empty, KernelMode, Limit, NULL, &Packet);
    }
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByName(PortName, OBJ_CASE_INSENSITIVE, NULL, PORT_CONNECT,
                                     AlpcPortType, Mode, NULL, (PVOID*)&Listener);
    if (!NT_SUCCESS(Status)) goto Done;
    if (!Listener->Listener)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }
    if (RequiredServerSid && !RtlEqualSid(ServerSid, Listener->OwnerSid))
    {
        Status = STATUS_SERVER_SID_MISMATCH;
        goto Done;
    }
    Channel = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Channel), ALPC_TAG);
    if (!Channel)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    RtlZeroMemory(Channel, sizeof(*Channel));
    Channel->References = 1;
    ObReferenceObject(Listener);
    Channel->Listener = Listener;
    Channel->ConnectStatus = STATUS_PENDING;
    InitializeListHead(&Channel->ConnectLink);
    InitializeListHead(&Channel->AcceptedLink);
    InitializeListHead(&Channel->Waiters);
    KeInitializeEvent(&Channel->ConnectEvent, NotificationEvent, FALSE);
    AlpcInitQueue(&Channel->Queues[0]);
    AlpcInitQueue(&Channel->Queues[1]);
    Channel->Limit[0] = Limit;
    Status = AlpcCreateObject(FALSE, ObjectAttributes, Limit, SectionLimit, TotalLimit,
                               PortFlags, &Qos, NULL, Mode, &Handle, &Client);
    if (!NT_SUCCESS(Status)) goto Done;
    Id = AlpcNextId();
    if (!Id) { Status = STATUS_QUOTA_EXCEEDED; goto Done; }
    AlpcStampPacket(Packet, LPC_CONNECTION_REQUEST, Id);
    Channel->ConnectId = Packet->Message.MessageId;
    Channel->ClientId = Packet->Message.ClientId;
    Channel->ConnectProcess = PsGetCurrentProcess();
    Channel->ConnectThread = PsGetCurrentThread();
    ObReferenceObject(Channel->ConnectProcess);
    ObReferenceObject(Channel->ConnectThread);
    Channel->ConnectToken = AlpcReferenceSenderToken();
    Status = AlpcCaptureClientSecurity(Client, &Channel->ConnectSecurity);
    if (!NT_SUCCESS(Status)) goto Done;
    Packet->Connection = Channel;

    KeAcquireGuardedMutex(&AlpcLock);
    if (Listener->Closed || Client->Closed) Status = STATUS_PORT_DISCONNECTED;
    else if (Listener->ConnectionCount >= ALPC_QUEUE_LIMIT ||
             Listener->ConnectionCount + Listener->AcceptedCount >= ALPC_CONNECTION_LIMIT)
        Status = STATUS_QUOTA_EXCEEDED;
    else if (AlpcPacketLength(Packet) > Listener->MaxLength)
        Status = STATUS_INVALID_PARAMETER;
    else Status = AlpcEnqueue(&Listener->Queue, Packet, Listener);
    if (NT_SUCCESS(Status))
    {
        Client->Channel = Channel;
        Channel->Endpoints[0] = Client;
        Channel->Limit[1] = Listener->MaxLength;
        InterlockedIncrement(&Channel->References);
        Channel->Pending = TRUE;
        Channel->ConnectPacket = Packet;
        Packet = NULL;
        InsertTailList(&Listener->Connections, &Channel->ConnectLink);
        Listener->ConnectionCount++;
        AlpcRefreshChannelSignalsLocked(Channel);
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) goto Done;

    AlpcMakeContext(Channel, 0, Channel->ConnectId, Mode, &Context);
    PublishStatus = AlpcPublishContext(&SendAttributes, &Context);
    Status = PublishStatus;
    if (NT_SUCCESS(Status))
        Status = AlpcWait(&Channel->ConnectEvent, Mode, Flags, Timeout ? &Deadline : NULL);
    KeAcquireGuardedMutex(&AlpcLock);
    if (Channel->Pending)
        AlpcFinishConnect(Listener, Channel, Status == STATUS_SUCCESS ? STATUS_UNSUCCESSFUL : Status);
    Status = Channel->ConnectStatus;
    if (Status == STATUS_SUCCESS && Channel->Disconnected)
        Status = STATUS_PORT_DISCONNECTED;
    KeReleaseGuardedMutex(&AlpcLock);

    /* A concurrent accept cannot turn a failed user-context write into a
     * successful connect. Closing the unpublished handle tears down the peer. */
    if (!NT_SUCCESS(PublishStatus)) Status = PublishStatus;
    if (Status == STATUS_SUCCESS && ConnectionMessage && Channel->ConnectReply)
        Status = AlpcCopyOut(ConnectionMessage, BufferLength, Capacity,
                             Channel->ConnectReply, AlpcPacketLength(Channel->ConnectReply));
    if (Status == STATUS_SUCCESS)
        Status = AlpcPublishContext(&ReceiveAttributes, &Context);
    if (Status == STATUS_SUCCESS)
        Status = AlpcReturnHandle(PortHandle, Handle);

Done:
    if (Handle && Status != STATUS_SUCCESS) ObCloseHandle(Handle, Mode);
    if (Client) ObDereferenceObject(Client);
    if (Listener) ObDereferenceObject(Listener);
    AlpcReleaseChannel(Channel);
    AlpcFreePacket(Packet);
    return Status;
}

NTSTATUS NTAPI
NtAlpcAcceptConnectPort(PHANDLE PortHandle, HANDLE ConnectionPortHandle,
                        ULONG Flags, POBJECT_ATTRIBUTES ObjectAttributes,
                        PALPC_PORT_ATTRIBUTES PortAttributes, PVOID PortContext,
                        PPORT_MESSAGE ConnectionRequest,
                        PALPC_MESSAGE_ATTRIBUTES ConnectionMessageAttributes,
                        BOOLEAN AcceptConnection)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    NTSTATUS Status;
    SIZE_T Limit, SectionLimit, TotalLimit;
    ULONG PortFlags;
    SECURITY_QUALITY_OF_SERVICE Qos;
    HANDLE Handle = NULL;
    PRC95_ALPC_PORT Listener, Server = NULL;
    PALPC_CHANNEL Channel;
    PALPC_PACKET Packet = NULL;
    PLIST_ENTRY Link;
    ALPC_CAPTURED_ATTRIBUTES CapturedAttributes;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    Status = AlpcProbeHandle(PortHandle, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureAttributes(PortAttributes, Mode, &Limit, &SectionLimit,
                                   &TotalLimit, &PortFlags, &Qos);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureMessageAttributes(ConnectionMessageAttributes, Mode, FALSE, &CapturedAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCapturePacket(ConnectionRequest, Mode, ALPC_INLINE_LIMIT, NULL, &Packet);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(ConnectionPortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Listener, NULL);
    if (!NT_SUCCESS(Status)) goto FreePacket;
    if (!Listener->Listener || Packet->Message.u2.s2.Type != LPC_CONNECTION_REQUEST)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }
    if (AcceptConnection)
    {
        Status = AlpcCreateObject(FALSE, ObjectAttributes, Limit, SectionLimit, TotalLimit,
                                  PortFlags, &Qos, PortContext, Mode, &Handle, &Server);
        if (!NT_SUCCESS(Status)) goto Done;
    }

    KeAcquireGuardedMutex(&AlpcLock);
    Status = STATUS_REPLY_MESSAGE_MISMATCH;
    for (Link = Listener->Connections.Flink; Link != &Listener->Connections; Link = Link->Flink)
    {
        Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, ConnectLink);
        if (!Channel->Delivered ||
            Channel->ConnectId != Packet->Message.MessageId ||
            !AlpcSameClient(&Channel->ClientId, &Packet->Message.ClientId)) continue;
        if (Channel->Disconnected || (Server && Server->Closed))
        {
            AlpcFinishConnect(Listener, Channel, STATUS_PORT_DISCONNECTED);
            Status = STATUS_PORT_DISCONNECTED;
            break;
        }
        if (AcceptConnection)
        {
            if (AlpcPacketLength(Packet) > Channel->Limit[0])
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Server->Side = 1;
            Server->Channel = Channel;
            Channel->Endpoints[1] = Server;
            Channel->Accepted = TRUE;
            Channel->ServerContext = PortContext;
            Channel->ServerContextMode = Mode;
            Listener->AcceptedCount++;
            InsertTailList(&Listener->AcceptedChannels, &Channel->AcceptedLink);
            InterlockedIncrement(&Channel->References);
            Channel->Limit[1] = min(Limit, Listener->MaxLength);
            Server->MaxLength = Channel->Limit[1];
            Packet->Message.u2.ZeroInit = 0;
            Packet->Message.u2.s2.Type = LPC_REPLY;
            Packet->Message.ClientViewSize = 0;
            Channel->ConnectReply = Packet;
            Packet = NULL;
            AlpcFinishConnect(Listener, Channel, STATUS_SUCCESS);
        }
        else AlpcFinishConnect(Listener, Channel, STATUS_PORT_CONNECTION_REFUSED);
        Status = STATUS_SUCCESS;
        break;
    }
    KeReleaseGuardedMutex(&AlpcLock);

    if (Status == STATUS_SUCCESS && AcceptConnection)
        Status = AlpcReturnHandle(PortHandle, Handle);
Done:
    if (Handle && Status != STATUS_SUCCESS) ObCloseHandle(Handle, Mode);
    if (Server) ObDereferenceObject(Server);
    ObDereferenceObject(Listener);
FreePacket:
    AlpcFreePacket(Packet);
    return Status;
}

static PRC95_ALPC_PORT
AlpcNotificationPort(PALPC_CHANNEL Channel, ULONG Side)
{
    PRC95_ALPC_PORT Port = Channel->Endpoints[Side];
    if (Side == 1 && (!Port || !Port->CompletionObject))
        Port = Channel->Listener;
    return Port;
}

static NTSTATUS
AlpcReplyLocked(PALPC_CHANNEL Channel, ULONG Sender, PALPC_PACKET Packet)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Pending;
    ULONG Peer = 1 - Sender;
    if (Channel->Disconnected || Channel->ConnectStatus != STATUS_SUCCESS)
        return STATUS_PORT_DISCONNECTED;
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
    {
        Pending = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Pending->Side == Peer && Pending->Status == STATUS_PENDING && Pending->Delivered &&
            Pending->Id == Packet->Message.MessageId &&
            AlpcSameClient(&Pending->ClientId, &Packet->Message.ClientId))
        {
            if (AlpcPacketLength(Packet) > Channel->Limit[Peer] ||
                AlpcPacketLength(Packet) > Channel->Limit[Sender])
                return STATUS_INVALID_PARAMETER;
            Packet->Message.u2.ZeroInit = 0;
            Packet->Message.u2.s2.Type = LPC_REPLY;
            Packet->Message.ClientViewSize = 0;
            if (Pending->Async)
            {
                NTSTATUS Status = AlpcEnqueue(&Channel->Queues[Peer], Packet, AlpcNotificationPort(Channel, Peer));
                if (!NT_SUCCESS(Status)) return Status;
                AlpcRefreshChannelSignalsLocked(Channel);
                AlpcRemoveWaiter(Channel, Pending);
                AlpcFreeWaiter(Pending);
            }
            else
            {
                Pending->Reply = Packet;
                Pending->Status = STATUS_SUCCESS;
                KeSetEvent(&Pending->Event, IO_NO_INCREMENT, FALSE);
            }
            return STATUS_SUCCESS;
        }
    }
    return STATUS_REPLY_MESSAGE_MISMATCH;
}

/* A receive-side release declines a delivered request without manufacturing
 * a reply. Never release by an unverified message ID alone. */
static NTSTATUS
AlpcReleaseRequestLocked(PALPC_CHANNEL Channel, ULONG Receiver, PPORT_MESSAGE Message)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Pending;
    if (!Channel || Channel->Disconnected) return STATUS_PORT_DISCONNECTED;
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
    {
        Pending = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Pending->Side != Receiver && Pending->Delivered &&
            Pending->Status == STATUS_PENDING && Pending->Id == Message->MessageId &&
            AlpcSameClient(&Pending->ClientId, &Message->ClientId))
        {
            AlpcCancelWaiterLocked(Channel, Pending, STATUS_CANCELLED);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_REPLY_MESSAGE_MISMATCH;
}

static NTSTATUS
AlpcReleaseMessage(PRC95_ALPC_PORT Port, PPORT_MESSAGE Message)
{
    PLIST_ENTRY Link;
    NTSTATUS Status = STATUS_REPLY_MESSAGE_MISMATCH;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!Port->Listener)
        Status = AlpcReleaseRequestLocked(Port->Channel, Port->Side, Message);
    else
    {
        for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
        {
            Status = AlpcReleaseRequestLocked(CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink),
                                              1, Message);
            if (Status == STATUS_SUCCESS) break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    return Status;
}

static NTSTATUS
AlpcSendLocked(PRC95_ALPC_PORT Port, PALPC_PACKET Packet, ULONG Flags,
                PALPC_WAITER Waiter, PALPC_CHANNEL *RoutedChannel)
{
    PALPC_CHANNEL Channel = Port->Channel;
    PLIST_ENTRY Link;
    NTSTATUS Status;
    ULONG Peer = 1 - Port->Side, Id;

    *RoutedChannel = Channel;
    if (Port->Closed) return STATUS_PORT_DISCONNECTED;
    if (Port->Listener)
    {
        if (!(Flags & ALPC_MSGFLG_REPLY_MESSAGE)) return STATUS_NOT_SUPPORTED;
        for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
        {
            Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink);
            Status = AlpcReplyLocked(Channel, 1, Packet);
            if (Status != STATUS_REPLY_MESSAGE_MISMATCH)
            {
                *RoutedChannel = Channel;
                return Status;
            }
        }
        return STATUS_REPLY_MESSAGE_MISMATCH;
    }
    if (!Channel || Channel->Disconnected || Channel->ConnectStatus != STATUS_SUCCESS)
        return STATUS_PORT_DISCONNECTED;
    if (AlpcPacketLength(Packet) > Channel->Limit[Peer])
        return STATUS_INVALID_PARAMETER;
    if (Flags & ALPC_MSGFLG_REPLY_MESSAGE)
        return AlpcReplyLocked(Channel, Port->Side, Packet);

    if (Waiter && Channel->WaiterCount >= ALPC_QUEUE_LIMIT)
        return STATUS_QUOTA_EXCEEDED;
    Id = AlpcNextId();
    if (!Id) return STATUS_QUOTA_EXCEEDED;
    AlpcStampPacket(Packet, Waiter ? LPC_REQUEST : LPC_DATAGRAM, Id);
    Status = AlpcEnqueue(&Channel->Queues[Peer], Packet, AlpcNotificationPort(Channel, Peer));
    if (NT_SUCCESS(Status))
        AlpcRefreshChannelSignalsLocked(Channel);
    if (NT_SUCCESS(Status) && Waiter)
    {
        Waiter->Id = Packet->Message.MessageId;
        Waiter->ClientId = Packet->Message.ClientId;
        Waiter->Side = Port->Side;
        InsertTailList(&Channel->Waiters, &Waiter->Link);
        Channel->WaiterCount++;
    }
    return Status;
}

/* Pick without changing arbitration state: short receives are non-consuming.
 * Alternate new connections with established channels when both have work. */
static PALPC_QUEUE
AlpcSelectListenerQueueLocked(PRC95_ALPC_PORT Port, PALPC_CHANNEL *SelectedChannel)
{
    PLIST_ENTRY Link;
    PALPC_CHANNEL Channel;

    *SelectedChannel = NULL;
    if (Port->PreferAccepted || IsListEmpty(&Port->Queue.List))
    {
        for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
        {
            Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink);
            if (!IsListEmpty(&Channel->Queues[1].List))
            {
                *SelectedChannel = Channel;
                return &Channel->Queues[1];
            }
        }
    }
    return &Port->Queue;
}

static VOID
AlpcAdvanceListenerLocked(PRC95_ALPC_PORT Port, PALPC_CHANNEL Channel)
{
    Port->PreferAccepted = !Channel;
    if (Channel)
    {
        RemoveEntryList(&Channel->AcceptedLink);
        InsertTailList(&Port->AcceptedChannels, &Channel->AcceptedLink);
    }
}

static NTSTATUS
AlpcReceive(PRC95_ALPC_PORT Port, PPORT_MESSAGE Message, PSIZE_T BufferLength,
             SIZE_T Capacity, ULONG Flags, KPROCESSOR_MODE Mode, PALPC_DEADLINE Deadline,
             PALPC_CAPTURED_ATTRIBUTES CapturedAttributes)
{
    PALPC_QUEUE Queue;
    PALPC_PACKET Packet;
    PALPC_CHANNEL Channel, Delivered, RequestChannel;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    PLIST_ENTRY Link;
    PKEVENT Event;
    SIZE_T Length;
    NTSTATUS Status;

    for (;;)
    {
        KeAcquireGuardedMutex(&AlpcLock);
        if (AlpcPortDisconnectedLocked(Port))
        {
            KeReleaseGuardedMutex(&AlpcLock);
            return STATUS_PORT_DISCONNECTED;
        }
        Channel = Port->Listener ? NULL : Port->Channel;
        Queue = Port->Listener ? &Port->Queue : &Channel->Queues[Port->Side];
        Event = Port->Listener ? &Port->AggregateEvent : &Queue->Event;
        if (Port->Listener)
        {
            Queue = AlpcSelectListenerQueueLocked(Port, &Channel);
            if (IsListEmpty(&Queue->List)) KeClearEvent(Event);
        }
        if (!IsListEmpty(&Queue->List))
        {
            Packet = CONTAINING_RECORD(Queue->List.Flink, ALPC_PACKET, Link);
            Length = AlpcPacketLength(Packet);
            if (Length > Capacity)
            {
                KeReleaseGuardedMutex(&AlpcLock);
                return AlpcCopyOut(Message, BufferLength, Capacity, NULL, Length);
            }
            AlpcUnlink(Queue, Packet);
            if (Port->Listener) AlpcAdvanceListenerLocked(Port, Channel);
            if (Channel) AlpcRefreshChannelSignalsLocked(Channel);
            else AlpcRefreshPortSignalLocked(Port);
            RequestChannel = NULL;
            if (Channel && Queue != &Port->Queue &&
                Packet->Message.u2.s2.Type == LPC_REQUEST)
            {
                for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
                {
                    Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
                    if (Waiter->Id == Packet->Message.MessageId &&
                        Waiter->Status == STATUS_PENDING &&
                        Waiter->Side != (Port->Listener ? 1 : Port->Side))
                    {
                        Waiter->Delivered = TRUE;
                        RequestChannel = Channel;
                        InterlockedIncrement(&Channel->References);
                        break;
                    }
                }
            }
            Delivered = Packet->Connection;
            if (Delivered)
            {
                InterlockedIncrement(&Delivered->References);
                Delivered->ConnectPacket = NULL;
                Delivered->Delivered = TRUE;
                Packet->Connection = NULL;
            }
            AlpcMakeContext(Delivered ? Delivered : Channel,
                            Port->Listener ? 1 : Port->Side,
                            Packet->Message.MessageId, Mode, &Context);
            Port->Sequence++;
            KeReleaseGuardedMutex(&AlpcLock);
            Status = AlpcCopyOut(Message, BufferLength, Capacity, Packet, Length);
            if (NT_SUCCESS(Status))
                Status = AlpcPublishContext(CapturedAttributes, &Context);
            if (RequestChannel && !NT_SUCCESS(Status))
            {
                KeAcquireGuardedMutex(&AlpcLock);
                for (Link = RequestChannel->Waiters.Flink;
                     Link != &RequestChannel->Waiters; Link = Link->Flink)
                {
                    Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
                    if (Waiter->Id == Packet->Message.MessageId)
                    {
                        AlpcCancelWaiterLocked(RequestChannel, Waiter, Status);
                        break;
                    }
                }
                KeReleaseGuardedMutex(&AlpcLock);
            }
            AlpcReleaseChannel(RequestChannel);
            if (Delivered && !NT_SUCCESS(Status))
            {
                KeAcquireGuardedMutex(&AlpcLock);
                if (Delivered->Pending)
                    AlpcFinishConnect(Port, Delivered, Status);
                KeReleaseGuardedMutex(&AlpcLock);
            }
            AlpcReleaseChannel(Delivered);
            AlpcFreePacket(Packet);
            return Status;
        }
        KeReleaseGuardedMutex(&AlpcLock);
        Status = AlpcWait(Event, Mode, Flags, Deadline);
        if (Status != STATUS_SUCCESS) return Status;
    }
}

NTSTATUS NTAPI
NtAlpcSendWaitReceivePort(HANDLE PortHandle, ULONG Flags, PPORT_MESSAGE SendMessage,
                          PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
                          PPORT_MESSAGE ReceiveMessage, PSIZE_T BufferLength,
                          PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
                          PLARGE_INTEGER Timeout)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    NTSTATUS Status;
    ALPC_DEADLINE Deadline;
    SIZE_T Capacity = 0;
    PRC95_ALPC_PORT Port;
    PALPC_PACKET Packet = NULL;
    PALPC_WAITER Waiter = NULL;
    PALPC_CHANNEL Channel;
    ALPC_CAPTURED_ATTRIBUTES SendAttributes, ReceiveAttributes;
    ALPC_CONTEXT_ATTR Context;
    BOOLEAN Async = FALSE;
    NTSTATUS PublishStatus = STATUS_SUCCESS;
    ULONG QueuedId = 0;
    PLIST_ENTRY Link;
    PALPC_WAITER Pending;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags & ~(ALPC_WAIT_FLAGS | ALPC_MSGFLG_REPLY_MESSAGE | ALPC_MSGFLG_SYNC_REQUEST | ALPC_MSGFLG_RELEASE_MESSAGE | RC95_ALPC_MSGFLG_USE_RESERVE))
        return STATUS_NOT_SUPPORTED;
    if ((Flags & RC95_ALPC_MSGFLG_USE_RESERVE) &&
        (!SendMessage || (Flags & (ALPC_MSGFLG_REPLY_MESSAGE | ALPC_MSGFLG_RELEASE_MESSAGE))))
        return STATUS_INVALID_PARAMETER;
    if ((!SendMessage && !ReceiveMessage) ||
        (!!ReceiveMessage != !!BufferLength) ||
        ((Flags & ALPC_MSGFLG_REPLY_MESSAGE) && !SendMessage) ||
        ((Flags & ALPC_MSGFLG_SYNC_REQUEST) &&
         (!SendMessage || !ReceiveMessage || (Flags & ALPC_MSGFLG_REPLY_MESSAGE))))
        return STATUS_INVALID_PARAMETER;
    if ((Flags & ALPC_MSGFLG_RELEASE_MESSAGE) &&
        (Flags != ALPC_MSGFLG_RELEASE_MESSAGE || !SendMessage || ReceiveMessage ||
         SendMessageAttributes || ReceiveMessageAttributes || Timeout))
        return STATUS_INVALID_PARAMETER;
    Status = AlpcCaptureMessageAttributes(SendMessageAttributes, Mode, TRUE, &SendAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureMessageAttributes(ReceiveMessageAttributes, Mode, TRUE, &ReceiveAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureWait(Timeout, Mode, &Deadline);
    if (!NT_SUCCESS(Status)) return Status;
    if (ReceiveMessage)
    {
        Status = AlpcCaptureReceive(ReceiveMessage, BufferLength, Mode, &Capacity);
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (Flags == ALPC_MSGFLG_RELEASE_MESSAGE)
    {
        /* Only the header identifies the request. DataLength may describe
         * the original packet; do not read that payload on a release. */
        PORT_MESSAGE Header;
        _SEH2_TRY
        {
            if (Mode != KernelMode) ProbeForRead(SendMessage, sizeof(Header), sizeof(ULONG));
            Header = *SendMessage;
            Status = STATUS_SUCCESS;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
        if (NT_SUCCESS(Status)) Status = AlpcReleaseMessage(Port, &Header);
        goto Done;
    }
    if (SendMessage)
    {
        if (Port->Listener && !(Flags & ALPC_MSGFLG_REPLY_MESSAGE))
        { Status = STATUS_NOT_SUPPORTED; goto Done; }
        Status = AlpcCapturePacket(SendMessage, Mode, Port->MaxLength,
                                   (Flags & RC95_ALPC_MSGFLG_USE_RESERVE) ? Port : NULL, &Packet);
        if (!NT_SUCCESS(Status)) goto Done;
        Async = !(Flags & (ALPC_MSGFLG_SYNC_REQUEST | ALPC_MSGFLG_REPLY_MESSAGE)) &&
                Packet->Message.u2.s2.Type == LPC_REQUEST;
        if ((Flags & ALPC_MSGFLG_SYNC_REQUEST) || Async)
        {
            Waiter = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Waiter), ALPC_TAG);
            if (!Waiter) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Done; }
            RtlZeroMemory(Waiter, sizeof(*Waiter));
            Waiter->Status = STATUS_PENDING;
            Waiter->Async = Async;
            Waiter->SenderProcess = PsGetCurrentProcess();
            Waiter->SenderThread = PsGetCurrentThread();
            ObReferenceObject(Waiter->SenderProcess);
            ObReferenceObject(Waiter->SenderThread);
            Waiter->SenderToken = AlpcReferenceSenderToken();
            Status = AlpcCaptureClientSecurity(Port, &Waiter->Security);
            if (!NT_SUCCESS(Status)) goto Done;
            KeInitializeEvent(&Waiter->Event, NotificationEvent, FALSE);
        }
        KeAcquireGuardedMutex(&AlpcLock);
        Status = AlpcSendLocked(Port, Packet, Flags, Waiter, &Channel);
        if (NT_SUCCESS(Status))
        {
            AlpcMakeContext(Channel, Port->Listener ? 1 : Port->Side,
                            Packet->Message.MessageId, Mode, &Context);
            if (!(Flags & (ALPC_MSGFLG_REPLY_MESSAGE | ALPC_MSGFLG_SYNC_REQUEST)))
                QueuedId = Packet->Message.MessageId;
        }
        KeReleaseGuardedMutex(&AlpcLock);
        if (!NT_SUCCESS(Status)) goto Done;
        Packet = NULL;
        if (Async) Waiter = NULL;
        PublishStatus = AlpcPublishContext(&SendAttributes, &Context);
        Status = PublishStatus;
        if (!NT_SUCCESS(Status) && !Waiter)
        {
            /* Retract an unpublished datagram if still queued, or cancel
             * the outstanding async request whose ID the sender did not get. */
            if (QueuedId)
            {
                KeAcquireGuardedMutex(&AlpcLock);
                Channel = Port->Channel;
                if (!Async) AlpcCancelQueuedDatagramLocked(Channel, QueuedId);
                else
                {
                    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
                    {
                        Pending = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
                        if (Pending->Id == QueuedId && Pending->Side == Port->Side)
                        {
                            AlpcCancelWaiterLocked(Channel, Pending, Status);
                            break;
                        }
                    }
                }
                KeReleaseGuardedMutex(&AlpcLock);
            }
            goto Done;
        }
    }
    if (Waiter)
    {
        if (NT_SUCCESS(Status))
            Status = AlpcWait(&Waiter->Event, Mode, Flags, Timeout ? &Deadline : NULL);
        KeAcquireGuardedMutex(&AlpcLock);
        Channel = Port->Channel;
        if (Waiter->Status == STATUS_PENDING)
            AlpcCancelWaiterLocked(Channel, Waiter,
                                   Status == STATUS_SUCCESS ? STATUS_UNSUCCESSFUL : Status);
        Status = Waiter->Status;
        Packet = Waiter->Reply;
        AlpcRemoveWaiter(Channel, Waiter);
        if (Status == STATUS_SUCCESS && Packet)
        {
            AlpcMakeContext(Channel, Port->Side, Packet->Message.MessageId, Mode, &Context);
            if (NT_SUCCESS(PublishStatus) && AlpcPacketLength(Packet) > Capacity &&
                !Channel->Disconnected)
            {
                SIZE_T Required = AlpcPacketLength(Packet);
                /* Preserve a short synchronous reply for an ordinary
                 * receive retry, subject to the inbound queue quota. */
                Status = AlpcEnqueue(&Channel->Queues[Port->Side], Packet,
                                     AlpcNotificationPort(Channel, Port->Side));
                if (NT_SUCCESS(Status))
                {
                    Packet = NULL;
                    AlpcRefreshChannelSignalsLocked(Channel);
                    KeReleaseGuardedMutex(&AlpcLock);
                    Status = AlpcCopyOut(ReceiveMessage, BufferLength, Capacity, NULL, Required);
                    goto Done;
                }
            }
        }
        KeReleaseGuardedMutex(&AlpcLock);
        /* Even if the reply won the race, a failed context publication is
         * still a syscall failure. Release the reply without copying it. */
        if (!NT_SUCCESS(PublishStatus)) Status = PublishStatus;
        if (Status == STATUS_SUCCESS && Packet)
        {
            Status = AlpcCopyOut(ReceiveMessage, BufferLength, Capacity, Packet,
                                 AlpcPacketLength(Packet));
            if (NT_SUCCESS(Status)) Status = AlpcPublishContext(&ReceiveAttributes, &Context);
        }
    }
    else if (ReceiveMessage)
        Status = AlpcReceive(Port, ReceiveMessage, BufferLength, Capacity, Flags, Mode,
                             Timeout ? &Deadline : NULL, &ReceiveAttributes);
    else Status = STATUS_SUCCESS;
Done:
    AlpcFreePacket(Packet);
    if (Waiter) AlpcFreeWaiter(Waiter);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcDisconnectPort(HANDLE PortHandle, ULONG Flags)
{
    PRC95_ALPC_PORT Port;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       KeGetPreviousMode(), (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    AlpcCloseLocked(Port);
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
NtAlpcQueryInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                       PVOID PortInformation, ULONG Length, PULONG ReturnLength)
{
    PRC95_ALPC_PORT Port;
    union
    {
        ALPC_BASIC_INFORMATION Basic;
        ALPC_PORT_ATTRIBUTES Attributes;
        RC95_ALPC_RESOURCE_INFORMATION Resources;
    } Information;
    ULONG Required;
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    switch (InformationClass)
    {
        case AlpcBasicInformation: Required = sizeof(Information.Basic); break;
        case AlpcPortInformation: Required = sizeof(Information.Attributes); break;
        case Rc95AlpcResourceInformation: Required = sizeof(Information.Resources); break;
        default: return STATUS_INVALID_INFO_CLASS;
    }
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Information, sizeof(Information));
    KeAcquireGuardedMutex(&AlpcLock);
    if (InformationClass == AlpcBasicInformation)
    {
        if (Mode == KernelMode || Port->ContextMode == UserMode)
            Information.Basic.PortContext = Port->Context;
        Information.Basic.Flags = Port->Flags;
        Information.Basic.SequenceNo = Port->Sequence;
    }
    else if (InformationClass == Rc95AlpcResourceInformation)
    {
        PLIST_ENTRY Link;
        AlpcReapReservesLocked(Port);
        for (Link = Port->Reserves.Flink; Link != &Port->Reserves; Link = Link->Flink)
            if (CONTAINING_RECORD(Link, ALPC_RESERVE, Link)->Deleted)
                Information.Resources.RetiredReservations++;
        Information.Resources.Reservations = Port->ReserveCount - Information.Resources.RetiredReservations;
        Information.Resources.ReservedNativeBytes = (ULONG)Port->ReserveBytes;
        Information.Resources.ReservationLimit = ALPC_RESERVE_LIMIT;
        Information.Resources.ReservationByteLimit = ALPC_RESERVE_BYTES;
        Information.Resources.Sections = Port->SectionCount;
        Information.Resources.SectionBytes = (ULONG)Port->SectionBytes;
    }
    else
    {
        /* RC95 query extension: return the effective limits and immutable
         * QoS, not the caller's original unnormalized input. */
        Information.Attributes.Flags = Port->Flags;
        Information.Attributes.SecurityQos.Length = sizeof(Port->SecurityQos);
        Information.Attributes.SecurityQos.ImpersonationLevel = Port->SecurityQos.ImpersonationLevel;
        Information.Attributes.SecurityQos.ContextTrackingMode = Port->SecurityQos.ContextTrackingMode;
        Information.Attributes.SecurityQos.EffectiveOnly = Port->SecurityQos.EffectiveOnly;
        Information.Attributes.MaxMessageLength = Port->MaxLength;
        Information.Attributes.MaxSectionSize = Port->MaxSectionSize;
        Information.Attributes.MaxTotalSectionSize = Port->MaxTotalSectionSize;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    _SEH2_TRY
    {
        if (ReturnLength)
        {
            if (Mode != KernelMode) ProbeForWrite(ReturnLength, sizeof(ULONG), sizeof(ULONG));
            *ReturnLength = Required;
        }
        if (Length < Required) _SEH2_YIELD(return STATUS_INFO_LENGTH_MISMATCH);
        if (Mode != KernelMode) ProbeForWrite(PortInformation, Required, InformationClass == Rc95AlpcResourceInformation ? sizeof(ULONG) : sizeof(PVOID));
        RtlCopyMemory(PortInformation, &Information, Required);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcCancelChannelMessage(PALPC_CHANNEL Channel, ULONG Id, ULONG Flags)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Waiter;

    if (Channel->Pending && Channel->ConnectId == Id)
    {
        if ((Flags & ALPC_CANCELFLG_TRY_CANCEL) && Channel->Delivered)
            return STATUS_UNSUCCESSFUL;
        AlpcFinishConnect(Channel->Listener, Channel, STATUS_CANCELLED);
        return STATUS_SUCCESS;
    }
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
    {
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Waiter->Id != Id || Waiter->Status != STATUS_PENDING) continue;
        if ((Flags & ALPC_CANCELFLG_TRY_CANCEL) && Waiter->Delivered)
            return STATUS_UNSUCCESSFUL;
        AlpcCancelWaiterLocked(Channel, Waiter, STATUS_CANCELLED);
        return STATUS_SUCCESS;
    }
    return AlpcCancelQueuedDatagramLocked(Channel, Id);
}

NTSTATUS NTAPI
NtAlpcCancelMessage(HANDLE PortHandle, ULONG Flags, PALPC_CONTEXT_ATTR MessageContext)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    ALPC_CONTEXT_ATTR Context;
    PRC95_ALPC_PORT Port;
    PALPC_CHANNEL Channel;
    PLIST_ENTRY Link;
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags & ~ALPC_CANCELFLG_TRY_CANCEL) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForRead(MessageContext, sizeof(Context), sizeof(PVOID));
        Context = *MessageContext;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (!Context.MessageId || Context.Sequence != Context.MessageId ||
        Context.MessageContext != UlongToPtr(Context.MessageId) || Context.CallbackId)
        return STATUS_INVALID_PARAMETER;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;

    KeAcquireGuardedMutex(&AlpcLock);
    if (Port->Closed) Status = STATUS_PORT_DISCONNECTED;
    else if (!Port->Listener)
    {
        Channel = Port->Channel;
        Status = Channel && !Channel->Disconnected ?
            AlpcCancelChannelMessage(Channel, Context.MessageId, Flags) : STATUS_PORT_DISCONNECTED;
    }
    else
    {
        Status = STATUS_NOT_FOUND;
        for (Link = Port->Connections.Flink; Link != &Port->Connections; Link = Link->Flink)
        {
            Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, ConnectLink);
            Status = AlpcCancelChannelMessage(Channel, Context.MessageId, Flags);
            if (Status != STATUS_NOT_FOUND) break;
        }
        if (Status == STATUS_NOT_FOUND)
        {
            for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
            {
                Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink);
                Status = AlpcCancelChannelMessage(Channel, Context.MessageId, Flags);
                if (Status != STATUS_NOT_FOUND) break;
            }
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcSetInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                     PVOID PortInformation, ULONG Length)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PRC95_ALPC_PORT Port;
    ALPC_PORT_ASSOCIATE_COMPLETION_PORT Association;
    PVOID Completion = NULL;
    SIZE_T Limit = 0, SectionLimit = 0, TotalLimit = 0;
    ULONG PortFlags = 0;
    SECURITY_QUALITY_OF_SERVICE Qos;
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    switch (InformationClass)
    {
        case AlpcPortInformation:
            if (!PortInformation || Length != sizeof(ALPC_PORT_ATTRIBUTES))
                return STATUS_INFO_LENGTH_MISMATCH;
            Status = AlpcCaptureAttributes(PortInformation, Mode, &Limit, &SectionLimit,
                                           &TotalLimit, &PortFlags, &Qos);
            if (!NT_SUCCESS(Status)) return Status;
            break;
        case AlpcAssociateCompletionPortInformation:
            if (!PortInformation || Length != sizeof(Association))
                return STATUS_INFO_LENGTH_MISMATCH;
            _SEH2_TRY
            {
                if (Mode != KernelMode)
                    ProbeForRead(PortInformation, sizeof(Association), sizeof(PVOID));
                Association = *(PALPC_PORT_ASSOCIATE_COMPLETION_PORT)PortInformation;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
            Status = ObReferenceObjectByHandle(Association.CompletionPort, IO_COMPLETION_MODIFY_STATE,
                                               IoCompletionType, Mode, &Completion, NULL);
            if (!NT_SUCCESS(Status)) return Status;
            break;
        default:
            return STATUS_INVALID_INFO_CLASS;
    }
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status))
    {
        if (Completion) ObDereferenceObject(Completion);
        return Status;
    }
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (InformationClass == AlpcPortInformation)
    {
        if (!Port->Listener || Port->ConnectionCount || Port->AcceptedCount || Port->SectionCount)
            Status = STATUS_DEVICE_BUSY;
        else if (PortFlags != Port->Flags ||
                 Qos.ImpersonationLevel != Port->SecurityQos.ImpersonationLevel ||
                 Qos.ContextTrackingMode != Port->SecurityQos.ContextTrackingMode ||
                 Qos.EffectiveOnly != Port->SecurityQos.EffectiveOnly)
            Status = STATUS_INVALID_PARAMETER;
        else
        {
            Port->MaxLength = Limit;
            Port->MaxSectionSize = SectionLimit;
            Port->MaxTotalSectionSize = TotalLimit;
            Status = STATUS_SUCCESS;
        }
    }
    else if (Port->CompletionObject) Status = STATUS_ALREADY_REGISTERED;
    else if ((Port->Listener && (Port->ConnectionCount || Port->AcceptedCount)) ||
             (!Port->Listener && Port->Channel &&
              Port->Channel->Queues[Port->Side].Count))
        Status = STATUS_DEVICE_BUSY;
    else
    {
        Port->CompletionObject = Completion;
        Port->CompletionKey = Association.CompletionKey;
        Completion = NULL;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Completion) ObDereferenceObject(Completion);
    ObDereferenceObject(Port);
    return Status;
}

typedef enum _ALPC_SENDER_KIND
{
    AlpcSenderProcess,
    AlpcSenderThread,
    AlpcSenderToken,
    AlpcSenderSecurity
} ALPC_SENDER_KIND;

static PVOID
AlpcFindSenderInChannel(PALPC_CHANNEL Channel, ULONG Receiver,
                        PPORT_MESSAGE Message, ALPC_SENDER_KIND Kind)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Waiter;

    if (Receiver == 1 && Channel->Pending && Channel->Delivered &&
        Channel->ConnectId == Message->MessageId &&
        AlpcSameClient(&Channel->ClientId, &Message->ClientId))
        return Kind == AlpcSenderSecurity ? (PVOID)&Channel->ConnectSecurity :
               Kind == AlpcSenderToken ? Channel->ConnectToken :
               Kind == AlpcSenderThread ? (PVOID)Channel->ConnectThread : (PVOID)Channel->ConnectProcess;
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
    {
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Waiter->Delivered && Waiter->Status == STATUS_PENDING &&
            Waiter->Side != Receiver && Waiter->Id == Message->MessageId &&
            AlpcSameClient(&Waiter->ClientId, &Message->ClientId))
            return Kind == AlpcSenderSecurity ? (PVOID)&Waiter->Security :
                   Kind == AlpcSenderToken ? Waiter->SenderToken :
                   Kind == AlpcSenderThread ? (PVOID)Waiter->SenderThread : (PVOID)Waiter->SenderProcess;
    }
    return NULL;
}

static NTSTATUS
AlpcReferenceSender(HANDLE PortHandle, PPORT_MESSAGE Message, ALPC_SENDER_KIND Kind,
                    KPROCESSOR_MODE Mode, PVOID *Result,
                    PSECURITY_CLIENT_CONTEXT Security)
{
    PRC95_ALPC_PORT Port;
    PALPC_CHANNEL Channel;
    PLIST_ENTRY Link;
    PVOID Sender = NULL;
    NTSTATUS Status;

    if (Result) *Result = NULL;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (!AlpcPortDisconnectedLocked(Port) &&
        (Kind != AlpcSenderSecurity || (Port->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION)))
    {
        if (Port->Listener)
        {
            for (Link = Port->Connections.Flink; Link != &Port->Connections; Link = Link->Flink)
            {
                Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, ConnectLink);
                Sender = AlpcFindSenderInChannel(Channel, 1, Message, Kind);
                if (Sender) break;
            }
            if (!Sender)
            {
                for (Link = Port->AcceptedChannels.Flink;
                     Link != &Port->AcceptedChannels; Link = Link->Flink)
                {
                    Channel = CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink);
                    Sender = AlpcFindSenderInChannel(Channel, 1, Message, Kind);
                    if (Sender) break;
                }
            }
        }
        else if (Port->Channel && !Port->Channel->Disconnected)
            Sender = AlpcFindSenderInChannel(Port->Channel, Port->Side, Message, Kind);
        if (Sender && Kind == AlpcSenderSecurity)
        {
            *Security = *(PSECURITY_CLIENT_CONTEXT)Sender;
            Sender = Security->ClientToken;
            if (Sender) ObReferenceObject(Sender);
        }
        else if (Sender) ObReferenceObject(Sender);
    }
    Status = AlpcPortDisconnectedLocked(Port) ? STATUS_PORT_DISCONNECTED :
             Kind == AlpcSenderSecurity ? STATUS_ACCESS_DENIED : STATUS_NOT_FOUND;
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    if (!Sender) return Status;
    if (Result) *Result = Sender;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
NtAlpcImpersonateClientOfPort(HANDLE PortHandle, PPORT_MESSAGE PortMessage, ULONG Flags)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PORT_MESSAGE Message;
    SECURITY_CLIENT_CONTEXT Security;
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForRead(PortMessage, sizeof(Message), sizeof(PVOID));
        Message = *PortMessage;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    RtlZeroMemory(&Security, sizeof(Security));
    Status = AlpcReferenceSender(PortHandle, &Message, AlpcSenderSecurity, Mode, NULL, &Security);
    if (NT_SUCCESS(Status))
    {
        /* The snapshot token is independently referenced across cancellation
         * or disconnect. The security subsystem enforces impersonation policy. */
        Status = SeImpersonateClientEx(&Security, NULL);
        ObDereferenceObject(Security.ClientToken);
    }
    return Status;
}

static NTSTATUS
AlpcOpenSender(PHANDLE Output, HANDLE PortHandle, PPORT_MESSAGE PortMessage,
               ULONG Flags, ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes,
               BOOLEAN Thread)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PORT_MESSAGE Message;
    OBJECT_ATTRIBUTES Attributes;
    PVOID Sender = NULL;
    ULONG HandleAttributes = 0;
    HANDLE Handle;
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    Status = AlpcProbeHandle(Output, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForRead(PortMessage, sizeof(Message), sizeof(ULONG));
        Message = *PortMessage;
        if (ObjectAttributes)
        {
            if (Mode != KernelMode)
                ProbeForRead(ObjectAttributes, sizeof(Attributes), sizeof(PVOID));
            Attributes = *ObjectAttributes;
            if (Attributes.Length != sizeof(Attributes) ||
                Attributes.ObjectName || Attributes.RootDirectory ||
                Attributes.SecurityDescriptor || Attributes.SecurityQualityOfService ||
                (Attributes.Attributes & ~(OBJ_INHERIT | OBJ_KERNEL_HANDLE)) ||
                (Mode != KernelMode && (Attributes.Attributes & OBJ_KERNEL_HANDLE)))
                _SEH2_YIELD(return STATUS_INVALID_PARAMETER);
            HandleAttributes = Attributes.Attributes;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    Status = AlpcReferenceSender(PortHandle, &Message,
                                 Thread ? AlpcSenderThread : AlpcSenderProcess, Mode, &Sender, NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Never turn a message identity into unrestricted kernel-mode access.
     * ObOpenObjectByPointer performs the receiving caller's access check. */
    Status = ObOpenObjectByPointer(Sender, HandleAttributes, NULL, DesiredAccess,
                                   Thread ? PsThreadType : PsProcessType, Mode, &Handle);
    ObDereferenceObject(Sender);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcReturnHandle(Output, Handle);
    if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, Mode);
    return Status;
}

NTSTATUS NTAPI
NtAlpcOpenSenderProcess(PHANDLE ProcessHandle, HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                         ULONG Flags, ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes)
{
    return AlpcOpenSender(ProcessHandle, PortHandle, PortMessage, Flags,
                          DesiredAccess, ObjectAttributes, FALSE);
}

NTSTATUS NTAPI
NtAlpcOpenSenderThread(PHANDLE ThreadHandle, HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                        ULONG Flags, ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes)
{
    return AlpcOpenSender(ThreadHandle, PortHandle, PortMessage, Flags,
                          DesiredAccess, ObjectAttributes, TRUE);
}

static NTSTATUS
AlpcDeleteSectionResource(PRC95_ALPC_PORT Port, ALPC_HANDLE SectionHandle)
{
    PALPC_SECTION_RESOURCE Resource = NULL, Candidate;
    PLIST_ENTRY Link;
    NTSTATUS Status;

    KeAcquireGuardedMutex(&AlpcLock);
    Status = Port->Closed ? STATUS_PORT_DISCONNECTED : STATUS_INVALID_HANDLE;
    for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
    {
        Candidate = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
        if (Candidate->Handle == SectionHandle)
        {
            Resource = Candidate;
            RemoveEntryList(Link);
            Port->SectionCount--;
            Port->SectionBytes -= Resource->Size;
            Status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Resource) AlpcFreeSection(Resource);
    return Status;
}

NTSTATUS NTAPI
NtAlpcCreatePortSection(HANDLE PortHandle, ULONG Flags, HANDLE SectionHandle,
                         SIZE_T SectionSize, PALPC_HANDLE AlpcSectionHandle,
                         PSIZE_T ActualSectionSize)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PRC95_ALPC_PORT Port;
    PALPC_SECTION_RESOURCE Resource;
    PVOID Section = NULL;
    NTSTATUS Status;
    HANDLE QueryHandle;
    SECTION_BASIC_INFORMATION Basic;
    LARGE_INTEGER MaximumSize;
    SIZE_T Actual;
    ALPC_HANDLE Id;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    if ((!SectionHandle && !SectionSize) || SectionSize > ALPC_SECTION_BYTES)
        return STATUS_INVALID_PARAMETER;
    Status = AlpcProbeHandle(AlpcSectionHandle, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    _SEH2_TRY
    {
        if (Mode != KernelMode)
            ProbeForWrite(ActualSectionSize, sizeof(SIZE_T), sizeof(SIZE_T));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    Status = AlpcPortDisconnectedLocked(Port) ? STATUS_PORT_DISCONNECTED : STATUS_SUCCESS;
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) goto Done;
    if (SectionHandle)
    {
        Status = ObReferenceObjectByHandle(SectionHandle,
                    SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE,
                    MmSectionObjectType, Mode, &Section, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else
    {
        MaximumSize.QuadPart = SectionSize;
        Status = MmCreateSection(&Section, SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE,
                                 NULL, &MaximumSize, PAGE_READWRITE, SEC_COMMIT, NULL, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    /* Only query through an explicitly kernel-owned temporary handle; access
     * to an imported section was already checked against PreviousMode. */
    Status = ObOpenObjectByPointer(Section, OBJ_KERNEL_HANDLE, NULL, SECTION_QUERY,
                                   MmSectionObjectType, KernelMode, &QueryHandle);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = ZwQuerySection(QueryHandle, SectionBasicInformation, &Basic, sizeof(Basic), NULL);
    ObCloseHandle(QueryHandle, KernelMode);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Basic.Size.QuadPart <= 0 || Basic.Size.QuadPart > ALPC_SECTION_BYTES ||
        (Basic.Attributes & SEC_IMAGE) ||
        (SectionSize && (ULONGLONG)SectionSize > (ULONGLONG)Basic.Size.QuadPart))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }
    Actual = (SIZE_T)Basic.Size.QuadPart;
    Resource = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Resource), ALPC_TAG);
    if (!Resource) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Done; }
    Id = UlongToHandle(AlpcNextId());
    if (!Id)
    {
        ExFreePoolWithTag(Resource, ALPC_TAG);
        Status = STATUS_QUOTA_EXCEEDED;
        goto Done;
    }
    Resource->Handle = Id;
    Resource->Section = Section;
    Resource->Size = Actual;
    Section = NULL;

    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->SectionCount >= ALPC_SECTION_LIMIT ||
             Actual > Port->MaxSectionSize ||
             Actual > Port->MaxTotalSectionSize - Port->SectionBytes)
        Status = STATUS_QUOTA_EXCEEDED;
    else
    {
        InsertTailList(&Port->Sections, &Resource->Link);
        Port->SectionCount++;
        Port->SectionBytes += Actual;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (NT_SUCCESS(Status))
    {
        /* The list ownership can be released by a concurrent disconnect.
         * Copy only the opaque ID and size from local variables below. */
        _SEH2_TRY
        {
            *AlpcSectionHandle = Id;
            *ActualSectionSize = Actual;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        /* Never resolve the caller's handle again: it may have been closed or
         * reused while the output pointer was faulting. */
        if (!NT_SUCCESS(Status)) AlpcDeleteSectionResource(Port, Id);
    }
    else AlpcFreeSection(Resource);
Done:
    if (Section) ObDereferenceObject(Section);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcDeletePortSection(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE SectionHandle)
{
    PRC95_ALPC_PORT Port;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       KeGetPreviousMode(), (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcDeleteSectionResource(Port, SectionHandle);
    ObDereferenceObject(Port);
    return Status;
}

static NTSTATUS
AlpcRemoveReserve(PRC95_ALPC_PORT Port, ALPC_HANDLE Id)
{
    PLIST_ENTRY Link;
    PALPC_RESERVE Reserve;
    NTSTATUS Status = STATUS_INVALID_HANDLE;
    KeAcquireGuardedMutex(&AlpcLock);
    if (Port->Closed) Status = STATUS_PORT_DISCONNECTED;
    for (Link = Port->Reserves.Flink; Link != &Port->Reserves; Link = Link->Flink)
    {
        Reserve = CONTAINING_RECORD(Link, ALPC_RESERVE, Link);
        if (!Reserve->Deleted && Reserve->Id == Id)
        {
            Reserve->Deleted = TRUE;
            Status = STATUS_SUCCESS;
            break;
        }
    }
    AlpcReapReservesLocked(Port);
    KeReleaseGuardedMutex(&AlpcLock);
    return Status;
}

NTSTATUS NTAPI
NtAlpcCreateResourceReserve(HANDLE PortHandle, ULONG Flags, SIZE_T MessageSize,
                             PALPC_HANDLE ResourceId)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PRC95_ALPC_PORT Port;
    PALPC_RESERVE Reserve;
    ALPC_HANDLE Id;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    if (MessageSize < sizeof(PORT_MESSAGE) || MessageSize > ALPC_INLINE_LIMIT)
        return STATUS_INVALID_PARAMETER;
    Status = AlpcProbeHandle(ResourceId, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID *)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Reserve = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Reserve), ALPC_TAG);
    if (!Reserve) { Status = STATUS_INSUFFICIENT_RESOURCES; goto Done; }
    Reserve->Packet = ExAllocatePoolWithTag(NonPagedPool,
                                  FIELD_OFFSET(ALPC_PACKET, Message) + MessageSize, ALPC_TAG);
    if (!Reserve->Packet)
    {
        ExFreePoolWithTag(Reserve, ALPC_TAG);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    Reserve->References = 1;
    Reserve->InUse = 0;
    Reserve->Deleted = FALSE;
    Reserve->Packet->Reserve = Reserve;
    Reserve->Size = MessageSize;
    Reserve->Id = Id = UlongToHandle(AlpcNextId());
    KeAcquireGuardedMutex(&AlpcLock);
    AlpcReapReservesLocked(Port);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || MessageSize > Port->MaxLength)
        Status = STATUS_INVALID_PARAMETER;
    else if (!Id || Port->ReserveCount >= ALPC_RESERVE_LIMIT ||
             MessageSize > ALPC_RESERVE_BYTES - Port->ReserveBytes)
        Status = STATUS_QUOTA_EXCEEDED;
    else
    {
        InsertTailList(&Port->Reserves, &Reserve->Link);
        Port->ReserveCount++;
        Port->ReserveBytes += MessageSize;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) AlpcDereferenceReserve(Reserve);
    else
    {
        _SEH2_TRY { *ResourceId = Id; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
        if (!NT_SUCCESS(Status)) AlpcRemoveReserve(Port, Id);
    }
Done:
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcDeleteResourceReserve(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE ResourceId)
{
    PRC95_ALPC_PORT Port;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       KeGetPreviousMode(), (PVOID *)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcRemoveReserve(Port, ResourceId);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcQueryInformationMessage(HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                              ALPC_MESSAGE_INFORMATION_CLASS InformationClass,
                              PVOID MessageInformation, ULONG Length, PULONG ReturnLength)
{
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    PORT_MESSAGE Message;
    PACCESS_TOKEN Token;
    PVOID TokenInformation = NULL, Data;
    ULONG Required;
    NTSTATUS Status;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (InformationClass != AlpcMessageSidInformation &&
        InformationClass != AlpcMessageTokenModifiedIdInformation)
        return STATUS_INVALID_INFO_CLASS;
    _SEH2_TRY
    {
        if (Mode != KernelMode) ProbeForRead(PortMessage, sizeof(Message), sizeof(ULONG));
        Message = *PortMessage;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    Status = AlpcReferenceSender(PortHandle, &Message, AlpcSenderToken,
                                 Mode, (PVOID*)&Token, NULL);
    if (!NT_SUCCESS(Status)) return Status;

    /* Query the effective token referenced when the request was sent,
     * not whichever token the sender may have installed subsequently. */
    Status = SeQueryInformationToken(Token,
                    InformationClass == AlpcMessageSidInformation ? TokenUser : TokenStatistics,
                    &TokenInformation);
    ObDereferenceObject(Token);
    if (!NT_SUCCESS(Status)) return Status;
    if (InformationClass == AlpcMessageSidInformation)
    {
        Data = ((PTOKEN_USER)TokenInformation)->User.Sid;
        Required = RtlLengthSid(Data);
    }
    else
    {
        Data = &((PTOKEN_STATISTICS)TokenInformation)->ModifiedId;
        Required = sizeof(LUID);
    }
    _SEH2_TRY
    {
        if (ReturnLength)
        {
            if (Mode != KernelMode) ProbeForWrite(ReturnLength, sizeof(ULONG), sizeof(ULONG));
            *ReturnLength = Required;
        }
        if (Length < Required) Status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            if (Mode != KernelMode) ProbeForWrite(MessageInformation, Required, sizeof(ULONG));
            RtlCopyMemory(MessageInformation, Data, Required);
            Status = STATUS_SUCCESS;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ExFreePool(TokenInformation);
    return Status;
}
