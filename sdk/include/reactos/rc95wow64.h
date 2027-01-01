/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Private guest thunk ABI and checked inline ALPC conversions
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef RC95_WOW64_H
#define RC95_WOW64_H

#include <stddef.h>
#include <stdint.h>

/* This is an RC95-private ABI, not a Windows syscall-number table.
 * Guest addresses are confined to the RC95 non-large-address-aware range.
 * The CPU provider must capture argument slots before entering native code. */
#define RC95_WOW64_ABI_VERSION 6u
#define RC95_WOW64_HEAP_ZERO_MEMORY 8u
#define RC95_WOW64_HEAP_IN_PLACE_ONLY 16u
#define RC95_WOW64_PARAMS_NORMALIZED 1u
/* Private current-thread-only FS binding; not a Windows THREADINFOCLASS. */
#define RC95_WOW64_THREAD_TEB32_CLASS 0x10000u
#define RC95_WOW64_USER_LIMIT UINT32_C(0x7ffeffff)
#define RC95_WOW64_ALPC_LIMIT 0x7fffu
#define RC95_WOW64_MAX_ARGS 11u
#define RC95_WOW64_CONTEXT_ATTRIBUTE UINT32_C(0x20000000)

/* Controlled PE32 entry convention: uint32_t __cdecl entry(uint32_t parameter,
 * uint32_t service_gate, uint32_t teb32). The service gate is a cdecl function taking
 * (operation, address_of_32bit_slots, slot_count). Not the Windows loader ABI. */
typedef struct _RC95_WOW64_EXCEPTION32
{
    uint32_t Code, Flags, Address, ParameterCount;
    uint32_t Parameters[15];
    uint32_t Eip, Esp, EFlags, Eax, Ebx, Ecx, Edx, Esi, Edi, Ebp;
} RC95_WOW64_EXCEPTION32;

typedef struct _RC95_WOW64_RUN_RESULT
{
    uint32_t Value;
    uint32_t Faulted;
    RC95_WOW64_EXCEPTION32 Exception;
} RC95_WOW64_RUN_RESULT;

typedef enum _RC95_WOW64_OPERATION
{
    Rc95Wow64Close = 1,
    Rc95Wow64QueryProcess,
    Rc95Wow64ReadMemory,
    Rc95Wow64WriteMemory,
    Rc95Wow64AlpcDisconnect,
    Rc95Wow64AlpcCancel,
    Rc95Wow64AlpcSendReceive,
    Rc95Wow64AlpcCreate,
    Rc95Wow64AlpcConnect,
    Rc95Wow64AlpcAccept,
    Rc95Wow64QueryAbi,
    Rc95Wow64AllocateMemory,
    Rc95Wow64FreeMemory,
    Rc95Wow64ProtectMemory,
    Rc95Wow64QueryMemory,
    Rc95Wow64Wait,
    Rc95Wow64AlpcQueryPort,
    Rc95Wow64AlpcSetPort,
    Rc95Wow64AlpcCreateSection,
    Rc95Wow64AlpcDeleteSection,
    Rc95Wow64AlpcImpersonate,
    Rc95Wow64AlpcOpenSenderProcess,
    Rc95Wow64AlpcOpenSenderThread,
    Rc95Wow64AlpcQueryMessage,
    Rc95Wow64CreateSection,
    Rc95Wow64OpenSection,
    Rc95Wow64MapSection,
    Rc95Wow64UnmapSection,
    Rc95Wow64HeapAllocate,
    Rc95Wow64HeapFree,
    Rc95Wow64HeapReallocate,
    Rc95Wow64HeapSize,
    Rc95Wow64QueryEnvironment,
    Rc95Wow64OpenFile,
    Rc95Wow64CreateFile,
    Rc95Wow64ReadFile,
    Rc95Wow64WriteFile,
    Rc95Wow64OpenKey,
    Rc95Wow64CreateKey,
    Rc95Wow64QueryValueKey,
    Rc95Wow64SetValueKey,
    Rc95Wow64DeleteValueKey,
    Rc95Wow64DeleteKey,
    Rc95Wow64FsRedirection,
    Rc95Wow64DelayExecution,
    Rc95Wow64QueryVirtualMemory,
    Rc95Wow64QueryInformationProcess,
    Rc95Wow64AlpcCreateReserve,
    Rc95Wow64AlpcDeleteReserve,
    Rc95Wow64CancelIoFile,
    /* Guest-call-only Win32 operations return the x86 API result, not NTSTATUS. */
    Rc95Wow64GetLastError,
    Rc95Wow64SetLastError,
    Rc95Wow64GetCurrentProcess,
    Rc95Wow64GetCurrentThread,
    Rc95Wow64GetCurrentProcessId,
    Rc95Wow64GetCurrentThreadId,
    Rc95Wow64GetProcessHeap,
    Rc95Wow64WinHeapAlloc,
    Rc95Wow64WinHeapFree,
    Rc95Wow64WinHeapReAlloc,
    Rc95Wow64WinHeapSize,
    Rc95Wow64TlsAlloc,
    Rc95Wow64TlsFree,
    Rc95Wow64TlsGetValue,
    Rc95Wow64TlsSetValue,
    Rc95Wow64GetCommandLineW,
    Rc95Wow64GetModuleHandleW,
    Rc95Wow64GetStdHandle,
    Rc95Wow64WinCloseHandle,
    Rc95Wow64Sleep,
    Rc95Wow64WinWait,
    Rc95Wow64CreateThread,
    Rc95Wow64DisableFsRedirection,
    Rc95Wow64RevertFsRedirection,
    Rc95Wow64GetSystemMetrics,
    Rc95Wow64GetDC,
    Rc95Wow64ReleaseDC,
    Rc95Wow64GetDeviceCaps,
    Rc95Wow64GetStockObject,
    Rc95Wow64DeleteObject,
    Rc95Wow64GetPixel,
    Rc95Wow64QueueUserApc,
    Rc95Wow64SleepEx,
    Rc95Wow64WaitEx,
    Rc95Wow64PopApc,
    Rc95Wow64SehDisposition,
    Rc95Wow64WinReadFile,
    Rc95Wow64WinWriteFile,
    Rc95Wow64GetOverlappedResult,
    Rc95Wow64MessageBoxW,
    Rc95Wow64IsWow64Process,
    Rc95Wow64LastOperation = Rc95Wow64IsWow64Process
} RC95_WOW64_OPERATION;

/* Private native/PE32 ALPC accounting information. All values are
 * architecture-independent; byte counts describe native reservations. */
#define RC95_ALPC_RESOURCE_INFORMATION_CLASS 0x10000u
typedef struct _RC95_ALPC_RESOURCE_INFORMATION
{
    uint32_t Reservations, RetiredReservations, ReservedNativeBytes;
    uint32_t ReservationLimit, ReservationByteLimit;
    uint32_t Sections, SectionBytes;
} RC95_ALPC_RESOURCE_INFORMATION;

/* The private guest frame uses 32-bit slots even on an AMD64 host.
 * Inline payload follows the header at offset 24 or 40 respectively.
 * No pointers inside opaque application payloads are translated. */
typedef struct _RC95_WOW64_MESSAGE32
{
    uint16_t DataLength, TotalLength, Type, DataInfoOffset;
    uint32_t ProcessId, ThreadId, MessageId, ViewOrCallback;
} RC95_WOW64_MESSAGE32;

typedef struct _RC95_WOW64_MESSAGE64
{
    uint16_t DataLength, TotalLength, Type, DataInfoOffset;
    uint64_t ProcessId, ThreadId;
    uint32_t MessageId, Reserved;
    uint64_t ViewOrCallback;
} RC95_WOW64_MESSAGE64;

/* Private counted name, object attributes and port configuration. The
 * self-relative security descriptors and QoS are captured into native storage. */
typedef struct _RC95_WOW64_NAME32
{
    uint16_t Length, MaximumLength;
    uint32_t Buffer;
} RC95_WOW64_NAME32;

/* RC95 guest parameter block: normalized, explicit-width version of the
 * existing RC95 process parameter prefix, not a Windows-private ABI claim. */
typedef struct _RC95_WOW64_CURDIR32
{
    RC95_WOW64_NAME32 DosPath;
    uint32_t Handle;
} RC95_WOW64_CURDIR32;

typedef struct _RC95_WOW64_DRIVE32
{
    uint16_t Flags, Length;
    uint32_t TimeStamp;
    RC95_WOW64_NAME32 DosPath;
} RC95_WOW64_DRIVE32;

typedef struct _RC95_WOW64_PARAMS32
{
    uint32_t MaximumLength, Length, Flags, DebugFlags;
    uint32_t ConsoleHandle, ConsoleFlags, StandardInput, StandardOutput, StandardError;
    RC95_WOW64_CURDIR32 CurrentDirectory;
    RC95_WOW64_NAME32 DllPath, ImagePathName, CommandLine;
    uint32_t Environment;
    uint32_t StartingX, StartingY, CountX, CountY, CountCharsX, CountCharsY;
    uint32_t FillAttribute, WindowFlags, ShowWindowFlags;
    RC95_WOW64_NAME32 WindowTitle, DesktopInfo, ShellInfo, RuntimeData;
    RC95_WOW64_DRIVE32 CurrentDirectories[32];
    uint32_t EnvironmentSize, EnvironmentVersion;
} RC95_WOW64_PARAMS32;

typedef struct _RC95_WOW64_ENV32
{
    uint32_t Peb, Teb, Parameters, Heap, HeapCapacity;
} RC95_WOW64_ENV32;

/* Synchronous IO_STATUS_BLOCK, never a native pointer or SIZE_T. */
typedef struct _RC95_WOW64_IOSB32
{
    uint32_t Status, Information;
} RC95_WOW64_IOSB32;

typedef struct _RC95_WOW64_QOS32
{
    uint32_t Length, ImpersonationLevel;
    uint8_t ContextTrackingMode, EffectiveOnly;
    uint16_t Reserved;
} RC95_WOW64_QOS32;

typedef struct _RC95_WOW64_OBJECT32
{
    uint32_t Length, RootDirectory, ObjectName, Attributes;
    uint32_t SecurityDescriptor, SecurityQos;
} RC95_WOW64_OBJECT32;

typedef struct _RC95_WOW64_PORT32
{
    uint32_t Flags, QosLength, ImpersonationLevel;
    uint8_t ContextTrackingMode, EffectiveOnly;
    uint16_t Reserved;
    uint32_t MaxMessageLength, MemoryBandwidth, MaxPoolUsage;
    uint32_t MaxSectionSize, MaxViewSize, MaxTotalSectionSize, DupObjectTypes;
} RC95_WOW64_PORT32;

/* Private fixed-width query output records; the native fields are copied
 * individually rather than reinterpreted as guest structures. */
typedef struct _RC95_WOW64_PROCESS_BASIC32
{
    uint32_t ExitStatus, Peb, AffinityMask, BasePriority, ProcessId, ParentProcessId;
} RC95_WOW64_PROCESS_BASIC32;

typedef struct _RC95_WOW64_MEMORY32
{
    uint32_t BaseAddress, AllocationBase, AllocationProtect, RegionSize;
    uint32_t State, Protect, Type;
} RC95_WOW64_MEMORY32;

typedef struct _RC95_WOW64_ALPC_BASIC32
{
    uint32_t Flags, SequenceNo, PortContext;
} RC95_WOW64_ALPC_BASIC32;

typedef struct _RC95_WOW64_COMPLETION32
{
    uint32_t CompletionKey, CompletionPort;
} RC95_WOW64_COMPLETION32;

typedef struct _RC95_WOW64_CONTEXT32
{
    uint32_t PortContext, MessageContext, Sequence, MessageId, CallbackId;
} RC95_WOW64_CONTEXT32;

typedef struct _RC95_WOW64_ATTRIBUTES32
{
    uint32_t AllocatedAttributes, ValidAttributes;
    RC95_WOW64_CONTEXT32 Context;
} RC95_WOW64_ATTRIBUTES32;

#ifdef _MSC_VER
#define RC95_WOW64_INLINE static __inline
#else
#define RC95_WOW64_INLINE static inline
#endif

RC95_WOW64_INLINE unsigned
Rc95Wow64ArgumentCount(unsigned Operation)
{
    switch (Operation)
    {
        case Rc95Wow64GetLastError:
        case Rc95Wow64GetCurrentProcess:
        case Rc95Wow64GetCurrentThread:
        case Rc95Wow64GetCurrentProcessId:
        case Rc95Wow64GetCurrentThreadId:
        case Rc95Wow64GetProcessHeap:
        case Rc95Wow64TlsAlloc:
        case Rc95Wow64GetCommandLineW: return 0;
        case Rc95Wow64PopApc:
        case Rc95Wow64SehDisposition:
        case Rc95Wow64SetLastError:
        case Rc95Wow64TlsFree:
        case Rc95Wow64TlsGetValue:
        case Rc95Wow64GetModuleHandleW:
        case Rc95Wow64GetStdHandle:
        case Rc95Wow64WinCloseHandle:
        case Rc95Wow64Sleep:
        case Rc95Wow64DisableFsRedirection:
        case Rc95Wow64RevertFsRedirection:
        case Rc95Wow64GetSystemMetrics:
        case Rc95Wow64GetDC:
        case Rc95Wow64GetStockObject:
        case Rc95Wow64DeleteObject:
        case Rc95Wow64Close:
        case Rc95Wow64QueryAbi:
        case Rc95Wow64QueryEnvironment:
        case Rc95Wow64DeleteKey: return 1;
        case Rc95Wow64IsWow64Process:
        case Rc95Wow64SleepEx:
        case Rc95Wow64TlsSetValue:
        case Rc95Wow64WinWait:
        case Rc95Wow64ReleaseDC:
        case Rc95Wow64GetDeviceCaps:
        case Rc95Wow64CancelIoFile:
        case Rc95Wow64QueryProcess:
        case Rc95Wow64AlpcDisconnect:
        case Rc95Wow64UnmapSection:
        case Rc95Wow64HeapFree:
        case Rc95Wow64DeleteValueKey:
        case Rc95Wow64FsRedirection:
        case Rc95Wow64DelayExecution: return 2;
        case Rc95Wow64QueueUserApc:
        case Rc95Wow64WaitEx:
        case Rc95Wow64WinHeapAlloc:
        case Rc95Wow64WinHeapFree:
        case Rc95Wow64WinHeapSize:
        case Rc95Wow64GetPixel:
        case Rc95Wow64AlpcDeleteReserve:
        case Rc95Wow64AlpcCancel:
        case Rc95Wow64AlpcCreate:
        case Rc95Wow64Wait:
        case Rc95Wow64AlpcDeleteSection:
        case Rc95Wow64AlpcImpersonate:
        case Rc95Wow64OpenSection:
        case Rc95Wow64HeapSize:
        case Rc95Wow64OpenKey: return 3;
        case Rc95Wow64GetOverlappedResult:
        case Rc95Wow64MessageBoxW:
        case Rc95Wow64WinHeapReAlloc:
        case Rc95Wow64AlpcCreateReserve:
        case Rc95Wow64FreeMemory:
        case Rc95Wow64AlpcSetPort:
        case Rc95Wow64HeapAllocate: return 4;
        case Rc95Wow64WinReadFile:
        case Rc95Wow64WinWriteFile:
        case Rc95Wow64ProtectMemory:
        case Rc95Wow64QueryMemory:
        case Rc95Wow64AlpcQueryPort:
        case Rc95Wow64HeapReallocate:
        case Rc95Wow64QueryInformationProcess: return 5;
        case Rc95Wow64CreateThread:
        case Rc95Wow64AllocateMemory:
        case Rc95Wow64AlpcCreateSection:
        case Rc95Wow64AlpcOpenSenderProcess:
        case Rc95Wow64AlpcOpenSenderThread:
        case Rc95Wow64AlpcQueryMessage:
        case Rc95Wow64OpenFile:
        case Rc95Wow64QueryValueKey:
        case Rc95Wow64SetValueKey:
        case Rc95Wow64QueryVirtualMemory: return 6;
        case Rc95Wow64ReadMemory:
        case Rc95Wow64WriteMemory: return 5;
        case Rc95Wow64CreateSection:
        case Rc95Wow64CreateKey: return 7;
        case Rc95Wow64AlpcSendReceive: return 8;
        case Rc95Wow64AlpcAccept:
        case Rc95Wow64ReadFile:
        case Rc95Wow64WriteFile: return 9;
        case Rc95Wow64MapSection: return 10;
        case Rc95Wow64AlpcConnect:
        case Rc95Wow64CreateFile: return 11;
        default: return 0;
    }
}

/* Zero-extend addresses; sign-extend handle slots (including pseudohandles).
 * Never use the handle conversion for an address. */
RC95_WOW64_INLINE uint64_t
Rc95Wow64Handle(uint32_t Handle)
{
    return (Handle & UINT32_C(0x80000000)) ?
           (UINT64_C(0xffffffff00000000) | Handle) : Handle;
}

RC95_WOW64_INLINE int
Rc95Wow64GuestRange(uint32_t Address, size_t Length)
{
    if (!Address || Address > RC95_WOW64_USER_LIMIT) return 0;
    return Length <= (size_t)(RC95_WOW64_USER_LIMIT - Address) + 1;
}

/* Bounds check a requested range including native page/granularity
 * rounding.  A zero base means a blind reserve, not a valid fixed range. */
RC95_WOW64_INLINE int
Rc95Wow64RoundedRange(uint32_t Base, uint32_t Size, uint32_t Alignment)
{
    uint64_t End;
    if (!Size || !Alignment || (Alignment & (Alignment - 1))) return 0;
    End = (uint64_t)Base + Size;
    End = (End + Alignment - 1) & ~((uint64_t)Alignment - 1);
    return End <= (uint64_t)RC95_WOW64_USER_LIMIT + 1 &&
           (!Base || Rc95Wow64GuestRange(Base, Size));
}

/* Reject overlapping independent output slots before invoking a service. */
RC95_WOW64_INLINE int
Rc95Wow64Disjoint(uint32_t A, size_t Asize, uint32_t B, size_t Bsize)
{
    return !Asize || !Bsize || (A <= B ? Asize <= B - A : Bsize <= A - B);
}

/* Shared with the native ALPC transport: the only supported messages have
 * inline data and at most seven trailing alignment bytes. */
RC95_WOW64_INLINE int
Rc95AlpcValidInlineLengths(size_t HeaderSize, size_t TotalLength,
                          size_t DataLength, unsigned DataInfoOffset,
                          size_t Capacity)
{
    return !DataInfoOffset &&
           HeaderSize <= TotalLength && TotalLength <= Capacity &&
           TotalLength <= RC95_WOW64_ALPC_LIMIT &&
           DataLength <= TotalLength - HeaderSize &&
           TotalLength - HeaderSize - DataLength < 8;
}

RC95_WOW64_INLINE int
Rc95Wow64WidenMessage(const RC95_WOW64_MESSAGE32 *Guest,
                      size_t Capacity, RC95_WOW64_MESSAGE64 *Native)
{
    size_t Length;
    if (!Guest || !Native ||
        !Rc95AlpcValidInlineLengths(sizeof(*Guest), Guest->TotalLength,
                                    Guest->DataLength, Guest->DataInfoOffset,
                                    Capacity))
        return 0;
    Length = (size_t)Guest->TotalLength - sizeof(*Guest) + sizeof(*Native);
    if (Length > RC95_WOW64_ALPC_LIMIT) return 0;
    Native->DataLength = Guest->DataLength;
    Native->TotalLength = (uint16_t)Length;
    Native->Type = Guest->Type;
    Native->DataInfoOffset = 0;
    Native->ProcessId = Guest->ProcessId;
    Native->ThreadId = Guest->ThreadId;
    Native->MessageId = Guest->MessageId;
    Native->Reserved = 0;
    Native->ViewOrCallback = Guest->ViewOrCallback;
    return 1;
}

RC95_WOW64_INLINE int
Rc95Wow64NarrowMessage(const RC95_WOW64_MESSAGE64 *Native,
                       size_t Capacity, RC95_WOW64_MESSAGE32 *Guest)
{
    if (!Native || !Guest ||
        !Rc95AlpcValidInlineLengths(sizeof(*Native), Native->TotalLength,
                                    Native->DataLength, Native->DataInfoOffset,
                                    Capacity) ||
        Native->ProcessId > UINT32_MAX || Native->ThreadId > UINT32_MAX ||
        Native->ViewOrCallback > UINT32_MAX)
        return 0;
    Guest->DataLength = Native->DataLength;
    Guest->TotalLength = (uint16_t)(Native->TotalLength - sizeof(*Native) + sizeof(*Guest));
    Guest->Type = Native->Type;
    Guest->DataInfoOffset = 0;
    Guest->ProcessId = (uint32_t)Native->ProcessId;
    Guest->ThreadId = (uint32_t)Native->ThreadId;
    Guest->MessageId = Native->MessageId;
    Guest->ViewOrCallback = (uint32_t)Native->ViewOrCallback;
    return 1;
}

RC95_WOW64_INLINE size_t
Rc95Wow64NativeCapacity(size_t GuestCapacity)
{
    if (GuestCapacity < sizeof(RC95_WOW64_MESSAGE32)) return 0;
    if (GuestCapacity > RC95_WOW64_ALPC_LIMIT -
        (sizeof(RC95_WOW64_MESSAGE64) - sizeof(RC95_WOW64_MESSAGE32)))
        return RC95_WOW64_ALPC_LIMIT;
    return GuestCapacity + sizeof(RC95_WOW64_MESSAGE64) - sizeof(RC95_WOW64_MESSAGE32);
}

RC95_WOW64_INLINE int
Rc95Wow64GuestRequired(size_t NativeLength, uint32_t *Required)
{
    if (!Required || NativeLength < sizeof(RC95_WOW64_MESSAGE64) ||
        NativeLength > RC95_WOW64_ALPC_LIMIT)
        return 0;
    *Required = (uint32_t)(NativeLength - sizeof(RC95_WOW64_MESSAGE64) +
                          sizeof(RC95_WOW64_MESSAGE32));
    return 1;
}

RC95_WOW64_INLINE int
Rc95Wow64ValidAttributes(uint32_t Allocated, uint32_t Valid)
{
    return !(Allocated & ~RC95_WOW64_CONTEXT_ATTRIBUTE) && !(Valid & ~Allocated);
}

#endif
