/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel
 * FILE:            ntoskrnl/ex/win32k.c
 * PURPOSE:         Executive Win32 Object Support (Desktop/WinStation)
 * PROGRAMMERS:     Alex Ionescu (alex@relsoft.net)
 */

#include <ntoskrnl.h>
#include <reactos/session/consoleroutekernel.h>
#include <reactos/session/sessioncontrol.h>
#include <reactos/session/handoff.h>
#define NDEBUG
#include <debug.h>

typedef struct _WIN32_KERNEL_OBJECT_HEADER
{
    ULONG SessionId;
} WIN32_KERNEL_OBJECT_HEADER, *PWIN32_KERNEL_OBJECT_HEADER;


BOOLEAN NTAPI
Rc95Win32kIsPrivateImage(PVOID Address)
{
    return MmGetSessionImageBase(Address) != NULL;
}

/* DATA **********************************************************************/

POBJECT_TYPE ExWindowStationObjectType = NULL;
POBJECT_TYPE ExDesktopObjectType = NULL;

GENERIC_MAPPING ExpWindowStationMapping =
{
    STANDARD_RIGHTS_READ,
    STANDARD_RIGHTS_WRITE,
    STANDARD_RIGHTS_EXECUTE,
    STANDARD_RIGHTS_REQUIRED
};

GENERIC_MAPPING ExpDesktopMapping =
{
    STANDARD_RIGHTS_READ,
    STANDARD_RIGHTS_WRITE,
    STANDARD_RIGHTS_EXECUTE,
    STANDARD_RIGHTS_REQUIRED
};

typedef struct _RC95_WIN32_OBJECT_BINDING
{
    LIST_ENTRY Link;
    PVOID Object;
    PVOID SessionReference;
} RC95_WIN32_OBJECT_BINDING, *PRC95_WIN32_OBJECT_BINDING;

static LIST_ENTRY ExpWin32ObjectBindings;
static KSPIN_LOCK ExpWin32ObjectBindingLock;

static PRC95_WIN32_OBJECT_BINDING
ExpFindWin32ObjectBinding(PVOID Object, BOOLEAN Remove)
{
    PLIST_ENTRY Entry;
    PRC95_WIN32_OBJECT_BINDING Binding = NULL;
    KIRQL Irql;

    KeAcquireSpinLock(&ExpWin32ObjectBindingLock, &Irql);
    for (Entry = ExpWin32ObjectBindings.Flink;
         Entry != &ExpWin32ObjectBindings; Entry = Entry->Flink)
    {
        PRC95_WIN32_OBJECT_BINDING Current =
            CONTAINING_RECORD(Entry, RC95_WIN32_OBJECT_BINDING, Link);
        if (Current->Object == Object)
        {
            Binding = Current;
            if (Remove)
                RemoveEntryList(Entry);
            break;
        }
    }
    KeReleaseSpinLock(&ExpWin32ObjectBindingLock, Irql);
    /* A caller holds the object's reference (or is its sole delete callback). */
    return Binding;
}

NTSTATUS
NTAPI
Rc95Win32kBindObject(PVOID Object)
{
    PRC95_WIN32_OBJECT_BINDING Binding;
    KIRQL Irql;
    ULONG SessionId;
    POBJECT_TYPE Type;

    if (!Object)
        return STATUS_INVALID_PARAMETER;
    Type = ObGetObjectType(Object);
    if (Type == PsJobType)
        SessionId = ((PEJOB)Object)->SessionId;
    else if (Type == ExDesktopObjectType || Type == ExWindowStationObjectType)
        SessionId = ((PWIN32_KERNEL_OBJECT_HEADER)Object)->SessionId;
    else
        return STATUS_OBJECT_TYPE_MISMATCH;
    if (SessionId == 0)
        return PspIsLegacyWin32kContext() ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    if (SessionId != MmGetCurrentMappedSessionId() ||
        ExpFindWin32ObjectBinding(Object, FALSE))
        return STATUS_INVALID_PARAMETER;
    if (Type != PsJobType && !MmGetSessionWin32kDispatch(NULL, NULL))
        return STATUS_DEVICE_NOT_READY;

    Binding = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Binding), 'bWcR');
    if (!Binding)
        return STATUS_INSUFFICIENT_RESOURCES;
    Binding->SessionReference = MmReferenceWin32kObjectSession();
    if (!Binding->SessionReference)
    {
        ExFreePoolWithTag(Binding, 'bWcR');
        return STATUS_DEVICE_NOT_READY;
    }
    Binding->Object = Object;
    KeAcquireSpinLock(&ExpWin32ObjectBindingLock, &Irql);
    InsertTailList(&ExpWin32ObjectBindings, &Binding->Link);
    KeReleaseSpinLock(&ExpWin32ObjectBindingLock, Irql);
    return STATUS_SUCCESS;
}

VOID
ExpReleaseWin32ObjectBinding(PVOID Object)
{
    PRC95_WIN32_OBJECT_BINDING Binding = ExpFindWin32ObjectBinding(Object, TRUE);
    if (Binding)
    {
        MmDereferenceWin32kObjectSession(Binding->SessionReference);
        ExFreePoolWithTag(Binding, 'bWcR');
    }
}

typedef enum _RC95_WIN32_OBJECT_OPERATION
{
    Rc95WinStaParse,
    Rc95WinStaDelete,
    Rc95WinStaOkayToClose,
    Rc95DesktopOkayToClose,
    Rc95DesktopDelete,
    Rc95DesktopOpen,
    Rc95DesktopClose
} RC95_WIN32_OBJECT_OPERATION;

/* Global physical console route, independent of session-space mappings. */
static RC95_CONSOLE_ROUTE ExpConsoleRoute;
static KSPIN_LOCK ExpConsoleRouteLock;
static RC95_SESSION_REGISTRY ExpSessionRegistry;
static RC95_CONSOLE_DEVICE_BACKEND ExpConsoleBackend;
static FAST_MUTEX ExpConsoleControlMutex;

/* Endpoint lifetime is tied to a referenced process in that session;
 * MmAttachSession additionally holds its address-space rundown. */
typedef struct _RC95_CONSOLE_ENDPOINT
{
    ULONG Id;
    ULONG Flags;
    ULONGLONG Incarnation;
    PEPROCESS Process;
    PRC95_CONSOLE_DEVICE_DISPATCH Dispatch;
} RC95_CONSOLE_ENDPOINT;

static RC95_CONSOLE_ENDPOINT ExpConsoleEndpoints[RC95_SESSION_LIMIT];
static ULONGLONG ExpEndpointIncarnation;

static RC95_CONSOLE_ENDPOINT *
ExpFindConsoleEndpoint(ULONG Id)
{
    ULONG Index;
    for (Index = 0; Index < RC95_SESSION_LIMIT; ++Index)
        if (ExpConsoleEndpoints[Index].Process && ExpConsoleEndpoints[Index].Id == Id)
            return &ExpConsoleEndpoints[Index];
    return NULL;
}

/* Invoke exactly the endpoint captured for this transaction. A session
 * ID can be reused while the request is waiting on hardware. The retained
 * process reference and address-space rundown prevent stale dispatch. */
static NTSTATUS
ExpInvokeConsoleEndpoint(const RC95_CONSOLE_ENDPOINT *Endpoint,
                         RC95_CONSOLE_DEVICE_OPERATION Operation)
{
    KAPC_STATE ApcState;
    NTSTATUS Status;

    if (!Endpoint->Process || !Endpoint->Id ||
        KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_DEVICE_NOT_READY;

    Status = MmAttachSession(Endpoint->Process, &ApcState);
    if (NT_SUCCESS(Status))
    {
        if (PsGetCurrentProcessSessionId() == Endpoint->Id &&
            MmIsSessionWin32kCode((PVOID)Endpoint->Dispatch))
            Status = Endpoint->Dispatch(Operation);
        else
            Status = STATUS_INVALID_DEVICE_STATE;
        MmDetachSession(Endpoint->Process, &ApcState);
    }
    return Status;
}

/* The private backend is dispatched exclusively via pinned transactions.
 * These markers cannot perform physical operations by session ID alone. */
static NTSTATUS NTAPI ExpEndpointMarker(ULONG Id)
{
    UNREFERENCED_PARAMETER(Id);
    return STATUS_INVALID_DEVICE_STATE;
}

static NTSTATUS NTAPI
ExpEndpointFindChooser(ULONG Source, PULONG Target)
{
    ULONG Index;
    KIRQL Irql;
    *Target = RC95_CONSOLE_NONE;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    for (Index = 0; Index < RC95_SESSION_LIMIT; ++Index)
    {
        RC95_CONSOLE_ENDPOINT *Endpoint = &ExpConsoleEndpoints[Index];
        if (Endpoint->Process && Endpoint->Id != Source &&
            (Endpoint->Flags & RC95_CONSOLE_ENDPOINT_CHOOSER))
        {
            *Target = Endpoint->Id;
            break;
        }
    }
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return *Target != RC95_CONSOLE_NONE ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

static const RC95_CONSOLE_DEVICE_BACKEND ExpEndpointBackend =
{
    sizeof(RC95_CONSOLE_DEVICE_BACKEND),
    ExpEndpointMarker, ExpEndpointMarker, ExpEndpointMarker,
    ExpEndpointMarker, ExpEndpointMarker, ExpEndpointFindChooser
};

NTSTATUS NTAPI
Rc95ConsoleRegisterDeviceEndpoint(ULONG SessionId, ULONG Flags,
                                  PRC95_CONSOLE_DEVICE_DISPATCH Dispatch)
{
    ULONG Index;
    KIRQL Irql;
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;

    if (!SessionId || SessionId == RC95_CONSOLE_NONE ||
        SessionId != PsGetCurrentProcessSessionId() ||
        Flags & ~RC95_CONSOLE_ENDPOINT_CHOOSER || !Dispatch ||
        KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;

    /* A global Win32k instance or unpublished staging mapping must never
     * register as an isolated physical device endpoint. */
    if (!MmIsSessionWin32kCode((PVOID)Dispatch))
        return STATUS_NOT_SUPPORTED;

    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    if (!Rc95SessionCanOwnIsolatedConsole(&ExpSessionRegistry, SessionId))
        Status = STATUS_NOT_FOUND;
    else if (ExpFindConsoleEndpoint(SessionId))
        Status = STATUS_ALREADY_REGISTERED;
    else if (ExpConsoleBackend.Size &&
             ExpConsoleBackend.PrepareTarget != ExpEndpointMarker)
        Status = STATUS_DEVICE_BUSY;
    else
    {
        for (Index = 0; Index < RC95_SESSION_LIMIT; ++Index)
        {
            RC95_CONSOLE_ENDPOINT *Endpoint = &ExpConsoleEndpoints[Index];
            if (!Endpoint->Process)
            {
                Endpoint->Id = SessionId;
                Endpoint->Flags = Flags;
                if (++ExpEndpointIncarnation == 0)
                    ++ExpEndpointIncarnation;
                Endpoint->Incarnation = ExpEndpointIncarnation;
                Endpoint->Process = PsGetCurrentProcess();
                ObReferenceObject(Endpoint->Process);
                Endpoint->Dispatch = Dispatch;
                /* Activate the permanent kernel coordinator only after
                 * an actual session-local endpoint has registered. */
                ExpConsoleBackend = ExpEndpointBackend;
                Status = STATUS_SUCCESS;
                break;
            }
        }
    }
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Status;
}

NTSTATUS NTAPI
Rc95ConsoleBegin(ULONG Source, ULONG Target, PULONG Cookie)
{
    KIRQL Irql;
    uint32_t Value;
    BOOLEAN Result;
    if (!Cookie || !Source || !Target)
        return STATUS_INVALID_PARAMETER;
    *Cookie = 0;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    /* Once native endpoints are registered, only the pinned coordinator
     * may begin an isolated transaction. */
    if (ExpConsoleBackend.PrepareTarget == ExpEndpointMarker &&
        (Source != 0 || Target != 0))
    {
        KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
        return STATUS_ACCESS_DENIED;
    }
    Result = (Source == RC95_CONSOLE_NONE || Rc95SessionFind(&ExpSessionRegistry, Source) >= 0) &&
             (Target == RC95_CONSOLE_NONE || Rc95SessionFind(&ExpSessionRegistry, Target) >= 0) &&
             Rc95RouteBegin(&ExpConsoleRoute, Source, Target, &Value);
    if (Result)
    {
        *Cookie = Value;
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    }
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Result ? STATUS_SUCCESS : STATUS_DEVICE_BUSY;
}

NTSTATUS NTAPI
Rc95ConsoleComplete(ULONG Cookie, BOOLEAN Commit)
{
    KIRQL Irql;
    BOOLEAN Result;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Result = Rc95RouteComplete(&ExpConsoleRoute, Cookie, Commit);
    if (Result)
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Result ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

VOID NTAPI
Rc95ConsoleRevoke(ULONG SessionId)
{
    KIRQL Irql;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    if (Rc95RouteRevoke(&ExpConsoleRoute, SessionId))
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
}

/* These entry points are only called by the Win32k logon authority. */
NTSTATUS NTAPI
Rc95ConsoleRegisterSession(ULONG SessionId)
{
    KIRQL Irql;
    BOOLEAN Result;
    if (!SessionId || SessionId != PsGetCurrentProcessSessionId())
        return STATUS_ACCESS_DENIED;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Result = Rc95SessionRegister(&ExpSessionRegistry, SessionId);
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Result ? STATUS_SUCCESS : STATUS_ALREADY_REGISTERED;
}

VOID NTAPI
Rc95ConsoleUnregisterSession(ULONG SessionId)
{
    KIRQL Irql;
    RC95_CONSOLE_ENDPOINT *Endpoint;
    PEPROCESS Process = NULL;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Rc95SessionRemove(&ExpSessionRegistry, SessionId);
    Endpoint = ExpFindConsoleEndpoint(SessionId);
    if (Endpoint)
    {
        Process = Endpoint->Process;
        RtlZeroMemory(Endpoint, sizeof(*Endpoint));
    }
    if (Rc95RouteRevoke(&ExpConsoleRoute, SessionId))
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    if (Process) ObDereferenceObject(Process);
}

/* Snapshot is a kernel buffer supplied by the system-information dispatcher;
 * never touch a caller's pageable buffer while holding the spin lock. */
VOID
ExpQueryRc95Sessions(RC95_SESSION_SNAPSHOT *Snapshot)
{
    KIRQL Irql;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Rc95SessionSnapshot(&ExpSessionRegistry, &ExpConsoleRoute, Snapshot);
    {
        ULONG Index;
        for (Index = 0; Index < Snapshot->Count; ++Index)
        {
            RC95_SESSION_ENTRY *Entry = &Snapshot->Entries[Index];
            RC95_CONSOLE_ENDPOINT *Endpoint = ExpFindConsoleEndpoint(Entry->SessionId);
            if (Endpoint && (Endpoint->Flags & RC95_CONSOLE_ENDPOINT_CHOOSER))
            {
                Entry->EndpointLow = (ULONG)Endpoint->Incarnation;
                Entry->EndpointHigh = (ULONG)(Endpoint->Incarnation >> 32);
            }
        }
    }
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
}

NTSTATUS NTAPI
Rc95ConsoleInstallDeviceBackend(const RC95_CONSOLE_DEVICE_BACKEND *Backend)
{
    KIRQL Irql;
    NTSTATUS Status = STATUS_ALREADY_REGISTERED;
    if (!Backend || Backend->Size != sizeof(*Backend) ||
        !Backend->PrepareTarget || !Backend->QuiesceSource || !Backend->ActivateTarget ||
        !Backend->DiscardTarget || !Backend->RestoreSource || !Backend->FindLogonSession ||
        MmIsSessionAddress((PVOID)Backend->PrepareTarget) ||
        MmIsSessionAddress((PVOID)Backend->QuiesceSource) ||
        MmIsSessionAddress((PVOID)Backend->ActivateTarget) ||
        MmIsSessionAddress((PVOID)Backend->DiscardTarget) ||
        MmIsSessionAddress((PVOID)Backend->RestoreSource) ||
        MmIsSessionAddress((PVOID)Backend->FindLogonSession))
        return STATUS_INVALID_PARAMETER;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    if (!ExpConsoleBackend.Size)
    {
        ExpConsoleBackend = *Backend;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Status;
}

static int ExpPrepare(void *Ctx, uint32_t Id)
{ return NT_SUCCESS(((RC95_CONSOLE_DEVICE_BACKEND *)Ctx)->PrepareTarget(Id)); }
static int ExpQuiesce(void *Ctx, uint32_t Id)
{ return NT_SUCCESS(((RC95_CONSOLE_DEVICE_BACKEND *)Ctx)->QuiesceSource(Id)); }
static int ExpActivate(void *Ctx, uint32_t Id)
{ return NT_SUCCESS(((RC95_CONSOLE_DEVICE_BACKEND *)Ctx)->ActivateTarget(Id)); }
static int ExpDiscard(void *Ctx, uint32_t Id)
{ return NT_SUCCESS(((RC95_CONSOLE_DEVICE_BACKEND *)Ctx)->DiscardTarget(Id)); }
static int ExpRestore(void *Ctx, uint32_t Id)
{ return NT_SUCCESS(((RC95_CONSOLE_DEVICE_BACKEND *)Ctx)->RestoreSource(Id)); }
static int ExpBegin(void *Ctx, uint32_t Source, uint32_t Target, uint32_t *Cookie)
{
    ULONG Value;
    NTSTATUS Status;
    UNREFERENCED_PARAMETER(Ctx);
    Status = Rc95ConsoleBegin(Source, Target, &Value);
    *Cookie = Value;
    return NT_SUCCESS(Status);
}
static int ExpComplete(void *Ctx, uint32_t Cookie, int Commit)
{
    UNREFERENCED_PARAMETER(Ctx);
    return NT_SUCCESS(Rc95ConsoleComplete(Cookie, Commit != 0));
}
static void ExpAbandon(void *Ctx, uint32_t Cookie)
{
    KIRQL Irql;
    UNREFERENCED_PARAMETER(Ctx);
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    if (Rc95RouteAbandon(&ExpConsoleRoute, Cookie))
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
}
static const RC95_HANDOFF_OPERATIONS ExpHandoffOperations =
{
    ExpPrepare, ExpQuiesce, ExpActivate, ExpDiscard, ExpRestore,
    ExpBegin, ExpComplete, ExpAbandon
};

typedef struct _RC95_PINNED_HANDOFF
{
    RC95_CONSOLE_ENDPOINT Source, Target;
} RC95_PINNED_HANDOFF;

static BOOLEAN
ExpEndpointMatches(const RC95_CONSOLE_ENDPOINT *Pinned)
{
    RC95_CONSOLE_ENDPOINT *Current;
    if (Pinned->Id == RC95_CONSOLE_NONE)
        return TRUE;
    Current = ExpFindConsoleEndpoint(Pinned->Id);
    return Current && Current->Process == Pinned->Process &&
           Current->Incarnation == Pinned->Incarnation &&
           Current->Dispatch == Pinned->Dispatch;
}

static NTSTATUS
ExpPinConsoleEndpoints(ULONG Source, ULONG Target, ULONGLONG Incarnation,
                       RC95_PINNED_HANDOFF *Pinned)
{
    RC95_CONSOLE_ENDPOINT *From, *To;
    KIRQL Irql;
    RtlZeroMemory(Pinned, sizeof(*Pinned));
    Pinned->Source.Id = Source;

    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    From = ExpFindConsoleEndpoint(Source);
    To = ExpFindConsoleEndpoint(Target);
    if ((Source != RC95_CONSOLE_NONE && !From) || !To ||
        ExpConsoleRoute.Owner != Source || ExpConsoleRoute.Pending ||
        (Incarnation && (To->Incarnation != Incarnation ||
                         !(To->Flags & RC95_CONSOLE_ENDPOINT_CHOOSER))))
    {
        KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
        return STATUS_DEVICE_NOT_READY;
    }

    if (From)
    {
        Pinned->Source = *From;
        ObReferenceObject(From->Process);
    }
    Pinned->Target = *To;
    ObReferenceObject(To->Process);
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return STATUS_SUCCESS;
}

static VOID
ExpUnpinConsoleEndpoints(RC95_PINNED_HANDOFF *Pinned)
{
    if (Pinned->Source.Process) ObDereferenceObject(Pinned->Source.Process);
    ObDereferenceObject(Pinned->Target.Process);
}

static int ExpPinnedPrepare(void *Ctx, uint32_t Id)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    return Id == Pinned->Target.Id &&
           NT_SUCCESS(ExpInvokeConsoleEndpoint(&Pinned->Target, Rc95DevicePrepare));
}
static int ExpPinnedQuiesce(void *Ctx, uint32_t Id)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    return Id == Pinned->Source.Id &&
           NT_SUCCESS(ExpInvokeConsoleEndpoint(&Pinned->Source, Rc95DeviceQuiesce));
}
static int ExpPinnedActivate(void *Ctx, uint32_t Id)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    return Id == Pinned->Target.Id &&
           NT_SUCCESS(ExpInvokeConsoleEndpoint(&Pinned->Target, Rc95DeviceActivate));
}
static int ExpPinnedDiscard(void *Ctx, uint32_t Id)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    return Id == Pinned->Target.Id &&
           NT_SUCCESS(ExpInvokeConsoleEndpoint(&Pinned->Target, Rc95DeviceDiscard));
}
static int ExpPinnedRestore(void *Ctx, uint32_t Id)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    return Id == Pinned->Source.Id &&
           NT_SUCCESS(ExpInvokeConsoleEndpoint(&Pinned->Source, Rc95DeviceRestore));
}
static int ExpPinnedBegin(void *Ctx, uint32_t Source, uint32_t Target, uint32_t *Cookie)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    KIRQL Irql;
    BOOLEAN Result;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Result = ExpEndpointMatches(&Pinned->Source) && ExpEndpointMatches(&Pinned->Target) &&
             Pinned->Source.Id == Source && Pinned->Target.Id == Target &&
             Rc95RouteBegin(&ExpConsoleRoute, Source, Target, Cookie);
    if (Result)
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Result;
}
static int ExpPinnedComplete(void *Ctx, uint32_t Cookie, int Commit)
{
    RC95_PINNED_HANDOFF *Pinned = Ctx;
    KIRQL Irql;
    BOOLEAN Result;
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Result = ExpEndpointMatches(Commit ? &Pinned->Target : &Pinned->Source) &&
             Rc95RouteComplete(&ExpConsoleRoute, Cookie, Commit != 0);
    if (Result)
        InterlockedExchange((volatile LONG *)&SharedUserData->ActiveConsoleId,
                            Rc95RouteVisible(&ExpConsoleRoute));
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);
    return Result;
}

static const RC95_HANDOFF_OPERATIONS ExpPinnedOperations =
{
    ExpPinnedPrepare, ExpPinnedQuiesce, ExpPinnedActivate,
    ExpPinnedDiscard, ExpPinnedRestore, ExpPinnedBegin,
    ExpPinnedComplete, ExpAbandon
};

NTSTATUS
ExpControlRc95Session(const RC95_SESSION_CONTROL *Request, KPROCESSOR_MODE Mode)
{
    KIRQL Irql;
    NTSTATUS Status;
    ULONG Caller = PsGetCurrentProcessSessionId();
    ULONG Target = Request->Target;
    RC95_CONSOLE_DEVICE_BACKEND Backend;
    enum RC95_HANDOFF_RESULT Result;
    BOOLEAN Selected = Request->Operation == RC95_SESSION_CONNECT_SELECTED;
    BOOLEAN Connect = Selected || Request->Operation == RC95_SESSION_CONNECT;
    ULONGLONG Incarnation = ((ULONGLONG)Request->EndpointHigh << 32) |
                            Request->EndpointLow;
    if (Request->Size != sizeof(*Request) || Request->Version != RC95_SESSION_VERSION ||
        Request->Flags || !Request->Source || (Connect && !Target) ||
        (!Connect && Request->Operation != RC95_SESSION_DISCONNECT) ||
        (Selected ? !Incarnation : Incarnation != 0) ||
        (Selected && (!Target || Target == RC95_CONSOLE_NONE || Request->Source == RC95_CONSOLE_NONE)))
        return STATUS_INVALID_PARAMETER;
    /* Cross-account/session connects require a trusted logon authority.
     * No password is accepted through this kernel protocol. */
    if (Selected && Request->Source != Caller)
        return STATUS_ACCESS_DENIED;
    if ((Connect || Request->Source != Caller) &&
        !SeSinglePrivilegeCheck(SeTcbPrivilege, Mode))
        return STATUS_ACCESS_DENIED;

    /* Never hold the routing spin lock across a device driver operation.
     * The control mutex serializes user requests; route generation protects
     * against teardown while callbacks are running. */
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&ExpConsoleControlMutex);
    KeAcquireSpinLock(&ExpConsoleRouteLock, &Irql);
    Backend = ExpConsoleBackend;
    if ((Request->Source != RC95_CONSOLE_NONE &&
         Rc95SessionFind(&ExpSessionRegistry, Request->Source) < 0) ||
        (Connect &&
         Rc95SessionFind(&ExpSessionRegistry, Target) < 0))
        Status = STATUS_NOT_FOUND;
    else if (Request->Source == RC95_CONSOLE_NONE &&
             (Request->Operation != RC95_SESSION_CONNECT ||
              Backend.PrepareTarget != ExpEndpointMarker))
        Status = STATUS_NOT_SUPPORTED;
    else if (ExpConsoleRoute.Pending)
        Status = STATUS_DEVICE_BUSY;
    else if (ExpConsoleRoute.Owner != Request->Source ||
             (Connect && Request->Source == Target))
        Status = STATUS_INVALID_PARAMETER;
    else if (!Backend.Size || (Selected && Backend.PrepareTarget != ExpEndpointMarker))
        Status = STATUS_NOT_SUPPORTED;
    else if (Backend.PrepareTarget == ExpEndpointMarker &&
             ((Request->Source != RC95_CONSOLE_NONE &&
               !ExpFindConsoleEndpoint(Request->Source)) ||
              (Connect &&
               !ExpFindConsoleEndpoint(Target))))
        Status = STATUS_DEVICE_NOT_READY;
    else
        Status = STATUS_SUCCESS;
    KeReleaseSpinLock(&ExpConsoleRouteLock, Irql);

    if (NT_SUCCESS(Status))
    {
        if (Request->Operation == RC95_SESSION_DISCONNECT)
            Status = Backend.FindLogonSession(Request->Source, &Target);
        if (NT_SUCCESS(Status))
        {
            /* A disconnect needs a real secure chooser to receive the
             * physical console; never simply strand an active user's input. */
            if (Target == RC95_CONSOLE_NONE || Target == Request->Source)
                Status = STATUS_NOT_SUPPORTED;
            else
            {
                if (Backend.PrepareTarget == ExpEndpointMarker)
                {
                    RC95_PINNED_HANDOFF Pinned;
                    Status = ExpPinConsoleEndpoints(Request->Source, Target, Incarnation, &Pinned);
                    if (!NT_SUCCESS(Status)) goto Done;
                    Result = Rc95ExecuteHandoff(&ExpPinnedOperations, &Pinned,
                                                Request->Source, Target);
                    ExpUnpinConsoleEndpoints(&Pinned);
                }
                else
                    Result = Rc95ExecuteHandoff(&ExpHandoffOperations, &Backend,
                                                Request->Source, Target);
                Status = Result == Rc95HandoffSuccess ? STATUS_SUCCESS :
                         Result == Rc95HandoffRejected ? STATUS_DEVICE_NOT_READY :
                         STATUS_UNSUCCESSFUL;
            }
        }
    }
Done:
    ExReleaseFastMutexUnsafe(&ExpConsoleControlMutex);
    KeLeaveCriticalRegion();
    return Status;
}

/* FUNCTIONS ****************************************************************/

static
NTSTATUS
NTAPI
ExpWin32SessionCallout(
    _In_ PVOID Object,
    _In_ RC95_WIN32_OBJECT_OPERATION Operation,
    _Inout_opt_ PVOID Parameter)
{
    ULONG SessionId = ((PWIN32_KERNEL_OBJECT_HEADER)Object)->SessionId;
    PVOID SessionEntry = NULL;
    KAPC_STATE ApcState;
    NTSTATUS Status;
    PWIN32_CALLOUTS_FPNS Callouts;
    PKWIN32_SESSION_CALLOUT Procedure = NULL;

    /* Secondary objects must carry a binding that pins their numeric ID.
     * A stale object cannot be routed into a later incarnation of a session. */
    if (SessionId != 0 && !ExpFindWin32ObjectBinding(Object, FALSE))
        return STATUS_NOT_FOUND;

    if (MmGetCurrentMappedSessionId() != SessionId)
    {
        /* A foreign GUI thread's THREADINFO belongs to its original image.
         * Only a non-GUI kernel worker may attach for object cleanup. */
        if (PsGetCurrentThreadWin32Thread())
            return STATUS_NOT_SUPPORTED;
        SessionEntry = MmGetSessionById(SessionId);
        if (!SessionEntry)
            return STATUS_NOT_FOUND;
        Status = MmAttachSession(SessionEntry, &ApcState);
        if (!NT_SUCCESS(Status))
        {
            MmQuitNextSession(SessionEntry);
            return Status;
        }
    }

    /* Resolve only after attaching. Never cache a session-local function
     * pointer across detach or use the initiating process's callback set. */
    Callouts = PspGetWin32kCallouts();
    if (PsGetCurrentThreadWin32Thread() &&
        KiGetThreadServiceTable(KeGetCurrentThread()) != PspGetWin32kServices())
        Callouts = NULL;
    if (Callouts)
    {
        switch (Operation)
        {
            case Rc95WinStaParse:       Procedure = Callouts->WindowStationParseProcedure; break;
            case Rc95WinStaDelete:      Procedure = Callouts->WindowStationDeleteProcedure; break;
            case Rc95WinStaOkayToClose: Procedure = Callouts->WindowStationOkToCloseProcedure; break;
            case Rc95DesktopOkayToClose: Procedure = Callouts->DesktopOkToCloseProcedure; break;
            case Rc95DesktopDelete:     Procedure = Callouts->DesktopDeleteProcedure; break;
            case Rc95DesktopOpen:       Procedure = Callouts->DesktopOpenProcedure; break;
            case Rc95DesktopClose:      Procedure = Callouts->DesktopCloseProcedure; break;
        }
    }
    Status = Procedure ? Procedure(Parameter) : STATUS_DEVICE_NOT_READY;

    if (SessionEntry)
    {
        MmDetachSession(SessionEntry, &ApcState);
        MmQuitNextSession(SessionEntry);
    }
    return Status;
}

static
BOOLEAN
NTAPI
ExpDesktopOkToClose( IN PEPROCESS Process OPTIONAL,
                     IN PVOID Object,
                     IN HANDLE Handle,
                     IN KPROCESSOR_MODE AccessMode)
{
    WIN32_OKAYTOCLOSEMETHOD_PARAMETERS Parameters;
    NTSTATUS Status;

    if (Process && PsGetProcessSessionId(Process) !=
        ((PWIN32_KERNEL_OBJECT_HEADER)Object)->SessionId)
        return TRUE;

    Parameters.Process = Process;
    Parameters.Object = Object;
    Parameters.Handle = Handle;
    Parameters.PreviousMode = AccessMode;

    Status = ExpWin32SessionCallout(Object,
                                    Rc95DesktopOkayToClose,
                                    &Parameters);

    return NT_SUCCESS(Status);
}

static
BOOLEAN
NTAPI
ExpWindowStationOkToClose( IN PEPROCESS Process OPTIONAL,
                     IN PVOID Object,
                     IN HANDLE Handle,
                     IN KPROCESSOR_MODE AccessMode)
{
    WIN32_OKAYTOCLOSEMETHOD_PARAMETERS Parameters;
    NTSTATUS Status;

    if (Process && PsGetProcessSessionId(Process) !=
        ((PWIN32_KERNEL_OBJECT_HEADER)Object)->SessionId)
        return TRUE;

    Parameters.Process = Process;
    Parameters.Object = Object;
    Parameters.Handle = Handle;
    Parameters.PreviousMode = AccessMode;

    Status = ExpWin32SessionCallout(Object,
                                    Rc95WinStaOkayToClose,
                                    &Parameters);

    return NT_SUCCESS(Status);
}

static
VOID
NTAPI
ExpWinStaObjectDelete(PVOID DeletedObject)
{
    WIN32_DELETEMETHOD_PARAMETERS Parameters;

    /* Fill out the callback structure */
    Parameters.Object = DeletedObject;

    ExpWin32SessionCallout(DeletedObject,
                           Rc95WinStaDelete,
                           &Parameters);
    ExpReleaseWin32ObjectBinding(DeletedObject);
}

static
NTSTATUS
NTAPI
ExpWinStaObjectParse(IN PVOID ParseObject,
                     IN PVOID ObjectType,
                     IN OUT PACCESS_STATE AccessState,
                     IN KPROCESSOR_MODE AccessMode,
                     IN ULONG Attributes,
                     IN OUT PUNICODE_STRING CompleteName,
                     IN OUT PUNICODE_STRING RemainingName,
                     IN OUT PVOID Context OPTIONAL,
                     IN PSECURITY_QUALITY_OF_SERVICE SecurityQos OPTIONAL,
                     OUT PVOID *Object)
{
    WIN32_PARSEMETHOD_PARAMETERS Parameters;

    /* A user-mode parse may not walk a foreign session's desktop list. */
    if (AccessMode == UserMode &&
        ((PWIN32_KERNEL_OBJECT_HEADER)ParseObject)->SessionId !=
        PsGetCurrentProcessSessionId())
        return STATUS_ACCESS_DENIED;

    /* Fill out the callback structure */
    Parameters.ParseObject = ParseObject;
    Parameters.ObjectType = ObjectType;
    Parameters.AccessState = AccessState;
    Parameters.AccessMode = AccessMode;
    Parameters.Attributes = Attributes;
    Parameters.CompleteName = CompleteName;
    Parameters.RemainingName = RemainingName;
    Parameters.Context = Context;
    Parameters.SecurityQos = SecurityQos;
    Parameters.Object = Object;

    return ExpWin32SessionCallout(ParseObject,
                                  Rc95WinStaParse,
                                  &Parameters);
}

static
VOID
NTAPI
ExpDesktopDelete(PVOID DeletedObject)
{
    WIN32_DELETEMETHOD_PARAMETERS Parameters;

    /* Fill out the callback structure */
    Parameters.Object = DeletedObject;

    ExpWin32SessionCallout(DeletedObject,
                           Rc95DesktopDelete,
                           &Parameters);
    ExpReleaseWin32ObjectBinding(DeletedObject);
}

static
NTSTATUS
NTAPI
ExpDesktopOpen(IN OB_OPEN_REASON Reason,
               IN KPROCESSOR_MODE AccessMode,
               IN PEPROCESS Process OPTIONAL,
               IN PVOID ObjectBody,
               IN PACCESS_MASK GrantedAccess,
               IN ULONG HandleCount)
{
    WIN32_OPENMETHOD_PARAMETERS Parameters;

    if (Process && PsGetProcessSessionId(Process) !=
        ((PWIN32_KERNEL_OBJECT_HEADER)ObjectBody)->SessionId)
        return STATUS_ACCESS_DENIED;

    Parameters.OpenReason = Reason;
    Parameters.Process = Process;
    Parameters.Object = ObjectBody;
    Parameters.GrantedAccess = *GrantedAccess;
    Parameters.HandleCount = HandleCount;

    return ExpWin32SessionCallout(ObjectBody,
                                  Rc95DesktopOpen,
                                  &Parameters);
}

static
VOID
NTAPI
ExpDesktopClose(IN PEPROCESS Process OPTIONAL,
                IN PVOID Object,
                IN ACCESS_MASK GrantedAccess,
                IN ULONG_PTR ProcessHandleCount,
                IN ULONG_PTR SystemHandleCount)
{
    WIN32_CLOSEMETHOD_PARAMETERS Parameters;

    if (Process && PsGetProcessSessionId(Process) !=
        ((PWIN32_KERNEL_OBJECT_HEADER)Object)->SessionId)
        return;

    Parameters.Process = Process;
    Parameters.Object = Object;
    Parameters.AccessMask = GrantedAccess;
    Parameters.ProcessHandleCount = ProcessHandleCount;
    Parameters.SystemHandleCount = SystemHandleCount;

    ExpWin32SessionCallout(Object,
                           Rc95DesktopClose,
                           &Parameters);
}

CODE_SEG("INIT")
BOOLEAN
NTAPI
ExpWin32kInit(VOID)
{
    OBJECT_TYPE_INITIALIZER ObjectTypeInitializer;
    UNICODE_STRING Name;
    NTSTATUS Status;
    DPRINT("Creating Win32 Object Types\n");
    KeInitializeSpinLock(&ExpConsoleRouteLock);
    ExInitializeFastMutex(&ExpConsoleControlMutex);
    Rc95RouteInitialize(&ExpConsoleRoute);
    InitializeListHead(&ExpWin32ObjectBindings);
    KeInitializeSpinLock(&ExpWin32ObjectBindingLock);

    /* Create the window station Object Type */
    RtlZeroMemory(&ObjectTypeInitializer, sizeof(ObjectTypeInitializer));
    RtlInitUnicodeString(&Name, L"WindowStation");
    ObjectTypeInitializer.Length = sizeof(ObjectTypeInitializer);
    ObjectTypeInitializer.GenericMapping = ExpWindowStationMapping;
    ObjectTypeInitializer.PoolType = NonPagedPool;
    ObjectTypeInitializer.DeleteProcedure = ExpWinStaObjectDelete;
    ObjectTypeInitializer.ParseProcedure = ExpWinStaObjectParse;
    ObjectTypeInitializer.OkayToCloseProcedure = ExpWindowStationOkToClose;
    ObjectTypeInitializer.SecurityRequired = TRUE;
    ObjectTypeInitializer.InvalidAttributes = OBJ_OPENLINK |
                                              OBJ_PERMANENT |
                                              OBJ_EXCLUSIVE;
    ObjectTypeInitializer.ValidAccessMask = STANDARD_RIGHTS_REQUIRED;
    Status = ObCreateObjectType(&Name,
                                &ObjectTypeInitializer,
                                NULL,
                                &ExWindowStationObjectType);
    if (!NT_SUCCESS(Status)) return FALSE;

    /* Create desktop object type */
    RtlInitUnicodeString(&Name, L"Desktop");
    ObjectTypeInitializer.GenericMapping = ExpDesktopMapping;
    ObjectTypeInitializer.DeleteProcedure = ExpDesktopDelete;
    ObjectTypeInitializer.ParseProcedure = NULL;
    ObjectTypeInitializer.OkayToCloseProcedure = ExpDesktopOkToClose;
    ObjectTypeInitializer.OpenProcedure = ExpDesktopOpen;
    ObjectTypeInitializer.CloseProcedure = ExpDesktopClose;
    Status = ObCreateObjectType(&Name,
                                &ObjectTypeInitializer,
                                NULL,
                                &ExDesktopObjectType);
    if (!NT_SUCCESS(Status)) return FALSE;

    return TRUE;
}

/* EOF */
