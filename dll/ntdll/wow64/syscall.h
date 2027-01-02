/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    RC95 x86 service ordinal to private marshalling operation
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_SYSCALL_H
#define RC95_WOW64_SYSCALL_H
#include <reactos/rc95wow64.h>
/* Match our own generated x86 NTDLL stubs, not undocumented Windows numbers. */
enum
{
#define SVC_(name, arguments) WowX86Nt##name,
#include "../../../ntoskrnl/include/sysfuncs.h"
#undef SVC_
    WowX86ServiceCount
};

RC95_WOW64_INLINE unsigned WowX86Service(unsigned Number)
{
    switch (Number)
    {
        case WowX86NtClose: return Rc95Wow64Close;
        case WowX86NtReadVirtualMemory: return Rc95Wow64ReadMemory;
        case WowX86NtWriteVirtualMemory: return Rc95Wow64WriteMemory;
        case WowX86NtAllocateVirtualMemory: return Rc95Wow64AllocateMemory;
        case WowX86NtFreeVirtualMemory: return Rc95Wow64FreeMemory;
        case WowX86NtProtectVirtualMemory: return Rc95Wow64ProtectMemory;
        case WowX86NtQueryVirtualMemory: return Rc95Wow64QueryVirtualMemory;
        case WowX86NtQueryInformationProcess: return Rc95Wow64QueryInformationProcess;
        case WowX86NtWaitForSingleObject: return Rc95Wow64Wait;
        case WowX86NtDelayExecution: return Rc95Wow64DelayExecution;
        case WowX86NtCreateSection: return Rc95Wow64CreateSection;
        case WowX86NtOpenSection: return Rc95Wow64OpenSection;
        case WowX86NtMapViewOfSection: return Rc95Wow64MapSection;
        case WowX86NtUnmapViewOfSection: return Rc95Wow64UnmapSection;
        case WowX86NtOpenFile: return Rc95Wow64OpenFile;
        case WowX86NtCreateFile: return Rc95Wow64CreateFile;
        case WowX86NtReadFile: return Rc95Wow64ReadFile;
        case WowX86NtWriteFile: return Rc95Wow64WriteFile;
        case WowX86NtOpenKey: return Rc95Wow64OpenKey;
        case WowX86NtCreateKey: return Rc95Wow64CreateKey;
        case WowX86NtQueryValueKey: return Rc95Wow64QueryValueKey;
        case WowX86NtSetValueKey: return Rc95Wow64SetValueKey;
        case WowX86NtDeleteValueKey: return Rc95Wow64DeleteValueKey;
        case WowX86NtDeleteKey: return Rc95Wow64DeleteKey;
        case WowX86NtAlpcCreatePort: return Rc95Wow64AlpcCreate;
        case WowX86NtAlpcConnectPort: return Rc95Wow64AlpcConnect;
        case WowX86NtAlpcAcceptConnectPort: return Rc95Wow64AlpcAccept;
        case WowX86NtAlpcSendWaitReceivePort: return Rc95Wow64AlpcSendReceive;
        case WowX86NtAlpcDisconnectPort: return Rc95Wow64AlpcDisconnect;
        case WowX86NtAlpcCancelMessage: return Rc95Wow64AlpcCancel;
        case WowX86NtAlpcQueryInformation: return Rc95Wow64AlpcQueryPort;
        case WowX86NtAlpcSetInformation: return Rc95Wow64AlpcSetPort;
        case WowX86NtAlpcCreatePortSection: return Rc95Wow64AlpcCreateSection;
        case WowX86NtAlpcDeletePortSection: return Rc95Wow64AlpcDeleteSection;
        case WowX86NtAlpcImpersonateClientOfPort: return Rc95Wow64AlpcImpersonate;
        case WowX86NtAlpcOpenSenderProcess: return Rc95Wow64AlpcOpenSenderProcess;
        case WowX86NtAlpcOpenSenderThread: return Rc95Wow64AlpcOpenSenderThread;
        case WowX86NtAlpcQueryInformationMessage: return Rc95Wow64AlpcQueryMessage;
        case WowX86NtAlpcCreateResourceReserve: return Rc95Wow64AlpcCreateReserve;
        case WowX86NtAlpcDeleteResourceReserve: return Rc95Wow64AlpcDeleteReserve;
        case WowX86NtSetInformationFile: return Rc95Wow64SetInformationFile;
        case WowX86NtQueueApcThread: return Rc95Wow64QueueApcThread;
        case WowX86NtTestAlert: return Rc95Wow64TestAlert;
        case WowX86NtDeviceIoControlFile: return Rc95Wow64DeviceIoControl;
        case WowX86NtFsControlFile: return Rc95Wow64FsControl;
        case WowX86NtCancelIoFileEx: return Rc95Wow64CancelIoFileEx;
        case WowX86NtRc95AlpcOpenPortSection: return Rc95Wow64AlpcOpenPortSection;
        case WowX86NtRc95AlpcOfferHandle: return Rc95Wow64AlpcOfferHandle;
        case WowX86NtRc95AlpcRedeemHandle: return Rc95Wow64AlpcRedeemHandle;
        case WowX86NtRc95AlpcRevokeHandle: return Rc95Wow64AlpcRevokeHandle;
        case WowX86NtRc95AlpcOfferSection: return Rc95Wow64AlpcOfferSection;
        case WowX86NtRc95AlpcRevokeSecurity: return Rc95Wow64AlpcRevokeSecurity;
        case WowX86NtRc95AlpcAckCompletion: return Rc95Wow64AlpcAckCompletion;
        case WowX86NtDuplicateObject: return Rc95Wow64DuplicateObject;
        case WowX86NtCancelIoFile: return Rc95Wow64CancelIoFile;
        case WowX86NtCreateEvent: return Rc95Wow64CreateEvent;
        case WowX86NtOpenEvent: return Rc95Wow64OpenEvent;
        case WowX86NtSetEvent: return Rc95Wow64SetEvent;
        case WowX86NtResetEvent: return Rc95Wow64ResetEvent;
        case WowX86NtClearEvent: return Rc95Wow64ClearEvent;
        case WowX86NtQueryEvent: return Rc95Wow64QueryEvent;
        case WowX86NtCreateSemaphore: return Rc95Wow64CreateSemaphore;
        case WowX86NtOpenSemaphore: return Rc95Wow64OpenSemaphore;
        case WowX86NtReleaseSemaphore: return Rc95Wow64ReleaseSemaphore;
        case WowX86NtQuerySemaphore: return Rc95Wow64QuerySemaphore;
        case WowX86NtWaitForMultipleObjects: return Rc95Wow64WaitMultiple;
        case WowX86NtCreateIoCompletion: return Rc95Wow64CreateIoCompletion;
        case WowX86NtOpenIoCompletion: return Rc95Wow64OpenIoCompletion;
        case WowX86NtQueryIoCompletion: return Rc95Wow64QueryIoCompletion;
        case WowX86NtSetIoCompletion: return Rc95Wow64SetIoCompletion;
        case WowX86NtRemoveIoCompletion: return Rc95Wow64RemoveIoCompletion;
        case WowX86NtWaitForMultipleObjects32: return Rc95Wow64WaitMultiple;
        case WowX86NtRc95AlpcSendWithGrant: return Rc95Wow64AlpcSendWithGrant;
        case WowX86NtRc95AlpcQueryCompletions: return Rc95Wow64AlpcQueryCompletions;
        case WowX86NtRc95AlpcAckCompletions: return Rc95Wow64AlpcAckCompletions;
        case WowX86NtRc95AlpcCreateCompletionSnapshot: return Rc95Wow64AlpcCreateCompletionSnapshot;
        case WowX86NtQueryInformationFile: return Rc95Wow64QueryInformationFile;
        case WowX86NtQueryVolumeInformationFile: return Rc95Wow64QueryVolumeInformationFile;
        case WowX86NtQueryDirectoryFile: return Rc95Wow64QueryDirectoryFile;
        case WowX86NtEnumerateKey: return Rc95Wow64EnumerateKey;
        case WowX86NtEnumerateValueKey: return Rc95Wow64EnumerateValueKey;
        case WowX86NtQueryKey: return Rc95Wow64QueryKey;
        case WowX86NtFlushBuffersFile: return Rc95Wow64FlushBuffersFile;
        case WowX86NtRc95AlpcOpenCompletionList: return Rc95Wow64AlpcOpenCompletionList;
        case WowX86NtOpenProcess: return Rc95Wow64OpenProcess;
        case WowX86NtOpenThread: return Rc95Wow64OpenThread;
        case WowX86NtQueryInformationThread: return Rc95Wow64QueryInformationThread;
        case WowX86NtRc95AlpcQueryPortSection: return Rc95Wow64AlpcQueryPortSection;
        case WowX86NtRc95AlpcRevokeRequestCapabilities: return Rc95Wow64AlpcRevokeRequestCapabilities;
        case WowX86NtRc95AlpcCloseCompletionList: return Rc95Wow64AlpcCloseCompletionList;
        case WowX86NtRc95AlpcMapSectionView: return Rc95Wow64AlpcMapSectionView;
        case WowX86NtRc95AlpcQuerySectionView: return Rc95Wow64AlpcQuerySectionView;
        case WowX86NtRc95AlpcDeleteSectionView: return Rc95Wow64AlpcDeleteSectionView;
        case WowX86NtRc95AlpcCreateSecurityContext: return Rc95Wow64AlpcCreateSecurityContext;
        case WowX86NtRc95AlpcQuerySecurityContext: return Rc95Wow64AlpcQuerySecurityContext;
        case WowX86NtRc95AlpcRevokeSecurityContext: return Rc95Wow64AlpcRevokeSecurityContext;
        case WowX86NtRc95AlpcDeleteSecurityContext: return Rc95Wow64AlpcDeleteSecurityContext;
        case WowX86NtRc95AlpcSendWithSecurity: return Rc95Wow64AlpcSendWithSecurity;
        case WowX86NtRc95AlpcAcceptSectionGrant: return Rc95Wow64AlpcAcceptSectionGrant;
        case WowX86NtCreateMutant: return Rc95Wow64CreateMutant;
        case WowX86NtOpenMutant: return Rc95Wow64OpenMutant;
        case WowX86NtQueryMutant: return Rc95Wow64QueryMutant;
        case WowX86NtReleaseMutant: return Rc95Wow64ReleaseMutant;
        case WowX86NtCreateTimer: return Rc95Wow64CreateTimer;
        case WowX86NtOpenTimer: return Rc95Wow64OpenTimer;
        case WowX86NtQueryTimer: return Rc95Wow64QueryTimer;
        case WowX86NtSetTimer: return Rc95Wow64SetTimer;
        case WowX86NtCancelTimer: return Rc95Wow64CancelTimer;
        case WowX86NtSignalAndWaitForSingleObject: return Rc95Wow64SignalAndWait;
        case WowX86NtQuerySystemTime: return Rc95Wow64QuerySystemTime;
        case WowX86NtQueryPerformanceCounter: return Rc95Wow64QueryPerformanceCounter;
        case WowX86NtQueryTimerResolution: return Rc95Wow64QueryTimerResolution;
        case WowX86NtSetTimerResolution: return Rc95Wow64SetTimerResolution;
        case WowX86NtYieldExecution: return Rc95Wow64YieldExecution;
        case WowX86NtFlushInstructionCache: return Rc95Wow64FlushInstructionCache;
        case WowX86NtFlushVirtualMemory: return Rc95Wow64FlushVirtualMemory;
        case WowX86NtLockVirtualMemory: return Rc95Wow64LockVirtualMemory;
        case WowX86NtUnlockVirtualMemory: return Rc95Wow64UnlockVirtualMemory;
        case WowX86NtQuerySection: return Rc95Wow64QuerySection;
        case WowX86NtSuspendThread: return Rc95Wow64SuspendThread;
        case WowX86NtResumeThread: return Rc95Wow64ResumeThread;
        case WowX86NtSetInformationThread: return Rc95Wow64SetInformationThread;
        case WowX86NtSetInformationProcess: return Rc95Wow64SetInformationProcess;
        case WowX86NtGetContextThread: return Rc95Wow64GetContextThread;
        case WowX86NtSetContextThread: return Rc95Wow64SetContextThread;
        default: return 0;
    }
}
#endif
