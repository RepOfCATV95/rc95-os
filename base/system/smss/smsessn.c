/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/smsessn.c
 * PURPOSE:         Main SMSS Code
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES *******************************************************************/

#include "smss.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

typedef struct _SMP_SESSION
{
    LIST_ENTRY Entry;
    ULONG SessionId;
    PSMP_SUBSYSTEM Subsystem;
    PSMP_SUBSYSTEM OtherSubsystem;
} SMP_SESSION, *PSMP_SESSION;

RTL_CRITICAL_SECTION SmpSessionListLock;
LIST_ENTRY SmpSessionListHead;
ULONG SmpNextSessionId;
BOOLEAN SmpNextSessionIdScanMode;
BOOLEAN SmpDbgSsLoaded;
HANDLE SmpSessionsObjectDirectory;

/* FUNCTIONS ******************************************************************/

BOOLEAN
NTAPI
SmpCheckDuplicateMuSessionId(IN ULONG MuSessionId)
{
    PSMP_SUBSYSTEM Subsystem;
    BOOLEAN FoundDuplicate = FALSE;
    PLIST_ENTRY NextEntry;

    /* Lock the subsystem database */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);

    /* Scan each entry */
    NextEntry = SmpKnownSubSysHead.Flink;
    while (NextEntry != &SmpKnownSubSysHead)
    {
        /* Check if this entry has the same session ID */
        Subsystem = CONTAINING_RECORD(NextEntry, SMP_SUBSYSTEM, Entry);
        if (Subsystem->MuSessionId == MuSessionId)
        {
            /* Break out of here! */
            FoundDuplicate = TRUE;
            break;
        }

        /* Keep going */
        NextEntry = NextEntry->Flink;
    }

    /* Release the database and return the result */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
    return FoundDuplicate;
}

PSMP_SESSION
NTAPI
SmpSessionIdToSession(IN ULONG SessionId)
{
    PSMP_SESSION Session, FoundSession = NULL;
    PLIST_ENTRY NextEntry;

    /* Loop the session list -- lock must already be held! */
    NextEntry = SmpSessionListHead.Flink;
    while (NextEntry != &SmpSessionListHead)
    {
        /* Check if this session's ID matches */
        Session = CONTAINING_RECORD(NextEntry, SMP_SESSION, Entry);
        if (Session->SessionId == SessionId)
        {
            /* Set this as the found session and break out */
            FoundSession = Session;
            break;
        }

        /* Keep going */
        NextEntry = NextEntry->Flink;
    }

    /* Return the session that was found and exit */
    return FoundSession;
}

/* Session records own references to their subsystems. Remove the record
 * under the session lock, then release references outside it. */
static NTSTATUS
SmpRemoveSession(ULONG SessionId, PSMP_SUBSYSTEM Owner, HANDLE ClientPid)
{
    PSMP_SESSION Session;
    RtlEnterCriticalSection(&SmpSessionListLock);
    Session = SmpSessionIdToSession(SessionId);
    if (!Session)
    {
        RtlLeaveCriticalSection(&SmpSessionListLock);
        return STATUS_NOT_FOUND;
    }
    if (Owner && (Session->Subsystem != Owner ||
                  Session->Subsystem->ClientId.UniqueProcess != ClientPid))
    {
        RtlLeaveCriticalSection(&SmpSessionListLock);
        return STATUS_ACCESS_DENIED;
    }
    RemoveEntryList(&Session->Entry);
    RtlLeaveCriticalSection(&SmpSessionListLock);

    if (Session->OtherSubsystem)
        SmpDereferenceSubsystem(Session->OtherSubsystem);
    SmpDereferenceSubsystem(Session->Subsystem);
    RtlFreeHeap(SmpHeap, 0, Session);
    return STATUS_SUCCESS;
}

VOID
NTAPI
SmpDeleteSession(IN ULONG SessionId)
{
    SmpRemoveSession(SessionId, NULL, NULL);
}

NTSTATUS
NTAPI
SmpCompleteSession(IN ULONG SessionId,
                   IN PSMP_SUBSYSTEM Owner,
                   IN HANDLE ClientPid)
{
    if (!Owner || !ClientPid)
        return STATUS_ACCESS_DENIED;
    return SmpRemoveSession(SessionId, Owner, ClientPid);
}

NTSTATUS
NTAPI
SmpAllocateSessionId(IN PSMP_SUBSYSTEM Subsystem,
                     IN PSMP_SUBSYSTEM OtherSubsystem,
                     OUT PULONG Result)
{
    ULONG SessionId, FirstId;
    PSMP_SESSION Session;

    *Result = 0;
    if (!Subsystem)
        return STATUS_INVALID_PARAMETER;

    Session = RtlAllocateHeap(SmpHeap, 0, sizeof(*Session));
    if (!Session)
        return STATUS_NO_MEMORY;

    /* Hold the subsystem references for the entire lifetime of the record. */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);
    if (Subsystem->Terminating || (OtherSubsystem && OtherSubsystem->Terminating))
    {
        RtlLeaveCriticalSection(&SmpKnownSubSysLock);
        RtlFreeHeap(SmpHeap, 0, Session);
        return STATUS_DELETE_PENDING;
    }
    Subsystem->ReferenceCount++;
    if (OtherSubsystem)
        OtherSubsystem->ReferenceCount++;
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);

    RtlEnterCriticalSection(&SmpSessionListLock);
    FirstId = SmpNextSessionId ? SmpNextSessionId : 1;
    SessionId = FirstId;
    /* Zero is reserved by CSRSS; after wrap, reuse only unoccupied IDs. */
    while (SmpNextSessionIdScanMode && SmpSessionIdToSession(SessionId))
    {
        if (++SessionId == 0)
            SessionId = 1;
        if (SessionId == FirstId)
        {
            RtlLeaveCriticalSection(&SmpSessionListLock);
            if (OtherSubsystem) SmpDereferenceSubsystem(OtherSubsystem);
            SmpDereferenceSubsystem(Subsystem);
            RtlFreeHeap(SmpHeap, 0, Session);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    SmpNextSessionId = SessionId + 1;
    if (!SmpNextSessionId)
    {
        SmpNextSessionId = 1;
        SmpNextSessionIdScanMode = TRUE;
    }
    Session->Subsystem = Subsystem;
    Session->OtherSubsystem = OtherSubsystem;
    Session->SessionId = SessionId;
    InsertTailList(&SmpSessionListHead, &Session->Entry);
    RtlLeaveCriticalSection(&SmpSessionListLock);
    *Result = SessionId;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
SmpGetProcessMuSessionId(IN HANDLE ProcessHandle,
                         OUT PULONG SessionId)
{
    NTSTATUS Status;
    ULONG ProcessSession;

    /* Query the kernel for the session ID */
    Status = NtQueryInformationProcess(ProcessHandle,
                                       ProcessSessionInformation,
                                       &ProcessSession,
                                       sizeof(ProcessSession),
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        /* Copy it back into the buffer */
        *SessionId = ProcessSession;
    }
    else
    {
        /* A failed query must not impersonate session zero. */
        DPRINT1("SMSS: GetProcessMuSessionId, Process=%p, Status=%x\n",
                ProcessHandle, Status);
        *SessionId = MAXULONG;
    }

    /* Return result */
    return Status;
}

NTSTATUS
NTAPI
SmpSetProcessMuSessionId(IN HANDLE ProcessHandle,
                         IN ULONG SessionId)
{
    NTSTATUS Status;

    /* Tell the kernel about the session ID */
    Status = NtSetInformationProcess(ProcessHandle,
                                     ProcessSessionInformation,
                                     &SessionId,
                                     sizeof(SessionId));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: SetProcessMuSessionId, Process=%p, Status=%x\n",
                ProcessHandle, Status);
    }

    /* Return */
    return Status;
}
