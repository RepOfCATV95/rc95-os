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
        case WowX86NtCancelIoFile: return Rc95Wow64CancelIoFile;
        default: return 0;
    }
}
#endif
