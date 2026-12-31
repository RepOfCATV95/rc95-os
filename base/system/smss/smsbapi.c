/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/smsbapi.c
 * PURPOSE:         Main SMSS Code
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES *******************************************************************/

#include "smss.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#if DBG
const PCSTR SmpSubSystemNames[] =
{
    "Unknown",
    "Native",
    "Windows GUI",
    "Windows CUI",
    NULL,
    "OS/2 CUI",
    NULL,
    "Posix CUI"
};
#endif

/* FUNCTIONS ******************************************************************/

NTSTATUS
NTAPI
SmpSbCreateSession(IN PVOID Reserved,
                   IN PSMP_SUBSYSTEM OtherSubsystem,
                   IN PRTL_USER_PROCESS_INFORMATION ProcessInformation,
                   IN ULONG DbgSessionId,
                   IN PCLIENT_ID DbgUiClientId)
{
    NTSTATUS Status;
    ULONG SubSystemType = ProcessInformation->ImageInformation.SubSystemType;
    ULONG MuSessionId;
    ULONG SessionId = 0;
    HANDLE RemoteProcess = NULL, RemoteThread = NULL;
    BOOLEAN Sent = FALSE;
    PSMP_SUBSYSTEM KnownSubsys;
    SB_API_MSG SbApiMsg = {0};
    PSB_CREATE_SESSION_MSG CreateSessionMsg = &SbApiMsg.u.CreateSession;

    /* Write out the create session message including its initial process */
    CreateSessionMsg->ProcessInfo = *ProcessInformation;
    CreateSessionMsg->DbgSessionId = DbgSessionId;
    if (DbgUiClientId)
    {
        CreateSessionMsg->DbgUiClientId = *DbgUiClientId;
    }
    else
    {
        CreateSessionMsg->DbgUiClientId.UniqueThread = NULL;
        CreateSessionMsg->DbgUiClientId.UniqueProcess = NULL;
    }

    /* Find a subsystem responsible for this session */
    Status = SmpGetProcessMuSessionId(ProcessInformation->ProcessHandle, &MuSessionId);
    if (!NT_SUCCESS(Status) || !SmpCheckDuplicateMuSessionId(MuSessionId))
    {
        if (NT_SUCCESS(Status)) Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Finish;
    }

    /* Retain the original handles until the request has actually completed,
     * so a failed handoff cannot leave a suspended process behind. */
    KnownSubsys = SmpLocateKnownSubSysByType(MuSessionId, SubSystemType);
    if (KnownSubsys)
    {
        if (KnownSubsys->ConnectionStatus != STATUS_SUCCESS || !KnownSubsys->SbApiPort)
        {
            Status = STATUS_DEVICE_NOT_READY;
            goto ReleaseSubsystem;
        }
        Status = SmpAllocateSessionId(KnownSubsys, OtherSubsystem, &SessionId);
        if (!NT_SUCCESS(Status)) goto ReleaseSubsystem;

        Status = NtDuplicateObject(NtCurrentProcess(),
                                   ProcessInformation->ProcessHandle,
                                   KnownSubsys->ProcessHandle,
                                   &RemoteProcess,
                                   PROCESS_ALL_ACCESS, 0, 0);
        if (!NT_SUCCESS(Status)) goto ReleaseSubsystem;

        Status = NtDuplicateObject(NtCurrentProcess(),
                                   ProcessInformation->ThreadHandle,
                                   KnownSubsys->ProcessHandle,
                                   &RemoteThread,
                                   THREAD_ALL_ACCESS, 0, 0);
        if (!NT_SUCCESS(Status)) goto ReleaseSubsystem;

        CreateSessionMsg->ProcessInfo.ProcessHandle = RemoteProcess;
        CreateSessionMsg->ProcessInfo.ThreadHandle = RemoteThread;
        CreateSessionMsg->SessionId = SessionId;
        SbApiMsg.ApiNumber = SbpCreateSession;
        SbApiMsg.h.u2.ZeroInit = 0;
        SbApiMsg.h.u1.s1.DataLength = sizeof(SB_CREATE_SESSION_MSG) + 8;
        SbApiMsg.h.u1.s1.TotalLength = sizeof(SbApiMsg);

        /* Once submitted, only the receiving subsystem may release its
         * copies: a failed reply does not prove that it never saw them. */
        Sent = TRUE;
        Status = NtRequestWaitReplyPort(KnownSubsys->SbApiPort,
                                        &SbApiMsg.h, &SbApiMsg.h);
        if (NT_SUCCESS(Status)) Status = SbApiMsg.ReturnValue;

ReleaseSubsystem:
        if (!Sent)
        {
            if (RemoteThread)
                NtDuplicateObject(KnownSubsys->ProcessHandle, RemoteThread,
                                  NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
            if (RemoteProcess)
                NtDuplicateObject(KnownSubsys->ProcessHandle, RemoteProcess,
                                  NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        }
        if (!NT_SUCCESS(Status) && SessionId)
            SmpDeleteSession(SessionId);
        SmpDereferenceSubsystem(KnownSubsys);
        goto Finish;
    }

    /* If we don't yet have a subsystem, only native images can be launched */
    if (SubSystemType != IMAGE_SUBSYSTEM_NATIVE)
    {
        /* Fail */
#if DBG
        PCSTR SubSysName = NULL;
        CHAR SubSysTypeName[sizeof("Type 0x")+8];

        if (SubSystemType < RTL_NUMBER_OF(SmpSubSystemNames))
            SubSysName = SmpSubSystemNames[SubSystemType];
        if (!SubSysName)
        {
            SubSysName = SubSysTypeName;
            sprintf(SubSysTypeName, "Type 0x%08lx", SubSystemType);
        }
        DPRINT1("SMSS: %s SubSystem not found (either not started or destroyed).\n", SubSysName);
#endif
        Status = STATUS_UNSUCCESSFUL;
        goto Finish;
    }

#if 0
    /*
     * This code is part of the LPC-based legacy debugging support for native
     * applications, implemented with the debug client interface (DbgUi) and
     * debug subsystem (DbgSs). It is now vestigial since WinXP+ and is here
     * for informational purposes only.
     */
    if ((*(ULONGLONG)&CreateSessionMsg.DbgUiClientId) && SmpDbgSsLoaded)
    {
        Process = RtlAllocateHeap(SmpHeap, SmBaseTag, sizeof(SMP_PROCESS));
        if (!Process)
        {
            DPRINT1("Unable to initialize debugging for Native App %lx.%lx -- out of memory\n",
                    ProcessInformation->ClientId.UniqueProcess,
                    ProcessInformation->ClientId.UniqueThread);
            NtClose(ProcessInformation->ProcessHandle);
            NtClose(ProcessInformation->ThreadHandle);
            return STATUS_NO_MEMORY;
        }

        Process->DbgUiClientId = CreateSessionMsg->DbgUiClientId;
        Process->ClientId = ProcessInformation->ClientId;
        InsertHeadList(&NativeProcessList, &Process->Entry);
        DPRINT1("Native Debug App %lx.%lx\n",
                Process->ClientId.UniqueProcess,
                Process->ClientId.UniqueThread);

        Status = NtSetInformationProcess(ProcessInformation->ProcessHandle,
                                         ProcessDebugPort,
                                         &SmpDebugPort,
                                         sizeof(SmpDebugPort));
        ASSERT(NT_SUCCESS(Status));
    }
#endif

    /* This is a native application being started as the initial command */
    DPRINT("Subsystem active, starting thread\n");
    Status = NtResumeThread(ProcessInformation->ThreadHandle, NULL);

Finish:
    if (!NT_SUCCESS(Status))
        NtTerminateProcess(ProcessInformation->ProcessHandle, Status);
    NtClose(ProcessInformation->ThreadHandle);
    NtClose(ProcessInformation->ProcessHandle);
    ProcessInformation->ThreadHandle = ProcessInformation->ProcessHandle = NULL;
    return Status;
}
