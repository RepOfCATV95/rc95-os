/*
 * PROJECT:     RC95-OS Kernel
 * PURPOSE:     Native ALPC inline-message transport
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntoskrnl.h>
#include <ndk/alpcfuncs.h>
#include <reactos/rc95wow64.h>
#define NDEBUG
#include <debug.h>

#define ALPC_TAG 'cplA'
/* Conservative inline transport limits and private capability extensions. */
#define ALPC_INLINE_LIMIT RC95_ALPC_INLINE_LIMIT
C_ASSERT(ALPC_INLINE_LIMIT == RC95_WOW64_ALPC_LIMIT);
#define ALPC_QUEUE_LIMIT RC95_ALPC_QUEUE_MESSAGES
#define ALPC_CONNECTION_LIMIT 128
#define ALPC_QUEUE_BYTES RC95_ALPC_QUEUE_BYTES
#define ALPC_SECTION_LIMIT RC95_ALPC_SECTION_COUNT
#define ALPC_RESERVE_LIMIT 16
#define ALPC_RESERVE_BYTES (256 * 1024)
#define ALPC_SECTION_BYTES RC95_ALPC_SECTION_CAPACITY
#define ALPC_INLINE_ACCESS (STANDARD_RIGHTS_REQUIRED | PORT_CONNECT)
#define ALPC_SUPPORTED_PORT_FLAGS (ALPC_PORFLG_WAITABLE_PORT | ALPC_PORFLG_ALLOW_IMPERSONATION | RC95_ALPC_PORTFLG_HANDLE_GRANTS | RC95_ALPC_PORTFLG_COMPLETION_LOG)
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
    PEPROCESS Creator;
    SIZE_T Size;
    ACCESS_MASK Access;
    ULONG Flags;
} ALPC_SECTION_RESOURCE, *PALPC_SECTION_RESOURCE;

typedef struct _ALPC_VIEW_RESOURCE
{
    LIST_ENTRY Link;
    WORK_QUEUE_ITEM WorkItem;
    PEPROCESS Creator;
    ULONG Id;
    ALPC_HANDLE SectionId;
    PVOID Base;
    SIZE_T Size, ChargedSize;
    ULONG Protection;
} ALPC_VIEW_RESOURCE, *PALPC_VIEW_RESOURCE;

typedef struct _ALPC_SECURITY_RESOURCE
{
    LIST_ENTRY Link;
    ULONG Id;
    PEPROCESS Creator;
    PETHREAD Thread;
    PACCESS_TOKEN SourceToken;
    LUID ModifiedId;
    SECURITY_IMPERSONATION_LEVEL Level;
    SECURITY_CLIENT_CONTEXT Security;
} ALPC_SECURITY_RESOURCE, *PALPC_SECURITY_RESOURCE;

typedef struct _ALPC_QUEUE
{
    LIST_ENTRY List;
    KEVENT Event;
    ULONG Count;
    SIZE_T Bytes;
    PRC95_ALPC_PORT Owner, Aggregate;
} ALPC_QUEUE, *PALPC_QUEUE;

typedef struct _ALPC_WAITER
{
    LIST_ENTRY Link;
    KEVENT Event;
    ULONG Id;
    ULONG Side;
    PRC95_ALPC_PORT Owner; /* referenced while linked */
    BOOLEAN Async;
    BOOLEAN Delivered;
    CLIENT_ID ClientId;
    PEPROCESS SenderProcess;
    PETHREAD SenderThread;
    PACCESS_TOKEN SenderToken;
    SECURITY_CLIENT_CONTEXT Security;
    ULONG SecurityContextId;
    NTSTATUS Status;
    PALPC_PACKET Reply;
    PVOID GrantObject;
    RC95_ALPC_GRANT_INFORMATION Grant;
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

typedef struct _ALPC_COMPLETION_MAPPING
{
    PVOID Section, View;
    PMDL Mdl;
    RC95_ALPC_COMPLETION_LIST *Writer;
} ALPC_COMPLETION_MAPPING, *PALPC_COMPLETION_MAPPING;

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
    RC95_ALPC_QUEUE_INFORMATION QueueAccount;
    RC95_ALPC_REQUEST_INFORMATION RequestAccount;
    RC95_ALPC_REPLY_INFORMATION ReplyAccount;
    RC95_ALPC_SECTION_INFORMATION SectionAccount;
    RC95_ALPC_COMPLETION_LOG CompletionLog;
    PALPC_COMPLETION_MAPPING CompletionMapping;
    BOOLEAN CompletionMappingCreating;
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
    LIST_ENTRY Views;
    LIST_ENTRY SecurityContexts;
    ULONG SecurityCount; /* pending and published */
    ULONG ViewCount; /* pending and published */
    ULONG SectionCount;
    SIZE_T SectionBytes;
    SIZE_T MaxSectionSize;
    SIZE_T MaxTotalSectionSize;
};

C_ASSERT(FIELD_OFFSET(RC95_ALPC_PORT, AggregateEvent) == 0);

static POBJECT_TYPE AlpcPortType;
static KGUARDED_MUTEX AlpcLock;
static volatile LONG AlpcMessageId;
static ULONG AlpcSecurityContexts;
static ULONG AlpcManagedViews;
static SIZE_T AlpcManagedViewBytes;
static ULONG AlpcCompletionMappings; /* pending, published and retiring writers, under AlpcLock */

static BOOLEAN AlpcGrantConsent(PALPC_CHANNEL Channel);
static ULONG AlpcGrantKind(PVOID Object, PACCESS_MASK Allowed);
static NTSTATUS AlpcSetSectionGrantLocked(PRC95_ALPC_PORT Port, PALPC_WAITER Waiter,
                                         ALPC_HANDLE SectionId, ACCESS_MASK Access);

/* Writer uses only locked, system-mapped pages: never fault in a section
 * or touch a user virtual address while the transport mutex is held. */
static VOID
AlpcPublishCompletionListLocked(PRC95_ALPC_PORT Port, BOOLEAN Closed)
{
    RC95_ALPC_COMPLETION_LIST *List;
    ULONG Count;
    if (!Port->CompletionMapping) return;
    List = Port->CompletionMapping->Writer;
    InterlockedIncrement((volatile LONG *)&List->Generation);
    KeMemoryBarrier();
    List->Version = RC95_ALPC_COMPLETION_LIST_VERSION;
    List->Flags = Closed ? RC95_ALPC_COMPLETION_LIST_CLOSED : 0;
    List->Dropped = Port->CompletionLog.Dropped;
    List->Limit = RC95_ALPC_COMPLETION_LIMIT;
    Count = Rc95AlpcCompletionCopy(&Port->CompletionLog, List->Records, RC95_ALPC_COMPLETION_LIMIT);
    RtlZeroMemory(&List->Records[Count], (RC95_ALPC_COMPLETION_LIMIT - Count) * sizeof(List->Records[0]));
    List->Count = Count;
    KeMemoryBarrier();
    InterlockedIncrement((volatile LONG *)&List->Generation);
}

/* A read-only section maximum prevents writable views even if a caller
 * obtains a broader handle. The only writable alias is the pinned MDL
 * mapping in system space. SEC_NO_CHANGE also forbids protection upgrades. */
static NTSTATUS
AlpcCreateCompletionMapping(PALPC_COMPLETION_MAPPING Mapping)
{
    LARGE_INTEGER Size;
    SIZE_T ViewSize = PAGE_SIZE;
    NTSTATUS Status;
    RtlZeroMemory(Mapping, sizeof(*Mapping));
    Size.QuadPart = PAGE_SIZE;
    Status = MmCreateSection(&Mapping->Section, SECTION_QUERY | SECTION_MAP_READ,
                             NULL, &Size, PAGE_READONLY, SEC_COMMIT | SEC_NO_CHANGE, NULL, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Status = MmMapViewInSystemSpace(Mapping->Section, &Mapping->View, &ViewSize);
    if (!NT_SUCCESS(Status)) return Status;
    if (ViewSize != PAGE_SIZE) return STATUS_INVALID_VIEW_SIZE;
    Mapping->Mdl = IoAllocateMdl(Mapping->View, PAGE_SIZE, FALSE, FALSE, NULL);
    if (!Mapping->Mdl) return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        MmProbeAndLockPages(Mapping->Mdl, KernelMode, IoModifyAccess);
        Status = STATUS_SUCCESS;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    if (!NT_SUCCESS(Status)) return Status;
    Mapping->Writer = MmGetSystemAddressForMdlSafe(Mapping->Mdl, NormalPagePriority);
    if (!Mapping->Writer) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Mapping->Writer, PAGE_SIZE);
    return STATUS_SUCCESS;
}

static VOID
AlpcFreeCompletionMapping(PALPC_COMPLETION_MAPPING Mapping)
{
    if (!Mapping) return;
    if (Mapping->Mdl)
    {
        if (Mapping->Mdl->MdlFlags & MDL_PAGES_LOCKED) MmUnlockPages(Mapping->Mdl);
        IoFreeMdl(Mapping->Mdl);
    }
    if (Mapping->View) MmUnmapViewInSystemSpace(Mapping->View);
    if (Mapping->Section) ObDereferenceObject(Mapping->Section);
    ExFreePoolWithTag(Mapping, ALPC_TAG);
}

static VOID
AlpcFreeChargedCompletionMapping(PALPC_COMPLETION_MAPPING Mapping)
{
    AlpcFreeCompletionMapping(Mapping);
    KeAcquireGuardedMutex(&AlpcLock);
    ASSERT(AlpcCompletionMappings != 0);
    --AlpcCompletionMappings;
    KeReleaseGuardedMutex(&AlpcLock);
}

static VOID
AlpcInitQueue(PALPC_QUEUE Queue)
{
    InitializeListHead(&Queue->List);
    KeInitializeEvent(&Queue->Event, NotificationEvent, FALSE);
    Queue->Count = 0;
    Queue->Bytes = 0;
    Queue->Owner = Queue->Aggregate = NULL;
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
    if (Port->Closed || (!Port->Listener && (!Port->Channel || Port->Channel->Disconnected))) Status = STATUS_PORT_DISCONNECTED;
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

/* Queue owners are bound before publication and cleared only after drain.
 * A server-side receive charges both its endpoint and the listener across
 * all accepted channels. Notification routing is independent of charges. */
static VOID
AlpcChargeQueue(PRC95_ALPC_PORT Port, SIZE_T Length, BOOLEAN Add)
{
    RC95_ALPC_QUEUE_INFORMATION *Account;
    if (!Port) return;
    Account = &Port->QueueAccount;
    if (Add)
    {
        ASSERT(Rc95AlpcQueueCanCharge(Account, Length));
        Account->QueuedMessages++;
        Account->QueuedNativeBytes += (ULONG)Length;
    }
    else
    {
        ASSERT(Account->QueuedMessages && Account->QueuedNativeBytes >= Length);
        Account->QueuedMessages--;
        Account->QueuedNativeBytes -= (ULONG)Length;
    }
}

/* All queue and channel transitions take AlpcLock. No user memory or
 * dispatcher waits occur under it. Completion posting is nonblocking. */
static NTSTATUS
AlpcEnqueue(PALPC_QUEUE Queue, PALPC_PACKET Packet, PRC95_ALPC_PORT Notify)
{
    SIZE_T Length = AlpcPacketLength(Packet);
    NTSTATUS Status;
    if (!Queue->Owner || Queue->Owner->Closed ||
        (Queue->Aggregate && Queue->Aggregate->Closed)) return STATUS_PORT_DISCONNECTED;
    if (Queue->Count >= ALPC_QUEUE_LIMIT ||
        Length > ALPC_QUEUE_BYTES - Queue->Bytes ||
        !Rc95AlpcQueueCanCharge(&Queue->Owner->QueueAccount, Length) ||
        (Queue->Aggregate && !Rc95AlpcQueueCanCharge(&Queue->Aggregate->QueueAccount, Length)))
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
    AlpcChargeQueue(Queue->Owner, Length, TRUE);
    AlpcChargeQueue(Queue->Aggregate, Length, TRUE);
    /* Journal each eligible receiver independently of IOCP routing.
     * A full journal loses only a hint, never an actual message. */
    if (Queue->Owner->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG)
    {
        Rc95AlpcCompletionPush(&Queue->Owner->CompletionLog, Packet->Message.MessageId,
                              Packet->Message.u2.s2.Type, (ULONG)Length);
        AlpcPublishCompletionListLocked(Queue->Owner, FALSE);
    }
    if (Queue->Aggregate && (Queue->Aggregate->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG))
    {
        Rc95AlpcCompletionPush(&Queue->Aggregate->CompletionLog, Packet->Message.MessageId,
                              Packet->Message.u2.s2.Type, (ULONG)Length);
        AlpcPublishCompletionListLocked(Queue->Aggregate, FALSE);
    }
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
    AlpcChargeQueue(Queue->Owner, AlpcPacketLength(Packet), FALSE);
    AlpcChargeQueue(Queue->Aggregate, AlpcPacketLength(Packet), FALSE);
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

/* Retire an unclaimed grant as soon as reply or cancellation wins.
 * Deferred deletion is safe while holding the transport mutex. */
static VOID
AlpcRetireGrant(PALPC_WAITER Waiter)
{
    if (Waiter->GrantObject)
    {
        ASSERT(Waiter->Grant.State == RC95_ALPC_GRANT_OFFERED);
        ObDereferenceObjectDeferDelete(Waiter->GrantObject);
        Waiter->GrantObject = NULL;
        Waiter->Grant.State = RC95_ALPC_GRANT_REVOKED;
    }
}

/* No future impersonation lookup may acquire this snapshot after a
 * request has retired. A receiver that already acquired a reference
 * owns it independently, just like a claimed handle. */
static VOID
AlpcRetireSecurity(PALPC_WAITER Waiter)
{
    if (Waiter->Security.ClientToken)
    {
        ObDereferenceObjectDeferDelete(Waiter->Security.ClientToken);
        RtlZeroMemory(&Waiter->Security, sizeof(Waiter->Security));
    }
}

/* Explicit registrations use a concrete captured effective token and its
 * modification ID, not a token handle or a numeric thread identifier.
 * Capturing the subject and querying/copying its token can page or acquire
 * security locks: never do it while holding AlpcLock. */
static NTSTATUS
AlpcSecurityModifiedId(PACCESS_TOKEN Token, LUID *ModifiedId)
{
    PTOKEN_STATISTICS Statistics;
    NTSTATUS Status = SeQueryInformationToken(Token, TokenStatistics, (PVOID*)&Statistics);
    if (NT_SUCCESS(Status))
    {
        *ModifiedId = Statistics->ModifiedId;
        ExFreePool(Statistics);
    }
    return Status;
}

static BOOLEAN
AlpcEqualLuid(LUID A, LUID B)
{
    return A.LowPart == B.LowPart && A.HighPart == B.HighPart;
}

static NTSTATUS
AlpcCaptureSecurityIdentity(PACCESS_TOKEN *Token, LUID *ModifiedId,
                            SECURITY_IMPERSONATION_LEVEL *Level,
                            PSECURITY_CLIENT_CONTEXT Snapshot)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    SECURITY_QUALITY_OF_SERVICE Qos;
    PACCESS_TOKEN Source;
    LUID After;
    NTSTATUS Status;
    *Token = NULL;
    SeCaptureSubjectContext(&Subject);
    if (Subject.ClientToken && Subject.ImpersonationLevel < SecurityImpersonation)
    {
        SeReleaseSubjectContext(&Subject);
        return STATUS_BAD_IMPERSONATION_LEVEL;
    }
    Source = SeQuerySubjectContextToken(&Subject);
    *Level = Subject.ClientToken ? Subject.ImpersonationLevel : SecurityAnonymous;
    Status = AlpcSecurityModifiedId(Source, ModifiedId);
    if (NT_SUCCESS(Status) && Snapshot)
    {
        Qos.Length = sizeof(Qos);
        Qos.ImpersonationLevel = SecurityImpersonation;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = TRUE;
        Status = SeCreateClientSecurityFromSubjectContext(&Subject, &Qos, FALSE, Snapshot);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcSecurityModifiedId(Source, &After);
            if (NT_SUCCESS(Status) && !AlpcEqualLuid(*ModifiedId, After))
                Status = STATUS_ACCESS_DENIED;
            if (!NT_SUCCESS(Status))
            {
                ObDereferenceObject(Snapshot->ClientToken);
                RtlZeroMemory(Snapshot, sizeof(*Snapshot));
            }
        }
    }
    if (NT_SUCCESS(Status))
    {
        ObReferenceObject(Source);
        *Token = Source;
    }
    SeReleaseSubjectContext(&Subject);
    return Status;
}

/* Explicit consent is required on both endpoints and the listener.
 * The original implicit snapshot behavior is unchanged. */
static BOOLEAN
AlpcSecurityConsentLocked(PRC95_ALPC_PORT Port)
{
    PALPC_CHANNEL Channel = Port->Channel;
    return !Port->Listener && Port->Side == 0 && Channel &&
           !Channel->Disconnected && Channel->ConnectStatus == STATUS_SUCCESS &&
           Channel->Endpoints[0] == Port && Channel->Endpoints[1] &&
           (Port->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION) &&
           (Channel->Endpoints[1]->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION) &&
           (Channel->Listener->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION) &&
           Port->SecurityQos.ImpersonationLevel == SecurityImpersonation &&
           Port->SecurityQos.ContextTrackingMode == SECURITY_STATIC_TRACKING;
}

static PALPC_SECURITY_RESOURCE
AlpcFindSecurityLocked(PRC95_ALPC_PORT Port, ULONG Id)
{
    PLIST_ENTRY Link;
    for (Link = Port->SecurityContexts.Flink; Link != &Port->SecurityContexts; Link = Link->Flink)
    {
        PALPC_SECURITY_RESOURCE Resource = CONTAINING_RECORD(Link, ALPC_SECURITY_RESOURCE, Link);
        if (Resource->Id == Id) return Resource;
    }
    return NULL;
}

static VOID
AlpcRevokeSecurityContextLocked(PRC95_ALPC_PORT Port, PALPC_SECURITY_RESOURCE Resource)
{
    PLIST_ENTRY Link;
    if (Resource->Security.ClientToken)
    {
        ObDereferenceObjectDeferDelete(Resource->Security.ClientToken);
        RtlZeroMemory(&Resource->Security, sizeof(Resource->Security));
    }
    if (Resource->SourceToken)
    {
        ObDereferenceObjectDeferDelete(Resource->SourceToken);
        Resource->SourceToken = NULL;
    }
    if (Resource->Thread)
    {
        ObDereferenceObjectDeferDelete(Resource->Thread);
        Resource->Thread = NULL;
    }
    /* Remove unclaimed security references on both queued and delivered
     * requests. A receiver that already acquired a reference owns it. */
    if (Port->Channel)
    {
        for (Link = Port->Channel->Waiters.Flink; Link != &Port->Channel->Waiters; Link = Link->Flink)
        {
            PALPC_WAITER Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
            if (Waiter->Owner == Port && Waiter->SecurityContextId == Resource->Id)
                AlpcRetireSecurity(Waiter);
        }
    }
}

static VOID
AlpcFreeSecurityResource(PALPC_SECURITY_RESOURCE Resource)
{
    if (Resource->Security.ClientToken) ObDereferenceObjectDeferDelete(Resource->Security.ClientToken);
    if (Resource->SourceToken) ObDereferenceObjectDeferDelete(Resource->SourceToken);
    if (Resource->Thread) ObDereferenceObjectDeferDelete(Resource->Thread);
    if (Resource->Creator) ObDereferenceObjectDeferDelete(Resource->Creator);
    ExFreePoolWithTag(Resource, ALPC_TAG);
}

static VOID
AlpcDeleteSecurityLocked(PRC95_ALPC_PORT Port, PALPC_SECURITY_RESOURCE Resource)
{
    AlpcRevokeSecurityContextLocked(Port, Resource);
    RemoveEntryList(&Resource->Link);
    ASSERT(Port->SecurityCount && AlpcSecurityContexts);
    --Port->SecurityCount;
    --AlpcSecurityContexts;
    AlpcFreeSecurityResource(Resource);
}

static NTSTATUS
AlpcAttachSecurityLocked(PRC95_ALPC_PORT Port, PALPC_WAITER Waiter,
                         ULONG Id, LUID ModifiedId, SECURITY_IMPERSONATION_LEVEL Level)
{
    PALPC_SECURITY_RESOURCE Resource;
    if (AlpcPortDisconnectedLocked(Port)) return STATUS_PORT_DISCONNECTED;
    if (!Waiter || !AlpcSecurityConsentLocked(Port)) return STATUS_ACCESS_DENIED;
    Resource = AlpcFindSecurityLocked(Port, Id);
    if (!Resource) return STATUS_INVALID_HANDLE;
    if (Resource->Creator != Waiter->SenderProcess || Resource->Thread != Waiter->SenderThread ||
        !Resource->Security.ClientToken || Resource->SourceToken != Waiter->SenderToken ||
        Resource->Level != Level || !AlpcEqualLuid(Resource->ModifiedId, ModifiedId))
        return STATUS_ACCESS_DENIED;
    Waiter->Security = Resource->Security;
    ObReferenceObject(Waiter->Security.ClientToken);
    Waiter->SecurityContextId = Id;
    return STATUS_SUCCESS;
}

static VOID
AlpcFreeWaiter(PALPC_WAITER Waiter)
{
    ASSERT(!Waiter->Owner);
    AlpcRetireGrant(Waiter);
    AlpcRetireSecurity(Waiter);
    if (Waiter->SenderToken) ObDereferenceObjectDeferDelete(Waiter->SenderToken);
    if (Waiter->SenderThread) ObDereferenceObjectDeferDelete(Waiter->SenderThread);
    if (Waiter->SenderProcess) ObDereferenceObjectDeferDelete(Waiter->SenderProcess);
    ExFreePoolWithTag(Waiter, ALPC_TAG);
}

static VOID
AlpcFreeSection(PALPC_SECTION_RESOURCE Resource)
{
    if (Resource->Section) ObDereferenceObjectDeferDelete(Resource->Section);
    if (Resource->Creator) ObDereferenceObjectDeferDelete(Resource->Creator);
    ExFreePoolWithTag(Resource, ALPC_TAG);
}

/* Used only while holding AlpcLock. The endpoint's channel keeps the
 * listener alive even after explicit disconnect. */
static VOID
AlpcChargeSectionLocked(PRC95_ALPC_PORT Port, SIZE_T Size, BOOLEAN Add)
{
    RC95_ALPC_SECTION_INFORMATION *Account = &Port->SectionAccount;
    RC95_ALPC_SECTION_INFORMATION *Aggregate = Port->Listener ? NULL : &Port->Channel->Listener->SectionAccount;
    if (Add)
    {
        ++Account->RegisteredSections;
        Account->RegisteredBytes += (ULONG)Size;
        if (Aggregate)
        {
            ++Aggregate->RegisteredSections;
            Aggregate->RegisteredBytes += (ULONG)Size;
        }
    }
    else
    {
        ASSERT(Account->RegisteredSections && Account->RegisteredBytes >= Size);
        --Account->RegisteredSections;
        Account->RegisteredBytes -= (ULONG)Size;
        if (Aggregate)
        {
            ASSERT(Aggregate->RegisteredSections && Aggregate->RegisteredBytes >= Size);
            --Aggregate->RegisteredSections;
            Aggregate->RegisteredBytes -= (ULONG)Size;
        }
    }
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
    PRC95_ALPC_PORT Owner = Waiter->Owner;
    ASSERT(Channel->WaiterCount && Owner &&
           Owner->RequestAccount.OutstandingRequests &&
           Channel->Listener->RequestAccount.OutstandingRequests);
    RemoveEntryList(&Waiter->Link);
    Channel->WaiterCount--;
    if (Waiter->Reply)
    {
        ULONG Length = (ULONG)AlpcPacketLength(Waiter->Reply);
        RC95_ALPC_REPLY_INFORMATION *Endpoint = &Owner->ReplyAccount;
        RC95_ALPC_REPLY_INFORMATION *Listener = &Channel->Listener->ReplyAccount;
        ASSERT(Endpoint->RetainedReplies && Listener->RetainedReplies &&
               Endpoint->RetainedNativeBytes >= Length && Listener->RetainedNativeBytes >= Length);
        Endpoint->RetainedReplies--;
        Endpoint->RetainedNativeBytes -= Length;
        Listener->RetainedReplies--;
        Listener->RetainedNativeBytes -= Length;
    }
    Owner->RequestAccount.OutstandingRequests--;
    Channel->Listener->RequestAccount.OutstandingRequests--;
    Waiter->Owner = NULL;
    /* A synchronous waiter may outlive endpoint disconnect. Its charge
     * owns a port reference until the sender collects the completion. */
    ObDereferenceObjectDeferDelete(Owner);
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
    AlpcRetireGrant(Waiter);
    AlpcRetireSecurity(Waiter);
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

/* Work items own detached view records and process references. No MM
 * operation is performed under the transport mutex. The global charge is
 * retained until retirement completes, including queued/racing creations. */
static NTSTATUS
AlpcFreeView(PALPC_VIEW_RESOURCE View)
{
    NTSTATUS Status = STATUS_SUCCESS;
    SIZE_T Charge = View->ChargedSize;
    if (View->Base)
    {
        Status = MmUnmapRc95AlpcView(View->Creator, View->Base, View->Id);
        if (Status == STATUS_NOT_MAPPED_VIEW || Status == STATUS_PROCESS_IS_TERMINATING)
            Status = STATUS_SUCCESS;
        if (!NT_SUCCESS(Status)) DPRINT1("ALPC managed view retirement: %lx\n", Status);
    }
    ObDereferenceObject(View->Creator);
    ExFreePoolWithTag(View, ALPC_TAG);
    KeAcquireGuardedMutex(&AlpcLock);
    ASSERT(AlpcManagedViews && AlpcManagedViewBytes >= Charge);
    --AlpcManagedViews;
    AlpcManagedViewBytes -= Charge;
    KeReleaseGuardedMutex(&AlpcLock);
    return Status;
}

static VOID NTAPI
AlpcViewWorker(PVOID Context)
{
    AlpcFreeView(Context);
}

static VOID
AlpcRetireViewsLocked(PRC95_ALPC_PORT Port, ALPC_HANDLE SectionId)
{
    PLIST_ENTRY Link, Next;
    for (Link = Port->Views.Flink; Link != &Port->Views; Link = Next)
    {
        PALPC_VIEW_RESOURCE View = CONTAINING_RECORD(Link, ALPC_VIEW_RESOURCE, Link);
        Next = Link->Flink;
        if (!SectionId || View->SectionId == SectionId)
        {
            RemoveEntryList(Link);
            --Port->ViewCount;
            ExQueueWorkItem(&View->WorkItem, DelayedWorkQueue);
        }
    }
}

/* Ordinary opened section handles/views keep their MM ownership; only
 * explicitly managed views are retired by registration/port teardown. */
static VOID
AlpcRetirePortResourcesLocked(PRC95_ALPC_PORT Port)
{
    PALPC_SECTION_RESOURCE Resource;
    if (!Port) return;
    while (!IsListEmpty(&Port->Reserves))
    {
        PLIST_ENTRY Link = RemoveHeadList(&Port->Reserves);
        PALPC_RESERVE Reserve = CONTAINING_RECORD(Link, ALPC_RESERVE, Link);
        AlpcDereferenceReserve(Reserve);
    }
    Port->ReserveCount = 0;
    Port->ReserveBytes = 0;
    AlpcRetireViewsLocked(Port, NULL);
    while (!IsListEmpty(&Port->SecurityContexts))
        AlpcDeleteSecurityLocked(Port, CONTAINING_RECORD(Port->SecurityContexts.Flink,
                                                        ALPC_SECURITY_RESOURCE, Link));
    while (!IsListEmpty(&Port->Sections))
    {
        Resource = CONTAINING_RECORD(Port->Sections.Flink, ALPC_SECTION_RESOURCE, Link);
        RemoveEntryList(&Resource->Link);
        AlpcChargeSectionLocked(Port, Resource->Size, FALSE);
        AlpcFreeSection(Resource);
    }
    Port->SectionCount = 0;
    Port->SectionBytes = 0;
    Port->CompletionLog.First = Port->CompletionLog.Count = 0;
    AlpcPublishCompletionListLocked(Port, TRUE);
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
    Channel->Queues[0].Owner = NULL;
    Channel->Queues[1].Owner = Channel->Queues[1].Aggregate = NULL;
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Next)
    {
        Next = Link->Flink;
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        AlpcCancelWaiterLocked(Channel, Waiter, STATUS_PORT_DISCONNECTED);
    }
    AlpcRetirePortResourcesLocked(Channel->Endpoints[0]);
    AlpcRetirePortResourcesLocked(Channel->Endpoints[1]);
    AlpcRefreshChannelSignalsLocked(Channel);
}

static VOID
AlpcCloseLocked(PRC95_ALPC_PORT Port)
{
    PALPC_CHANNEL Channel;

    if (Port->Closed) return;
    Port->Closed = TRUE;
    AlpcRetirePortResourcesLocked(Port);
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
    ASSERT(!Port->QueueAccount.QueuedMessages && !Port->QueueAccount.QueuedNativeBytes);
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
    PALPC_COMPLETION_MAPPING Mapping;
    KeAcquireGuardedMutex(&AlpcLock);
    AlpcCloseLocked(Port);
    ASSERT(!Port->CompletionMappingCreating);
    ASSERT(!Port->ViewCount && IsListEmpty(&Port->Views));
    ASSERT(!Port->SecurityCount && IsListEmpty(&Port->SecurityContexts));
    Mapping = Port->CompletionMapping;
    Port->CompletionMapping = NULL;
    KeReleaseGuardedMutex(&AlpcLock);
    if (Mapping) AlpcFreeChargedCompletionMapping(Mapping);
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
    Port->Queue.Owner = Port;
    Port->QueueAccount.MessageLimit = Listener ? RC95_ALPC_LISTENER_MESSAGES : RC95_ALPC_QUEUE_MESSAGES;
    Port->QueueAccount.NativeByteLimit = Listener ? RC95_ALPC_LISTENER_BYTES : RC95_ALPC_QUEUE_BYTES;
    Port->RequestAccount.RequestLimit = Listener ? RC95_ALPC_LISTENER_REQUEST_LIMIT : RC95_ALPC_REQUEST_LIMIT;
    Port->ReplyAccount.NativeByteLimit = Listener ? RC95_ALPC_LISTENER_REPLY_BYTES : RC95_ALPC_REPLY_BYTES;
    Port->SectionAccount.SectionLimit = Listener ? RC95_ALPC_LISTENER_SECTION_COUNT : RC95_ALPC_SECTION_COUNT;
    Port->SectionAccount.ByteLimit = Listener ? RC95_ALPC_LISTENER_SECTION_CAPACITY : RC95_ALPC_SECTION_CAPACITY;
    KeInitializeEvent(&Port->AggregateEvent, NotificationEvent, FALSE);
    InitializeListHead(&Port->Connections);
    InitializeListHead(&Port->AcceptedChannels);
    InitializeListHead(&Port->Sections);
    InitializeListHead(&Port->Views);
    InitializeListHead(&Port->SecurityContexts);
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
        Channel->Queues[0].Owner = Client;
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
            Channel->Queues[1].Owner = Server;
            Channel->Queues[1].Aggregate = Listener;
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
                ULONG Length = (ULONG)AlpcPacketLength(Packet);
                RC95_ALPC_REPLY_INFORMATION *Endpoint = &Pending->Owner->ReplyAccount;
                RC95_ALPC_REPLY_INFORMATION *Listener = &Channel->Listener->ReplyAccount;
                if (!Rc95AlpcReplyCanCharge(Endpoint, Length) ||
                    !Rc95AlpcReplyCanCharge(Listener, Length))
                    return STATUS_QUOTA_EXCEEDED;
                Endpoint->RetainedReplies++;
                Endpoint->RetainedNativeBytes += Length;
                Listener->RetainedReplies++;
                Listener->RetainedNativeBytes += Length;
                Pending->Reply = Packet;
                Pending->Status = STATUS_SUCCESS;
                AlpcRetireGrant(Pending);
                AlpcRetireSecurity(Pending);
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

    /* Consent and publication are serialized with request insertion. */
    if (Waiter && Waiter->GrantObject && !AlpcGrantConsent(Channel))
        return STATUS_ACCESS_DENIED;

    /* Delivered requests continue to pin sender objects and security.
     * Charge both channel endpoints' requests to the common listener. */
    if (Waiter && (Channel->WaiterCount >= ALPC_QUEUE_LIMIT ||
                   !Rc95AlpcRequestCanCharge(&Port->RequestAccount) ||
                   !Rc95AlpcRequestCanCharge(&Channel->Listener->RequestAccount)))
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
        ObReferenceObject(Port);
        Waiter->Owner = Port;
        Port->RequestAccount.OutstandingRequests++;
        Channel->Listener->RequestAccount.OutstandingRequests++;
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

static NTSTATUS
AlpcSendWaitReceiveInternal(HANDLE PortHandle, ULONG Flags, PPORT_MESSAGE SendMessage,
                          PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
                          PPORT_MESSAGE ReceiveMessage, PSIZE_T BufferLength,
                          PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
                          PLARGE_INTEGER Timeout, HANDLE GrantHandle,
                          ACCESS_MASK GrantAccess, ULONG Policy, ULONG SecurityId)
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
    PVOID GrantObject = NULL;
    ACCESS_MASK Allowed;
    ULONG Kind;
    LUID ModifiedId = {0};
    SECURITY_IMPERSONATION_LEVEL Level = SecurityAnonymous;

    if ((GrantHandle || Policy || SecurityId) && Mode != UserMode) return STATUS_NOT_SUPPORTED;
    if (!!GrantHandle != !!GrantAccess || (Policy & ~RC95_ALPC_SEND_POLICY_MASK) ||
        ((Policy & RC95_ALPC_SEND_SECTION_GRANT) && !GrantHandle) ||
        (SecurityId && (GrantHandle || Policy)) ||
        ((GrantHandle || Policy || SecurityId) && (!SendMessage ||
          (Flags & (ALPC_MSGFLG_REPLY_MESSAGE | ALPC_MSGFLG_RELEASE_MESSAGE)))))
        return STATUS_INVALID_PARAMETER;
    if (GrantAccess & ~(SYNCHRONIZE | 0xffffu)) return STATUS_ACCESS_DENIED;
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
        if ((GrantHandle || Policy || SecurityId) && !(Flags & ALPC_MSGFLG_SYNC_REQUEST) && !Async)
        { Status = STATUS_INVALID_PARAMETER; goto Done; }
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
            if (SecurityId)
            {
                Status = AlpcCaptureSecurityIdentity(&Waiter->SenderToken, &ModifiedId, &Level, NULL);
                if (!NT_SUCCESS(Status)) goto Done;
            }
            else Waiter->SenderToken = AlpcReferenceSenderToken();
            if (!SecurityId && !(Policy & RC95_ALPC_SEND_NO_IMPERSONATION))
            {
                Status = AlpcCaptureClientSecurity(Port, &Waiter->Security);
                if (!NT_SUCCESS(Status)) goto Done;
            }
            if (GrantHandle && !(Policy & RC95_ALPC_SEND_SECTION_GRANT))
            {
                Status = ObReferenceObjectByHandle(GrantHandle, GrantAccess, NULL,
                                                   Mode, &GrantObject, NULL);
                if (!NT_SUCCESS(Status)) goto Done;
                Kind = AlpcGrantKind(GrantObject, &Allowed);
                if (!Kind || (GrantAccess & ~Allowed))
                { Status = STATUS_ACCESS_DENIED; goto Done; }
                Waiter->GrantObject = GrantObject;
                Waiter->Grant.State = RC95_ALPC_GRANT_OFFERED;
                Waiter->Grant.Access = GrantAccess;
                Waiter->Grant.Kind = Kind;
                GrantObject = NULL;
            }
            KeInitializeEvent(&Waiter->Event, NotificationEvent, FALSE);
        }
        KeAcquireGuardedMutex(&AlpcLock);
        if (Policy & RC95_ALPC_SEND_SECTION_GRANT)
        {
            if (AlpcPortDisconnectedLocked(Port))
                Status = STATUS_PORT_DISCONNECTED;
            else if (!Waiter || Port->Listener || !AlpcGrantConsent(Port->Channel))
                Status = STATUS_ACCESS_DENIED;
            else
                Status = AlpcSetSectionGrantLocked(Port, Waiter, (ALPC_HANDLE)GrantHandle, GrantAccess);
        }
        else if (SecurityId) Status = AlpcAttachSecurityLocked(Port, Waiter, SecurityId, ModifiedId, Level);
        else Status = STATUS_SUCCESS;
        if (NT_SUCCESS(Status))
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
    if (GrantObject) ObDereferenceObject(GrantObject);
    AlpcFreePacket(Packet);
    if (Waiter) AlpcFreeWaiter(Waiter);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtAlpcSendWaitReceivePort(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
                          PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive,
                          PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
                          PLARGE_INTEGER Timeout)
{
    return AlpcSendWaitReceiveInternal(Port, Flags, Send, SendAttributes, Receive,
                                      Length, ReceiveAttributes, Timeout, NULL, 0, 0, 0);
}

NTSTATUS NTAPI
NtRc95AlpcSendWithGrant(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
                       PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive,
                       PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
                       PLARGE_INTEGER Timeout, HANDLE GrantHandle,
                       ACCESS_MASK GrantAccess, ULONG Policy)
{
    if (KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    return AlpcSendWaitReceiveInternal(Port, Flags, Send, SendAttributes, Receive,
                                      Length, ReceiveAttributes, Timeout,
                                      GrantHandle, GrantAccess, Policy, 0);
}

NTSTATUS NTAPI
NtRc95AlpcSendWithSecurity(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
                          PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive,
                          PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
                          PLARGE_INTEGER Timeout, ULONG SecurityId)
{
    if (!SecurityId) return STATUS_INVALID_PARAMETER;
    return AlpcSendWaitReceiveInternal(Port, Flags, Send, SendAttributes, Receive,
                                      Length, ReceiveAttributes, Timeout, NULL, 0, 0, SecurityId);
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
        RC95_ALPC_QUEUE_INFORMATION Queue;
        RC95_ALPC_REQUEST_INFORMATION Requests;
        RC95_ALPC_REPLY_INFORMATION Replies;
        RC95_ALPC_SECTION_INFORMATION Sections;
        RC95_ALPC_COMPLETION_INFORMATION Completion;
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
        case Rc95AlpcQueueInformation: Required = sizeof(Information.Queue); break;
        case Rc95AlpcRequestInformation: Required = sizeof(Information.Requests); break;
        case Rc95AlpcReplyInformation: Required = sizeof(Information.Replies); break;
        case Rc95AlpcSectionInformation: Required = sizeof(Information.Sections); break;
        case Rc95AlpcCompletionInformation: Required = sizeof(Information.Completion); break;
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
    else if (InformationClass == Rc95AlpcQueueInformation)
        Information.Queue = Port->QueueAccount;
    else if (InformationClass == Rc95AlpcRequestInformation)
        Information.Requests = Port->RequestAccount;
    else if (InformationClass == Rc95AlpcReplyInformation)
        Information.Replies = Port->ReplyAccount;
    else if (InformationClass == Rc95AlpcSectionInformation)
        Information.Sections = Port->SectionAccount;
    else if (InformationClass == Rc95AlpcCompletionInformation)
    {
        if (!(Port->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG))
        {
            KeReleaseGuardedMutex(&AlpcLock);
            ObDereferenceObject(Port);
            return STATUS_NOT_SUPPORTED;
        }
        Information.Completion.Count = Port->CompletionLog.Count;
        Information.Completion.Dropped = Port->CompletionLog.Dropped;
        Information.Completion.Limit = RC95_ALPC_COMPLETION_LIMIT;
        if (Port->CompletionLog.Count)
            Information.Completion.Head = Port->CompletionLog.Records[Port->CompletionLog.First];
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
        if (Mode != KernelMode)
            ProbeForWrite(PortInformation, Required,
                          (InformationClass == Rc95AlpcResourceInformation ||
                           InformationClass == Rc95AlpcQueueInformation ||
                           InformationClass == Rc95AlpcRequestInformation ||
                           InformationClass == Rc95AlpcReplyInformation ||
                           InformationClass == Rc95AlpcSectionInformation ||
                           InformationClass == Rc95AlpcCompletionInformation) ? sizeof(ULONG) : sizeof(PVOID));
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
    RC95_ALPC_QUEUE_INFORMATION Queue;
    RC95_ALPC_REQUEST_INFORMATION Requests;
    RC95_ALPC_REPLY_INFORMATION Replies;
    RC95_ALPC_SECTION_INFORMATION Sections;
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
        case Rc95AlpcQueueInformation:
            if (!PortInformation || Length != sizeof(Queue))
                return STATUS_INFO_LENGTH_MISMATCH;
            _SEH2_TRY
            {
                if (Mode != KernelMode)
                    ProbeForRead(PortInformation, sizeof(Queue), sizeof(ULONG));
                Queue = *(RC95_ALPC_QUEUE_INFORMATION*)PortInformation;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
            break;
        case Rc95AlpcRequestInformation:
            if (!PortInformation || Length != sizeof(Requests))
                return STATUS_INFO_LENGTH_MISMATCH;
            _SEH2_TRY
            {
                if (Mode != KernelMode)
                    ProbeForRead(PortInformation, sizeof(Requests), sizeof(ULONG));
                Requests = *(RC95_ALPC_REQUEST_INFORMATION*)PortInformation;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
            break;
        case Rc95AlpcReplyInformation:
            if (!PortInformation || Length != sizeof(Replies))
                return STATUS_INFO_LENGTH_MISMATCH;
            _SEH2_TRY
            {
                if (Mode != KernelMode)
                    ProbeForRead(PortInformation, sizeof(Replies), sizeof(ULONG));
                Replies = *(RC95_ALPC_REPLY_INFORMATION*)PortInformation;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
            break;
        case Rc95AlpcSectionInformation:
            if (!PortInformation || Length != sizeof(Sections))
                return STATUS_INFO_LENGTH_MISMATCH;
            _SEH2_TRY
            {
                if (Mode != KernelMode)
                    ProbeForRead(PortInformation, sizeof(Sections), sizeof(ULONG));
                Sections = *(RC95_ALPC_SECTION_INFORMATION*)PortInformation;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                _SEH2_YIELD(return _SEH2_GetExceptionCode());
            }
            _SEH2_END;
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
    else if (InformationClass == Rc95AlpcQueueInformation)
    {
        if (!Rc95AlpcQueueValidLimits(&Queue, Port->Listener) ||
            Queue.NativeByteLimit < sizeof(PORT_MESSAGE))
            Status = STATUS_INVALID_PARAMETER;
        else if (Queue.MessageLimit < Port->QueueAccount.QueuedMessages ||
                 Queue.NativeByteLimit < Port->QueueAccount.QueuedNativeBytes)
            Status = STATUS_DEVICE_BUSY;
        else
        {
            Port->QueueAccount.MessageLimit = Queue.MessageLimit;
            Port->QueueAccount.NativeByteLimit = Queue.NativeByteLimit;
            Status = STATUS_SUCCESS;
        }
    }
    else if (InformationClass == Rc95AlpcRequestInformation)
    {
        if (!Rc95AlpcRequestValidLimit(&Requests, Port->Listener))
            Status = STATUS_INVALID_PARAMETER;
        else if (Requests.RequestLimit < Port->RequestAccount.OutstandingRequests)
            Status = STATUS_DEVICE_BUSY;
        else
        {
            Port->RequestAccount.RequestLimit = Requests.RequestLimit;
            Status = STATUS_SUCCESS;
        }
    }
    else if (InformationClass == Rc95AlpcReplyInformation)
    {
        if (!Rc95AlpcReplyValidLimit(&Replies, Port->Listener) ||
            Replies.NativeByteLimit < sizeof(PORT_MESSAGE))
            Status = STATUS_INVALID_PARAMETER;
        else if (Replies.NativeByteLimit < Port->ReplyAccount.RetainedNativeBytes)
            Status = STATUS_DEVICE_BUSY;
        else
        {
            Port->ReplyAccount.NativeByteLimit = Replies.NativeByteLimit;
            Status = STATUS_SUCCESS;
        }
    }
    else if (InformationClass == Rc95AlpcSectionInformation)
    {
        if (!Rc95AlpcSectionValidLimit(&Sections, Port->Listener))
            Status = STATUS_INVALID_PARAMETER;
        else if (Sections.SectionLimit < Port->SectionAccount.RegisteredSections ||
                 Sections.ByteLimit < Port->SectionAccount.RegisteredBytes)
            Status = STATUS_DEVICE_BUSY;
        else
        {
            Port->SectionAccount.SectionLimit = Sections.SectionLimit;
            Port->SectionAccount.ByteLimit = Sections.ByteLimit;
            Status = STATUS_SUCCESS;
        }
    }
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
    Status = AlpcPortDisconnectedLocked(Port) ? STATUS_PORT_DISCONNECTED : STATUS_INVALID_HANDLE;
    for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
    {
        Candidate = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
        if (Candidate->Handle == SectionHandle)
        {
            if (KeGetPreviousMode() != KernelMode && Candidate->Creator != PsGetCurrentProcess())
            {
                Status = STATUS_ACCESS_DENIED;
                break;
            }
            Resource = Candidate;
            AlpcRetireViewsLocked(Port, SectionHandle);
            RemoveEntryList(Link);
            Port->SectionCount--;
            Port->SectionBytes -= Resource->Size;
            AlpcChargeSectionLocked(Port, Resource->Size, FALSE);
            Status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Resource) AlpcFreeSection(Resource);
    return Status;
}

/* Common registration accounting, for ordinary imports and explicitly
 * claimed grants. Resource owns its references on entry/success. */
static NTSTATUS
AlpcInsertSectionLocked(PRC95_ALPC_PORT Port, PALPC_SECTION_RESOURCE Resource)
{
    SIZE_T Actual = Resource->Size;
    if (AlpcPortDisconnectedLocked(Port)) return STATUS_PORT_DISCONNECTED;
    if (Port->SectionCount >= ALPC_SECTION_LIMIT ||
        Actual > Port->MaxSectionSize ||
        Actual > Port->MaxTotalSectionSize - Port->SectionBytes ||
        !Rc95AlpcSectionCanCharge(&Port->SectionAccount, Actual) ||
        (!Port->Listener && !Rc95AlpcSectionCanCharge(&Port->Channel->Listener->SectionAccount, Actual)))
        return STATUS_QUOTA_EXCEEDED;
    InsertTailList(&Port->Sections, &Resource->Link);
    ++Port->SectionCount;
    Port->SectionBytes += Actual;
    AlpcChargeSectionLocked(Port, Actual, TRUE);
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpcQuerySectionObject(PVOID Section, PSECTION_BASIC_INFORMATION Basic)
{
    HANDLE QueryHandle;
    NTSTATUS Status = ObOpenObjectByPointer(Section, OBJ_KERNEL_HANDLE, NULL, SECTION_QUERY,
                                             MmSectionObjectType, KernelMode, &QueryHandle);
    if (NT_SUCCESS(Status))
    {
        Status = ZwQuerySection(QueryHandle, SectionBasicInformation, Basic, sizeof(*Basic), NULL);
        ObCloseHandle(QueryHandle, KernelMode);
    }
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
    SECTION_BASIC_INFORMATION Basic;
    LARGE_INTEGER MaximumSize;
    SIZE_T Actual;
    ALPC_HANDLE Id;
    ACCESS_MASK Access = SECTION_QUERY | SECTION_MAP_READ;

    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (Flags & ~RC95_ALPC_SECTION_READ_ONLY) return STATUS_NOT_SUPPORTED;
    if (!(Flags & RC95_ALPC_SECTION_READ_ONLY)) Access |= SECTION_MAP_WRITE;
    if ((!SectionHandle && !SectionSize) || SectionSize > ALPC_SECTION_BYTES)
        return STATUS_INVALID_PARAMETER;
    /* Both outputs are native pointer-width: reject overlap before creating
     * any section or changing port accounting. */
    if ((ULONG_PTR)AlpcSectionHandle <= (ULONG_PTR)ActualSectionSize ?
        (ULONG_PTR)ActualSectionSize - (ULONG_PTR)AlpcSectionHandle < sizeof(ALPC_HANDLE) :
        (ULONG_PTR)AlpcSectionHandle - (ULONG_PTR)ActualSectionSize < sizeof(SIZE_T))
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
                    Access,
                    MmSectionObjectType, Mode, &Section, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    else
    {
        MaximumSize.QuadPart = SectionSize;
        Status = MmCreateSection(&Section, Access, NULL, &MaximumSize,
                                 (Flags & RC95_ALPC_SECTION_READ_ONLY) ? PAGE_READONLY : PAGE_READWRITE,
                                 SEC_COMMIT, NULL, NULL);
        if (!NT_SUCCESS(Status)) goto Done;
    }
    /* Only query through an explicitly kernel-owned temporary handle; access
     * to an imported section was already checked against PreviousMode. */
    Status = AlpcQuerySectionObject(Section, &Basic);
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
    Resource->Creator = PsGetCurrentProcess();
    ObReferenceObject(Resource->Creator);
    Resource->Size = Actual;
    Resource->Access = Access;
    Resource->Flags = Flags;
    Section = NULL;

    KeAcquireGuardedMutex(&AlpcLock);
    Status = AlpcInsertSectionLocked(Port, Resource);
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

/* All IDs come from one non-reusing allocator. The MM identity is installed
 * with the VAD, not retrofitted after mapping. Only the creating process
 * may query or delete a view, even when a port handle is duplicated. */
static PALPC_SECTION_RESOURCE
AlpcFindSectionLocked(PRC95_ALPC_PORT Port, ALPC_HANDLE Id)
{
    PLIST_ENTRY Link;
    for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
    {
        PALPC_SECTION_RESOURCE Resource = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
        if (Resource->Handle == Id) return Resource;
    }
    return NULL;
}

static PALPC_VIEW_RESOURCE
AlpcFindViewLocked(PRC95_ALPC_PORT Port, ULONG Id)
{
    PLIST_ENTRY Link;
    for (Link = Port->Views.Flink; Link != &Port->Views; Link = Link->Flink)
    {
        PALPC_VIEW_RESOURCE View = CONTAINING_RECORD(Link, ALPC_VIEW_RESOURCE, Link);
        if (View->Id == Id) return View;
    }
    return NULL;
}

static VOID
AlpcDescribeView(PALPC_VIEW_RESOURCE View, RC95_ALPC_VIEW_INFORMATION *Info)
{
    Info->Id = View->Id;
    Info->SectionId = HandleToUlong(View->SectionId);
    Info->Base = PtrToUlong(View->Base);
    Info->Size = (ULONG)View->Size;
    Info->Protection = View->Protection;
    Info->Reserved = 0;
}

NTSTATUS NTAPI
NtRc95AlpcMapSectionView(HANDLE PortHandle, ALPC_HANDLE SectionId,
                        ULONG Protection, ULONG Size, PVOID Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_SECTION_RESOURCE Resource;
    PALPC_VIEW_RESOURCE View;
    PVOID Section = NULL;
    ACCESS_MASK Access = SECTION_MAP_READ;
    RC95_ALPC_VIEW_INFORMATION Info;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (!SectionId || (Protection != PAGE_READONLY && Protection != PAGE_READWRITE))
        return STATUS_INVALID_PARAMETER;
    if (Protection == PAGE_READWRITE) Access |= SECTION_MAP_WRITE;
    _SEH2_TRY { ProbeForWrite(Output, sizeof(Info), sizeof(ULONG)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    View = ExAllocatePoolWithTag(NonPagedPool, sizeof(*View), ALPC_TAG);
    if (!View) { ObDereferenceObject(Port); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlZeroMemory(View, sizeof(*View));
    View->Id = AlpcNextId();
    View->SectionId = SectionId;
    View->Protection = Protection;
    View->Creator = PsGetCurrentProcess();
    ExInitializeWorkItem(&View->WorkItem, AlpcViewWorker, View);
    KeAcquireGuardedMutex(&AlpcLock);
    Resource = AlpcFindSectionLocked(Port, SectionId);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!Resource) Status = STATUS_INVALID_HANDLE;
    else if (Resource->Creator != View->Creator || (Access & ~Resource->Access))
        Status = STATUS_ACCESS_DENIED;
    else if (Size > Resource->Size) Status = STATUS_INVALID_VIEW_SIZE;
    else
    {
        View->Size = Size ? Size : Resource->Size;
        View->ChargedSize = ROUND_TO_PAGES(View->Size);
        if (!View->Id || Port->ViewCount >= RC95_ALPC_VIEW_PORT_LIMIT ||
            AlpcManagedViews >= RC95_ALPC_VIEW_GLOBAL_LIMIT ||
            View->ChargedSize > RC95_ALPC_VIEW_GLOBAL_BYTES - AlpcManagedViewBytes)
            Status = STATUS_QUOTA_EXCEEDED;
        else
        {
            Section = Resource->Section;
            ObReferenceObject(Section);
            ObReferenceObject(View->Creator);
            ++Port->ViewCount;
            ++AlpcManagedViews;
            AlpcManagedViewBytes += View->ChargedSize;
            Status = STATUS_SUCCESS;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (!Section)
    {
        ExFreePoolWithTag(View, ALPC_TAG);
        ObDereferenceObject(Port);
        return Status;
    }

    Status = MmMapRc95AlpcView(Section, View->Creator, &View->Base,
                              &View->Size, Protection, View->Id);
    ObDereferenceObject(Section);
    if (NT_SUCCESS(Status))
    {
        if (View->Base != UlongToPtr(PtrToUlong(View->Base)) || View->Size != View->ChargedSize ||
            !Rc95Wow64GuestRange(PtrToUlong(View->Base), View->Size))
            Status = STATUS_CONFLICTING_ADDRESSES;
        else
        {
            AlpcDescribeView(View, &Info);
            _SEH2_TRY { *(RC95_ALPC_VIEW_INFORMATION*)Output = Info; }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
            _SEH2_END;
        }
    }

    /* Output may have faulted or the owner may have deleted the registration
     * while the mapping was in progress. The pending charge holds the port
     * budget, never the registration pointer. No half-published view survives. */
    KeAcquireGuardedMutex(&AlpcLock);
    if (NT_SUCCESS(Status))
    {
        if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
        else if (!AlpcFindSectionLocked(Port, SectionId)) Status = STATUS_INVALID_HANDLE;
        else InsertTailList(&Port->Views, &View->Link);
    }
    if (!NT_SUCCESS(Status)) --Port->ViewCount;
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) AlpcFreeView(View);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcQuerySectionView(HANDLE PortHandle, ULONG Id, PVOID Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_VIEW_RESOURCE View;
    RC95_ALPC_VIEW_INFORMATION Info;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY { ProbeForWrite(Output, sizeof(Info), sizeof(ULONG)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    View = AlpcFindViewLocked(Port, Id);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!View) Status = STATUS_INVALID_HANDLE;
    else if (View->Creator != PsGetCurrentProcess()) Status = STATUS_ACCESS_DENIED;
    else { AlpcDescribeView(View, &Info); Status = STATUS_SUCCESS; }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    if (!NT_SUCCESS(Status)) return Status;
    if (!MmIsRc95AlpcViewMapped(PsGetCurrentProcess(), UlongToPtr(Info.Base), Id))
        return STATUS_NOT_MAPPED_VIEW;
    _SEH2_TRY { *(RC95_ALPC_VIEW_INFORMATION*)Output = Info; }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcDeleteSectionView(HANDLE PortHandle, ULONG Id)
{
    PRC95_ALPC_PORT Port;
    PALPC_VIEW_RESOURCE View;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    View = AlpcFindViewLocked(Port, Id);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!View) Status = STATUS_INVALID_HANDLE;
    else if (View->Creator != PsGetCurrentProcess()) Status = STATUS_ACCESS_DENIED;
    else { RemoveEntryList(&View->Link); --Port->ViewCount; Status = STATUS_SUCCESS; }
    KeReleaseGuardedMutex(&AlpcLock);
    if (NT_SUCCESS(Status)) Status = AlpcFreeView(View);
    ObDereferenceObject(Port);
    return Status;
}

/*
 * Open a normal section handle to a local registration, not a raw mapped
 * address. Memory manager ownership of any subsequent view is independent
 * of the registration; no stale-base unmapping during port cleanup.
 */
NTSTATUS NTAPI
NtRc95AlpcOpenPortSection(HANDLE PortHandle, ALPC_HANDLE SectionId,
                          ACCESS_MASK Access, PHANDLE Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_SECTION_RESOURCE Resource;
    PLIST_ENTRY Link;
    PVOID Section = NULL;
    HANDLE Handle = NULL;
    NTSTATUS Status;
    KPROCESSOR_MODE Mode = KeGetPreviousMode();
    if (!AlpcPortType || Mode != UserMode) return STATUS_NOT_SUPPORTED;
    if (!Access || (Access & ~(SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE)))
        return STATUS_ACCESS_DENIED;
    Status = AlpcProbeHandle(Output, Mode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else
    {
        Status = STATUS_INVALID_HANDLE;
        for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
        {
            Resource = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
            if (Resource->Handle != SectionId) continue;
            if (Resource->Creator != PsGetCurrentProcess() || (Access & ~Resource->Access))
                Status = STATUS_ACCESS_DENIED;
            else
            {
                Section = Resource->Section;
                ObReferenceObject(Section);
                Status = STATUS_SUCCESS;
            }
            break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Section)
    {
        Status = ObOpenObjectByPointer(Section, 0, NULL, Access, MmSectionObjectType, Mode, &Handle);
        ObDereferenceObject(Section);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcReturnHandle(Output, Handle);
            if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, Mode);
        }
    }
    ObDereferenceObject(Port);
    return Status;
}

/* Query only the caller-owned registration, not the address of any view.
 * Capture under the transport lock and publish outside it. */
NTSTATUS NTAPI
NtRc95AlpcQueryPortSection(HANDLE PortHandle, ALPC_HANDLE SectionId,
                          PVOID OutputBuffer)
{
    RC95_ALPC_PORT_SECTION_INFO *Output = OutputBuffer;
    PRC95_ALPC_PORT Port;
    PALPC_SECTION_RESOURCE Resource;
    PLIST_ENTRY Link;
    RC95_ALPC_PORT_SECTION_INFO Info;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY { ProbeForWrite(Output, sizeof(Info), sizeof(ULONG)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Info, sizeof(Info));
    KeAcquireGuardedMutex(&AlpcLock);
    Status = AlpcPortDisconnectedLocked(Port) ? STATUS_PORT_DISCONNECTED : STATUS_INVALID_HANDLE;
    if (Status == STATUS_INVALID_HANDLE)
    {
        for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
        {
            Resource = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
            if (Resource->Handle != SectionId) continue;
            if (Resource->Creator != PsGetCurrentProcess()) Status = STATUS_ACCESS_DENIED;
            else
            {
                Info.Size = (ULONG)Resource->Size;
                Info.Access = Resource->Access;
                Info.Flags = Resource->Flags;
                Status = STATUS_SUCCESS;
            }
            break;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    if (!NT_SUCCESS(Status)) return Status;
    _SEH2_TRY { *Output = Info; }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    return Status;
}

static NTSTATUS
AlpcRemoveReserve(PRC95_ALPC_PORT Port, ALPC_HANDLE Id)
{
    PLIST_ENTRY Link;
    PALPC_RESERVE Reserve;
    NTSTATUS Status = STATUS_INVALID_HANDLE;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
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

/* The grant is a deliberately private handshake bound to a live request:
 * sender offers after submission, receiver redeems after delivery. It is
 * never a transfer of a numeric handle value, and never grants more rights
 * than the existing sender handle and the receiving access check permit. */
static BOOLEAN
AlpcGrantConsent(PALPC_CHANNEL Channel)
{
    return Channel && !Channel->Disconnected && Channel->Endpoints[0] && Channel->Endpoints[1] &&
           (Channel->Listener->Flags & RC95_ALPC_PORTFLG_HANDLE_GRANTS) &&
           (Channel->Endpoints[0]->Flags & RC95_ALPC_PORTFLG_HANDLE_GRANTS) &&
           (Channel->Endpoints[1]->Flags & RC95_ALPC_PORTFLG_HANDLE_GRANTS);
}

static ULONG
AlpcGrantKind(PVOID Object, PACCESS_MASK Allowed)
{
    POBJECT_TYPE Type = ObGetObjectType(Object);
    if (Type == ExEventObjectType)
    {
        *Allowed = EVENT_QUERY_STATE | EVENT_MODIFY_STATE | SYNCHRONIZE;
        return RC95_ALPC_GRANT_EVENT;
    }
    if (Type == ExSemaphoreObjectType)
    {
        *Allowed = SEMAPHORE_QUERY_STATE | SEMAPHORE_MODIFY_STATE | SYNCHRONIZE;
        return RC95_ALPC_GRANT_SEMAPHORE;
    }
    if (Type == MmSectionObjectType)
    {
        *Allowed = SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE;
        return RC95_ALPC_GRANT_SECTION;
    }
    if (Type == IoCompletionType)
    {
        *Allowed = IO_COMPLETION_QUERY_STATE | IO_COMPLETION_MODIFY_STATE | SYNCHRONIZE;
        return RC95_ALPC_GRANT_COMPLETION;
    }
    *Allowed = 0;
    return 0;
}

static NTSTATUS
AlpcCaptureGrantContext(PALPC_CONTEXT_ATTR Input, PALPC_CONTEXT_ATTR Context)
{
    _SEH2_TRY
    {
        ProbeForRead(Input, sizeof(*Context), sizeof(PVOID));
        *Context = *Input;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (!Context->MessageId || Context->Sequence != Context->MessageId ||
        Context->MessageContext != UlongToPtr(Context->MessageId) || Context->CallbackId)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

/* Sender is identified by its referenced submission process and port,
 * not just by possession of a copied or guessed numeric message ID. */
static PALPC_WAITER
AlpcOwnedRequestLocked(PRC95_ALPC_PORT Port, ULONG Id)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Waiter;
    if (Port->Listener || !Port->Channel || Port->Channel->Disconnected) return NULL;
    for (Link = Port->Channel->Waiters.Flink; Link != &Port->Channel->Waiters; Link = Link->Flink)
    {
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Waiter->Id == Id && Waiter->Status == STATUS_PENDING &&
            Waiter->Owner == Port && Waiter->SenderProcess == PsGetCurrentProcess())
            return Waiter;
    }
    return NULL;
}

NTSTATUS NTAPI
NtRc95AlpcOfferHandle(HANDLE PortHandle, PALPC_CONTEXT_ATTR MessageContext,
                      HANDLE Handle, ACCESS_MASK Access)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    PVOID Object = NULL;
    ACCESS_MASK Allowed;
    ULONG Kind;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (!Access || (Access & ~(SYNCHRONIZE | 0xffffu))) return STATUS_ACCESS_DENIED;
    Status = AlpcCaptureGrantContext(MessageContext, &Context);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(Handle, Access, NULL, UserMode, &Object, NULL);
    if (!NT_SUCCESS(Status)) goto Done;
    Kind = AlpcGrantKind(Object, &Allowed);
    if (!Kind || (Access & ~Allowed)) { Status = STATUS_ACCESS_DENIED; goto Done; }
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || !AlpcGrantConsent(Port->Channel)) Status = STATUS_ACCESS_DENIED;
    else if (!(Waiter = AlpcOwnedRequestLocked(Port, Context.MessageId))) Status = STATUS_NOT_FOUND;
    else if (Waiter->Grant.State != RC95_ALPC_GRANT_NONE) Status = STATUS_ALREADY_REGISTERED;
    else
    {
        Waiter->GrantObject = Object;
        Waiter->Grant.State = RC95_ALPC_GRANT_OFFERED;
        Waiter->Grant.Access = Access;
        Waiter->Grant.Kind = Kind;
        Object = NULL;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
Done:
    if (Object) ObDereferenceObject(Object);
    ObDereferenceObject(Port);
    return Status;
}

/* Registration and the grant share the lock; no section ID can be
 * retired/reused between lookup and the reference becoming request-owned. */
static NTSTATUS
AlpcSetSectionGrantLocked(PRC95_ALPC_PORT Port, PALPC_WAITER Waiter,
                          ALPC_HANDLE SectionId, ACCESS_MASK Access)
{
    PALPC_SECTION_RESOURCE Resource;
    PLIST_ENTRY Link;
    if (!Access || (Access & ~(SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE)))
        return STATUS_ACCESS_DENIED;
    for (Link = Port->Sections.Flink; Link != &Port->Sections; Link = Link->Flink)
    {
        Resource = CONTAINING_RECORD(Link, ALPC_SECTION_RESOURCE, Link);
        if (Resource->Handle != SectionId) continue;
        if (Resource->Creator != PsGetCurrentProcess() || (Access & ~Resource->Access))
            return STATUS_ACCESS_DENIED;
        ObReferenceObject(Resource->Section);
        Waiter->GrantObject = Resource->Section;
        Waiter->Grant.State = RC95_ALPC_GRANT_OFFERED;
        Waiter->Grant.Access = Access;
        Waiter->Grant.Kind = RC95_ALPC_GRANT_SECTION;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_HANDLE;
}

/* Export a registered non-executable section through the same one-shot
 * request grant. The receiver redeems an ordinary access-checked section
 * handle and maps it with its own memory-manager view lifetime. */
NTSTATUS NTAPI
NtRc95AlpcOfferSection(HANDLE PortHandle, PALPC_CONTEXT_ATTR MessageContext,
                       ALPC_HANDLE SectionId, ACCESS_MASK Access)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (!Access || (Access & ~(SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE)))
        return STATUS_ACCESS_DENIED;
    Status = AlpcCaptureGrantContext(MessageContext, &Context);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || !AlpcGrantConsent(Port->Channel)) Status = STATUS_ACCESS_DENIED;
    else if (!(Waiter = AlpcOwnedRequestLocked(Port, Context.MessageId))) Status = STATUS_NOT_FOUND;
    else if (Waiter->Grant.State != RC95_ALPC_GRANT_NONE) Status = STATUS_ALREADY_REGISTERED;
    else Status = AlpcSetSectionGrantLocked(Port, Waiter, SectionId, Access);
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

/* Retire only the request's static impersonation snapshot. A token that
 * was already referenced by an impersonation call, or installed on a
 * receiver thread, cannot be retroactively revoked by this operation. */
NTSTATUS NTAPI
NtRc95AlpcRevokeSecurity(HANDLE PortHandle, PALPC_CONTEXT_ATTR MessageContext)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = AlpcCaptureGrantContext(MessageContext, &Context);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || Port->Side != 0 || !(Port->Flags & ALPC_PORFLG_ALLOW_IMPERSONATION))
        Status = STATUS_ACCESS_DENIED;
    else if (!(Waiter = AlpcOwnedRequestLocked(Port, Context.MessageId)) || !Waiter->Security.ClientToken)
        Status = STATUS_NOT_FOUND;
    else
    {
        AlpcRetireSecurity(Waiter);
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcCreateSecurityContext(HANDLE PortHandle, PULONG Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_SECURITY_RESOURCE Resource;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY { ProbeForWrite(Output, sizeof(ULONG), sizeof(ULONG)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Resource = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Resource), ALPC_TAG);
    if (!Resource) { ObDereferenceObject(Port); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlZeroMemory(Resource, sizeof(*Resource));
    Resource->Id = AlpcNextId();
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!AlpcSecurityConsentLocked(Port)) Status = STATUS_ACCESS_DENIED;
    else if (!Resource->Id || Port->SecurityCount >= RC95_ALPC_SECURITY_PORT_LIMIT ||
             AlpcSecurityContexts >= RC95_ALPC_SECURITY_GLOBAL_LIMIT)
        Status = STATUS_QUOTA_EXCEEDED;
    else
    {
        ++Port->SecurityCount;
        ++AlpcSecurityContexts;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) goto Done;
    Resource->Creator = PsGetCurrentProcess();
    Resource->Thread = PsGetCurrentThread();
    ObReferenceObject(Resource->Creator);
    ObReferenceObject(Resource->Thread);
    Status = AlpcCaptureSecurityIdentity(&Resource->SourceToken, &Resource->ModifiedId,
                                         &Resource->Level, &Resource->Security);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY { *Output = Resource->Id; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
    }
    KeAcquireGuardedMutex(&AlpcLock);
    if (NT_SUCCESS(Status))
    {
        if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
        else if (!AlpcSecurityConsentLocked(Port)) Status = STATUS_ACCESS_DENIED;
        else
        {
            InsertTailList(&Port->SecurityContexts, &Resource->Link);
            Resource = NULL;
        }
    }
    if (Resource)
    {
        --Port->SecurityCount;
        --AlpcSecurityContexts;
    }
    KeReleaseGuardedMutex(&AlpcLock);
Done:
    if (Resource) AlpcFreeSecurityResource(Resource);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcQuerySecurityContext(HANDLE PortHandle, ULONG Id, PVOID Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_SECURITY_RESOURCE Resource;
    RC95_ALPC_SECURITY_CONTEXT_INFO Info;
    PLIST_ENTRY Link;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    _SEH2_TRY { ProbeForWrite(Output, sizeof(Info), sizeof(ULONG)); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Info, sizeof(Info));
    KeAcquireGuardedMutex(&AlpcLock);
    Resource = AlpcFindSecurityLocked(Port, Id);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!Resource) Status = STATUS_INVALID_HANDLE;
    else if (Resource->Creator != PsGetCurrentProcess()) Status = STATUS_ACCESS_DENIED;
    else
    {
        Info.Id = Id;
        Info.State = Resource->Security.ClientToken ? RC95_ALPC_SECURITY_ACTIVE : RC95_ALPC_SECURITY_REVOKED;
        for (Link = Port->Channel->Waiters.Flink; Link != &Port->Channel->Waiters; Link = Link->Flink)
        {
            PALPC_WAITER Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
            if (Waiter->Owner == Port && Waiter->SecurityContextId == Id && Waiter->Security.ClientToken)
                ++Info.OutstandingRequests;
        }
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY { *(RC95_ALPC_SECURITY_CONTEXT_INFO*)Output = Info; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
    }
    return Status;
}

/* Process-wide revocation/deletion permits cleanup after the creating
 * thread exits. Only the original thread may attach the context to a send. */
static NTSTATUS
AlpcChangeSecurityContext(HANDLE PortHandle, ULONG Id, BOOLEAN Delete)
{
    PRC95_ALPC_PORT Port;
    PALPC_SECURITY_RESOURCE Resource;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    Resource = AlpcFindSecurityLocked(Port, Id);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!Resource) Status = STATUS_INVALID_HANDLE;
    else if (Resource->Creator != PsGetCurrentProcess()) Status = STATUS_ACCESS_DENIED;
    else if (!Delete && !Resource->Security.ClientToken) Status = STATUS_NOT_FOUND;
    else
    {
        if (Delete) AlpcDeleteSecurityLocked(Port, Resource);
        else AlpcRevokeSecurityContextLocked(Port, Resource);
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcRevokeSecurityContext(HANDLE Port, ULONG Id)
{
    return AlpcChangeSecurityContext(Port, Id, FALSE);
}

NTSTATUS NTAPI
NtRc95AlpcDeleteSecurityContext(HANDLE Port, ULONG Id)
{
    return AlpcChangeSecurityContext(Port, Id, TRUE);
}

/* Snapshot via the port query, then acknowledge exactly that head. No
 * user output occurs here; a failed/faulting query cannot consume a hint. */
NTSTATUS NTAPI
NtRc95AlpcAckCompletions(HANDLE PortHandle, ULONG Sequence, ULONG Count)
{
    PRC95_ALPC_PORT Port;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    if (!Sequence || !Count || Count > RC95_ALPC_COMPLETION_LIMIT) return STATUS_INVALID_PARAMETER;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       KeGetPreviousMode(), (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!(Port->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG)) Status = STATUS_NOT_SUPPORTED;
    else if (Rc95AlpcCompletionAckRange(&Port->CompletionLog, Sequence, Count))
    {
        AlpcPublishCompletionListLocked(Port, FALSE);
        Status = STATUS_SUCCESS;
    }
    else Status = STATUS_NOT_FOUND;
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcAckCompletion(HANDLE PortHandle, ULONG Sequence)
{
    return NtRc95AlpcAckCompletions(PortHandle, Sequence, 1);
}

/* Copy a consistent bounded snapshot while holding the transport mutex.
 * Neither probing callers nor memory-manager operations belong under it. */
static NTSTATUS
AlpcCaptureCompletionSnapshot(HANDLE PortHandle, RC95_ALPC_COMPLETION_SNAPSHOT *Snapshot,
                              ULONG Capacity)
{
    PRC95_ALPC_PORT Port;
    NTSTATUS Status;
    if (!AlpcPortType) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       KeGetPreviousMode(), (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(Snapshot, sizeof(*Snapshot));
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!(Port->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG)) Status = STATUS_NOT_SUPPORTED;
    else
    {
        Snapshot->Version = RC95_ALPC_COMPLETION_SNAPSHOT_VERSION;
        Snapshot->Limit = RC95_ALPC_COMPLETION_LIMIT;
        Snapshot->Dropped = Port->CompletionLog.Dropped;
        Snapshot->Count = Rc95AlpcCompletionCopy(&Port->CompletionLog, Snapshot->Records, Capacity);
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcQueryCompletions(HANDLE PortHandle, PVOID Records, ULONG Capacity, PULONG Returned)
{
    RC95_ALPC_COMPLETION_SNAPSHOT Snapshot;
    SIZE_T Bytes;
    ULONG_PTR A = (ULONG_PTR)Records, B = (ULONG_PTR)Returned;
    NTSTATUS Status;
    if (!Capacity || Capacity > RC95_ALPC_COMPLETION_LIMIT || !Records || !Returned)
        return STATUS_INVALID_PARAMETER;
    Bytes = Capacity * sizeof(RC95_ALPC_COMPLETION_RECORD);
    if (A > MAXULONG_PTR - Bytes || B > MAXULONG_PTR - sizeof(ULONG) ||
        (A < B + sizeof(ULONG) && B < A + Bytes))
        return STATUS_INVALID_PARAMETER;
    _SEH2_TRY
    {
        if (KeGetPreviousMode() != KernelMode)
        {
            ProbeForWrite(Records, Bytes, sizeof(ULONG));
            ProbeForWrite(Returned, sizeof(ULONG), sizeof(ULONG));
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = AlpcCaptureCompletionSnapshot(PortHandle, &Snapshot, Capacity);
    if (!NT_SUCCESS(Status)) return Status;
    _SEH2_TRY
    {
        RtlCopyMemory(Records, Snapshot.Records, Snapshot.Count * sizeof(Snapshot.Records[0]));
        *Returned = Snapshot.Count;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    return Status;
}

/* A read-only point-in-time section, not a writable shared queue. It
 * contains no kernel pointers, is independent of the port's lifetime, and
 * does not consume records. A normal MM handle/view owns its lifetime. */
NTSTATUS NTAPI
NtRc95AlpcCreateCompletionSnapshot(HANDLE PortHandle, PHANDLE Output)
{
    RC95_ALPC_COMPLETION_SNAPSHOT Snapshot;
    PALPC_COMPLETION_MAPPING Mapping;
    HANDLE Handle;
    NTSTATUS Status;
    C_ASSERT(sizeof(Snapshot) <= PAGE_SIZE);
    if (KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = AlpcProbeHandle(Output, UserMode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = AlpcCaptureCompletionSnapshot(PortHandle, &Snapshot, RC95_ALPC_COMPLETION_LIMIT);
    if (!NT_SUCCESS(Status)) return Status;
    Mapping = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Mapping), ALPC_TAG);
    if (!Mapping) return STATUS_INSUFFICIENT_RESOURCES;
    Status = AlpcCreateCompletionMapping(Mapping);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Mapping->Writer, &Snapshot, sizeof(Snapshot));
        Status = ObOpenObjectByPointer(Mapping->Section, 0, NULL, SECTION_QUERY | SECTION_MAP_READ,
                                       MmSectionObjectType, UserMode, &Handle);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcReturnHandle(Output, Handle);
            if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, UserMode);
        }
    }
    AlpcFreeCompletionMapping(Mapping);
    return Status;
}

/* Open one live mirror per opted-in port. Allocation and locking pages
 * happen outside AlpcLock; the reserved count bounds even in-flight
 * creation. Existing view handles hold only the section, not the port. */
NTSTATUS NTAPI
NtRc95AlpcOpenCompletionList(HANDLE PortHandle, PHANDLE Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_COMPLETION_MAPPING Mapping = NULL;
    PVOID Section = NULL;
    HANDLE Handle;
    BOOLEAN Create = FALSE;
    NTSTATUS Status;
    C_ASSERT(sizeof(RC95_ALPC_COMPLETION_LIST) <= PAGE_SIZE);
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = AlpcProbeHandle(Output, UserMode);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!(Port->Flags & RC95_ALPC_PORTFLG_COMPLETION_LOG)) Status = STATUS_NOT_SUPPORTED;
    else if (Port->CompletionMapping)
    {
        Section = Port->CompletionMapping->Section;
        ObReferenceObject(Section);
        Status = STATUS_SUCCESS;
    }
    else if (Port->CompletionMappingCreating) Status = STATUS_DEVICE_BUSY;
    else if (AlpcCompletionMappings >= RC95_ALPC_COMPLETION_LIST_MAX_PORTS) Status = STATUS_QUOTA_EXCEEDED;
    else
    {
        ++AlpcCompletionMappings;
        Port->CompletionMappingCreating = Create = TRUE;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Create)
    {
        Mapping = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Mapping), ALPC_TAG);
        Status = Mapping ? AlpcCreateCompletionMapping(Mapping) : STATUS_INSUFFICIENT_RESOURCES;
        KeAcquireGuardedMutex(&AlpcLock);
        Port->CompletionMappingCreating = FALSE;
        if (NT_SUCCESS(Status) && AlpcPortDisconnectedLocked(Port))
            Status = STATUS_PORT_DISCONNECTED;
        if (NT_SUCCESS(Status))
        {
            Port->CompletionMapping = Mapping;
            Section = Mapping->Section;
            ObReferenceObject(Section);
            Mapping = NULL;
            AlpcPublishCompletionListLocked(Port, FALSE);
        }
        KeReleaseGuardedMutex(&AlpcLock);
        if (!NT_SUCCESS(Status)) AlpcFreeChargedCompletionMapping(Mapping);
    }
    if (Section)
    {
        Status = ObOpenObjectByPointer(Section, 0, NULL, SECTION_QUERY | SECTION_MAP_READ,
                                       MmSectionObjectType, UserMode, &Handle);
        ObDereferenceObject(Section);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcReturnHandle(Output, Handle);
            if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, UserMode);
        }
    }
    ObDereferenceObject(Port);
    return Status;
}

/* Detach and freeze the old mirror without consuming the journal. New
 * opens may allocate another mirror; the old view never becomes live again. */
NTSTATUS NTAPI
NtRc95AlpcCloseCompletionList(HANDLE PortHandle)
{
    PRC95_ALPC_PORT Port;
    PALPC_COMPLETION_MAPPING Mapping = NULL;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (Port->CompletionMappingCreating) Status = STATUS_DEVICE_BUSY;
    else if (!Port->CompletionMapping) Status = STATUS_NOT_FOUND;
    else
    {
        AlpcPublishCompletionListLocked(Port, TRUE);
        Mapping = Port->CompletionMapping;
        Port->CompletionMapping = NULL;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Mapping) AlpcFreeChargedCompletionMapping(Mapping);
    ObDereferenceObject(Port);
    return Status;
}

/* Atomically retire selected unclaimed capabilities belonging to the
 * submission process. No retroactive recall of a claimed handle/token. */
NTSTATUS NTAPI
NtRc95AlpcRevokeRequestCapabilities(HANDLE PortHandle, PALPC_CONTEXT_ATTR MessageContext,
                                    ULONG Flags)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (!Flags || (Flags & ~RC95_ALPC_REVOKE_MASK)) return STATUS_INVALID_PARAMETER;
    Status = AlpcCaptureGrantContext(MessageContext, &Context);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!(Waiter = AlpcOwnedRequestLocked(Port, Context.MessageId))) Status = STATUS_NOT_FOUND;
    else
    {
        Status = STATUS_NOT_FOUND;
        if ((Flags & RC95_ALPC_REVOKE_GRANT) && Waiter->GrantObject)
        {
            AlpcRetireGrant(Waiter);
            Status = STATUS_SUCCESS;
        }
        if ((Flags & RC95_ALPC_REVOKE_IMPERSONATION) && Waiter->Security.ClientToken)
        {
            AlpcRetireSecurity(Waiter);
            Status = STATUS_SUCCESS;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

NTSTATUS NTAPI
NtRc95AlpcRevokeHandle(HANDLE PortHandle, PALPC_CONTEXT_ATTR MessageContext)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    ALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    Status = AlpcCaptureGrantContext(MessageContext, &Context);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || !AlpcGrantConsent(Port->Channel)) Status = STATUS_ACCESS_DENIED;
    else if (!(Waiter = AlpcOwnedRequestLocked(Port, Context.MessageId)) || !Waiter->GrantObject)
        Status = STATUS_NOT_FOUND;
    else
    {
        AlpcRetireGrant(Waiter);
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    return Status;
}

static PALPC_WAITER
AlpcFindRetainedWaiter(PALPC_CHANNEL Channel, PPORT_MESSAGE Message)
{
    PLIST_ENTRY Link;
    PALPC_WAITER Waiter;
    for (Link = Channel->Waiters.Flink; Link != &Channel->Waiters; Link = Link->Flink)
    {
        Waiter = CONTAINING_RECORD(Link, ALPC_WAITER, Link);
        if (Waiter->Id == Message->MessageId && AlpcSameClient(&Waiter->ClientId, &Message->ClientId))
            return Waiter;
    }
    return NULL;
}

static PALPC_WAITER
AlpcGrantReceiverInChannel(PALPC_CHANNEL Channel, ULONG Side, PPORT_MESSAGE Message)
{
    PALPC_WAITER Waiter;
    if (!AlpcGrantConsent(Channel)) return NULL;
    Waiter = AlpcFindRetainedWaiter(Channel, Message);
    if (!Waiter || Waiter->Side == Side || !Waiter->Delivered || Waiter->Status != STATUS_PENDING)
        return NULL;
    return Waiter;
}

NTSTATUS NTAPI
NtRc95AlpcRedeemHandle(HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                       ACCESS_MASK Access, PHANDLE Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter = NULL;
    PORT_MESSAGE Message;
    PLIST_ENTRY Link;
    PVOID Object = NULL;
    HANDLE Handle = NULL;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (!Access) return STATUS_INVALID_PARAMETER;
    Status = AlpcProbeHandle(Output, UserMode);
    if (!NT_SUCCESS(Status)) return Status;
    _SEH2_TRY
    {
        ProbeForRead(PortMessage, sizeof(Message), sizeof(ULONG));
        Message = *PortMessage;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (!(Port->Flags & RC95_ALPC_PORTFLG_HANDLE_GRANTS)) Status = STATUS_ACCESS_DENIED;
    else
    {
        if (Port->Listener)
        {
            for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
                if ((Waiter = AlpcGrantReceiverInChannel(CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink), 1, &Message)))
                    break;
        }
        else Waiter = AlpcGrantReceiverInChannel(Port->Channel, Port->Side, &Message);
        if (!Waiter || !Waiter->GrantObject) Status = STATUS_NOT_FOUND;
        else if (!Rc95AlpcGrantCanClaim(&Waiter->Grant, Access)) Status = STATUS_ACCESS_DENIED;
        else
        {
            /* Claim under the mutex, then open with the receiver's normal
             * access state outside it. No retry after a claim (including
             * access-check or publication failure); no double delivery. */
            Object = Waiter->GrantObject;
            Waiter->GrantObject = NULL;
            Waiter->Grant.State = RC95_ALPC_GRANT_CLAIMED;
            Status = STATUS_SUCCESS;
        }
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (Object)
    {
        Status = ObOpenObjectByPointer(Object, 0, NULL, Access, ObGetObjectType(Object), UserMode, &Handle);
        ObDereferenceObject(Object);
        if (NT_SUCCESS(Status))
        {
            Status = AlpcReturnHandle(Output, Handle);
            if (!NT_SUCCESS(Status)) ObCloseHandle(Handle, UserMode);
        }
    }
    ObDereferenceObject(Port);
    return Status;
}

/* Claim a section grant directly into a receiver-owned registration on
 * the actual communication endpoint. This avoids exposing a temporary
 * user handle or accepting a raw sender address. Normal receiver object
 * access checks and local registration quotas still apply. A claim is
 * one-shot even when subsequent authorization/publication fails. */
NTSTATUS NTAPI
NtRc95AlpcAcceptSectionGrant(HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                             ULONG Flags, PVOID Output)
{
    PRC95_ALPC_PORT Port;
    PALPC_WAITER Waiter;
    PALPC_SECTION_RESOURCE Resource;
    PORT_MESSAGE Message;
    RC95_ALPC_ACCEPTED_SECTION_INFO Info;
    SECTION_BASIC_INFORMATION Basic;
    ACCESS_MASK Access = SECTION_QUERY | SECTION_MAP_READ;
    HANDLE Checked = NULL;
    NTSTATUS Status;
    if (!AlpcPortType || KeGetPreviousMode() != UserMode) return STATUS_NOT_SUPPORTED;
    if (Flags & ~RC95_ALPC_SECTION_READ_ONLY) return STATUS_INVALID_PARAMETER;
    if (!(Flags & RC95_ALPC_SECTION_READ_ONLY)) Access |= SECTION_MAP_WRITE;
    _SEH2_TRY
    {
        ProbeForRead(PortMessage, sizeof(Message), sizeof(ULONG));
        Message = *PortMessage;
        ProbeForWrite(Output, sizeof(Info), sizeof(ULONG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return _SEH2_GetExceptionCode()); }
    _SEH2_END;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType, UserMode,
                                       (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    Resource = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Resource), ALPC_TAG);
    if (!Resource) { ObDereferenceObject(Port); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlZeroMemory(Resource, sizeof(*Resource));
    Resource->Handle = UlongToHandle(AlpcNextId());
    Resource->Creator = PsGetCurrentProcess();
    ObReferenceObject(Resource->Creator);
    Resource->Flags = Flags;
    Resource->Access = Access;

    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else if (Port->Listener || !AlpcGrantConsent(Port->Channel)) Status = STATUS_ACCESS_DENIED;
    else if (!Resource->Handle || Port->SectionCount >= ALPC_SECTION_LIMIT) Status = STATUS_QUOTA_EXCEEDED;
    else if (!(Waiter = AlpcGrantReceiverInChannel(Port->Channel, Port->Side, &Message)) ||
             !Waiter->GrantObject) Status = STATUS_NOT_FOUND;
    else if (Waiter->Grant.Kind != RC95_ALPC_GRANT_SECTION ||
             !Rc95AlpcGrantCanClaim(&Waiter->Grant, Access))
        Status = STATUS_ACCESS_DENIED;
    else
    {
        Resource->Section = Waiter->GrantObject;
        Waiter->GrantObject = NULL;
        Waiter->Grant.State = RC95_ALPC_GRANT_CLAIMED;
        Status = STATUS_SUCCESS;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    if (!NT_SUCCESS(Status)) goto Done;

    /* The receiver must independently be allowed the requested access.
     * The referenced object, not the temporary numeric handle, is queried. */
    Status = ObOpenObjectByPointer(Resource->Section, 0, NULL, Access,
                                   MmSectionObjectType, UserMode, &Checked);
    if (!NT_SUCCESS(Status)) goto Done;
    ObCloseHandle(Checked, UserMode);
    Status = AlpcQuerySectionObject(Resource->Section, &Basic);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Basic.Size.QuadPart <= 0 || Basic.Size.QuadPart > ALPC_SECTION_BYTES ||
        (Basic.Attributes & SEC_IMAGE))
    {
        Status = STATUS_INVALID_VIEW_SIZE;
        goto Done;
    }
    Resource->Size = (SIZE_T)Basic.Size.QuadPart;
    Info.Id = HandleToUlong(Resource->Handle);
    Info.Size = (ULONG)Resource->Size;
    Info.Access = Access;
    Info.Flags = Flags;
    KeAcquireGuardedMutex(&AlpcLock);
    Status = AlpcInsertSectionLocked(Port, Resource);
    KeReleaseGuardedMutex(&AlpcLock);
    if (NT_SUCCESS(Status))
    {
        Resource = NULL; /* concurrent disconnect can now retire it */
        _SEH2_TRY { *(RC95_ALPC_ACCEPTED_SECTION_INFO*)Output = Info; }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
        _SEH2_END;
        if (!NT_SUCCESS(Status)) AlpcDeleteSectionResource(Port, UlongToHandle(Info.Id));
    }
Done:
    if (Resource) AlpcFreeSection(Resource);
    ObDereferenceObject(Port);
    return Status;
}

/* Snapshot only retained request state. Caller supplies the stamped
 * message ID AND client identity; no kernel address leaves the transport. */
static BOOLEAN
AlpcSnapshotRequestLocked(PALPC_CHANNEL Channel, PPORT_MESSAGE Message,
                          RC95_ALPC_MESSAGE_STATE *State, RC95_ALPC_GRANT_INFORMATION *Grant)
{
    PALPC_WAITER Waiter = AlpcFindRetainedWaiter(Channel, Message);
    if (!Waiter) return FALSE;
    if (Grant)
    {
        *Grant = Waiter->Grant;
        return TRUE;
    }
    State->Status = Waiter->Status;
    State->Flags = Waiter->Async ? RC95_ALPC_REQUEST_ASYNC : 0;
    State->SenderSide = Waiter->Side;
    State->NativeReplyBytes = Waiter->Reply ? (ULONG)AlpcPacketLength(Waiter->Reply) : 0;
    if (Waiter->Status == STATUS_PENDING)
        State->State = Waiter->Delivered ? RC95_ALPC_REQUEST_DELIVERED : RC95_ALPC_REQUEST_QUEUED;
    else
        State->State = Waiter->Reply ? RC95_ALPC_REQUEST_REPLIED : RC95_ALPC_REQUEST_CANCELLED;
    return TRUE;
}

static NTSTATUS
AlpcQueryRequestState(HANDLE PortHandle, PPORT_MESSAGE Message, KPROCESSOR_MODE Mode,
                      BOOLEAN GrantQuery, PVOID Output, ULONG Length, PULONG ReturnLength)
{
    PRC95_ALPC_PORT Port;
    PLIST_ENTRY Link;
    RC95_ALPC_MESSAGE_STATE State;
    RC95_ALPC_GRANT_INFORMATION Grant;
    ULONG Required = GrantQuery ? sizeof(Grant) : sizeof(State);
    BOOLEAN Found = FALSE;
    NTSTATUS Status;
    if (!Message->MessageId) return STATUS_INVALID_PARAMETER;
    Status = ObReferenceObjectByHandle(PortHandle, PORT_CONNECT, AlpcPortType,
                                       Mode, (PVOID*)&Port, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&State, sizeof(State));
    RtlZeroMemory(&Grant, sizeof(Grant));
    KeAcquireGuardedMutex(&AlpcLock);
    if (AlpcPortDisconnectedLocked(Port)) Status = STATUS_PORT_DISCONNECTED;
    else
    {
        if (Port->Listener)
        {
            for (Link = Port->AcceptedChannels.Flink; Link != &Port->AcceptedChannels; Link = Link->Flink)
                if ((Found = AlpcSnapshotRequestLocked(CONTAINING_RECORD(Link, ALPC_CHANNEL, AcceptedLink),
                                                        Message, &State, GrantQuery ? &Grant : NULL)))
                    break;
        }
        else if (Port->Channel)
            Found = AlpcSnapshotRequestLocked(Port->Channel, Message, &State, GrantQuery ? &Grant : NULL);
        Status = Found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
    }
    KeReleaseGuardedMutex(&AlpcLock);
    ObDereferenceObject(Port);
    if (!NT_SUCCESS(Status)) return Status;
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
            if (Mode != KernelMode) ProbeForWrite(Output, Required, sizeof(ULONG));
            RtlCopyMemory(Output, GrantQuery ? (PVOID)&Grant : (PVOID)&State, Required);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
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
        InformationClass != AlpcMessageTokenModifiedIdInformation &&
        InformationClass != Rc95AlpcMessageStateInformation &&
        InformationClass != Rc95AlpcMessageGrantInformation)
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
    if (InformationClass == Rc95AlpcMessageStateInformation || InformationClass == Rc95AlpcMessageGrantInformation)
        return AlpcQueryRequestState(PortHandle, &Message, Mode,
                                    InformationClass == Rc95AlpcMessageGrantInformation,
                                    MessageInformation, Length, ReturnLength);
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
