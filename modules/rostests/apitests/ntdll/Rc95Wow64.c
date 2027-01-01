/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise the native AMD64 WOW64 service bridge using real NT calls
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "precomp.h"
#include <reactos/rc95wow64.h>

#ifdef _M_AMD64
#include "../../../../dll/ntdll/wow64/syscall.h"
#include "../../../../dll/ntdll/wow64/gate.h"
static VOID TestCompatibilityGate(VOID)
{
    NTSTATUS (NTAPI *RunGuest)(ULONG, ULONG, RC95_WOW64_RUN_RESULT *);
    NTSTATUS (NTAPI *Dispatch)(ULONG, const ULONG *, ULONG);
    NTSTATUS (NTAPI *RunPe32)(HANDLE, ULONG, RC95_WOW64_RUN_RESULT *);
    RC95_WOW64_RUN_RESULT Result;
    NTSTATUS (NTAPI *GetGuestContext)(HANDLE, PWOW64_CONTEXT);
    WOW64_CONTEXT GuestContext;
    const BYTE ReturnParameter[] = {0x8b,0x44,0x24,0x04,0xc3};
    const BYTE IllegalInstruction[] = {0x0f,0x0b,0xc3};
    /* FS:[TEB32.Self] must equal the explicit third argument. */
    BYTE CheckTeb[] = {0x64,0xa1,0,0,0,0,0x3b,0x44,0x24,0x0c,
                       0x0f,0x94,0xc0,0x0f,0xb6,0xc0,0xc3};
    /* Return a field from the guest PEB found through FS. */
    BYTE CheckPeb[] = {0x64,0xa1,0,0,0,0,0x8b,0x80,0,0,0,0,0xc3};
    BYTE CheckParams[] = {0x64,0xa1,0,0,0,0,0x8b,0x80,0,0,0,0,0x8b,0x40,0x08,0xc3};
    BYTE CheckReloc[] = {0x64,0xa1,0,0,0,0,0x8b,0x80,0,0,0,0,
                         0x3d,0,0,0,0,0x0f,0x94,0xc0,0x0f,0xb6,0xc0,0xc3};
    /* x86 cdecl gateway sequence: query environment, allocate zeroed
     * memory, write it, query requested size, free it. Return NTSTATUS. */
    const BYTE CheckHeap[] = {
        0x55,0x89,0xe5,0x83,0xec,0x60,0x8d,0x45,0xc0,0x89,0x45,0xa0,
        0x6a,0x01,0x8d,0x45,0xa0,0x50,0x6a,0x21,0xff,0x55,0x0c,0x83,
        0xc4,0x0c,0x85,0xc0,0x75,0x70,0x8b,0x45,0xcc,0x89,0x45,0xa0,
        0xc7,0x45,0xa4,0x08,0x00,0x00,0x00,0xc7,0x45,0xa8,0x20,0x00,
        0x00,0x00,0x8d,0x45,0xd8,0x89,0x45,0xac,0x6a,0x04,0x8d,0x45,
        0xa0,0x50,0x6a,0x1d,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x85,0xc0,
        0x75,0x44,0x8b,0x55,0xd8,0x83,0x3a,0x00,0x75,0x37,0xc7,0x02,
        0x78,0x56,0x34,0x12,0x89,0x55,0xa4,0x8d,0x45,0xd4,0x89,0x45,
        0xa8,0x6a,0x03,0x8d,0x45,0xa0,0x50,0x6a,0x20,0xff,0x55,0x0c,
        0x83,0xc4,0x0c,0x85,0xc0,0x75,0x1b,0x83,0x7d,0xd4,0x20,0x75,
        0x10,0x6a,0x02,0x8d,0x45,0xa0,0x50,0x6a,0x1e,0xff,0x55,0x0c,
        0x83,0xc4,0x0c,0xeb,0x05,0xb8,0x01,0x00,0x00,0xc0,0xc9,0xc3,
    };
    C_ASSERT(Rc95Wow64HeapAllocate == 29 && Rc95Wow64HeapFree == 30 &&
             Rc95Wow64HeapSize == 32 && Rc95Wow64QueryEnvironment == 33);
    /* Real x86 instructions, using the RC95 service ordinal table. */
    BYTE IntService[] = {0xb8,0,0,0,0,0xff,0x74,0x24,0x04,0x6a,0,0x89,0xe2,
                         0xcd,0x2e,0x83,0xc4,0x08,0xc3};
    BYTE FastService[] = {0xff,0x74,0x24,0x04,0x6a,0,
                          0xe8,0x04,0,0,0,0x83,0xc4,0x08,0xc3,
                          0xb8,0,0,0,0,0xe8,0x01,0,0,0,0xc3,0x89,0xe2,0x0f,0x34};
    /* Register an x86 handler on FS:[0], skip the fault by modifying EIP. */
    BYTE CheckSeh[] = {
        0x55,0x89,0xe5,0x68,0x44,0x33,0x22,0x11,0x64,0xff,0x35,0x00,0x00,0x00,0x00,0x64,
        0x89,0x25,0x00,0x00,0x00,0x00,0x0f,0x0b,0x64,0x8f,0x05,0x00,0x00,0x00,0x00,0x83,
        0xc4,0x04,0xb8,0x78,0x56,0x34,0x12,0xc9,0xc3,0x8b,0x44,0x24,0x0c,0x83,0x80,0x88,
        0x77,0x66,0x55,0x02,0x31,0xc0,0xc3,
    };
    /* CreateThread, wait, and close via the private Win32 operations. The
     * worker compares its PEB32 with the primary's via shared data. */
    BYTE CheckWorker[] = {
        0x55,0x89,0xe5,0x83,0xec,0x20,0x8b,0x55,0x08,0x64,0xa1,0x44,0x33,0x22,0x11,0x89,
        0x02,0xc7,0x45,0xe8,0x00,0x00,0x00,0x00,0xc7,0x45,0xec,0x00,0x00,0x00,0x00,0xc7,
        0x45,0xf0,0x88,0x77,0x66,0x55,0x89,0x55,0xf4,0xc7,0x45,0xf8,0x00,0x00,0x00,0x00,
        0xc7,0x45,0xfc,0x00,0x00,0x00,0x00,0x6a,0x06,0x8d,0x45,0xe8,0x50,0x6a,0x48,0xff,
        0x55,0x0c,0x83,0xc4,0x0c,0x85,0xc0,0x74,0x3b,0x89,0x45,0xe4,0x89,0x45,0xe8,0xc7,
        0x45,0xec,0x88,0x13,0x00,0x00,0x6a,0x02,0x8d,0x45,0xe8,0x50,0x6a,0x47,0xff,0x55,
        0x0c,0x83,0xc4,0x0c,0x85,0xc0,0x75,0x1c,0x8b,0x45,0xe4,0x89,0x45,0xe8,0x6a,0x01,
        0x8d,0x45,0xe8,0x50,0x6a,0x45,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x8b,0x55,0x08,0x8b,
        0x42,0x04,0xc9,0xc3,0x31,0xc0,0xc9,0xc3,0x8b,0x54,0x24,0x04,0x64,0xa1,0x44,0x33,
        0x22,0x11,0x3b,0x02,0x75,0x0c,0xc7,0x42,0x04,0x78,0x56,0x34,0x12,0x31,0xc0,0xc2,
        0x04,0x00,0xc7,0x42,0x04,0xef,0xbe,0xad,0xde,0x31,0xc0,0xc2,0x04,0x00,
    };
    /* Queue a self APC, enter an alertable SleepEx, run its x86 callback. */
    BYTE CheckApc[] = {
        0x55,0x89,0xe5,0x83,0xec,0x10,0xc7,0x45,0xf4,0x44,0x33,0x22,0x11,0xc7,0x45,0xf8,
        0xfe,0xff,0xff,0xff,0x8b,0x45,0x08,0x89,0x45,0xfc,0x6a,0x03,0x8d,0x45,0xf4,0x50,
        0x6a,0x52,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x85,0xc0,0x74,0x34,0xc7,0x45,0xf4,0x00,
        0x00,0x00,0x00,0xc7,0x45,0xf8,0x01,0x00,0x00,0x00,0x6a,0x02,0x8d,0x45,0xf4,0x50,
        0x6a,0x53,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x3d,0xc0,0x00,0x00,0x00,0x75,0x11,0x8b,
        0x45,0x0c,0x05,0xc0,0x00,0x00,0x00,0xff,0xd0,0x8b,0x45,0x08,0x8b,0x00,0xc9,0xc3,
        0x31,0xc0,0xc9,0xc3,0x8b,0x44,0x24,0x04,0xc7,0x00,0x78,0x56,0x34,0x12,0xc2,0x04,
        0x00,
    };
    BYTE CheckIo[] = {
        0x55,0x89,0xe5,0x8b,0x45,0x08,0x6a,0x09,0x50,0x6a,0x23,0xff,0x55,0x0c,0x83,0xc4,
        0x0c,0x3d,0x03,0x01,0x00,0x00,0x75,0x11,0x8b,0x45,0x08,0x83,0xc0,0x24,0x6a,0x03,
        0x50,0x6a,0x10,0xff,0x55,0x0c,0x83,0xc4,0x0c,0xc9,0xc3,
    };
    /* 11-slot directory request; long PUSH supports operation IDs >127.
     * Wait for the separate event only when the syscall returns pending. */
    BYTE CheckDirectory[] = {
        0x55,0x89,0xe5,0x8b,0x45,0x08,0x6a,0x0b,0x50,0x68,0,0,0,0,0xff,0x55,0x0c,
        0x83,0xc4,0x0c,0x3d,0x03,0x01,0x00,0x00,0x75,0x11,0x8b,0x45,0x08,0x83,0xc0,0x2c,
        0x6a,0x03,0x50,0x6a,Rc95Wow64Wait,0xff,0x55,0x0c,0x83,0xc4,0x0c,0xc9,0xc3
    };
    /* Actual guest thread query through INT 2E, using a five-slot frame. */
    BYTE CheckThreadInfo[] = {0x8b,0x54,0x24,0x04,0xb8,0,0,0,0,0xcd,0x2e,0xc3};
    /* Native x86 INT 2E path: EDX points to a two-slot SetEvent frame. */
    BYTE CheckSetEvent[] = {0x8b,0x54,0x24,0x04,0xb8,0,0,0,0,0xcd,0x2e,0xc3};
    /* Queue a native three-argument guest APC via INT 2E and deliver it
     * through the intercepted NtTestAlert continuation (no import stub). */
    BYTE CheckNativeApc[] = {0x8b,0x54,0x24,4,0xb8,0,0,0,0,0xcd,0x2e,
                             0x85,0xc0,0x75,7,0xb8,0,0,0,0,0xcd,0x2e,0xc3};
    const BYTE NativeApcRoutine[] = {0x8b,0x44,0x24,4,0x8b,0x4c,0x24,8,
                                     0x03,0x4c,0x24,12,0x89,0x08,0xc2,12,0};
    BYTE CheckIdentity[] = {0x55,0x89,0xe5,0x83,0xec,8,
        0xc7,0x45,0xf8,0xff,0xff,0xff,0xff,0x8b,0x55,0x08,0x89,0x55,0xfc,
        0x6a,2,0x8d,0x45,0xf8,0x50,0x6a,Rc95Wow64IsWow64Process,
        0xff,0x55,0x0c,0x83,0xc4,0x0c,0xc9,0xc3};
    /* Allocate, set, get, then either free or leave the value for the
     * normal thread-exit callback. The callback increments a shared counter. */
    BYTE CheckFls[] = {
        0x55,0x89,0xe5,0x83,0xec,0x08,0xc7,0x45,0xfc,0x44,0x33,0x22,0x11,0x6a,0x01,0x8d,
        0x45,0xfc,0x50,0x6a,0x71,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x83,0xf8,0xff,0x74,0x4f,
        0x89,0x45,0xf8,0x8b,0x55,0x08,0x89,0x55,0xfc,0x6a,0x02,0x8d,0x45,0xf8,0x50,0x6a,
        0x72,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x85,0xc0,0x74,0x34,0x6a,0x01,0x8d,0x45,0xf8,
        0x50,0x6a,0x73,0xff,0x55,0x0c,0x83,0xc4,0x0c,0x3b,0x45,0x08,0x75,0x21,0x8b,0x45,
        0x08,0x83,0x78,0x04,0x00,0x75,0x11,0xff,0x75,0xf8,0x8b,0x45,0x0c,0x05,0x88,0x77,
        0x66,0x55,0xff,0xd0,0x85,0xc0,0x74,0x07,0xb8,0x01,0x00,0x00,0x00,0xc9,0xc3,0x31,
        0xc0,0xc9,0xc3,0x8b,0x44,0x24,0x04,0xff,0x00,0xc2,0x04,0x00,
    };
    ULONG Offset, InvalidBase = 0x80000000;
    ULONG_PTR NativePeb = 0;
    PIMAGE_BASE_RELOCATION Block;
    PVOID Occupied = UlongToPtr(0x30000000);
    SIZE_T OccupiedSize = 0x2000;
    USHORT Relocation = (IMAGE_REL_BASED_HIGHLOW << 12) | 13;


    /* Call the private gateway with QueryAbi, one slot, then return NTSTATUS. */
    const BYTE Service[] = {0x8b,0x44,0x24,0x08,0x8d,0x54,0x24,0x04,
                            0x6a,0x01,0x52,0x6a,Rc95Wow64QueryAbi,
                            0xff,0xd0,0x83,0xc4,0x0c,0xc3};
    PVOID Base = NULL, Protect;
    SIZE_T Size = 2 * PAGE_SIZE, ProtectSize;
    ULONG Old, *Value;
    NTSTATUS Status;
    BYTE Image[1536] = {0};
    PIMAGE_DOS_HEADER Dos = (PIMAGE_DOS_HEADER)Image;
    PIMAGE_NT_HEADERS32 Pe = (PIMAGE_NT_HEADERS32)(Image + 0x80);
    PIMAGE_SECTION_HEADER Section;
    WCHAR Path[MAX_PATH], Name[MAX_PATH];
    HANDLE File;
    DWORD Written;

    RunGuest = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "Rc95Wow64RunGuest");
    RunPe32 = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "Rc95Wow64RunPe32");
    if (!RunGuest || !RunPe32)
    {
        skip("RC95 WOW64 compatibility provider unavailable\n");
        return;
    }
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 33, &Size,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return;
    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange(PtrToUlong(Base), Size)) goto CleanupGate;

    Offset = FIELD_OFFSET(TEB32, NtTib.Self);
    RtlCopyMemory(CheckTeb + 2, &Offset, sizeof(Offset));
    Offset = FIELD_OFFSET(TEB32, ProcessEnvironmentBlock);
    RtlCopyMemory(CheckPeb + 2, &Offset, sizeof(Offset));
    RtlCopyMemory(CheckParams + 2, &Offset, sizeof(Offset));
    Offset = FIELD_OFFSET(PEB32, OSMajorVersion);
    RtlCopyMemory(CheckPeb + 8, &Offset, sizeof(Offset));
    Offset = FIELD_OFFSET(PEB32, ProcessParameters);
    RtlCopyMemory(CheckParams + 8, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 448, CheckParams, sizeof(CheckParams));
    RtlCopyMemory((PBYTE)Base + 96, CheckTeb, sizeof(CheckTeb));
    RtlCopyMemory((PBYTE)Base + 128, CheckPeb, sizeof(CheckPeb));
    RtlCopyMemory((PBYTE)Base + 256, CheckHeap, sizeof(CheckHeap));
    RtlCopyMemory(Base, ReturnParameter, sizeof(ReturnParameter));
    RtlCopyMemory((PBYTE)Base + 32, IllegalInstruction, sizeof(IllegalInstruction));
    RtlCopyMemory((PBYTE)Base + 64, Service, sizeof(Service));
    Offset = WowX86NtDelayExecution;
    RtlCopyMemory(IntService + 1, &Offset, sizeof(Offset));
    RtlCopyMemory(FastService + 16, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0x500, IntService, sizeof(IntService));
    RtlCopyMemory((PBYTE)Base + 0x540, FastService, sizeof(FastService));
    Offset = PtrToUlong((PBYTE)Base + 0x580 + 0x29);
    RtlCopyMemory(CheckSeh + 4, &Offset, sizeof(Offset));
    Offset = FIELD_OFFSET(WOW64_CONTEXT, Eip);
    RtlCopyMemory(CheckSeh + 47, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0x580, CheckSeh, sizeof(CheckSeh));
    Offset = FIELD_OFFSET(TEB32, ProcessEnvironmentBlock);
    RtlCopyMemory(CheckWorker + 11, &Offset, sizeof(Offset));
    RtlCopyMemory(CheckWorker + 142, &Offset, sizeof(Offset));
    Offset = PtrToUlong((PBYTE)Base + 0x600 + 0x88);
    RtlCopyMemory(CheckWorker + 34, &Offset, sizeof(Offset));
    CheckWorker[0x3e] = Rc95Wow64CreateThread;
    CheckWorker[0x5d] = Rc95Wow64WinWait;
    CheckWorker[0x75] = Rc95Wow64WinCloseHandle;
    RtlCopyMemory((PBYTE)Base + 0x600, CheckWorker, sizeof(CheckWorker));
    Offset = PtrToUlong((PBYTE)Base + 0x700 + 0x64);
    RtlCopyMemory(CheckApc + 9, &Offset, sizeof(Offset));
    Offset = WOW_GATE_APC32 - WOW_GATE_SERVICE32;
    RtlCopyMemory(CheckApc + 0x53, &Offset, sizeof(Offset));
    CheckApc[0x21] = Rc95Wow64QueueUserApc;
    CheckApc[0x41] = Rc95Wow64SleepEx;
    RtlCopyMemory((PBYTE)Base + 0x700, CheckApc, sizeof(CheckApc));
    CheckIo[10] = Rc95Wow64ReadFile;
    CheckIo[0x22] = Rc95Wow64Wait;
    RtlCopyMemory((PBYTE)Base + 0x800, CheckIo, sizeof(CheckIo));
    Offset = Rc95Wow64QueryDirectoryFile;
    RtlCopyMemory(CheckDirectory + 10, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0xb00, CheckDirectory, sizeof(CheckDirectory));
    Offset = WowX86NtQueryInformationThread;
    RtlCopyMemory(CheckThreadInfo + 5, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0xb40, CheckThreadInfo, sizeof(CheckThreadInfo));
    RtlCopyMemory((PBYTE)Base + 0x840, CheckIdentity, sizeof(CheckIdentity));
    Offset = WowX86NtSetEvent;
    RtlCopyMemory(CheckSetEvent + 5, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0xa00, CheckSetEvent, sizeof(CheckSetEvent));
    Offset = WowX86NtQueueApcThread;
    RtlCopyMemory(CheckNativeApc + 5, &Offset, sizeof(Offset));
    Offset = WowX86NtTestAlert;
    RtlCopyMemory(CheckNativeApc + 16, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0xa40, CheckNativeApc, sizeof(CheckNativeApc));
    RtlCopyMemory((PBYTE)Base + 0xa80, NativeApcRoutine, sizeof(NativeApcRoutine));
    Offset = PtrToUlong((PBYTE)Base + 0x900 + 0x73);
    RtlCopyMemory(CheckFls + 9, &Offset, sizeof(Offset));
    CheckFls[0x14] = Rc95Wow64FlsAlloc;
    CheckFls[0x30] = Rc95Wow64FlsSetValue;
    CheckFls[0x42] = Rc95Wow64FlsGetValue;
    Offset = WOW_GATE_FLS32 - WOW_GATE_SERVICE32;
    RtlCopyMemory(CheckFls + 0x5e, &Offset, sizeof(Offset));
    RtlCopyMemory((PBYTE)Base + 0x900, CheckFls, sizeof(CheckFls));
    Value = (PULONG)((PBYTE)Base + PAGE_SIZE);
    Protect = Base;
    ProtectSize = PAGE_SIZE;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Protect, &ProtectSize,
                                    PAGE_EXECUTE_READ, &Old);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) goto CleanupGate;
    NtFlushInstructionCache(NtCurrentProcess(), Base, PAGE_SIZE);
    RtlZeroMemory(&Result, sizeof(Result));
    ok_hex(RunGuest(PtrToUlong(Base), 123, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 123);
    ok_eq_ulong(Result.Faulted, 0);
    ok_hex(RunGuest(PtrToUlong(Base) + 64, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_hex(Result.Value, STATUS_SUCCESS);
    ok_eq_ulong(*Value, RC95_WOW64_ABI_VERSION);
    ok_hex(RunGuest(PtrToUlong(Base) + 32, 0, &Result), STATUS_ILLEGAL_INSTRUCTION);
    ok_eq_ulong(Result.Faulted, 1);
    ok_eq_ulong(Result.Exception.Eip, PtrToUlong(Base) + 32);
    ok_hex(RunGuest(PtrToUlong(Base), 456, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 456);
    ok_hex(RunGuest(PtrToUlong(Base) + 96, 0, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 1);
    ok_hex(RunGuest(PtrToUlong(Base) + 128, 0, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, NtCurrentTeb()->ProcessEnvironmentBlock->OSMajorVersion);
    ok_hex(RunGuest(PtrToUlong(Base) + 448, 0, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value & RC95_WOW64_PARAMS_NORMALIZED, RC95_WOW64_PARAMS_NORMALIZED);
    ok_hex(RunGuest(PtrToUlong(Base) + 256, 0, &Result), STATUS_SUCCESS);
    ok_hex(Result.Value, STATUS_SUCCESS);
    Value[0] = Value[1] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x500, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_hex(Result.Value, STATUS_SUCCESS);
    ok_hex(RunGuest(PtrToUlong(Base) + 0x540, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_hex(Result.Value, STATUS_SUCCESS);
    ok_hex(RunGuest(PtrToUlong(Base) + 0x580, 0, &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 0x12345678);
    ok_eq_ulong(Result.Faulted, 0);
    Value[0] = Value[1] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x600, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 0x12345678);
    Value[0] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x700, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 0x12345678);
    Value[0] = MAXULONG - 1;
    Value[1] = PtrToUlong((PBYTE)Base + 0xa80);
    Value[2] = PtrToUlong(Value + 5); Value[3] = 123; Value[4] = 456; Value[5] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0xa40, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_hex(Result.Value, STATUS_SUCCESS);
    ok_eq_ulong(Value[5], 579);
    Value[0] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x840, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, TRUE);
    ok_eq_ulong(Value[0], TRUE);
    {
        HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        ok(Event != NULL, "Event creation failed\n");
        if (Event)
        {
            Value[0] = PtrToUlong(Event); Value[1] = 0;
            ok_hex(RunGuest(PtrToUlong(Base) + 0xa00, PtrToUlong(Value), &Result), STATUS_SUCCESS);
            ok_hex(Result.Value, STATUS_SUCCESS);
            ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_OBJECT_0);
            CloseHandle(Event);
        }
    }
    Value[0] = Value[1] = 0;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x900, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 1);
    ok_eq_ulong(Value[0], 1);
    Value[0] = 0; Value[1] = 1;
    ok_hex(RunGuest(PtrToUlong(Base) + 0x900, PtrToUlong(Value), &Result), STATUS_SUCCESS);
    ok_eq_ulong(Result.Value, 1);
    ok_eq_ulong(Value[0], 1);
    ok_hex(NtQueryInformationProcess(NtCurrentProcess(), ProcessWow64Information,
                                     &NativePeb, sizeof(NativePeb), NULL), STATUS_SUCCESS);
    ok(NativePeb == 0, "Stale native WOW64 identity: %p\n", (PVOID)NativePeb);
    {
        RC95_WOW64_THREAD_BASIC32 *Basic = (void *)(Value + 16);
        Value[0] = (ULONG)-2; Value[1] = ThreadBasicInformation;
        Value[2] = PtrToUlong(Basic); Value[3] = sizeof(*Basic); Value[4] = PtrToUlong(Value + 8);
        ok_hex(RunGuest(PtrToUlong(Base) + 0xb40, PtrToUlong(Value), &Result), STATUS_SUCCESS);
        ok_hex(Result.Value, STATUS_SUCCESS);
        ok_eq_ulong(Value[8], sizeof(*Basic));
        ok(Basic->Teb && Rc95Wow64GuestRange(Basic->Teb, 1), "Invalid guest TEB %lx\n", Basic->Teb);
        ok_eq_ulong(Basic->ThreadId, GetCurrentThreadId());
        ok_hex(NtQueryInformationThread(NtCurrentThread(), (THREADINFOCLASS)RC95_WOW64_THREAD_BASIC32_CLASS,
                                         Basic, sizeof(*Basic), NULL), STATUS_NOT_SUPPORTED);
    }
    /* Complete a file read through the widened IOSB and a guest event. */
    if (GetTempPathW(MAX_PATH, Path) && GetTempFileNameW(Path, L"wio", 0, Name))
    {
        ULONG Magic = 0x95abcdef;
        HANDLE Event;
        File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            WriteFile(File, &Magic, sizeof(Magic), &Written, NULL);
            CloseHandle(File);
            File = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
            Event = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (File != INVALID_HANDLE_VALUE && Event &&
                (ULONG_PTR)File <= MAXULONG && (ULONG_PTR)Event <= MAXULONG)
            {
                RtlZeroMemory(Value, 32 * sizeof(ULONG));
                Value[0] = PtrToUlong(File); Value[1] = PtrToUlong(Event);
                Value[4] = PtrToUlong(Value + 16); Value[5] = PtrToUlong(Value + 18);
                Value[6] = sizeof(Magic); Value[7] = PtrToUlong(Value + 20);
                Value[9] = PtrToUlong(Event); Value[11] = PtrToUlong(Value + 22);
                *(PLONGLONG)(Value + 22) = -50000000;
                ok_hex(RunGuest(PtrToUlong(Base) + 0x800, PtrToUlong(Value), &Result), STATUS_SUCCESS);
                ok_hex(Result.Value, STATUS_SUCCESS);
                ok_hex(Value[16], STATUS_SUCCESS);
                ok_eq_ulong(Value[17], sizeof(Magic));
                ok_eq_ulong(Value[18], Magic);
                ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_OBJECT_0);

                /* Associate the actual file object via the PE32 adapter,
                 * then verify the kernel's completion packet and guard
                 * words next to the eight-byte guest IOSB. */
                Dispatch = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "Rc95Wow64Dispatch");
                if (Dispatch)
                {
                    HANDLE Completion = NULL;
                    Status = NtCreateIoCompletion(&Completion, IO_COMPLETION_ALL_ACCESS, NULL, 1);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status))
                    {
                        ULONG Slots[5];
                        LARGE_INTEGER Wait;
                        IO_STATUS_BLOCK Io;
                        PVOID Key = NULL, Context = NULL;
                        Value[24] = PtrToUlong(Completion); Value[25] = 0xf0000000u;
                        Slots[0] = PtrToUlong(File); Slots[1] = PtrToUlong(Value + 26);
                        Slots[2] = PtrToUlong(Value + 24); Slots[3] = 8; Slots[4] = FileCompletionInformation;
                        Status = Dispatch(Rc95Wow64SetInformationFile, Slots, 5);
                        ok_hex(Status, STATUS_SUCCESS);
                        if (NT_SUCCESS(Status))
                        {
                            Value[3] = 0x80000001u;
                            Value[16] = STATUS_PENDING; Value[17] = 0;
                            Value[18] = 0; Value[19] = 0x12345678;
                            ok_hex(RunGuest(PtrToUlong(Base) + 0x800, PtrToUlong(Value), &Result), STATUS_SUCCESS);
                            ok_hex(Result.Value, STATUS_SUCCESS);
                            Wait.QuadPart = -50000000;
                            Status = NtRemoveIoCompletion(Completion, &Key, &Context, &Io, &Wait);
                            ok_hex(Status, STATUS_SUCCESS);
                            if (Status == STATUS_SUCCESS)
                            {
                                ok((ULONG_PTR)Key == 0xf0000000u, "Unexpected key %p\n", Key);
                                ok((ULONG_PTR)Context == 0x80000001u, "Unexpected context %p\n", Context);
                                ok_hex(Io.Status, STATUS_SUCCESS);
                                ok_eq_ulong(Io.Information, sizeof(Magic));
                                ok_hex(Value[16], STATUS_SUCCESS);
                                ok_eq_ulong(Value[17], sizeof(Magic));
                                ok_eq_ulong(Value[18], Magic);
                                ok_eq_ulong(Value[19], 0x12345678);
                            }
                        }
                        NtClose(Completion);
                    }
                }
            }
            if (Event) CloseHandle(Event);
            if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
        }
        /* The file stays present for an actual async directory query. */
        {
            HANDLE Directory, Event;
            WCHAR *Leaf = wcsrchr(Name, L'\\');
            RC95_WOW64_NAME32 *Pattern = (void *)(Value + 24);
            PWCHAR PatternText = (PWCHAR)(Value + 32);
            SIZE_T PathLength = wcslen(Path);
            /* CreateFileW requires a directory name without a trailing
             * separator, except at the root of a volume. */
            if (PathLength > 3 && Path[PathLength - 1] == L'\\')
                Path[PathLength - 1] = 0;
            Directory = CreateFileW(Path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
            Event = CreateEventW(NULL, TRUE, FALSE, NULL);
            ok(Directory != INVALID_HANDLE_VALUE && Event && Leaf,
               "Directory test preparation failed (error %lu)\n", GetLastError());
            if (Directory != INVALID_HANDLE_VALUE && Event && Leaf)
            {
                RtlZeroMemory(Value, 256 * sizeof(ULONG));
                ++Leaf;
                Pattern->Length = Pattern->MaximumLength = (USHORT)(wcslen(Leaf) * sizeof(WCHAR));
                Pattern->Buffer = PtrToUlong(PatternText);
                RtlCopyMemory(PatternText, Leaf, Pattern->Length);
                Value[0] = PtrToUlong(Directory); Value[1] = PtrToUlong(Event);
                Value[4] = PtrToUlong(Value + 16); Value[5] = PtrToUlong(Value + 128);
                Value[6] = 512; Value[7] = FileNamesInformation; Value[8] = TRUE;
                Value[9] = PtrToUlong(Pattern); Value[10] = TRUE;
                Value[11] = PtrToUlong(Event); Value[13] = PtrToUlong(Value + 20);
                *(PLONGLONG)(Value + 20) = -50000000;
                Value[18] = 0x12345678;
                ok_hex(RunGuest(PtrToUlong(Base) + 0xb00, PtrToUlong(Value), &Result), STATUS_SUCCESS);
                ok_hex(Result.Value, STATUS_SUCCESS);
                ok_hex(Value[16], STATUS_SUCCESS);
                ok(Value[17] >= 12 && Value[17] <= 512, "Unexpected directory length %lu\n", Value[17]);
                ok_eq_ulong(Value[18], 0x12345678);
                ok_eq_ulong(Value[130], Pattern->Length);
            }
            if (Event) CloseHandle(Event);
            if (Directory != INVALID_HANDLE_VALUE) CloseHandle(Directory);
        }
        DeleteFileW(Name);
    }
    ok_hex(NtSetInformationThread(NtCurrentThread(),
                                  (THREADINFOCLASS)RC95_WOW64_THREAD_TEB32_CLASS,
                                  &InvalidBase, sizeof(InvalidBase)), STATUS_INVALID_PARAMETER);
    ok_hex(NtSetInformationThread(NtCurrentThread(),
                                  (THREADINFOCLASS)RC95_WOW64_THREAD_TEB32_CLASS,
                                  &InvalidBase, 1), STATUS_INFO_LENGTH_MISMATCH);
    GetGuestContext = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                            "RtlWow64GetThreadContext");
    if (GetGuestContext)
    {
        RtlZeroMemory(&GuestContext, sizeof(GuestContext));
        GuestContext.ContextFlags = WOW64_CONTEXT_i386;
        ok_hex(GetGuestContext(NtCurrentThread(), &GuestContext), STATUS_INVALID_PARAMETER);
        GuestContext.ContextFlags = WOW64_CONTEXT_XSTATE;
        ok_hex(GetGuestContext(NtCurrentThread(), &GuestContext), STATUS_NOT_SUPPORTED);
        GuestContext.ContextFlags = WOW64_CONTEXT_INTEGER;
        ok_hex(GetGuestContext(NtCurrentThread(), &GuestContext), STATUS_INVALID_PARAMETER);
    }

    /* Construct a minimal import-free PE32 file, using the public PE format. */
    Dos->e_magic = IMAGE_DOS_SIGNATURE;
    Dos->e_lfanew = 0x80;
    Pe->Signature = IMAGE_NT_SIGNATURE;
    Pe->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
    Pe->FileHeader.NumberOfSections = 1;
    Pe->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
    Pe->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_32BIT_MACHINE |
                                     IMAGE_FILE_RELOCS_STRIPPED;
    Pe->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    Pe->OptionalHeader.ImageBase = 0x30000000;
    Pe->OptionalHeader.AddressOfEntryPoint = 0x1000;
    Pe->OptionalHeader.BaseOfCode = 0x1000;
    Pe->OptionalHeader.SizeOfCode = 0x200;
    Pe->OptionalHeader.SectionAlignment = 0x1000;
    Pe->OptionalHeader.FileAlignment = 0x200;
    Pe->OptionalHeader.SizeOfImage = 0x2000;
    Pe->OptionalHeader.SizeOfHeaders = 0x200;
    Pe->OptionalHeader.MajorOperatingSystemVersion = 5;
    Pe->OptionalHeader.MajorSubsystemVersion = 5;
    Pe->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
    Pe->OptionalHeader.SizeOfStackReserve = 0x100000;
    Pe->OptionalHeader.SizeOfStackCommit = 0x1000;
    Pe->OptionalHeader.SizeOfHeapReserve = 0x100000;
    Pe->OptionalHeader.SizeOfHeapCommit = 0x1000;
    Pe->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    Section = IMAGE_FIRST_SECTION(Pe);
    RtlCopyMemory(Section->Name, ".text", 5);
    Section->Misc.VirtualSize = sizeof(CheckPeb);
    Section->VirtualAddress = 0x1000;
    Section->SizeOfRawData = 0x200;
    Section->PointerToRawData = 0x200;
    Section->Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
    Offset = FIELD_OFFSET(PEB32, ImageBaseAddress);
    RtlCopyMemory(CheckPeb + 8, &Offset, sizeof(Offset));
    RtlCopyMemory(Image + 0x200, CheckPeb, sizeof(CheckPeb));
    if (GetTempPathW(MAX_PATH, Path) && GetTempFileNameW(Path, L"w64", 0, Name))
    {
        File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE,
                           FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            if (WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image))
            {
                Status = RunPe32(File, 789, &Result);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status)) ok_eq_ulong(Result.Value, 0x30000000);
            }
            CloseHandle(File);
        }
        /* Cross-built media includes the native startup host. The same
         * user-facing CreateProcess path must honor CREATE_SUSPENDED. */
        if (GetSystemDirectoryW(Path, MAX_PATH) < MAX_PATH - 16)
        {
            wcscat(Path, L"\\wow64host.exe");
            if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
            {
                STARTUPINFOW Startup = {sizeof(Startup)};
                PROCESS_INFORMATION Child;
                DWORD Code;
                WCHAR Line[MAX_PATH + 3];
                Line[0] = L'"'; wcscpy(Line + 1, Name); wcscat(Line, L"\"");
                if (CreateProcessW(Name, Line, NULL, NULL, FALSE, CREATE_SUSPENDED,
                                   NULL, NULL, &Startup, &Child))
                {
                    ok_eq_ulong(WaitForSingleObject(Child.hProcess, 0), WAIT_TIMEOUT);
                    ok(ResumeThread(Child.hThread) != (DWORD)-1, "Resume failed: %lu\n", GetLastError());
                    if (WaitForSingleObject(Child.hProcess, 10000) == WAIT_OBJECT_0)
                    {
                        Code = 0;
                        ok(GetExitCodeProcess(Child.hProcess, &Code), "Exit code query failed\n");
                        ok_eq_ulong(Code, 0x30000000);
                    }
                    else { ok(0, "Guest startup timed out\n"); TerminateProcess(Child.hProcess, 1); }
                    CloseHandle(Child.hThread);
                    CloseHandle(Child.hProcess);
                }
                else ok(0, "WOW64 process startup failed: %lu\n", GetLastError());
            }
            else skip("Cross-built WOW64 application startup host unavailable\n");
        }
        DeleteFileW(Name);
    }

    /* PE32 import veneers must use the guest stdcall ABI, not native
     * syscall IDs. A zero-delay NtDelayExecution returns success. */
    {
        const BYTE ImportCode[] = {0x68,0x70,0x11,0x00,0x30,0x6a,0x00,
                                   0xff,0x15,0x40,0x11,0x00,0x30,0xc3};
        PIMAGE_IMPORT_DESCRIPTOR Desc = (PIMAGE_IMPORT_DESCRIPTOR)(Image + 0x300);
        Section->Misc.VirtualSize = 0x200;
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress = 0x1100;
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size = 2 * sizeof(*Desc);
        RtlCopyMemory(Image + 0x200, ImportCode, sizeof(ImportCode));
        Desc->OriginalFirstThunk = 0x1138;
        Desc->Name = 0x1128;
        Desc->FirstThunk = 0x1140;
        RtlCopyMemory(Image + 0x328, "ntdll.dll", 10);
        *(PULONG)(Image + 0x338) = 0x1148;
        *(PULONG)(Image + 0x340) = 0x1148;
        RtlCopyMemory(Image + 0x34a, "NtDelayExecution", 17);
        if (GetTempPathW(MAX_PATH, Path) && GetTempFileNameW(Path, L"w64", 0, Name))
        {
            File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE,
                               FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
            if (File != INVALID_HANDLE_VALUE)
            {
                if (WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image))
                {
                    Status = RunPe32(File, 0, &Result);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status)) ok_hex(Result.Value, STATUS_SUCCESS);
                    /* Zero-argument kernel32 import via the same PE32 loader. */
                    {
                        const BYTE Kernel32Code[] = {0xff,0x15,0x40,0x11,0x00,0x30,0xc3};
                        RtlZeroMemory(Image + 0x200, 0x100);
                        RtlCopyMemory(Image + 0x200, Kernel32Code, sizeof(Kernel32Code));
                        RtlCopyMemory(Image + 0x328, "kernel32.dll", 13);
                        RtlCopyMemory(Image + 0x34a, "GetCurrentProcessId", 20);
                        SetFilePointer(File, 0, NULL, FILE_BEGIN);
                        if (WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image))
                        {
                            Status = RunPe32(File, 0, &Result);
                            ok_hex(Status, STATUS_SUCCESS);
                            if (NT_SUCCESS(Status)) ok_eq_ulong(Result.Value, GetCurrentProcessId());
                        }
                    }
                }
                CloseHandle(File);
            }
            DeleteFileW(Name);
        }
        RtlZeroMemory(Image + 0x200, 0x200);
        RtlZeroMemory(&Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT], sizeof(IMAGE_DATA_DIRECTORY));
    }

    /* Force the preferred image base to conflict, then check that HIGHLOW
     * rebases the guest's immediate to the actual PEB32 image base. */
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Occupied, 0, &OccupiedSize,
                                     MEM_RESERVE, PAGE_NOACCESS);
    if (NT_SUCCESS(Status))
    {
        Pe->FileHeader.Characteristics &= ~IMAGE_FILE_RELOCS_STRIPPED;
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress = 0x1100;
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size = 12;
        Section->Misc.VirtualSize = 0x200;
        Offset = FIELD_OFFSET(TEB32, ProcessEnvironmentBlock);
        RtlCopyMemory(CheckReloc + 2, &Offset, sizeof(Offset));
        Offset = FIELD_OFFSET(PEB32, ImageBaseAddress);
        RtlCopyMemory(CheckReloc + 8, &Offset, sizeof(Offset));
        RtlCopyMemory(CheckReloc + 13, &Pe->OptionalHeader.ImageBase, sizeof(ULONG));
        RtlCopyMemory(Image + 0x200, CheckReloc, sizeof(CheckReloc));
        Block = (PIMAGE_BASE_RELOCATION)(Image + 0x300);
        Block->VirtualAddress = 0x1000;
        Block->SizeOfBlock = 12;
        RtlCopyMemory(Block + 1, &Relocation, sizeof(Relocation));
        if (GetTempPathW(MAX_PATH, Path) && GetTempFileNameW(Path, L"w64", 0, Name))
        {
            File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE,
                               FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
            if (File != INVALID_HANDLE_VALUE)
            {
                if (WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image))
                {
                    Status = RunPe32(File, 0, &Result);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status)) ok_eq_ulong(Result.Value, 1);
                }
                CloseHandle(File);
            }
            DeleteFileW(Name);
        }
        OccupiedSize = 0;
        NtFreeVirtualMemory(NtCurrentProcess(), &Occupied, &OccupiedSize, MEM_RELEASE);
    }
    else skip("Unable to reserve PE32 preferred base for relocation regression\n");

    /* Static TLS: the process-attach callback changes the initial thread's
     * template, then the executable reads the result through its TEB32. */
    {
        BYTE Entry[] = {0x64,0xa1,0,0,0,0,0x8b,0x00,0x8b,0x00,0xc3};
        BYTE Callback[] = {0x64,0xa1,0,0,0,0,0x8b,0x00,
                           0xc7,0x00,0x78,0x56,0x34,0x12,0xc2,0x0c,0x00};
        PIMAGE_TLS_DIRECTORY32 Tls = (PIMAGE_TLS_DIRECTORY32)(Image + 0x400);
        ULONG CallbackVa = Pe->OptionalHeader.ImageBase + 0x1040;
        ULONG Template = 0xabcdef01;
        Pe->FileHeader.NumberOfSections = 2;
        Pe->FileHeader.Characteristics |= IMAGE_FILE_RELOCS_STRIPPED;
        Pe->OptionalHeader.SizeOfImage = 0x3000;
        Pe->OptionalHeader.SizeOfInitializedData = 0x200;
        Pe->OptionalHeader.BaseOfData = 0x2000;
        RtlZeroMemory(Pe->OptionalHeader.DataDirectory, sizeof(Pe->OptionalHeader.DataDirectory));
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress = 0x2000;
        Pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].Size = sizeof(*Tls);
        Section->Misc.VirtualSize = 0x200;
        RtlZeroMemory(Section + 1, sizeof(*Section));
        RtlCopyMemory(Section[1].Name, ".data", 5);
        Section[1].Misc.VirtualSize = 0x200;
        Section[1].VirtualAddress = 0x2000;
        Section[1].SizeOfRawData = 0x200;
        Section[1].PointerToRawData = 0x400;
        Section[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
        RtlZeroMemory(Image + 0x200, 0x400);
        Offset = FIELD_OFFSET(TEB32, ThreadLocalStoragePointer);
        RtlCopyMemory(Entry + 2, &Offset, sizeof(Offset));
        RtlCopyMemory(Callback + 2, &Offset, sizeof(Offset));
        RtlCopyMemory(Image + 0x200, Entry, sizeof(Entry));
        RtlCopyMemory(Image + 0x240, Callback, sizeof(Callback));
        Tls->StartAddressOfRawData = Pe->OptionalHeader.ImageBase + 0x2080;
        Tls->EndAddressOfRawData = Tls->StartAddressOfRawData + sizeof(Template);
        Tls->AddressOfIndex = Pe->OptionalHeader.ImageBase + 0x2090;
        Tls->AddressOfCallBacks = Pe->OptionalHeader.ImageBase + 0x20a0;
        Tls->SizeOfZeroFill = 12;
        RtlCopyMemory(Image + 0x480, &Template, sizeof(Template));
        RtlCopyMemory(Image + 0x4a0, &CallbackVa, sizeof(CallbackVa));
        if (GetTempPathW(MAX_PATH, Path) && GetTempFileNameW(Path, L"w64", 0, Name))
        {
            File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE,
                               FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
            if (File != INVALID_HANDLE_VALUE)
            {
                if (WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image))
                {
                    Status = RunPe32(File, 0, &Result);
                    ok_hex(Status, STATUS_SUCCESS);
                    if (NT_SUCCESS(Status)) ok_eq_ulong(Result.Value, 0x12345678);
                }
                CloseHandle(File);
            }
            DeleteFileW(Name);
        }
    }

CleanupGate:
    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
}
#endif

START_TEST(Rc95Wow64)
{
#ifdef _M_AMD64
    NTSTATUS (NTAPI *Dispatch)(ULONG, const ULONG *, ULONG);
    ULONG Slots[RC95_WOW64_MAX_ARGS];
    PULONG Values;
    PVOID Base = NULL;
    SIZE_T Size = PAGE_SIZE;
    NTSTATUS Status;
    ULONG Handle32 = 0;

    Dispatch = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "Rc95Wow64Dispatch");
    if (!Dispatch)
    {
        skip("RC95 native WOW64 service bridge is unavailable\n");
        return;
    }

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 33, &Size,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        skip("Low guest memory unavailable: %lx\n", Status);
        return;
    }
    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT ||
        !Rc95Wow64GuestRange(PtrToUlong(Base), Size))
    {
        skip("Allocation is outside the private guest range\n");
        goto Cleanup;
    }
    Values = Base;
    RtlZeroMemory(Slots, sizeof(Slots));

    Slots[0] = PtrToUlong(Values);
    ok_hex(Dispatch(Rc95Wow64QueryAbi, Slots, 1), STATUS_SUCCESS);
    ok_eq_ulong(Values[0], RC95_WOW64_ABI_VERSION);

    Slots[0] = MAXULONG;
    Slots[1] = PtrToUlong(Values);
    ok_hex(Dispatch(Rc95Wow64QueryProcess, Slots, 2), STATUS_SUCCESS);
    ok_eq_ulong(Values[0], 0);

    Values[1] = 0x95abcdef;
    Slots[1] = PtrToUlong(Values + 1);
    Slots[2] = PtrToUlong(Values + 2);
    Slots[3] = sizeof(ULONG);
    Slots[4] = PtrToUlong(Values + 3);
    ok_hex(Dispatch(Rc95Wow64ReadMemory, Slots, 5), STATUS_SUCCESS);
    ok_eq_ulong(Values[2], Values[1]);
    ok_eq_ulong(Values[3], sizeof(ULONG));
    Slots[2] = RC95_WOW64_USER_LIMIT;
    ok_hex(Dispatch(Rc95Wow64ReadMemory, Slots, 5), STATUS_ACCESS_VIOLATION);

    /* Reserve/commit a second region using guest-sized in/out slots. */
    RtlZeroMemory(Slots, sizeof(Slots));
    Values[4] = 0;
    Values[5] = PAGE_SIZE;
    Slots[0] = MAXULONG;
    Slots[1] = PtrToUlong(Values + 4);
    Slots[3] = PtrToUlong(Values + 5);
    Slots[4] = MEM_RESERVE | MEM_COMMIT;
    Slots[5] = PAGE_READWRITE;
    Status = Dispatch(Rc95Wow64AllocateMemory, Slots, 6);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        RC95_WOW64_MEMORY32 *Memory = (RC95_WOW64_MEMORY32 *)(Values + 16);
        PVOID Allocation = UlongToPtr(Values[4]);
        SIZE_T Release = 0;
        ok(Rc95Wow64GuestRange(Values[4], Values[5]), "Invalid guest region\n");
        Slots[1] = Values[4];
        Slots[2] = PtrToUlong(Memory);
        Slots[3] = sizeof(*Memory);
        Slots[4] = PtrToUlong(Values + 6);
        ok_hex(Dispatch(Rc95Wow64QueryMemory, Slots, 5), STATUS_SUCCESS);
        ok_eq_ulong(Values[6], sizeof(*Memory));
        ok_eq_ulong(Memory->AllocationBase, Values[4]);
        ok_eq_ulong(Memory->State, MEM_COMMIT);
        Slots[1] = Values[4]; Slots[2] = Values[5];
        ok_hex(Dispatch(Rc95Wow64FlushInstructionCache, Slots, 3), STATUS_SUCCESS);
        Slots[1] = RC95_WOW64_USER_LIMIT; Slots[2] = PAGE_SIZE;
        ok_hex(Dispatch(Rc95Wow64FlushInstructionCache, Slots, 3), STATUS_INVALID_PARAMETER);
        Slots[1] = PtrToUlong(Values + 4);
        Slots[2] = PtrToUlong(Values + 5);
        Slots[3] = PAGE_READONLY;
        Slots[4] = PtrToUlong(Values + 6);
        ok_hex(Dispatch(Rc95Wow64ProtectMemory, Slots, 5), STATUS_SUCCESS);
        ok_eq_ulong(Values[6], PAGE_READWRITE);
        Values[5] = 0;
        Slots[3] = MEM_RELEASE;
        Status = Dispatch(Rc95Wow64FreeMemory, Slots, 4);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS)
            NtFreeVirtualMemory(NtCurrentProcess(), &Allocation, &Release, MEM_RELEASE);
    }

    /* Native synchronization and completion ports through the PE32-sized
     * service frames. Keep handle slots separate from return buffers. */
    {
        ULONG Event = 0, Semaphore = 0, Completion = 0;
        RtlZeroMemory(Slots, sizeof(Slots));
        Slots[0] = PtrToUlong(Values);
        Slots[1] = EVENT_ALL_ACCESS;
        Slots[3] = NotificationEvent;
        Status = Dispatch(Rc95Wow64CreateEvent, Slots, 5);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status)) Event = Values[0];
        Slots[1] = SEMAPHORE_ALL_ACCESS;
        Slots[3] = 1; Slots[4] = 2;
        Status = Dispatch(Rc95Wow64CreateSemaphore, Slots, 5);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status)) Semaphore = Values[0];
        if (Event && Semaphore)
        {
            Values[1] = Event; Values[2] = Semaphore;
            ((PLARGE_INTEGER)(Values + 10))->QuadPart = 0;
            Slots[0] = 2; Slots[1] = PtrToUlong(Values + 1);
            Slots[2] = WaitAny; Slots[3] = 0; Slots[4] = PtrToUlong(Values + 10);
            ok_hex(Dispatch(Rc95Wow64WaitMultiple, Slots, 5), STATUS_WAIT_1);
            Slots[0] = Event; Slots[1] = PtrToUlong(Values + 3);
            ok_hex(Dispatch(Rc95Wow64SetEvent, Slots, 2), STATUS_SUCCESS);
            ok_eq_ulong(Values[3], 0);
            Slots[0] = Semaphore; Slots[1] = 1; Slots[2] = PtrToUlong(Values + 3);
            ok_hex(Dispatch(Rc95Wow64ReleaseSemaphore, Slots, 3), STATUS_SUCCESS);
            ok_eq_ulong(Values[3], 0);
            Slots[1] = SemaphoreBasicInformation; Slots[2] = PtrToUlong(Values + 4);
            Slots[3] = 8; Slots[4] = PtrToUlong(Values + 6);
            ok_hex(Dispatch(Rc95Wow64QuerySemaphore, Slots, 5), STATUS_SUCCESS);
            ok_eq_ulong(Values[4], 1);
            ok_eq_ulong(Values[5], 2);
        }
        RtlZeroMemory(Slots, sizeof(Slots));
        Slots[0] = PtrToUlong(Values); Slots[1] = IO_COMPLETION_ALL_ACCESS; Slots[3] = 1;
        Status = Dispatch(Rc95Wow64CreateIoCompletion, Slots, 4);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Completion = Values[0];
            Slots[0] = Completion; Slots[1] = 0xf0000000; Slots[2] = 0x87654321;
            Slots[3] = STATUS_ACCESS_DENIED; Slots[4] = 44;
            ok_hex(Dispatch(Rc95Wow64SetIoCompletion, Slots, 5), STATUS_SUCCESS);
            Slots[1] = IoCompletionBasicInformation; Slots[2] = PtrToUlong(Values + 4);
            Slots[3] = 4; Slots[4] = PtrToUlong(Values + 6);
            ok_hex(Dispatch(Rc95Wow64QueryIoCompletion, Slots, 5), STATUS_SUCCESS);
            ok_eq_ulong(Values[4], 1);
            Slots[1] = PtrToUlong(Values + 1); Slots[2] = PtrToUlong(Values + 2);
            Slots[3] = PtrToUlong(Values + 4); Slots[4] = PtrToUlong(Values + 10);
            ((PLARGE_INTEGER)(Values + 10))->QuadPart = 0;
            ok_hex(Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5), STATUS_SUCCESS);
            ok_eq_ulong(Values[1], 0xf0000000);
            ok_eq_ulong(Values[2], 0x87654321);
            ok_hex(Values[4], STATUS_ACCESS_DENIED);
            ok_eq_ulong(Values[5], 44);
            Values[1] = 0x1234;
            ok_hex(Dispatch(Rc95Wow64RemoveIoCompletion, Slots, 5), STATUS_TIMEOUT);
            ok_eq_ulong(Values[1], 0x1234);
        }
        if (Completion) NtClose(UlongToPtr(Completion));
        if (Semaphore) NtClose(UlongToPtr(Semaphore));
        if (Event) NtClose(UlongToPtr(Event));
    }

    /* Map an ordinary pagefile-backed section below the guest ceiling. */
    RtlZeroMemory(Slots, sizeof(Slots));
    ((PLARGE_INTEGER)(Values + 10))->QuadPart = PAGE_SIZE;
    Slots[0] = PtrToUlong(Values + 7);
    Slots[1] = SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY;
    Slots[3] = PtrToUlong(Values + 10);
    Slots[4] = PAGE_READWRITE;
    Slots[5] = SEC_COMMIT;
    Status = Dispatch(Rc95Wow64CreateSection, Slots, 7);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ULONG Section32 = Values[7];
        RC95_WOW64_SECTION_BASIC32 *SectionInfo = (void *)(Values + 32);
        RtlZeroMemory(Slots, sizeof(Slots));
        Slots[0] = Section32;
        Slots[1] = SectionBasicInformation;
        Slots[2] = PtrToUlong(SectionInfo);
        Slots[3] = sizeof(*SectionInfo);
        Slots[4] = PtrToUlong(Values + 36);
        ok_hex(Dispatch(Rc95Wow64QuerySection, Slots, 5), STATUS_SUCCESS);
        ok_eq_ulong(Values[36], sizeof(*SectionInfo));
        ok_eq_ulong(SectionInfo->SizeLow, PAGE_SIZE);
        ok_eq_ulong(SectionInfo->SizeHigh, 0);
        RtlZeroMemory(Slots, sizeof(Slots));
        Slots[0] = Section32;
        Slots[1] = MAXULONG;
        Values[4] = 0;
        Values[5] = PAGE_SIZE;
        Slots[2] = PtrToUlong(Values + 4);
        Slots[6] = PtrToUlong(Values + 5);
        Slots[7] = ViewUnmap;
        Slots[9] = PAGE_READWRITE;
        Status = Dispatch(Rc95Wow64MapSection, Slots, 10);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok(Rc95Wow64GuestRange(Values[4], Values[5]), "Invalid mapped guest view\n");
            Slots[0] = MAXULONG;
            Slots[1] = Values[4];
            ok_hex(Dispatch(Rc95Wow64UnmapSection, Slots, 2), STATUS_SUCCESS);
        }
        Slots[0] = Section32;
        ok_hex(Dispatch(Rc95Wow64Close, Slots, 1), STATUS_SUCCESS);
    }

    RtlZeroMemory(Slots, sizeof(Slots));
    Slots[0] = PtrToUlong(Values);
    Values[0] = 0;
    Status = Dispatch(Rc95Wow64AlpcCreate, Slots, 3);
    ok_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        Handle32 = Values[0];
        Slots[0] = Handle32;
        Slots[1] = AlpcBasicInformation;
        Slots[2] = PtrToUlong(Values + 16);
        Slots[3] = sizeof(RC95_WOW64_ALPC_BASIC32);
        Slots[4] = PtrToUlong(Values + 6);
        ok_hex(Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5), STATUS_SUCCESS);
        ok_eq_ulong(Values[6], sizeof(RC95_WOW64_ALPC_BASIC32));
        Slots[1] = AlpcPortInformation;
        Slots[3] = sizeof(RC95_WOW64_PORT32);
        ok_hex(Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5), STATUS_SUCCESS);
        ok_eq_ulong(Values[6], sizeof(RC95_WOW64_PORT32));
        ok_hex(Dispatch(Rc95Wow64AlpcSetPort, Slots, 4), STATUS_SUCCESS);

        Slots[1] = Slots[2] = 0;
        Slots[3] = PAGE_SIZE;
        Slots[4] = PtrToUlong(Values + 7);
        Slots[5] = PtrToUlong(Values + 8);
        Status = Dispatch(Rc95Wow64AlpcCreateSection, Slots, 6);
        ok_hex(Status, STATUS_SUCCESS);
        if (Status == STATUS_SUCCESS)
        {
            ok(Values[8] >= PAGE_SIZE, "Section too small\n");
            Slots[2] = Values[7];
            ok_hex(Dispatch(Rc95Wow64AlpcDeleteSection, Slots, 3), STATUS_SUCCESS);
        }
        ok_hex(Dispatch(Rc95Wow64AlpcDisconnect, Slots, 2), STATUS_SUCCESS);
        ok_hex(Dispatch(Rc95Wow64Close, Slots, 1), STATUS_SUCCESS);
    }
    ok_hex(Dispatch(Rc95Wow64QueryAbi, Slots, 0), STATUS_INVALID_PARAMETER);
    ok_hex(Dispatch(MAXULONG, Slots, 1), STATUS_NOT_IMPLEMENTED);
    TestCompatibilityGate();

Cleanup:
    Size = 0;
    ok_hex(NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE), STATUS_SUCCESS);
#else
    skip("The RC95 native WOW64 bridge is AMD64-only\n");
#endif
}
