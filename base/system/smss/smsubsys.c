/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/smsubsys.c
 * PURPOSE:         Main SMSS Code
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES *******************************************************************/

#include "smss.h"
#include <reactos/session/sessioncontrol.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

RTL_CRITICAL_SECTION SmpKnownSubSysLock;
LIST_ENTRY SmpKnownSubSysHead;
HANDLE SmpWindowsSubSysProcess;
HANDLE SmpWindowsSubSysProcessId;
BOOLEAN RegPosixSingleInstance;
WCHAR InitialCommandBuffer[256];

#define DEFAULT_INITIAL_COMMAND     L"winlogon.exe"
#define DEFAULT_KMODE_SUBSYSTEM     L"\\SystemRoot\\System32\\win32k.sys"

/* FUNCTIONS ******************************************************************/

NTSTATUS
NTAPI
SmpCallCsrCreateProcess(IN PSB_API_MSG SbApiMsg,
                        IN USHORT MessageLength,
                        IN HANDLE PortHandle)
{
    NTSTATUS Status;

    if (!SbApiMsg || !PortHandle ||
        MessageLength != sizeof(SbApiMsg->u.CreateProcess))
        return STATUS_INVALID_PARAMETER;

    /* Initialize the header and send the message to CSRSS */
    SbApiMsg->h.u2.ZeroInit = 0;
    SbApiMsg->h.u1.s1.DataLength = MessageLength + 8;
    SbApiMsg->h.u1.s1.TotalLength = sizeof(SB_API_MSG);
    SbApiMsg->ApiNumber = SbpCreateProcess;
    Status = NtRequestWaitReplyPort(PortHandle, &SbApiMsg->h, &SbApiMsg->h);
    if (NT_SUCCESS(Status)) Status = SbApiMsg->ReturnValue;
    return Status;
}

VOID
NTAPI
SmpDereferenceSubsystem(IN PSMP_SUBSYSTEM SubSystem)
{
    /* Acquire the database lock while we (potentially) destroy this subsystem */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);

    /* Drop the reference and see if it's terminating */
    if (!(--SubSystem->ReferenceCount) && (SubSystem->Terminating))
    {
        /* Close all handles and free it */
        if (SubSystem->Event) NtClose(SubSystem->Event);
        if (SubSystem->ProcessHandle) NtClose(SubSystem->ProcessHandle);
        if (SubSystem->SbApiPort) NtClose(SubSystem->SbApiPort);
        RtlFreeHeap(SmpHeap, 0, SubSystem);
    }

    /* Release the database lock */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
}

PSMP_SUBSYSTEM
NTAPI
SmpLocateKnownSubSysByCid(IN PCLIENT_ID ClientId)
{
    PSMP_SUBSYSTEM Subsystem = NULL;
    PLIST_ENTRY NextEntry;

    /* Lock the subsystem database */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);

    /* Loop each subsystem in the database */
    NextEntry = SmpKnownSubSysHead.Flink;
    while (NextEntry != &SmpKnownSubSysHead)
    {
        /* Check if this one matches the client ID and is still valid */
        Subsystem = CONTAINING_RECORD(NextEntry, SMP_SUBSYSTEM, Entry);
        if ((Subsystem->ClientId.UniqueProcess == ClientId->UniqueProcess) &&
            (Subsystem->ClientId.UniqueThread == ClientId->UniqueThread) &&
            !(Subsystem->Terminating))
        {
            /* Add a reference and return it */
            Subsystem->ReferenceCount++;
            break;
        }

        /* Reset the current pointer and keep searching */
        Subsystem = NULL;
        NextEntry = NextEntry->Flink;
    }

    /* Release the lock and return the subsystem we found */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
    return Subsystem;
}

PSMP_SUBSYSTEM
NTAPI
SmpLocateKnownSubSysByType(IN ULONG MuSessionId,
                           IN ULONG ImageType)
{
    PSMP_SUBSYSTEM Subsystem = NULL;
    PLIST_ENTRY NextEntry;

    /* Lock the subsystem database */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);

    /* Loop each subsystem in the database */
    NextEntry = SmpKnownSubSysHead.Flink;
    while (NextEntry != &SmpKnownSubSysHead)
    {
        /* Check if this one matches the image and uID, and is still valid */
        Subsystem = CONTAINING_RECORD(NextEntry, SMP_SUBSYSTEM, Entry);
        if ((Subsystem->ImageType == ImageType) &&
            !(Subsystem->Terminating) &&
            (Subsystem->MuSessionId == MuSessionId))
        {
            /* Return it referenced for the caller */
            Subsystem->ReferenceCount++;
            break;
        }

        /* Reset the current pointer and keep searching */
        Subsystem = NULL;
        NextEntry = NextEntry->Flink;
    }

    /* Release the lock and return the subsystem we found */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
    return Subsystem;
}

NTSTATUS
NTAPI
SmpLoadSubSystem(IN PUNICODE_STRING FileName,
                 IN PUNICODE_STRING Directory,
                 IN PUNICODE_STRING CommandLine,
                 IN ULONG MuSessionId,
                 OUT PHANDLE ProcessId,
                 IN ULONG Flags)
{
    PSMP_SUBSYSTEM Subsystem, NewSubsystem, KnownSubsystem = NULL;
    HANDLE SubSysProcessId;
    ULONG InternalSessionId = 0;
    HANDLE RemoteProcess = NULL, RemoteThread = NULL;
    BOOLEAN SessionRequestSent = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    SB_API_MSG SbApiMsg = {0};
    RTL_USER_PROCESS_INFORMATION ProcessInformation;
    LARGE_INTEGER Timeout;
    PSB_CREATE_PROCESS_MSG CreateProcess = &SbApiMsg.u.CreateProcess;
    PSB_CREATE_SESSION_MSG CreateSession = &SbApiMsg.u.CreateSession;

    /* Make sure this is a found subsystem */
    if (Flags & SMP_INVALID_PATH)
    {
        DPRINT1("SMSS: Unable to find subsystem - %wZ\n", FileName);
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    /* Don't use a session if the flag is set */
    if (Flags & 0x80) MuSessionId = 0;

    /* Lock the subsystems while we do a look up */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);
    while (TRUE)
    {
        /* Check if we found a subsystem not yet fully initialized */
        Subsystem = SmpLocateKnownSubSysByType(MuSessionId, -1);
        if (!Subsystem) break;
        RtlLeaveCriticalSection(&SmpKnownSubSysLock);

        /* A different session loader may be responsible for initialization.
         * Bound this wait too, and do not retry on a failed wait. */
        Timeout.QuadPart = -1200000000LL;
        Status = NtWaitForSingleObject(Subsystem->Event, FALSE, &Timeout);

        RtlEnterCriticalSection(&SmpKnownSubSysLock);
        SmpDereferenceSubsystem(Subsystem);
        if (Status != STATUS_WAIT_0)
        {
            RtlLeaveCriticalSection(&SmpKnownSubSysLock);
            if (ProcessId) *ProcessId = NULL;
            return Status == STATUS_TIMEOUT ? STATUS_IO_TIMEOUT :
                   (NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status);
        }
    }

    /* Check if this is a POSIX subsystem */
    if (Flags & SMP_POSIX_FLAG)
    {
        /* Do we already have it? */
        Subsystem = SmpLocateKnownSubSysByType(MuSessionId, IMAGE_SUBSYSTEM_POSIX_CUI);
    }
    else if (Flags & SMP_OS2_FLAG)
    {
        /* This is an OS/2 subsystem, do we we already have it? */
        Subsystem = SmpLocateKnownSubSysByType(MuSessionId, IMAGE_SUBSYSTEM_OS2_CUI);
    }

    /* Check if we already have one of the optional subsystems for the session */
    if (Subsystem)
    {
        /* Dereference and return, no work to do */
        SmpDereferenceSubsystem(Subsystem);
        RtlLeaveCriticalSection(&SmpKnownSubSysLock);
        return STATUS_SUCCESS;
    }

    /* Allocate a new subsystem! */
    NewSubsystem = RtlAllocateHeap(SmpHeap, SmBaseTag | HEAP_ZERO_MEMORY, sizeof(SMP_SUBSYSTEM));
    if (!NewSubsystem)
    {
        RtlLeaveCriticalSection(&SmpKnownSubSysLock);
        return STATUS_NO_MEMORY;
    }

    /* Initialize its header and reference count */
    NewSubsystem->ReferenceCount = 1;
    NewSubsystem->MuSessionId = MuSessionId;
    NewSubsystem->ImageType = -1;
    NewSubsystem->ConnectionStatus = STATUS_PENDING;

    /* Clear out all the other data for now */
    NewSubsystem->Terminating = FALSE;
    NewSubsystem->ProcessHandle = NULL;
    NewSubsystem->Event = NULL;
    NewSubsystem->ClientId.UniqueProcess = NULL;
    NewSubsystem->ClientId.UniqueThread = NULL;
    NewSubsystem->PortHandle = NULL;
    NewSubsystem->SbApiPort = NULL;

    /* Create the event we'll be waiting on for initialization */
    Status = NtCreateEvent(&NewSubsystem->Event,
                           EVENT_ALL_ACCESS,
                           NULL,
                           NotificationEvent,
                           FALSE);
    if (!NT_SUCCESS(Status))
    {
        /* This failed, bail out */
        RtlFreeHeap(SmpHeap, 0, NewSubsystem);
        RtlLeaveCriticalSection(&SmpKnownSubSysLock);
        return Status;
    }

    /* Insert the subsystem and release the lock. It can now be found */
    InsertTailList(&SmpKnownSubSysHead, &NewSubsystem->Entry);
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);

    /* The OS/2 and POSIX subsystems are actually Windows applications! */
    if (Flags & (SMP_POSIX_FLAG | SMP_OS2_FLAG))
    {
        /* Locate the Windows subsystem for this session */
        KnownSubsystem = SmpLocateKnownSubSysByType(MuSessionId,
                                                    IMAGE_SUBSYSTEM_WINDOWS_GUI);
        if (!KnownSubsystem || KnownSubsystem->ConnectionStatus != STATUS_SUCCESS ||
            !KnownSubsystem->SbApiPort)
        {
            DPRINT1("SMSS: SmpLoadSubSystem - SmpLocateKnownSubSysByType Failed\n");
            Status = STATUS_NOT_FOUND;
            goto Quickie2;
        }

        /* Fill out all the process details and call CSRSS to launch it */
        CreateProcess->In.ImageName = FileName;
        CreateProcess->In.CurrentDirectory = Directory;
        CreateProcess->In.CommandLine = CommandLine;
        CreateProcess->In.DllPath = SmpDefaultLibPath.Length ?
                                    &SmpDefaultLibPath : NULL;
        CreateProcess->In.Flags = Flags | SMP_DEFERRED_FLAG;
        CreateProcess->In.DebugFlags = SmpDebug;
        Status = SmpCallCsrCreateProcess(&SbApiMsg,
                                         sizeof(*CreateProcess),
                                         KnownSubsystem->SbApiPort);
        if (!NT_SUCCESS(Status))
        {
            /* Handle failures */
            DPRINT1("SMSS: SmpLoadSubSystem - SmpCallCsrCreateProcess Failed with  Status %lx\n",
                    Status);
            goto Quickie2;
        }

        /* Save the process information we'll need for the create session */
        ProcessInformation.ProcessHandle = CreateProcess->Out.ProcessHandle;
        ProcessInformation.ThreadHandle = CreateProcess->Out.ThreadHandle;
        ProcessInformation.ClientId = CreateProcess->Out.ClientId;
        ProcessInformation.ImageInformation.SubSystemType = CreateProcess->Out.SubsystemType;
    }
    else
    {
        /* This must be CSRSS itself, so just launch it and that's it */
        Status = SmpExecuteImage(FileName,
                                 Directory,
                                 CommandLine,
                                 MuSessionId,
                                 Flags | SMP_DEFERRED_FLAG,
                                 &ProcessInformation);
        if (!NT_SUCCESS(Status))
        {
            /* Handle failures */
            DPRINT1("SMSS: SmpLoadSubSystem - SmpExecuteImage Failed with  Status %lx\n",
                    Status);
            goto Quickie2;
        }
    }

    /* Fill out the handle and client ID in the subsystem structure now */
    NewSubsystem->ProcessHandle = ProcessInformation.ProcessHandle;
    NewSubsystem->ClientId = ProcessInformation.ClientId;

    /* Check if we launched a native image or a subsystem-backed image */
    if (ProcessInformation.ImageInformation.SubSystemType == IMAGE_SUBSYSTEM_NATIVE)
    {
        /* This must be CSRSS itself, since it's a native subsystem image */
        SubSysProcessId = ProcessInformation.ClientId.UniqueProcess;
        if ((ProcessId) && !(*ProcessId)) *ProcessId = SubSysProcessId;

        /* Was this the initial CSRSS on Session 0? */
        if (!MuSessionId)
        {
            /* Then save it in the global variables */
            SmpWindowsSubSysProcessId = SubSysProcessId;
            SmpWindowsSubSysProcess = ProcessInformation.ProcessHandle;
        }
        ASSERT(NT_SUCCESS(Status));
    }
    else
    {
        /* This is the POSIX or OS/2 subsystem process, copy its information */
        CreateSession->ProcessInfo = ProcessInformation;

        CreateSession->DbgSessionId = 0;
        RtlZeroMemory(&CreateSession->DbgUiClientId, sizeof(CreateSession->DbgUiClientId));

        /* This should find CSRSS because they are POSIX or OS/2 subsystems */
        Subsystem = SmpLocateKnownSubSysByType(MuSessionId,
                                               ProcessInformation.ImageInformation.SubSystemType);
        if (!Subsystem)
        {
            /* Odd failure -- but handle it anyway */
            Status = STATUS_NO_SUCH_PACKAGE;
            DPRINT1("SMSS: SmpLoadSubSystem - SmpLocateKnownSubSysByType Failed with  Status %lx for sessionid %lu\n",
                    Status,
                    MuSessionId);
            goto Quickie;
        }

        if (Subsystem->ConnectionStatus != STATUS_SUCCESS || !Subsystem->SbApiPort)
        {
            Status = STATUS_DEVICE_NOT_READY;
            goto Quickie;
        }
        Status = SmpAllocateSessionId(Subsystem, NULL, &InternalSessionId);
        if (!NT_SUCCESS(Status)) goto Quickie;
        CreateSession->SessionId = InternalSessionId;

        /* Duplicate the parent process handle for the subsystem to have */
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   ProcessInformation.ProcessHandle,
                                   Subsystem->ProcessHandle,
                                   &RemoteProcess,
                                   PROCESS_ALL_ACCESS,
                                   0,
                                   0);
        if (!NT_SUCCESS(Status))
        {
            /* Fail since this is critical */
            DPRINT1("SMSS: SmpLoadSubSystem - NtDuplicateObject Failed with  Status %lx for sessionid %lu\n",
                    Status,
                    MuSessionId);
            goto Quickie;
        }

        /* Duplicate the initial thread handle for the subsystem to have */
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   ProcessInformation.ThreadHandle,
                                   Subsystem->ProcessHandle,
                                   &RemoteThread,
                                   THREAD_ALL_ACCESS,
                                   0,
                                   0);
        if (!NT_SUCCESS(Status))
        {
            /* Fail since this is critical */
            DPRINT1("SMSS: SmpLoadSubSystem - NtDuplicateObject Failed with  Status %lx for sessionid %lu\n",
                    Status,
                    MuSessionId);
            goto Quickie;
        }

        CreateSession->ProcessInfo.ProcessHandle = RemoteProcess;
        CreateSession->ProcessInfo.ThreadHandle = RemoteThread;

        /* Send the create session message to the subsystem */
        SbApiMsg.ReturnValue = STATUS_SUCCESS;
        SbApiMsg.h.u2.ZeroInit = 0;
        SbApiMsg.h.u1.s1.DataLength = sizeof(SB_CREATE_SESSION_MSG) + 8;
        SbApiMsg.h.u1.s1.TotalLength = sizeof(SB_API_MSG);
        SbApiMsg.ApiNumber = SbpCreateSession;
        SessionRequestSent = TRUE;
        Status = NtRequestWaitReplyPort(Subsystem->SbApiPort,
                                        &SbApiMsg.h,
                                        &SbApiMsg.h);
        if (NT_SUCCESS(Status)) Status = SbApiMsg.ReturnValue;
        if (!NT_SUCCESS(Status))
        {
            /* Delete the session and handle failure if the LPC call failed */
            DPRINT1("SMSS: SmpLoadSubSystem - NtRequestWaitReplyPort Failed with  Status %lx for sessionid %lu\n",
                    Status,
                    MuSessionId);
            goto Quickie;
        }
    }

    /* Okay, everything looks good to go, initialize this subsystem now! */
    Status = NtResumeThread(ProcessInformation.ThreadHandle, NULL);
    if (!NT_SUCCESS(Status))
    {
        /* That didn't work -- back out of everything */
        DPRINT1("SMSS: SmpLoadSubSystem - NtResumeThread failed Status %lx\n", Status);
        goto Quickie;
    }

    /* Watch the process as well as its readiness event, so an early exit
     * does not leave a boot or interactive session waiting indefinitely. */
    {
        HANDLE WaitHandles[2] = {NewSubsystem->Event, ProcessInformation.ProcessHandle};
        Timeout.QuadPart = -1200000000LL;
        Status = NtWaitForMultipleObjects(RTL_NUMBER_OF(WaitHandles), WaitHandles,
                                          WaitAny, FALSE, &Timeout);
        if (Status != STATUS_WAIT_0)
        {
            if (Status == STATUS_TIMEOUT) Status = STATUS_IO_TIMEOUT;
            else if (Status == STATUS_WAIT_1) Status = STATUS_PROCESS_IS_TERMINATING;
            else if (NT_SUCCESS(Status)) Status = STATUS_UNSUCCESSFUL;
            goto Quickie;
        }
        Timeout.QuadPart = 0;
        Status = NtWaitForSingleObject(ProcessInformation.ProcessHandle, FALSE, &Timeout);
        if (Status != STATUS_TIMEOUT)
        {
            if (NT_SUCCESS(Status)) Status = STATUS_PROCESS_IS_TERMINATING;
            goto Quickie;
        }
    }

    Status = NewSubsystem->ConnectionStatus;
    if (Status != STATUS_SUCCESS)
    {
        if (NT_SUCCESS(Status)) Status = STATUS_UNSUCCESSFUL;
        goto Quickie;
    }

    /* Subsystem is created, resumed, and initialized. Close handles and exit */
    NtClose(ProcessInformation.ThreadHandle);
    Status = STATUS_SUCCESS;
    goto Quickie2;

Quickie:
    if (Subsystem && !SessionRequestSent)
    {
        if (RemoteThread)
            NtDuplicateObject(Subsystem->ProcessHandle, RemoteThread,
                              NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        if (RemoteProcess)
            NtDuplicateObject(Subsystem->ProcessHandle, RemoteProcess,
                              NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
    }
    if (InternalSessionId) SmpDeleteSession(InternalSessionId);
    /* Only the startup transaction that created the leader mapping may
     * detach it. A subsystem failure must not detach another session. */
    /* Since this is the failure path, terminate the subsystem process */
    NtTerminateProcess(ProcessInformation.ProcessHandle, Status);
    NtClose(ProcessInformation.ThreadHandle);

Quickie2:
    /* This is the cleanup path -- first dereference our subsystems */
    RtlEnterCriticalSection(&SmpKnownSubSysLock);
    if (Subsystem) SmpDereferenceSubsystem(Subsystem);
    if (KnownSubsystem) SmpDereferenceSubsystem(KnownSubsystem);

    /* In the failure case, destroy the new subsystem we just created */
    if (!NT_SUCCESS(Status))
    {
        if (!MuSessionId && SmpWindowsSubSysProcess == NewSubsystem->ProcessHandle)
        {
            SmpWindowsSubSysProcess = NULL;
            SmpWindowsSubSysProcessId = NULL;
        }
        if (ProcessId) *ProcessId = NULL;
        NewSubsystem->Terminating = TRUE;
        RemoveEntryList(&NewSubsystem->Entry);
        NtSetEvent(NewSubsystem->Event, NULL);
        SmpDereferenceSubsystem(NewSubsystem);
    }

    /* Finally, we're all done! */
    RtlLeaveCriticalSection(&SmpKnownSubSysLock);
    return Status;
}

NTSTATUS
NTAPI
SmpLoadSubSystemsForMuSession(IN PULONG MuSessionId,
                              OUT PHANDLE ProcessId,
                              IN PUNICODE_STRING InitialCommand)
{
    NTSTATUS Status = STATUS_SUCCESS, Status2;
    PSMP_REGISTRY_VALUE RegEntry;
    UNICODE_STRING DestinationString, NtPath;
    PLIST_ENTRY NextEntry;
    LARGE_INTEGER Timeout;
    PVOID State;

    /* Write a few last registry keys with the boot partition information */
    SmpTranslateSystemPartitionInformation();

    /* Process "SetupExecute" values */
    NextEntry = SmpSetupExecuteList.Flink;
    while (NextEntry != &SmpSetupExecuteList)
    {
        /* Execute each one and move on */
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        SmpExecuteCommand(&RegEntry->Name, 0, NULL, 0);
        NextEntry = NextEntry->Flink;
    }

    /* Now process the subsystems */
    NextEntry = SmpSubSystemList.Flink;
    while (NextEntry != &SmpSubSystemList)
    {
        /* Get the entry and check if this is the special Win32k entry */
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        if (_wcsicmp(RegEntry->Name.Buffer, L"Kmode") == 0)
        {
            /* Translate it */
            if (!RtlDosPathNameToNtPathName_U(RegEntry->Value.Buffer,
                                              &NtPath,
                                              NULL,
                                              NULL))
            {
                Status = STATUS_OBJECT_PATH_SYNTAX_BAD;
                DPRINT1("Failed: %lx\n", Status);
                return Status;
            }
            else
            {
                /* Get the driver privilege */
                Status = SmpAcquirePrivilege(SE_LOAD_DRIVER_PRIVILEGE, &State);
                if (NT_SUCCESS(Status))
                {
                    /* Create the new session */
                    ASSERT(AttachedSessionId == -1);
                    Status = NtSetSystemInformation(SystemSessionCreate,
                                                    MuSessionId,
                                                    sizeof(*MuSessionId));
                    if (!NT_SUCCESS(Status))
                    {
                        DPRINT1("SMSS: Session space creation failed\n");
                        SmpReleasePrivilege(State);
                        RtlFreeHeap(RtlGetProcessHeap(), 0, NtPath.Buffer);
                        return Status;
                    }
                    AttachedSessionId = *MuSessionId;

                    /*
                     * Start Win32k.sys on this session. Use a hardcoded value
                     * instead of the Kmode one...
                     */
                    RtlInitUnicodeString(&DestinationString,
                                         DEFAULT_KMODE_SUBSYSTEM);
                    Status = NtSetSystemInformation(SystemExtendServiceTableInformation,
                                                    &DestinationString,
                                                    sizeof(DestinationString));
                    RtlFreeHeap(RtlGetProcessHeap(), 0, NtPath.Buffer);
                    if (!NT_SUCCESS(Status))
                    {
                        Status2 = NtSetSystemInformation(SystemSessionDetach,
                                                         &AttachedSessionId,
                                                         sizeof(AttachedSessionId));
                        if (NT_SUCCESS(Status2)) AttachedSessionId = -1;
                        SmpReleasePrivilege(State);
                        DPRINT1("SMSS: Load of WIN32K failed.\n");
                        return Status;
                    }
                    SmpReleasePrivilege(State);
                }
                else
                {
                    RtlFreeHeap(RtlGetProcessHeap(), 0, NtPath.Buffer);
                    return Status;
                }
            }
        }

        /* Next entry */
        NextEntry = NextEntry->Flink;
    }

    /* Now parse the required subsystem list */
    NextEntry = SmpSubSystemsToLoad.Flink;
    while (NextEntry != &SmpSubSystemsToLoad)
    {
        /* Get each entry and check if it's the internal debug or not */
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        if (_wcsicmp(RegEntry->Name.Buffer, L"Debug") == 0)
        {
            /* Load the internal debug system */
            Status = SmpExecuteCommand(&RegEntry->Value,
                                       *MuSessionId,
                                       ProcessId,
                                       SMP_DEBUG_FLAG | SMP_SUBSYSTEM_FLAG);
        }
        else
        {
            /* Load the required subsystem */
            Status = SmpExecuteCommand(&RegEntry->Value,
                                       *MuSessionId,
                                       ProcessId,
                                       SMP_SUBSYSTEM_FLAG);
        }
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SMSS: Subsystem execute failed (%wZ)\n", &RegEntry->Value);
            return Status;
        }

        /* Move to the next entry */
        NextEntry = NextEntry->Flink;
    }

    /* Process the "Execute" list now */
    NextEntry = SmpExecuteList.Blink;
    if (NextEntry != &SmpExecuteList)
    {
        /* Get the custom initial command */
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);

        /* Write the initial command and wait for 5 seconds (why??!) */
        *InitialCommand = RegEntry->Name;
        Timeout.QuadPart = -50000000;
        NtDelayExecution(FALSE, &Timeout);
    }
    else
    {
        /* Use the default initial command (Winlogon) */
        RtlInitUnicodeString(InitialCommand, DEFAULT_INITIAL_COMMAND);
        InitialCommandBuffer[0] = UNICODE_NULL;

        /* Check if there is a debugger for it */
        Status2 = LdrQueryImageFileExecutionOptions(InitialCommand,
                                                    L"Debugger",
                                                    REG_SZ,
                                                    InitialCommandBuffer,
                                                    sizeof(InitialCommandBuffer) -
                                                    InitialCommand->Length,
                                                    NULL);
        if ((NT_SUCCESS(Status2)) && (InitialCommandBuffer[0]))
        {
            /* Set up the debugger string */
            RtlStringCbCatW(InitialCommandBuffer, sizeof(InitialCommandBuffer), L" ");
            RtlStringCbCatW(InitialCommandBuffer, sizeof(InitialCommandBuffer), InitialCommand->Buffer);
            RtlInitUnicodeString(InitialCommand, InitialCommandBuffer);
        }
    }

    /* Finally check if there was a custom initial command */
    NextEntry = SmpExecuteList.Flink;
    while (NextEntry != &SmpExecuteList)
    {
        /* Execute each one */
        RegEntry = CONTAINING_RECORD(NextEntry, SMP_REGISTRY_VALUE, Entry);
        SmpExecuteCommand(&RegEntry->Name, *MuSessionId, NULL, 0);
        NextEntry = NextEntry->Flink;
    }

    /* Return status */
    return Status;
}


/* A nonblocking gate is essential: a simultaneous LPC request must not
 * occupy the other SM worker needed for CSRSS's callback connection. */
volatile LONG SmpInteractiveStartupEnabled;
static volatile LONG SmpInteractiveStartupBusy;

NTSTATUS
SmpStartInteractiveSession(OUT PULONG SessionId,
                           OUT PHANDLE CsrPid,
                           OUT PHANDLE WinlogonPid)
{
    NTSTATUS Status, DetachStatus;
    PVOID PrivilegeState = NULL;
    ULONG Id = MAXULONG;
    HANDLE Csr = NULL, Winlogon = NULL, WinlogonProcess = NULL;
    PLIST_ENTRY Link;
    PSMP_REGISTRY_VALUE Windows = NULL;
    PSMP_SUBSYSTEM Subsystem;
    UNICODE_STRING InitialCommand;
    RC95_SESSION_IMAGE_PREPARE Request = {
        sizeof(Request), RC95_SESSION_VERSION, 0, 0
    };

    *SessionId = MAXULONG;
    *CsrPid = *WinlogonPid = NULL;
    if (!InterlockedCompareExchange(&SmpInteractiveStartupEnabled, 0, 0) ||
        InterlockedCompareExchange(&SmpInteractiveStartupBusy, 1, 0))
        return STATUS_DEVICE_BUSY;

    if (AttachedSessionId != MAXULONG)
    {
        Status = STATUS_DEVICE_BUSY;
        goto Done;
    }
    for (Link = SmpSubSystemsToLoad.Flink; Link != &SmpSubSystemsToLoad; Link = Link->Flink)
    {
        PSMP_REGISTRY_VALUE Entry = CONTAINING_RECORD(Link, SMP_REGISTRY_VALUE, Entry);
        if (_wcsicmp(Entry->Name.Buffer, L"Windows") == 0)
        {
            Windows = Entry;
            break;
        }
    }
    if (!Windows)
    {
        Status = STATUS_NOT_FOUND;
        goto Done;
    }

    Status = SmpAcquirePrivilege(SE_LOAD_DRIVER_PRIVILEGE, &PrivilegeState);
    if (!NT_SUCCESS(Status)) goto Done;
    Status = NtSetSystemInformation(SystemSessionCreate, &Id, sizeof(Id));
    if (!NT_SUCCESS(Status)) goto Done;
    AttachedSessionId = Id;
    if (!Id)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Detach;
    }

    Request.SessionId = Id;
    Status = NtSetSystemInformation((SYSTEM_INFORMATION_CLASS)RC95_SYSTEM_SESSION_PREPARE_WIN32K,
                                    &Request, sizeof(Request));
    if (!NT_SUCCESS(Status)) goto Detach;
    Request.Flags = RC95_SESSION_IMAGE_INITIALIZE;
    Status = NtSetSystemInformation((SYSTEM_INFORMATION_CLASS)RC95_SYSTEM_SESSION_PREPARE_WIN32K,
                                    &Request, sizeof(Request));
    if (!NT_SUCCESS(Status)) goto Detach;

    /* Start only Windows, never replay BootExecute/SetupExecute/Execute. */
    Status = SmpExecuteCommand(&Windows->Value, Id, &Csr, SMP_SUBSYSTEM_FLAG);
    if (NT_SUCCESS(Status) && !Csr) Status = STATUS_INVALID_DEVICE_STATE;

    /* Session membership is inherited at creation time, not assignable later.
     * Retain the leader mapping until BOTH children have been created. */
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&InitialCommand, DEFAULT_INITIAL_COMMAND);
        Status = SmpExecuteInitialCommand(Id, &InitialCommand, &WinlogonProcess, &Winlogon);
    }

Detach:
    DetachStatus = NtSetSystemInformation(SystemSessionDetach, &Id, sizeof(Id));
    if (NT_SUCCESS(DetachStatus)) AttachedSessionId = MAXULONG;
    else if (NT_SUCCESS(Status)) Status = DetachStatus;

    if (!NT_SUCCESS(Status))
    {
        if (WinlogonProcess) NtTerminateProcess(WinlogonProcess, Status);
        /* Target by the tracked subsystem, not an untrusted/reused PID. */
        if (Csr)
        {
            Subsystem = SmpLocateKnownSubSysByType(Id, IMAGE_SUBSYSTEM_WINDOWS_GUI);
            if (Subsystem)
            {
                NtTerminateProcess(Subsystem->ProcessHandle, Status);
                SmpDereferenceSubsystem(Subsystem);
            }
        }
        goto Done;
    }

    *SessionId = Id;
    *CsrPid = Csr;
    *WinlogonPid = Winlogon;

Done:
    if (WinlogonProcess) NtClose(WinlogonProcess);
    if (PrivilegeState) SmpReleasePrivilege(PrivilegeState);
    InterlockedExchange(&SmpInteractiveStartupBusy, 0);
    return Status;
}
