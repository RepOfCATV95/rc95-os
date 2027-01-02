/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Restricted x86 stdcall import-to-gateway veneers
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_IMPORTS_H
#define RC95_WOW64_IMPORTS_H
#include "gate.h"
#include "fls.h"

#define WOW_IMPORT_STUB_SIZE 40u /* largest (alertable) veneer */
#define WOW_IMPORT_SMALL_SIZE 24u
#define WOW_IMPORT_EXTRA_BYTES (6u * (WOW_IMPORT_STUB_SIZE - WOW_IMPORT_SMALL_SIZE))
#define WOW_IMPORT_LONG_EXTRA ((Rc95Wow64LastOperation > 127 ? Rc95Wow64LastOperation - 127 : 0) * 4u)
typedef struct { const char *Module, *Name; unsigned Operation; } WOW_IMPORT;
static const WOW_IMPORT WowImports[] = {
    {"ntdll.dll", "NtClose", Rc95Wow64Close},
    {"ntdll.dll", "NtReadVirtualMemory", Rc95Wow64ReadMemory},
    {"ntdll.dll", "NtWriteVirtualMemory", Rc95Wow64WriteMemory},
    {"ntdll.dll", "NtAllocateVirtualMemory", Rc95Wow64AllocateMemory},
    {"ntdll.dll", "NtFreeVirtualMemory", Rc95Wow64FreeMemory},
    {"ntdll.dll", "NtProtectVirtualMemory", Rc95Wow64ProtectMemory},
    {"ntdll.dll", "NtQueryVirtualMemory", Rc95Wow64QueryVirtualMemory},
    {"ntdll.dll", "NtQueryInformationProcess", Rc95Wow64QueryInformationProcess},
    {"ntdll.dll", "NtWaitForSingleObject", Rc95Wow64Wait},
    {"ntdll.dll", "NtDelayExecution", Rc95Wow64DelayExecution},
    {"ntdll.dll", "NtCreateSection", Rc95Wow64CreateSection},
    {"ntdll.dll", "NtOpenSection", Rc95Wow64OpenSection},
    {"ntdll.dll", "NtMapViewOfSection", Rc95Wow64MapSection},
    {"ntdll.dll", "NtUnmapViewOfSection", Rc95Wow64UnmapSection},
    {"ntdll.dll", "NtOpenFile", Rc95Wow64OpenFile},
    {"ntdll.dll", "NtCreateFile", Rc95Wow64CreateFile},
    {"ntdll.dll", "NtReadFile", Rc95Wow64ReadFile},
    {"ntdll.dll", "NtWriteFile", Rc95Wow64WriteFile},
    {"ntdll.dll", "NtOpenKey", Rc95Wow64OpenKey},
    {"ntdll.dll", "NtCreateKey", Rc95Wow64CreateKey},
    {"ntdll.dll", "NtQueryValueKey", Rc95Wow64QueryValueKey},
    {"ntdll.dll", "NtSetValueKey", Rc95Wow64SetValueKey},
    {"ntdll.dll", "NtDeleteValueKey", Rc95Wow64DeleteValueKey},
    {"ntdll.dll", "NtDeleteKey", Rc95Wow64DeleteKey},
    {"ntdll.dll", "RtlWow64EnableFsRedirectionEx", Rc95Wow64FsRedirection},
    {"ntdll.dll", "NtAlpcCreatePort", Rc95Wow64AlpcCreate},
    {"ntdll.dll", "NtAlpcConnectPort", Rc95Wow64AlpcConnect},
    {"ntdll.dll", "NtAlpcAcceptConnectPort", Rc95Wow64AlpcAccept},
    {"ntdll.dll", "NtAlpcSendWaitReceivePort", Rc95Wow64AlpcSendReceive},
    {"ntdll.dll", "NtAlpcDisconnectPort", Rc95Wow64AlpcDisconnect},
    {"ntdll.dll", "NtAlpcCancelMessage", Rc95Wow64AlpcCancel},
    {"ntdll.dll", "NtAlpcQueryInformation", Rc95Wow64AlpcQueryPort},
    {"ntdll.dll", "NtAlpcSetInformation", Rc95Wow64AlpcSetPort},
    {"ntdll.dll", "NtAlpcCreatePortSection", Rc95Wow64AlpcCreateSection},
    {"ntdll.dll", "NtAlpcDeletePortSection", Rc95Wow64AlpcDeleteSection},
    {"ntdll.dll", "NtAlpcImpersonateClientOfPort", Rc95Wow64AlpcImpersonate},
    {"ntdll.dll", "NtAlpcOpenSenderProcess", Rc95Wow64AlpcOpenSenderProcess},
    {"ntdll.dll", "NtAlpcOpenSenderThread", Rc95Wow64AlpcOpenSenderThread},
    {"ntdll.dll", "NtAlpcQueryInformationMessage", Rc95Wow64AlpcQueryMessage},
    {"ntdll.dll", "NtAlpcCreateResourceReserve", Rc95Wow64AlpcCreateReserve},
    {"ntdll.dll", "NtAlpcDeleteResourceReserve", Rc95Wow64AlpcDeleteReserve},
    {"ntdll.dll", "NtCancelIoFile", Rc95Wow64CancelIoFile},
    {"kernel32.dll", "GetLastError", Rc95Wow64GetLastError},
    {"kernel32.dll", "SetLastError", Rc95Wow64SetLastError},
    {"kernel32.dll", "GetCurrentProcess", Rc95Wow64GetCurrentProcess},
    {"kernel32.dll", "GetCurrentThread", Rc95Wow64GetCurrentThread},
    {"kernel32.dll", "GetCurrentProcessId", Rc95Wow64GetCurrentProcessId},
    {"kernel32.dll", "GetCurrentThreadId", Rc95Wow64GetCurrentThreadId},
    {"kernel32.dll", "GetProcessHeap", Rc95Wow64GetProcessHeap},
    {"kernel32.dll", "HeapAlloc", Rc95Wow64WinHeapAlloc},
    {"kernel32.dll", "HeapFree", Rc95Wow64WinHeapFree},
    {"kernel32.dll", "HeapReAlloc", Rc95Wow64WinHeapReAlloc},
    {"kernel32.dll", "HeapSize", Rc95Wow64WinHeapSize},
    {"kernel32.dll", "TlsAlloc", Rc95Wow64TlsAlloc},
    {"kernel32.dll", "TlsFree", Rc95Wow64TlsFree},
    {"kernel32.dll", "TlsGetValue", Rc95Wow64TlsGetValue},
    {"kernel32.dll", "TlsSetValue", Rc95Wow64TlsSetValue},
    {"kernel32.dll", "GetCommandLineW", Rc95Wow64GetCommandLineW},
    {"kernel32.dll", "GetModuleHandleW", Rc95Wow64GetModuleHandleW},
    {"kernel32.dll", "GetStdHandle", Rc95Wow64GetStdHandle},
    {"kernel32.dll", "CloseHandle", Rc95Wow64WinCloseHandle},
    {"kernel32.dll", "Sleep", Rc95Wow64Sleep},
    {"kernel32.dll", "WaitForSingleObject", Rc95Wow64WinWait},
    {"kernel32.dll", "CreateThread", Rc95Wow64CreateThread},
    {"kernel32.dll", "Wow64DisableWow64FsRedirection", Rc95Wow64DisableFsRedirection},
    {"kernel32.dll", "Wow64RevertWow64FsRedirection", Rc95Wow64RevertFsRedirection},
    {"user32.dll", "GetSystemMetrics", Rc95Wow64GetSystemMetrics},
    {"user32.dll", "GetDC", Rc95Wow64GetDC},
    {"user32.dll", "ReleaseDC", Rc95Wow64ReleaseDC},
    {"gdi32.dll", "GetDeviceCaps", Rc95Wow64GetDeviceCaps},
    {"gdi32.dll", "GetStockObject", Rc95Wow64GetStockObject},
    {"gdi32.dll", "DeleteObject", Rc95Wow64DeleteObject},
    {"gdi32.dll", "GetPixel", Rc95Wow64GetPixel},
    {"kernel32.dll", "QueueUserAPC", Rc95Wow64QueueUserApc},
    {"kernel32.dll", "SleepEx", Rc95Wow64SleepEx},
    {"kernel32.dll", "WaitForSingleObjectEx", Rc95Wow64WaitEx},
    {"kernel32.dll", "ReadFile", Rc95Wow64WinReadFile},
    {"kernel32.dll", "WriteFile", Rc95Wow64WinWriteFile},
    {"kernel32.dll", "GetOverlappedResult", Rc95Wow64GetOverlappedResult},
    {"user32.dll", "MessageBoxW", Rc95Wow64MessageBoxW},
    {"kernel32.dll", "IsWow64Process", Rc95Wow64IsWow64Process},
    {"kernel32.dll", "FlsAlloc", Rc95Wow64FlsAlloc},
    {"kernel32.dll", "FlsGetValue", Rc95Wow64FlsGetValue},
    {"kernel32.dll", "FlsSetValue", Rc95Wow64FlsSetValue},
    {"kernel32.dll", "FlsFree", Rc95Wow64FlsFree},
    {"ntdll.dll", "NtCreateEvent", Rc95Wow64CreateEvent},
    {"ntdll.dll", "NtOpenEvent", Rc95Wow64OpenEvent},
    {"ntdll.dll", "NtSetEvent", Rc95Wow64SetEvent},
    {"ntdll.dll", "NtResetEvent", Rc95Wow64ResetEvent},
    {"ntdll.dll", "NtClearEvent", Rc95Wow64ClearEvent},
    {"ntdll.dll", "NtQueryEvent", Rc95Wow64QueryEvent},
    {"ntdll.dll", "NtCreateSemaphore", Rc95Wow64CreateSemaphore},
    {"ntdll.dll", "NtOpenSemaphore", Rc95Wow64OpenSemaphore},
    {"ntdll.dll", "NtReleaseSemaphore", Rc95Wow64ReleaseSemaphore},
    {"ntdll.dll", "NtQuerySemaphore", Rc95Wow64QuerySemaphore},
    {"ntdll.dll", "NtWaitForMultipleObjects", Rc95Wow64WaitMultiple},
    {"ntdll.dll", "NtCreateIoCompletion", Rc95Wow64CreateIoCompletion},
    {"ntdll.dll", "NtOpenIoCompletion", Rc95Wow64OpenIoCompletion},
    {"ntdll.dll", "NtQueryIoCompletion", Rc95Wow64QueryIoCompletion},
    {"ntdll.dll", "NtSetIoCompletion", Rc95Wow64SetIoCompletion},
    {"ntdll.dll", "NtRemoveIoCompletion", Rc95Wow64RemoveIoCompletion},
    {"ntdll.dll", "NtSetInformationFile", Rc95Wow64SetInformationFile},
    {"ntdll.dll", "NtQueueApcThread", Rc95Wow64QueueApcThread},
    {"ntdll.dll", "NtTestAlert", Rc95Wow64TestAlert},
    {"ntdll.dll", "NtDeviceIoControlFile", Rc95Wow64DeviceIoControl},
    {"ntdll.dll", "NtFsControlFile", Rc95Wow64FsControl},
    {"ntdll.dll", "NtCancelIoFileEx", Rc95Wow64CancelIoFileEx},
    {"ntdll.dll", "NtRc95AlpcOpenPortSection", Rc95Wow64AlpcOpenPortSection},
    {"ntdll.dll", "NtRc95AlpcOfferHandle", Rc95Wow64AlpcOfferHandle},
    {"ntdll.dll", "NtRc95AlpcRedeemHandle", Rc95Wow64AlpcRedeemHandle},
    {"ntdll.dll", "NtRc95AlpcRevokeHandle", Rc95Wow64AlpcRevokeHandle},
    {"ntdll.dll", "NtRc95AlpcOfferSection", Rc95Wow64AlpcOfferSection},
    {"ntdll.dll", "NtRc95AlpcRevokeSecurity", Rc95Wow64AlpcRevokeSecurity},
    {"ntdll.dll", "NtRc95AlpcAckCompletion", Rc95Wow64AlpcAckCompletion},
    {"ntdll.dll", "NtDuplicateObject", Rc95Wow64DuplicateObject},
    {"kernel32.dll", "CancelIoEx", Rc95Wow64WinCancelIoEx},
    {"kernel32.dll", "DeviceIoControl", Rc95Wow64WinDeviceIoControl},
    {"kernel32.dll", "DuplicateHandle", Rc95Wow64WinDuplicateHandle},
    {"ntdll.dll", "NtRc95AlpcSendWithGrant", Rc95Wow64AlpcSendWithGrant},
    {"ntdll.dll", "NtRc95AlpcQueryCompletions", Rc95Wow64AlpcQueryCompletions},
    {"ntdll.dll", "NtRc95AlpcAckCompletions", Rc95Wow64AlpcAckCompletions},
    {"ntdll.dll", "NtRc95AlpcCreateCompletionSnapshot", Rc95Wow64AlpcCreateCompletionSnapshot},
    {"ntdll.dll", "NtQueryInformationFile", Rc95Wow64QueryInformationFile},
    {"ntdll.dll", "NtQueryVolumeInformationFile", Rc95Wow64QueryVolumeInformationFile},
    {"ntdll.dll", "NtQueryDirectoryFile", Rc95Wow64QueryDirectoryFile},
    {"ntdll.dll", "NtEnumerateKey", Rc95Wow64EnumerateKey},
    {"ntdll.dll", "NtEnumerateValueKey", Rc95Wow64EnumerateValueKey},
    {"ntdll.dll", "NtQueryKey", Rc95Wow64QueryKey},
    {"ntdll.dll", "NtFlushBuffersFile", Rc95Wow64FlushBuffersFile},
    {"ntdll.dll", "NtRc95AlpcOpenCompletionList", Rc95Wow64AlpcOpenCompletionList},
    {"ntdll.dll", "NtOpenProcess", Rc95Wow64OpenProcess},
    {"ntdll.dll", "NtOpenThread", Rc95Wow64OpenThread},
    {"ntdll.dll", "NtQueryInformationThread", Rc95Wow64QueryInformationThread},
    {"kernel32.dll", "OpenProcess", Rc95Wow64WinOpenProcess},
    {"kernel32.dll", "OpenThread", Rc95Wow64WinOpenThread},
    {"kernel32.dll", "GetExitCodeProcess", Rc95Wow64WinGetExitCodeProcess},
    {"kernel32.dll", "GetExitCodeThread", Rc95Wow64WinGetExitCodeThread},
    {"kernel32.dll", "FlushFileBuffers", Rc95Wow64WinFlushFileBuffers},
    {"kernel32.dll", "GetFileSizeEx", Rc95Wow64WinGetFileSizeEx},
    {"ntdll.dll", "NtRc95AlpcQueryPortSection", Rc95Wow64AlpcQueryPortSection},
    {"ntdll.dll", "NtRc95AlpcRevokeRequestCapabilities", Rc95Wow64AlpcRevokeRequestCapabilities},
    {"ntdll.dll", "NtRc95AlpcCloseCompletionList", Rc95Wow64AlpcCloseCompletionList},
    {"ntdll.dll", "NtRc95AlpcMapSectionView", Rc95Wow64AlpcMapSectionView},
    {"ntdll.dll", "NtRc95AlpcQuerySectionView", Rc95Wow64AlpcQuerySectionView},
    {"ntdll.dll", "NtRc95AlpcDeleteSectionView", Rc95Wow64AlpcDeleteSectionView},
    {"ntdll.dll", "NtRc95AlpcCreateSecurityContext", Rc95Wow64AlpcCreateSecurityContext},
    {"ntdll.dll", "NtRc95AlpcQuerySecurityContext", Rc95Wow64AlpcQuerySecurityContext},
    {"ntdll.dll", "NtRc95AlpcRevokeSecurityContext", Rc95Wow64AlpcRevokeSecurityContext},
    {"ntdll.dll", "NtRc95AlpcDeleteSecurityContext", Rc95Wow64AlpcDeleteSecurityContext},
    {"ntdll.dll", "NtRc95AlpcSendWithSecurity", Rc95Wow64AlpcSendWithSecurity},
    {"ntdll.dll", "NtRc95AlpcAcceptSectionGrant", Rc95Wow64AlpcAcceptSectionGrant},
    {"ntdll.dll", "NtCreateMutant", Rc95Wow64CreateMutant},
    {"ntdll.dll", "NtOpenMutant", Rc95Wow64OpenMutant},
    {"ntdll.dll", "NtQueryMutant", Rc95Wow64QueryMutant},
    {"ntdll.dll", "NtReleaseMutant", Rc95Wow64ReleaseMutant},
    {"ntdll.dll", "NtCreateTimer", Rc95Wow64CreateTimer},
    {"ntdll.dll", "NtOpenTimer", Rc95Wow64OpenTimer},
    {"ntdll.dll", "NtQueryTimer", Rc95Wow64QueryTimer},
    {"ntdll.dll", "NtSetTimer", Rc95Wow64SetTimer},
    {"ntdll.dll", "NtCancelTimer", Rc95Wow64CancelTimer},
    {"ntdll.dll", "NtSignalAndWaitForSingleObject", Rc95Wow64SignalAndWait},
    {"ntdll.dll", "NtQuerySystemTime", Rc95Wow64QuerySystemTime},
    {"ntdll.dll", "NtQueryPerformanceCounter", Rc95Wow64QueryPerformanceCounter},
    {"ntdll.dll", "NtQueryTimerResolution", Rc95Wow64QueryTimerResolution},
    {"ntdll.dll", "NtSetTimerResolution", Rc95Wow64SetTimerResolution},
    {"ntdll.dll", "NtYieldExecution", Rc95Wow64YieldExecution},
    {"ntdll.dll", "NtFlushInstructionCache", Rc95Wow64FlushInstructionCache},
    {"ntdll.dll", "NtFlushVirtualMemory", Rc95Wow64FlushVirtualMemory},
    {"ntdll.dll", "NtLockVirtualMemory", Rc95Wow64LockVirtualMemory},
    {"ntdll.dll", "NtUnlockVirtualMemory", Rc95Wow64UnlockVirtualMemory},
    {"ntdll.dll", "NtQuerySection", Rc95Wow64QuerySection},
    {"ntdll.dll", "NtSuspendThread", Rc95Wow64SuspendThread},
    {"ntdll.dll", "NtResumeThread", Rc95Wow64ResumeThread},
    {"ntdll.dll", "NtSetInformationThread", Rc95Wow64SetInformationThread},
    {"ntdll.dll", "NtSetInformationProcess", Rc95Wow64SetInformationProcess},
    {"ntdll.dll", "NtGetContextThread", Rc95Wow64GetContextThread},
    {"ntdll.dll", "NtSetContextThread", Rc95Wow64SetContextThread},
    {"kernel32.dll", "VirtualAlloc", Rc95Wow64WinVirtualAlloc},
    {"kernel32.dll", "VirtualFree", Rc95Wow64WinVirtualFree},
    {"kernel32.dll", "VirtualProtect", Rc95Wow64WinVirtualProtect},
    {"kernel32.dll", "VirtualQuery", Rc95Wow64WinVirtualQuery},
    {"kernel32.dll", "FlushInstructionCache", Rc95Wow64WinFlushInstructionCache},
    {"kernel32.dll", "SuspendThread", Rc95Wow64WinSuspendThread},
    {"kernel32.dll", "ResumeThread", Rc95Wow64WinResumeThread},
    {"user32.dll", "GetDesktopWindow", Rc95Wow64GetDesktopWindow},
    {"user32.dll", "GetClientRect", Rc95Wow64GetClientRect},
    {"user32.dll", "GetWindowRect", Rc95Wow64GetWindowRect},
    {"user32.dll", "GetCursorPos", Rc95Wow64GetCursorPos},
    {"gdi32.dll", "SetPixel", Rc95Wow64SetPixel}
};
#define WOW_IMPORT_COUNT (sizeof(WowImports) / sizeof(WowImports[0]))

/* Every veneer returning STATUS_USER_APC enters the same x86 dispatcher. */
RC95_WOW64_INLINE int WowApcOperation(unsigned operation)
{
    return operation == Rc95Wow64SleepEx || operation == Rc95Wow64WaitEx ||
           operation == Rc95Wow64Wait || operation == Rc95Wow64WaitMultiple ||
           operation == Rc95Wow64DelayExecution || operation == Rc95Wow64TestAlert;
}

RC95_WOW64_INLINE unsigned WowImportLength(unsigned operation, int fs_relative)
{
    return fs_relative && WowApcOperation(operation) ?
           WOW_IMPORT_STUB_SIZE : WOW_IMPORT_SMALL_SIZE + (operation > 127 ? 4u : 0u);
}

/* Compact normal veneers; APC-capable veneers need the extended size.
 * All stubs and helpers remain in the bounded two-page RX area. */
RC95_WOW64_INLINE unsigned WowImportOffset(unsigned index)
{
    unsigned i, offset = WOW_GATE_SIZE;
    for (i = 0; i < index; ++i)
        offset += WowImportLength(WowImports[i].Operation, 1);
    return offset;
}

/* Each import has the ordinary x86 stdcall stack shape. Call the cdecl
 * gate with the address of the original argument slots, then pop exactly
 * the stdcall argument byte count. No x86 native syscall number is assumed. */
RC95_WOW64_INLINE void WowImportStubAt(uint8_t *code, uint32_t gate, unsigned operation, int fs_relative, const uint8_t *base)
{
    uint8_t *p = code;
    unsigned n = Rc95Wow64ArgumentCount(operation), i;
    for (i = 0; i < WowImportLength(operation, fs_relative); ++i) code[i] = 0xcc;
    if (fs_relative && operation == Rc95Wow64FlsFree)
    {
        uintptr_t helper = (uintptr_t)base + WOW_GATE_FLS32;
        WowGateByte(&p, 0xe9); WowGateU32(&p, (uint32_t)(helper - (uintptr_t)(p + 4)));
        return;
    }
    WowGateByte(&p, 0x8d); WowGateByte(&p, 0x44); WowGateByte(&p, 0x24); WowGateByte(&p, 4); /* lea eax,[esp+4] */
    WowGateByte(&p, 0x6a); WowGateByte(&p, n);
    WowGateByte(&p, 0x50);
    /* PUSH imm8 sign extends; operation 128 and above need imm32. */
    if (operation <= 127)
    {
        WowGateByte(&p, 0x6a); WowGateByte(&p, operation);
    }
    else
    {
        WowGateByte(&p, 0x68); WowGateU32(&p, operation);
    }
    if (fs_relative)
    {
        /* call dword ptr fs:[WOW32Reserved]; every worker uses its own gate. */
        WowGateByte(&p, 0x64); WowGateByte(&p, 0xff); WowGateByte(&p, 0x15);
        WowGateU32(&p, gate);
    }
    else
    {
        WowGateByte(&p, 0xb8); WowGateU32(&p, gate);
        WowGateByte(&p, 0xff); WowGateByte(&p, 0xd0);
    }
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 12);
    if (fs_relative && WowApcOperation(operation))
    {
        uintptr_t helper = (uintptr_t)base + WOW_GATE_APC32;
        WowGateByte(&p, 0x3d); WowGateU32(&p, 0xc0); /* cmp eax, WAIT_IO_COMPLETION */
        WowGateByte(&p, 0x75); WowGateByte(&p, operation == Rc95Wow64TestAlert ? 7 : 5); /* jne ret */
        WowGateByte(&p, 0xe8);
        WowGateU32(&p, (uint32_t)(helper - (uintptr_t)(p + 4)));
        /* NtTestAlert returns success once its queued callbacks have run. */
        if (operation == Rc95Wow64TestAlert) { WowGateByte(&p, 0x31); WowGateByte(&p, 0xc0); }
    }
    WowGateByte(&p, 0xc2); WowGateByte(&p, n * 4); WowGateByte(&p, 0);
}
RC95_WOW64_INLINE void WowImportStubEx(uint8_t *code, uint32_t gate, unsigned operation, int fs_relative)
{
    WowImportStubAt(code, gate, operation, fs_relative, (const uint8_t *)((uintptr_t)code & ~(uintptr_t)4095));
}

/* The private pop service captures routine, 3 arguments and arity into
 * a 20-byte frame. Preserve the wait status over arbitrary stdcall
 * callbacks; one-argument Win32 and three-argument native APCs may mix. */
RC95_WOW64_INLINE void WowApcHelperEx(uint8_t *code, uint32_t gate, int fs_relative)
{
    uint8_t *p = code, *loop, *skip, *one, *again;
    unsigned i;
    WowGateByte(&p, 0x50); /* preserve original EAX */
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xec); WowGateByte(&p, 20);
    loop = p;
    WowGateByte(&p, 0x8d); WowGateByte(&p, 0x04); WowGateByte(&p, 0x24);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x89); WowGateByte(&p, 0xe0);
    WowGateByte(&p, 0x6a); WowGateByte(&p, 1);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x6a); WowGateByte(&p, Rc95Wow64PopApc);
    if (fs_relative)
    {
        WowGateByte(&p, 0x64); WowGateByte(&p, 0xff); WowGateByte(&p, 0x15);
        WowGateU32(&p, gate);
    }
    else
    {
        WowGateByte(&p, 0xb8); WowGateU32(&p, gate);
        WowGateByte(&p, 0xff); WowGateByte(&p, 0xd0);
    }
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 16);
    WowGateByte(&p, 0x85); WowGateByte(&p, 0xc0);
    WowGateByte(&p, 0x74); skip = p++;
    /* cmp dword ptr [esp+16],3; jne one */
    WowGateByte(&p, 0x83); WowGateByte(&p, 0x7c); WowGateByte(&p, 0x24); WowGateByte(&p, 16); WowGateByte(&p, 3);
    WowGateByte(&p, 0x75); one = p++;
    for (i = 0; i < 3; ++i)
    {
        WowGateByte(&p, 0xff); WowGateByte(&p, 0x74); WowGateByte(&p, 0x24); WowGateByte(&p, 12);
    }
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x54); WowGateByte(&p, 0x24); WowGateByte(&p, 12);
    WowGateByte(&p, 0xeb); again = p++;
    *one = (uint8_t)(p - (one + 1));
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x74); WowGateByte(&p, 0x24); WowGateByte(&p, 4);
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x54); WowGateByte(&p, 0x24); WowGateByte(&p, 4);
    *again = (uint8_t)(loop - (again + 1));
    WowGateByte(&p, 0xeb); WowGateByte(&p, (uint8_t)(loop - (p + 1)));
    *skip = (uint8_t)(p - (skip + 1));
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 20);
    WowGateByte(&p, 0x58); /* restore original EAX */
    WowGateByte(&p, 0xc3);
}

RC95_WOW64_INLINE void WowApcHelper(uint8_t *code, uint32_t fs_offset)
{
    WowApcHelperEx(code, fs_offset, 1);
}

/* SEH helper: on a dedicated guest exception stack, call the cdecl
 * registration handler with four arguments and hand its disposition to
 * the native continuation engine. This call must never return. */
RC95_WOW64_INLINE void WowSehHelper(uint8_t *code, uint32_t fs_offset)
{
    uint8_t *p = code;
    unsigned i;
    for (i = 0; i < 4; ++i)
    {
        WowGateByte(&p, 0xff); WowGateByte(&p, 0x74); WowGateByte(&p, 0x24); WowGateByte(&p, 16);
    }
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x54); WowGateByte(&p, 0x24); WowGateByte(&p, 16);
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 16);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x89); WowGateByte(&p, 0xe0);
    WowGateByte(&p, 0x6a); WowGateByte(&p, 1);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x6a); WowGateByte(&p, Rc95Wow64SehDisposition);
    WowGateByte(&p, 0x64); WowGateByte(&p, 0xff); WowGateByte(&p, 0x15);
    WowGateU32(&p, fs_offset);
    WowGateByte(&p, 0x0f); WowGateByte(&p, 0x0b);
}

/* FlsFree(index) captures a callback and all non-null values into a
 * private stack frame. Invoke them in the calling guest, outside native
 * locks; recursive FlsFree uses its own independent frame. */
RC95_WOW64_INLINE void WowFlsFreeHelper(uint8_t *code, uint32_t gate, int fs_relative)
{
    uint8_t *p = code, *failure, *done, *loop;
    unsigned size = sizeof(WOW_FLS_FREE_RESULT);
    WowGateByte(&p, 0x8b); WowGateByte(&p, 0x44); WowGateByte(&p, 0x24); WowGateByte(&p, 4);
    WowGateByte(&p, 0x53); WowGateByte(&p, 0x56); WowGateByte(&p, 0x57);
    WowGateByte(&p, 0x81); WowGateByte(&p, 0xec); WowGateU32(&p, size);
    WowGateByte(&p, 0x89); WowGateByte(&p, 0xe7); /* edi = frame */
    WowGateByte(&p, 0x57); WowGateByte(&p, 0x50); /* two slots */
    WowGateByte(&p, 0x89); WowGateByte(&p, 0xe0);
    WowGateByte(&p, 0x6a); WowGateByte(&p, 2);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x6a); WowGateByte(&p, Rc95Wow64FlsFree);
    if (fs_relative)
    {
        WowGateByte(&p, 0x64); WowGateByte(&p, 0xff); WowGateByte(&p, 0x15); WowGateU32(&p, gate);
    }
    else
    {
        WowGateByte(&p, 0xb8); WowGateU32(&p, gate);
        WowGateByte(&p, 0xff); WowGateByte(&p, 0xd0);
    }
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 20);
    WowGateByte(&p, 0x85); WowGateByte(&p, 0xc0);
    WowGateByte(&p, 0x74); failure = p++;
    WowGateByte(&p, 0x8b); WowGateByte(&p, 0x37); /* esi = count */
    WowGateByte(&p, 0x8b); WowGateByte(&p, 0x5f); WowGateByte(&p, 4); /* ebx = callback */
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc7); WowGateByte(&p, 8);
    loop = p;
    WowGateByte(&p, 0x85); WowGateByte(&p, 0xf6);
    WowGateByte(&p, 0x74); done = p++;
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x37);
    WowGateByte(&p, 0xff); WowGateByte(&p, 0xd3);
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc7); WowGateByte(&p, 4);
    WowGateByte(&p, 0x4e); /* dec esi in compatibility mode */
    WowGateByte(&p, 0xeb); WowGateByte(&p, (uint8_t)(loop - (p + 1)));
    *done = (uint8_t)(p - (done + 1));
    WowGateByte(&p, 0xb8); WowGateU32(&p, 1);
    *failure = (uint8_t)(p - (failure + 1));
    WowGateByte(&p, 0x81); WowGateByte(&p, 0xc4); WowGateU32(&p, size);
    WowGateByte(&p, 0x5f); WowGateByte(&p, 0x5e); WowGateByte(&p, 0x5b);
    WowGateByte(&p, 0xc2); WowGateByte(&p, 4); WowGateByte(&p, 0);
}

RC95_WOW64_INLINE void WowImportStub(uint8_t *code, uint32_t gate, unsigned operation)
{
    WowImportStubEx(code, gate, operation, 0);
}
#endif
