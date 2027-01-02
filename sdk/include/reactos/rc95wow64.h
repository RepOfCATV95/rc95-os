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
#define RC95_WOW64_ABI_VERSION 16u
#define RC95_WOW64_HEAP_ZERO_MEMORY 8u
#define RC95_WOW64_HEAP_IN_PLACE_ONLY 16u
#define RC95_WOW64_PARAMS_NORMALIZED 1u
/* Private current-thread-only FS binding; not a Windows THREADINFOCLASS. */
#define RC95_WOW64_THREAD_TEB32_CLASS 0x10000u
#define RC95_WOW64_THREAD_BASIC32_CLASS 0x10001u
/* Private read/write syscall IOSB tag. The native kernel captures it before
 * creating an IRP; it is never inferred from the contents of a native IOSB. */
#define RC95_WOW64_IOSB_TAG 3u
#define RC95_WOW64_IOSB_APC_TAG 2u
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
    Rc95Wow64FlsAlloc,
    Rc95Wow64FlsGetValue,
    Rc95Wow64FlsSetValue,
    Rc95Wow64FlsFree, /* private index + captured callback frame */
    Rc95Wow64CreateEvent,
    Rc95Wow64OpenEvent,
    Rc95Wow64SetEvent,
    Rc95Wow64ResetEvent,
    Rc95Wow64ClearEvent,
    Rc95Wow64QueryEvent,
    Rc95Wow64CreateSemaphore,
    Rc95Wow64OpenSemaphore,
    Rc95Wow64ReleaseSemaphore,
    Rc95Wow64QuerySemaphore,
    Rc95Wow64WaitMultiple,
    Rc95Wow64CreateIoCompletion,
    Rc95Wow64OpenIoCompletion,
    Rc95Wow64QueryIoCompletion,
    Rc95Wow64SetIoCompletion,
    Rc95Wow64RemoveIoCompletion,
    Rc95Wow64SetInformationFile,
    Rc95Wow64QueueApcThread,
    Rc95Wow64TestAlert,
    Rc95Wow64DeviceIoControl,
    Rc95Wow64FsControl,
    Rc95Wow64CancelIoFileEx,
    Rc95Wow64AlpcOpenPortSection,
    Rc95Wow64AlpcOfferHandle,
    Rc95Wow64AlpcRedeemHandle,
    Rc95Wow64AlpcRevokeHandle,
    Rc95Wow64AlpcOfferSection,
    Rc95Wow64AlpcRevokeSecurity,
    Rc95Wow64AlpcAckCompletion,
    Rc95Wow64DuplicateObject,
    Rc95Wow64WinCancelIoEx,
    Rc95Wow64WinDeviceIoControl,
    Rc95Wow64WinDuplicateHandle,
    Rc95Wow64AlpcSendWithGrant,
    Rc95Wow64AlpcQueryCompletions,
    Rc95Wow64AlpcAckCompletions,
    Rc95Wow64AlpcCreateCompletionSnapshot,
    Rc95Wow64QueryInformationFile,
    Rc95Wow64QueryVolumeInformationFile,
    Rc95Wow64QueryDirectoryFile,
    Rc95Wow64EnumerateKey,
    Rc95Wow64EnumerateValueKey,
    Rc95Wow64QueryKey,
    Rc95Wow64FlushBuffersFile,
    Rc95Wow64AlpcOpenCompletionList,
    Rc95Wow64OpenProcess,
    Rc95Wow64OpenThread,
    Rc95Wow64QueryInformationThread,
    Rc95Wow64WinOpenProcess,
    Rc95Wow64WinOpenThread,
    Rc95Wow64WinGetExitCodeProcess,
    Rc95Wow64WinGetExitCodeThread,
    Rc95Wow64WinFlushFileBuffers,
    Rc95Wow64WinGetFileSizeEx,
    Rc95Wow64AlpcQueryPortSection,
    Rc95Wow64AlpcRevokeRequestCapabilities,
    Rc95Wow64AlpcCloseCompletionList,
    Rc95Wow64FlushInstructionCache,
    Rc95Wow64FlushVirtualMemory,
    Rc95Wow64LockVirtualMemory,
    Rc95Wow64UnlockVirtualMemory,
    Rc95Wow64QuerySection,
    Rc95Wow64SuspendThread,
    Rc95Wow64ResumeThread,
    Rc95Wow64SetInformationThread,
    Rc95Wow64SetInformationProcess,
    Rc95Wow64GetContextThread,
    Rc95Wow64SetContextThread,
    Rc95Wow64WinVirtualAlloc,
    Rc95Wow64WinVirtualFree,
    Rc95Wow64WinVirtualProtect,
    Rc95Wow64WinVirtualQuery,
    Rc95Wow64WinFlushInstructionCache,
    Rc95Wow64WinSuspendThread,
    Rc95Wow64WinResumeThread,
    Rc95Wow64GetDesktopWindow,
    Rc95Wow64GetClientRect,
    Rc95Wow64GetWindowRect,
    Rc95Wow64GetCursorPos,
    Rc95Wow64SetPixel,
    Rc95Wow64AlpcMapSectionView,
    Rc95Wow64AlpcQuerySectionView,
    Rc95Wow64AlpcDeleteSectionView,
    Rc95Wow64CreateMutant,
    Rc95Wow64OpenMutant,
    Rc95Wow64QueryMutant,
    Rc95Wow64ReleaseMutant,
    Rc95Wow64CreateTimer,
    Rc95Wow64OpenTimer,
    Rc95Wow64QueryTimer,
    Rc95Wow64SetTimer,
    Rc95Wow64CancelTimer,
    Rc95Wow64AlpcCreateSecurityContext,
    Rc95Wow64AlpcQuerySecurityContext,
    Rc95Wow64AlpcRevokeSecurityContext,
    Rc95Wow64AlpcDeleteSecurityContext,
    Rc95Wow64AlpcSendWithSecurity,
    Rc95Wow64AlpcAcceptSectionGrant,
    Rc95Wow64SignalAndWait,
    Rc95Wow64QuerySystemTime,
    Rc95Wow64QueryPerformanceCounter,
    Rc95Wow64QueryTimerResolution,
    Rc95Wow64SetTimerResolution,
    Rc95Wow64YieldExecution,
    Rc95Wow64LastOperation = Rc95Wow64YieldExecution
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

/* Private inline receive-queue policy. Query returns current charges and
 * limits; set accepts zero charges plus nonzero bounded limits. */
#define RC95_ALPC_QUEUE_INFORMATION_CLASS 0x10001u
#define RC95_ALPC_QUEUE_MESSAGES 64u
#define RC95_ALPC_QUEUE_BYTES (256u * 1024u)
#define RC95_ALPC_LISTENER_MESSAGES 512u
#define RC95_ALPC_LISTENER_BYTES (2u * 1024u * 1024u)
typedef struct _RC95_ALPC_QUEUE_INFORMATION
{
    uint32_t QueuedMessages, QueuedNativeBytes;
    uint32_t MessageLimit, NativeByteLimit;
} RC95_ALPC_QUEUE_INFORMATION;

/* Outstanding request entries retain sender identity/security and, for a
 * synchronous reply, the packet until the waiting call takes ownership. */
#define RC95_ALPC_REQUEST_INFORMATION_CLASS 0x10002u
#define RC95_ALPC_REQUEST_LIMIT 64u
#define RC95_ALPC_LISTENER_REQUEST_LIMIT 512u
typedef struct _RC95_ALPC_REQUEST_INFORMATION
{
    uint32_t OutstandingRequests, RequestLimit;
} RC95_ALPC_REQUEST_INFORMATION;

/* Native-sized bytes held by completed synchronous replies until the
 * issuing call collects them. Excludes ordinary receive queues. */
#define RC95_ALPC_REPLY_INFORMATION_CLASS 0x10003u
#define RC95_ALPC_REPLY_BYTES RC95_ALPC_QUEUE_BYTES
#define RC95_ALPC_LISTENER_REPLY_BYTES RC95_ALPC_LISTENER_BYTES
typedef struct _RC95_ALPC_REPLY_INFORMATION
{
    uint32_t RetainedReplies, RetainedNativeBytes, NativeByteLimit;
} RC95_ALPC_REPLY_INFORMATION;

/* Private snapshot of a retained request on an access-checked channel.
 * State is not a promise that the entry remains after the query returns. */
#define RC95_ALPC_MESSAGE_STATE_CLASS 0x10000u
#define RC95_ALPC_REQUEST_QUEUED 1u
#define RC95_ALPC_REQUEST_DELIVERED 2u
#define RC95_ALPC_REQUEST_REPLIED 3u
#define RC95_ALPC_REQUEST_CANCELLED 4u
#define RC95_ALPC_REQUEST_ASYNC 1u
typedef struct _RC95_ALPC_MESSAGE_STATE
{
    uint32_t State, Status, Flags, SenderSide, NativeReplyBytes;
} RC95_ALPC_MESSAGE_STATE;

/* Registered section capacity, not the lifetime/size of independently
 * opened handles or memory manager views. Listener counts both endpoints. */
#define RC95_ALPC_SECTION_INFORMATION_CLASS 0x10004u
/* Registration authority is distinct from the backing section's protection.
 * With this private flag an imported section needs only QUERY/MAP_READ. */
#define RC95_ALPC_SECTION_READ_ONLY UINT32_C(0x80000000)
typedef struct _RC95_ALPC_PORT_SECTION_INFO
{
    uint32_t Size, Access, Flags, Reserved;
} RC95_ALPC_PORT_SECTION_INFO;

/* RC95-managed, committed pagefile view (not Windows ALPC_DATA_VIEW_ATTR). */
#define RC95_ALPC_VIEW_PORT_LIMIT 16u
#define RC95_ALPC_VIEW_GLOBAL_LIMIT 256u
#define RC95_ALPC_VIEW_GLOBAL_BYTES (128u * 1024u * 1024u)
typedef struct _RC95_ALPC_VIEW_INFORMATION
{
    uint32_t Id, SectionId, Base, Size, Protection, Reserved;
} RC95_ALPC_VIEW_INFORMATION;

#define RC95_ALPC_SECURITY_PORT_LIMIT 16u
#define RC95_ALPC_SECURITY_GLOBAL_LIMIT 256u
#define RC95_ALPC_SECURITY_ACTIVE 1u
#define RC95_ALPC_SECURITY_REVOKED 2u
typedef struct _RC95_ALPC_SECURITY_CONTEXT_INFO
{
    uint32_t Id, State, OutstandingRequests, Reserved;
} RC95_ALPC_SECURITY_CONTEXT_INFO;
typedef struct _RC95_ALPC_ACCEPTED_SECTION_INFO
{
    uint32_t Id, Size, Access, Flags;
} RC95_ALPC_ACCEPTED_SECTION_INFO;

/* Fixed x86 query layouts. Explicit padding never leaks native stack bytes. */
typedef struct _RC95_WOW64_MUTANT_BASIC32
{
    int32_t CurrentCount;
    uint8_t OwnedByCaller, AbandonedState, Reserved[2];
} RC95_WOW64_MUTANT_BASIC32;
typedef struct _RC95_WOW64_TIMER_BASIC32
{
    int64_t TimeRemaining;
    uint8_t SignalState, Reserved[7];
} RC95_WOW64_TIMER_BASIC32;
#define RC95_ALPC_SECTION_COUNT 16u
#define RC95_ALPC_SECTION_CAPACITY (16u * 1024u * 1024u)
#define RC95_ALPC_LISTENER_SECTION_COUNT 64u
#define RC95_ALPC_LISTENER_SECTION_CAPACITY (64u * 1024u * 1024u)
typedef struct _RC95_ALPC_SECTION_INFORMATION
{
    uint32_t RegisteredSections, RegisteredBytes, SectionLimit, ByteLimit;
} RC95_ALPC_SECTION_INFORMATION;

/* Explicit one-shot request grant; NOT the Windows ALPC handle attribute.
 * All participating ports opt in. A live waiter owns at most one grant. */
#define RC95_ALPC_PORTFLG_HANDLE_GRANTS UINT32_C(0x80000000)
#define RC95_ALPC_MESSAGE_GRANT_CLASS 0x10001u
#define RC95_ALPC_SEND_NO_IMPERSONATION 1u
#define RC95_ALPC_SEND_SECTION_GRANT 2u
#define RC95_ALPC_SEND_POLICY_MASK (RC95_ALPC_SEND_NO_IMPERSONATION | RC95_ALPC_SEND_SECTION_GRANT)
#define RC95_ALPC_REVOKE_GRANT 1u
#define RC95_ALPC_REVOKE_IMPERSONATION 2u
#define RC95_ALPC_REVOKE_MASK (RC95_ALPC_REVOKE_GRANT | RC95_ALPC_REVOKE_IMPERSONATION)
#define RC95_ALPC_GRANT_NONE 0u
#define RC95_ALPC_GRANT_OFFERED 1u
#define RC95_ALPC_GRANT_CLAIMED 2u
#define RC95_ALPC_GRANT_REVOKED 3u
#define RC95_ALPC_GRANT_EVENT 1u
#define RC95_ALPC_GRANT_SEMAPHORE 2u
#define RC95_ALPC_GRANT_SECTION 3u
#define RC95_ALPC_GRANT_COMPLETION 4u
typedef struct _RC95_ALPC_GRANT_INFORMATION
{
    uint32_t State, Access, Kind;
} RC95_ALPC_GRANT_INFORMATION;

/* Private completion notifications: bounded, acknowledge-by-sequence
 * journal. Notifications are hints; they never consume transport packets. */
#define RC95_ALPC_PORTFLG_COMPLETION_LOG UINT32_C(0x40000000)
#define RC95_ALPC_COMPLETION_INFORMATION_CLASS 0x10005u
#define RC95_ALPC_COMPLETION_LIMIT 32u
typedef struct _RC95_ALPC_COMPLETION_RECORD
{
    uint32_t Sequence, MessageId, Type, NativeBytes;
} RC95_ALPC_COMPLETION_RECORD;
typedef struct _RC95_ALPC_COMPLETION_INFORMATION
{
    uint32_t Count, Dropped, Limit, Reserved;
    RC95_ALPC_COMPLETION_RECORD Head;
} RC95_ALPC_COMPLETION_INFORMATION;

#define RC95_ALPC_COMPLETION_SNAPSHOT_VERSION 1u
typedef struct _RC95_ALPC_COMPLETION_SNAPSHOT
{
    uint32_t Version, Count, Dropped, Limit;
    RC95_ALPC_COMPLETION_RECORD Records[RC95_ALPC_COMPLETION_LIMIT];
} RC95_ALPC_COMPLETION_SNAPSHOT;

/* Read-only live mirror: one writer under the port mutex. Readers sample
 * an even Generation, copy, issue an acquire barrier, then recheck it.
 * They must never acknowledge using a stale or inconsistent snapshot. */
#define RC95_ALPC_COMPLETION_LIST_VERSION 1u
#define RC95_ALPC_COMPLETION_LIST_CLOSED 1u
#define RC95_ALPC_COMPLETION_LIST_MAX_PORTS 256u
typedef struct _RC95_ALPC_COMPLETION_LIST
{
    uint32_t Generation, Version, Flags, Count, Dropped, Limit;
    RC95_ALPC_COMPLETION_RECORD Records[RC95_ALPC_COMPLETION_LIMIT];
} RC95_ALPC_COMPLETION_LIST;

typedef struct _RC95_ALPC_COMPLETION_LOG
{
    uint32_t First, Count, Dropped, LastSequence;
    RC95_ALPC_COMPLETION_RECORD Records[RC95_ALPC_COMPLETION_LIMIT];
} RC95_ALPC_COMPLETION_LOG;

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

typedef struct _RC95_WOW64_THREAD_BASIC32
{
    uint32_t ExitStatus, Teb, ProcessId, ThreadId, AffinityMask, Priority, BasePriority;
} RC95_WOW64_THREAD_BASIC32;

typedef struct _RC95_WOW64_CLIENT_ID32
{
    uint32_t ProcessId, ThreadId;
} RC95_WOW64_CLIENT_ID32;

/* Fixed RC95 section-basic record: explicit 32-bit address and a
 * split unsigned 64-bit size, independent of host alignment. */
typedef struct _RC95_WOW64_SECTION_BASIC32
{
    uint32_t BaseAddress, Attributes, SizeLow, SizeHigh;
} RC95_WOW64_SECTION_BASIC32;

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

RC95_WOW64_INLINE void
Rc95AlpcCompletionPush(RC95_ALPC_COMPLETION_LOG *log, uint32_t id,
                       uint32_t type, uint32_t bytes)
{
    RC95_ALPC_COMPLETION_RECORD *record;
    if (log->Count == RC95_ALPC_COMPLETION_LIMIT || log->LastSequence == UINT32_MAX)
    {
        if (log->Dropped != UINT32_MAX) ++log->Dropped;
        return;
    }
    record = &log->Records[(log->First + log->Count) % RC95_ALPC_COMPLETION_LIMIT];
    record->Sequence = ++log->LastSequence;
    record->MessageId = id;
    record->Type = type;
    record->NativeBytes = bytes;
    ++log->Count;
}

RC95_WOW64_INLINE uint32_t
Rc95AlpcCompletionCopy(const RC95_ALPC_COMPLETION_LOG *log,
                      RC95_ALPC_COMPLETION_RECORD *records, uint32_t capacity)
{
    uint32_t i, count = capacity < log->Count ? capacity : log->Count;
    for (i = 0; i < count; ++i)
        records[i] = log->Records[(log->First + i) % RC95_ALPC_COMPLETION_LIMIT];
    return count;
}

RC95_WOW64_INLINE int
Rc95AlpcCompletionGenerationValid(uint32_t before, uint32_t after)
{
    return !(before & 1u) && before == after;
}

RC95_WOW64_INLINE int
Rc95AlpcCompletionAckRange(RC95_ALPC_COMPLETION_LOG *log, uint32_t sequence,
                          uint32_t count)
{
    if (!sequence || !count || count > log->Count ||
        log->Records[log->First].Sequence != sequence)
        return 0;
    log->First = (log->First + count) % RC95_ALPC_COMPLETION_LIMIT;
    log->Count -= count;
    return 1;
}

RC95_WOW64_INLINE int
Rc95AlpcCompletionAck(RC95_ALPC_COMPLETION_LOG *log, uint32_t sequence)
{
    return Rc95AlpcCompletionAckRange(log, sequence, 1);
}

RC95_WOW64_INLINE int
Rc95AlpcQueueCanCharge(const RC95_ALPC_QUEUE_INFORMATION *info, size_t length)
{
    return info->QueuedMessages < info->MessageLimit &&
           info->QueuedNativeBytes <= info->NativeByteLimit &&
           length <= info->NativeByteLimit - info->QueuedNativeBytes;
}

RC95_WOW64_INLINE int
Rc95AlpcQueueValidLimits(const RC95_ALPC_QUEUE_INFORMATION *info, int listener)
{
    return !info->QueuedMessages && !info->QueuedNativeBytes &&
           info->MessageLimit && info->NativeByteLimit &&
           info->MessageLimit <= (listener ? RC95_ALPC_LISTENER_MESSAGES : RC95_ALPC_QUEUE_MESSAGES) &&
           info->NativeByteLimit <= (listener ? RC95_ALPC_LISTENER_BYTES : RC95_ALPC_QUEUE_BYTES);
}

RC95_WOW64_INLINE int
Rc95AlpcRequestCanCharge(const RC95_ALPC_REQUEST_INFORMATION *info)
{
    return info->OutstandingRequests < info->RequestLimit;
}

RC95_WOW64_INLINE int
Rc95AlpcRequestValidLimit(const RC95_ALPC_REQUEST_INFORMATION *info, int listener)
{
    return !info->OutstandingRequests && info->RequestLimit &&
           info->RequestLimit <= (listener ? RC95_ALPC_LISTENER_REQUEST_LIMIT : RC95_ALPC_REQUEST_LIMIT);
}

RC95_WOW64_INLINE int
Rc95AlpcReplyCanCharge(const RC95_ALPC_REPLY_INFORMATION *info, size_t length)
{
    return info->RetainedNativeBytes <= info->NativeByteLimit &&
           length <= info->NativeByteLimit - info->RetainedNativeBytes;
}

RC95_WOW64_INLINE int
Rc95AlpcReplyValidLimit(const RC95_ALPC_REPLY_INFORMATION *info, int listener)
{
    return !info->RetainedReplies && !info->RetainedNativeBytes &&
           info->NativeByteLimit &&
           info->NativeByteLimit <= (listener ? RC95_ALPC_LISTENER_REPLY_BYTES : RC95_ALPC_REPLY_BYTES);
}

RC95_WOW64_INLINE int
Rc95AlpcSectionCanCharge(const RC95_ALPC_SECTION_INFORMATION *info, size_t size)
{
    return info->RegisteredSections < info->SectionLimit &&
           info->RegisteredBytes <= info->ByteLimit &&
           size <= info->ByteLimit - info->RegisteredBytes;
}

RC95_WOW64_INLINE int
Rc95AlpcSectionValidLimit(const RC95_ALPC_SECTION_INFORMATION *info, int listener)
{
    return !info->RegisteredSections && !info->RegisteredBytes &&
           info->SectionLimit && info->ByteLimit &&
           info->SectionLimit <= (listener ? RC95_ALPC_LISTENER_SECTION_COUNT : RC95_ALPC_SECTION_COUNT) &&
           info->ByteLimit <= (listener ? RC95_ALPC_LISTENER_SECTION_CAPACITY : RC95_ALPC_SECTION_CAPACITY);
}

RC95_WOW64_INLINE int
Rc95AlpcGrantCanClaim(const RC95_ALPC_GRANT_INFORMATION *info, uint32_t access)
{
    return info->State == RC95_ALPC_GRANT_OFFERED && access && !(access & ~info->Access);
}

/* Guest-only Win32/FLS operations occupy the original contiguous range.
 * Later native service opcodes must not be routed through Win32 veneers. */
RC95_WOW64_INLINE int
Rc95Wow64Win32Operation(unsigned operation)
{
    return (operation >= Rc95Wow64GetLastError && operation <= Rc95Wow64FlsFree) ||
           (operation >= Rc95Wow64WinCancelIoEx && operation <= Rc95Wow64WinDuplicateHandle) ||
           (operation >= Rc95Wow64WinOpenProcess && operation <= Rc95Wow64WinGetFileSizeEx) ||
           (operation >= Rc95Wow64WinVirtualAlloc && operation <= Rc95Wow64SetPixel);
}

RC95_WOW64_INLINE unsigned
Rc95Wow64ArgumentCount(unsigned Operation)
{
    switch (Operation)
    {
        case Rc95Wow64YieldExecution:
        case Rc95Wow64GetDesktopWindow:
        case Rc95Wow64TestAlert:
        case Rc95Wow64GetLastError:
        case Rc95Wow64GetCurrentProcess:
        case Rc95Wow64GetCurrentThread:
        case Rc95Wow64GetCurrentProcessId:
        case Rc95Wow64GetCurrentThreadId:
        case Rc95Wow64GetProcessHeap:
        case Rc95Wow64TlsAlloc:
        case Rc95Wow64GetCommandLineW: return 0;
        case Rc95Wow64QuerySystemTime:
        case Rc95Wow64AlpcCloseCompletionList:
        case Rc95Wow64WinSuspendThread:
        case Rc95Wow64WinResumeThread:
        case Rc95Wow64GetCursorPos:
        case Rc95Wow64ClearEvent:
        case Rc95Wow64FlsAlloc:
        case Rc95Wow64FlsGetValue:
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
        case Rc95Wow64WinFlushFileBuffers:
        case Rc95Wow64Close:
        case Rc95Wow64QueryAbi:
        case Rc95Wow64QueryEnvironment:
        case Rc95Wow64DeleteKey: return 1;
        case Rc95Wow64AlpcDeleteSectionView:
        case Rc95Wow64ReleaseMutant:
        case Rc95Wow64CancelTimer:
        case Rc95Wow64AlpcCreateSecurityContext:
        case Rc95Wow64AlpcRevokeSecurityContext:
        case Rc95Wow64AlpcDeleteSecurityContext:
        case Rc95Wow64QueryPerformanceCounter:
        case Rc95Wow64SuspendThread:
        case Rc95Wow64ResumeThread:
        case Rc95Wow64GetContextThread:
        case Rc95Wow64SetContextThread:
        case Rc95Wow64GetClientRect:
        case Rc95Wow64GetWindowRect:
        case Rc95Wow64AlpcOpenCompletionList:
        case Rc95Wow64WinGetExitCodeProcess:
        case Rc95Wow64WinGetExitCodeThread:
        case Rc95Wow64WinGetFileSizeEx:
        case Rc95Wow64AlpcRevokeHandle:
        case Rc95Wow64AlpcRevokeSecurity:
        case Rc95Wow64AlpcCreateCompletionSnapshot:
        case Rc95Wow64FlushBuffersFile:
        case Rc95Wow64AlpcAckCompletion:
        case Rc95Wow64WinCancelIoEx:
        case Rc95Wow64SetEvent:
        case Rc95Wow64ResetEvent:
        case Rc95Wow64FlsSetValue:
        case Rc95Wow64FlsFree:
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
        case Rc95Wow64AlpcQuerySectionView:
        case Rc95Wow64OpenMutant:
        case Rc95Wow64OpenTimer:
        case Rc95Wow64AlpcQuerySecurityContext:
        case Rc95Wow64QueryTimerResolution:
        case Rc95Wow64SetTimerResolution:
        case Rc95Wow64AlpcQueryPortSection:
        case Rc95Wow64AlpcRevokeRequestCapabilities:
        case Rc95Wow64FlushInstructionCache:
        case Rc95Wow64WinVirtualFree:
        case Rc95Wow64WinVirtualQuery:
        case Rc95Wow64WinFlushInstructionCache:
        case Rc95Wow64WinOpenProcess:
        case Rc95Wow64WinOpenThread:
        case Rc95Wow64AlpcAckCompletions:
        case Rc95Wow64CancelIoFileEx:
        case Rc95Wow64OpenEvent:
        case Rc95Wow64OpenSemaphore:
        case Rc95Wow64ReleaseSemaphore:
        case Rc95Wow64OpenIoCompletion:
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
        case Rc95Wow64AlpcAcceptSectionGrant:
        case Rc95Wow64SignalAndWait:
        case Rc95Wow64CreateMutant:
        case Rc95Wow64CreateTimer:
        case Rc95Wow64FlushVirtualMemory:
        case Rc95Wow64LockVirtualMemory:
        case Rc95Wow64UnlockVirtualMemory:
        case Rc95Wow64SetInformationThread:
        case Rc95Wow64SetInformationProcess:
        case Rc95Wow64WinVirtualAlloc:
        case Rc95Wow64WinVirtualProtect:
        case Rc95Wow64SetPixel:
        case Rc95Wow64OpenProcess:
        case Rc95Wow64OpenThread:
        case Rc95Wow64AlpcQueryCompletions:
        case Rc95Wow64AlpcOpenPortSection:
        case Rc95Wow64AlpcOfferHandle:
        case Rc95Wow64AlpcOfferSection:
        case Rc95Wow64AlpcRedeemHandle:
        case Rc95Wow64CreateIoCompletion:
        case Rc95Wow64GetOverlappedResult:
        case Rc95Wow64MessageBoxW:
        case Rc95Wow64WinHeapReAlloc:
        case Rc95Wow64AlpcCreateReserve:
        case Rc95Wow64FreeMemory:
        case Rc95Wow64AlpcSetPort:
        case Rc95Wow64HeapAllocate: return 4;
        case Rc95Wow64AlpcMapSectionView:
        case Rc95Wow64QueryMutant:
        case Rc95Wow64QueryTimer:
        case Rc95Wow64QuerySection:
        case Rc95Wow64QueryInformationThread:
        case Rc95Wow64QueryInformationFile:
        case Rc95Wow64QueryVolumeInformationFile:
        case Rc95Wow64QueryKey:
        case Rc95Wow64SetInformationFile:
        case Rc95Wow64QueueApcThread:
        case Rc95Wow64CreateEvent:
        case Rc95Wow64QueryEvent:
        case Rc95Wow64CreateSemaphore:
        case Rc95Wow64QuerySemaphore:
        case Rc95Wow64WaitMultiple:
        case Rc95Wow64QueryIoCompletion:
        case Rc95Wow64SetIoCompletion:
        case Rc95Wow64RemoveIoCompletion:
        case Rc95Wow64WinReadFile:
        case Rc95Wow64WinWriteFile:
        case Rc95Wow64ProtectMemory:
        case Rc95Wow64QueryMemory:
        case Rc95Wow64AlpcQueryPort:
        case Rc95Wow64HeapReallocate:
        case Rc95Wow64QueryInformationProcess: return 5;
        case Rc95Wow64EnumerateKey:
        case Rc95Wow64EnumerateValueKey:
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
        case Rc95Wow64SetTimer:
        case Rc95Wow64DuplicateObject:
        case Rc95Wow64WinDuplicateHandle:
        case Rc95Wow64CreateSection:
        case Rc95Wow64CreateKey: return 7;
        case Rc95Wow64WinDeviceIoControl:
        case Rc95Wow64AlpcSendReceive: return 8;
        case Rc95Wow64AlpcSendWithSecurity:
        case Rc95Wow64AlpcAccept:
        case Rc95Wow64ReadFile:
        case Rc95Wow64WriteFile: return 9;
        case Rc95Wow64DeviceIoControl:
        case Rc95Wow64FsControl:
        case Rc95Wow64MapSection: return 10;
        case Rc95Wow64AlpcSendWithGrant:
        case Rc95Wow64QueryDirectoryFile:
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
/* A tag is accepted only on the explicit read/write path and only on an
 * aligned, complete guest IOSB. Native user pointers are not narrowed. */
RC95_WOW64_INLINE int
Rc95Wow64DecodeIosb(uint64_t tagged, uint32_t *address)
{
    if (((tagged & 3u) != RC95_WOW64_IOSB_TAG &&
         (tagged & 3u) != RC95_WOW64_IOSB_APC_TAG) ||
        tagged > UINT32_MAX ||
        !Rc95Wow64GuestRange((uint32_t)tagged & ~3u, 8))
        return 0;
    *address = (uint32_t)tagged & ~3u;
    return 1;
}

/* Buffered and MDL-backed direct I/O only. Payloads with embedded
 * pointers require a separate protocol-specific marshaller. */
#define RC95_WOW64_CONTROL_LIMIT (1024u * 1024u)
RC95_WOW64_INLINE int
Rc95Wow64ControlValid(uint32_t iosb, uint32_t code, uint32_t input,
                      uint32_t inlen, uint32_t output, uint32_t outlen)
{
    return (code & 3u) != 3u &&
           inlen <= RC95_WOW64_CONTROL_LIMIT && outlen <= RC95_WOW64_CONTROL_LIMIT &&
           Rc95Wow64GuestRange(iosb, 8) &&
           (!inlen || Rc95Wow64GuestRange(input, inlen)) &&
           (!outlen || Rc95Wow64GuestRange(output, outlen)) &&
           (!inlen || (uint64_t)iosb + 8 <= input || (uint64_t)input + inlen <= iosb) &&
           (!outlen || (uint64_t)iosb + 8 <= output || (uint64_t)output + outlen <= iosb);
}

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
