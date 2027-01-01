/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Restricted x86 stdcall import-to-gateway veneers
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_IMPORTS_H
#define RC95_WOW64_IMPORTS_H
#include "gate.h"

#define WOW_IMPORT_STUB_SIZE 40u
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
    {"kernel32.dll", "IsWow64Process", Rc95Wow64IsWow64Process}
};
#define WOW_IMPORT_COUNT (sizeof(WowImports) / sizeof(WowImports[0]))

/* Each import has the ordinary x86 stdcall stack shape. Call the cdecl
 * gate with the address of the original argument slots, then pop exactly
 * the stdcall argument byte count. No x86 native syscall number is assumed. */
RC95_WOW64_INLINE void WowImportStubEx(uint8_t *code, uint32_t gate, unsigned operation, int fs_relative)
{
    uint8_t *p = code;
    unsigned n = Rc95Wow64ArgumentCount(operation), i;
    for (i = 0; i < WOW_IMPORT_STUB_SIZE; ++i) code[i] = 0xcc;
    WowGateByte(&p, 0x8d); WowGateByte(&p, 0x44); WowGateByte(&p, 0x24); WowGateByte(&p, 4); /* lea eax,[esp+4] */
    WowGateByte(&p, 0x6a); WowGateByte(&p, n);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x6a); WowGateByte(&p, operation);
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
    if (fs_relative && (operation == Rc95Wow64SleepEx || operation == Rc95Wow64WaitEx))
    {
        uintptr_t helper = ((uintptr_t)code & ~(uintptr_t)4095) + WOW_GATE_APC32;
        WowGateByte(&p, 0x3d); WowGateU32(&p, 0xc0); /* cmp eax, WAIT_IO_COMPLETION */
        WowGateByte(&p, 0x75); WowGateByte(&p, 5);   /* jne ret */
        WowGateByte(&p, 0xe8);
        WowGateU32(&p, (uint32_t)(helper - (uintptr_t)(p + 4)));
    }
    WowGateByte(&p, 0xc2); WowGateByte(&p, n * 4); WowGateByte(&p, 0);
}
/* Cooperative alertable Win32 APC dispatcher. The private PopApc service
 * captures one routine and argument into eight bytes on the current stack.
 * Actual callbacks execute in x86 mode using their stdcall convention. */
RC95_WOW64_INLINE void WowApcHelper(uint8_t *code, uint32_t fs_offset)
{
    uint8_t *p = code, *loop, *skip;
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xec); WowGateByte(&p, 8);
    loop = p;
    WowGateByte(&p, 0x8d); WowGateByte(&p, 0x04); WowGateByte(&p, 0x24); /* lea eax,[esp] */
    WowGateByte(&p, 0x50); /* output address as one slot */
    WowGateByte(&p, 0x89); WowGateByte(&p, 0xe0); /* mov eax,esp */
    WowGateByte(&p, 0x6a); WowGateByte(&p, 1);
    WowGateByte(&p, 0x50);
    WowGateByte(&p, 0x6a); WowGateByte(&p, Rc95Wow64PopApc);
    WowGateByte(&p, 0x64); WowGateByte(&p, 0xff); WowGateByte(&p, 0x15);
    WowGateU32(&p, fs_offset);
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 16);
    WowGateByte(&p, 0x85); WowGateByte(&p, 0xc0);
    WowGateByte(&p, 0x74); skip = p++;
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x74); WowGateByte(&p, 0x24); WowGateByte(&p, 4);
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x54); WowGateByte(&p, 0x24); WowGateByte(&p, 4);
    WowGateByte(&p, 0xeb); WowGateByte(&p, (uint8_t)(loop - (p + 1)));
    *skip = (uint8_t)(p - (skip + 1));
    WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 8);
    WowGateByte(&p, 0xb8); WowGateU32(&p, 0xc0);
    WowGateByte(&p, 0xc3);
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

RC95_WOW64_INLINE void WowImportStub(uint8_t *code, uint32_t gate, unsigned operation)
{
    WowImportStubEx(code, gate, operation, 0);
}
#endif
