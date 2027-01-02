/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Minimal host-only native-call test shim for the WOW64 bridge
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t BOOLEAN, UCHAR;
typedef uint32_t *PULONG;
typedef uint16_t USHORT, WCHAR, *PWCHAR;
typedef uint32_t ULONG;
typedef int32_t LONG;
typedef uintptr_t ULONG_PTR;
typedef size_t SIZE_T;
typedef int32_t NTSTATUS;
typedef void VOID, *PVOID, *HANDLE, *PSID;
typedef HANDLE *PHANDLE, ALPC_HANDLE, *PALPC_HANDLE;
typedef SIZE_T *PSIZE_T;
typedef int SECURITY_IMPERSONATION_LEVEL;
typedef struct { int64_t QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef enum { ViewShare = 1, ViewUnmap = 2 } SECTION_INHERIT;
typedef struct { ULONG Length; int ImpersonationLevel; BOOLEAN ContextTrackingMode, EffectiveOnly; } SECURITY_QUALITY_OF_SERVICE;
typedef struct { uint8_t Revision, SubAuthorityCount, IdentifierAuthority[6]; ULONG SubAuthority[1]; } SID;
typedef struct { USHORT Length, MaximumLength; uint16_t *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct { ULONG Length; HANDLE RootDirectory; PUNICODE_STRING ObjectName; ULONG Attributes; PVOID SecurityDescriptor, SecurityQualityOfService; } OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;
typedef struct {
    union { struct { int16_t DataLength, TotalLength; } s1; ULONG Length; } u1;
    union { struct { int16_t Type, DataInfoOffset; } s2; ULONG ZeroInit; } u2;
    struct { HANDLE UniqueProcess, UniqueThread; } ClientId;
    ULONG MessageId;
    union { SIZE_T ClientViewSize; ULONG CallbackId; };
} PORT_MESSAGE, *PPORT_MESSAGE;
typedef struct { ULONG Flags; SECURITY_QUALITY_OF_SERVICE SecurityQos; SIZE_T MaxMessageLength, MemoryBandwidth, MaxPoolUsage, MaxSectionSize, MaxViewSize, MaxTotalSectionSize; ULONG DupObjectTypes, Reserved; } ALPC_PORT_ATTRIBUTES, *PALPC_PORT_ATTRIBUTES;
typedef struct { ULONG AllocatedAttributes, ValidAttributes; } ALPC_MESSAGE_ATTRIBUTES, *PALPC_MESSAGE_ATTRIBUTES;
typedef struct { PVOID PortContext, MessageContext; ULONG Sequence, MessageId, CallbackId; } ALPC_CONTEXT_ATTR, *PALPC_CONTEXT_ATTR;

typedef struct { PVOID BaseAddress, AllocationBase; ULONG AllocationProtect; SIZE_T RegionSize; ULONG State, Protect, Type; } MEMORY_BASIC_INFORMATION;
typedef struct { ULONG Flags, SequenceNo; PVOID PortContext; } ALPC_BASIC_INFORMATION;
typedef struct { PVOID CompletionKey; HANDLE CompletionPort; } ALPC_PORT_ASSOCIATE_COMPLETION_PORT;
typedef enum { AlpcBasicInformation, AlpcPortInformation, AlpcAssociateCompletionPortInformation } ALPC_PORT_INFORMATION_CLASS;
typedef enum { AlpcMessageSidInformation, AlpcMessageTokenModifiedIdInformation } ALPC_MESSAGE_INFORMATION_CLASS;

#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE 0x8000u
#define MEM_TOP_DOWN 0x100000u
#define ALPC_MSGFLG_REPLY_MESSAGE 0x1u
#define ALPC_MSGFLG_RELEASE_MESSAGE 0x10000u
#define ALPC_MESSAGE_CONTEXT_ATTRIBUTE 0x20000000u
#define RC95_ALPC_INLINE_LIMIT 0x7fffu
#define SID_REVISION 1u
#define SID_MAX_SUB_AUTHORITIES 15u
#define SECURITY_MAX_SID_SIZE 68u
#define MAXULONG UINT32_MAX
#define NTAPI
#define CONST const
#define TRUE 1
#define FALSE 0
#define RTL_NUMBER_OF(a) (sizeof(a)/sizeof((a)[0]))
#define MAXUSHORT UINT16_MAX
#define STATUS_NAME_TOO_LONG ((NTSTATUS)0xc0000106u)
#define STATUS_OBJECT_NAME_INVALID ((NTSTATUS)0xc0000033u)
#define SE_SELF_RELATIVE 0x8000
#define SE_DACL_PRESENT 4
#define SE_SACL_PRESENT 16
#define SECURITY_DESCRIPTOR_REVISION 1
#define STATUS_INVALID_SECURITY_DESCR ((NTSTATUS)0xc0000079u)
typedef struct { uint8_t Revision, Reserved; uint16_t AclSize, AceCount, Reserved2; } ACL, *PACL;
#define RtlCompareMemory(a,b,n) (memcmp(a,b,n)==0 ? (n) : 0)
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xc0000001u)
#define STATUS_PENDING 0x103
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005u)
#define SYNCHRONIZE 0x100000u
#define DUPLICATE_CLOSE_SOURCE 1
#define DUPLICATE_SAME_ACCESS 2
#define DUPLICATE_SAME_ATTRIBUTES 4
#define OBJ_INHERIT 2
#define FILE_SYNCHRONOUS_IO_ALERT 0x10
#define FILE_SYNCHRONOUS_IO_NONALERT 0x20
#define KEY_WOW64_32KEY 0x200
#define KEY_WOW64_64KEY 0x100
#define NtCurrentProcess() ((HANDLE)(uintptr_t)UINTPTR_MAX)
#define NtCurrentThread() ((HANDLE)(uintptr_t)(UINTPTR_MAX - 1))
#define MAP_PROCESS 1u
#define MAP_SYSTEM 2u
#define C_ASSERT(x) _Static_assert(x, #x)
#define FIELD_OFFSET(type, field) offsetof(type, field)
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xc0000004u)
#define STATUS_INVALID_INFO_CLASS ((NTSTATUS)0xc0000003u)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xc000000du)
#define STATUS_ACCESS_VIOLATION ((NTSTATUS)0xc0000005u)
#define STATUS_INTEGER_OVERFLOW ((NTSTATUS)0xc0000095u)
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xc00000bbu)
#define STATUS_NOT_IMPLEMENTED ((NTSTATUS)0xc0000002u)
#define STATUS_NO_MEMORY ((NTSTATUS)0xc0000017u)
#define STATUS_PARTIAL_COPY ((NTSTATUS)0x8000000du)
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xc0000023u)
#define STATUS_INVALID_SID ((NTSTATUS)0xc0000078u)
#define _SEH2_TRY if (1)
#define _SEH2_EXCEPT(x) else
#define _SEH2_YIELD(x) x
#define _SEH2_END
#define _SEH2_GetExceptionCode() STATUS_ACCESS_VIOLATION
#define RtlCopyMemory(d,s,n) memcpy(d,s,n)
#define RtlZeroMemory(d,n) memset(d,0,n)
#define UlongToPtr(x) ((PVOID)(uintptr_t)(ULONG)(x))
#define PtrToUlong(x) ((ULONG)(uintptr_t)(x))
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define HEAP_ZERO_MEMORY 8
#define RtlGetProcessHeap() NULL
#define RtlAllocateHeap(h,f,n) calloc(1,n)
#define RtlFreeHeap(h,f,p) free(p)
#define InitializeObjectAttributes(o,n,a,r,s) do { (o)->Length=sizeof(*(o)); (o)->ObjectName=(n); (o)->Attributes=(a); (o)->RootDirectory=(r); (o)->SecurityDescriptor=(s); (o)->SecurityQualityOfService=NULL; } while (0)

typedef enum { ProcessBasicInformation=0, ProcessTimes=4, ProcessDefaultHardErrorMode=12, ProcessHandleCount=20, ProcessAffinityMask=21, ProcessPriorityBoost=22,
               ProcessSessionInformation=24, ProcessWow64Information=26 } PROCESSINFOCLASS;
typedef enum { ThreadBasicInformation=0, ThreadTimes=1, ThreadPriority=2,
               ThreadBasePriority=3, ThreadAffinityMask=4, ThreadPriorityBoost=14 } THREADINFOCLASS;
typedef enum { SectionBasicInformation=0, SectionImageInformation=1 } SECTION_INFORMATION_CLASS;
typedef struct { PVOID BaseAddress; ULONG Attributes; LARGE_INTEGER Size; } SECTION_BASIC_INFORMATION;
/* Opaque test buffer for the public native WOW64_CONTEXT layout. The mock
 * exercises transfer size and ContextFlags, not register interpretation. */
typedef struct { ULONG ContextFlags; ULONG Payload[178]; } WOW64_CONTEXT;
enum { MemoryBasicInformation = 0 };
typedef struct { HANDLE UniqueProcess, UniqueThread; } CLIENT_ID;
typedef struct { NTSTATUS ExitStatus; PVOID PebBaseAddress; ULONG_PTR AffinityMask;
                 LONG BasePriority; ULONG_PTR UniqueProcessId, InheritedFromUniqueProcessId; } PROCESS_BASIC_INFORMATION;
typedef struct { LARGE_INTEGER CreateTime, ExitTime, KernelTime, UserTime; } KERNEL_USER_TIMES;
NTSTATUS NtQueryInformationThread(HANDLE, THREADINFOCLASS, PVOID, ULONG, PULONG);
NTSTATUS NtSuspendThread(HANDLE, PULONG);
NTSTATUS NtResumeThread(HANDLE, PULONG);
NTSTATUS NtSetInformationThread(HANDLE, THREADINFOCLASS, PVOID, ULONG);
NTSTATUS NtSetInformationProcess(HANDLE, PROCESSINFOCLASS, PVOID, ULONG);
NTSTATUS RtlWow64GetThreadContext(HANDLE, WOW64_CONTEXT *);
NTSTATUS RtlWow64SetThreadContext(HANDLE, WOW64_CONTEXT *);
NTSTATUS NtOpenProcess(PHANDLE, ULONG, POBJECT_ATTRIBUTES, CLIENT_ID *);
NTSTATUS NtOpenThread(PHANDLE, ULONG, POBJECT_ATTRIBUTES, CLIENT_ID *);
NTSTATUS NtQueryInformationProcess(HANDLE, int, PVOID, ULONG, ULONG *);
NTSTATUS NtReadVirtualMemory(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtWriteVirtualMemory(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtClose(HANDLE);
NTSTATUS NtAllocateVirtualMemory(HANDLE, PVOID *, ULONG_PTR, PSIZE_T, ULONG, ULONG);
NTSTATUS NtFreeVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG);
NTSTATUS NtProtectVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG, ULONG *);
NTSTATUS NtFlushInstructionCache(HANDLE, PVOID, SIZE_T);
NTSTATUS NtLockVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG);
NTSTATUS NtUnlockVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG);
NTSTATUS NtQuerySection(HANDLE, SECTION_INFORMATION_CLASS, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtQueryVirtualMemory(HANDLE, PVOID, int, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtWaitForSingleObject(HANDLE, BOOLEAN, PLARGE_INTEGER);
NTSTATUS NtCreateSection(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
NTSTATUS NtOpenSection(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtMapViewOfSection(HANDLE, HANDLE, PVOID *, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, SECTION_INHERIT, ULONG, ULONG);
NTSTATUS NtUnmapViewOfSection(HANDLE, PVOID);
int RtlValidSid(PSID);

NTSTATUS NtAlpcCreatePort(PHANDLE, POBJECT_ATTRIBUTES, PALPC_PORT_ATTRIBUTES);
NTSTATUS NtAlpcConnectPort(PHANDLE, PUNICODE_STRING, POBJECT_ATTRIBUTES, PALPC_PORT_ATTRIBUTES, ULONG, PSID, PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER);
NTSTATUS NtAlpcAcceptConnectPort(PHANDLE, HANDLE, ULONG, POBJECT_ATTRIBUTES, PALPC_PORT_ATTRIBUTES, PVOID, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES, BOOLEAN);
NTSTATUS NtAlpcSendWaitReceivePort(HANDLE, ULONG, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES, PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER);
NTSTATUS NtAlpcDisconnectPort(HANDLE, ULONG);
NTSTATUS NtAlpcCancelMessage(HANDLE, ULONG, PALPC_CONTEXT_ATTR);
NTSTATUS NtAlpcQueryInformation(HANDLE, ALPC_PORT_INFORMATION_CLASS, PVOID, ULONG, ULONG *);
NTSTATUS NtAlpcSetInformation(HANDLE, ALPC_PORT_INFORMATION_CLASS, PVOID, ULONG);
NTSTATUS NtAlpcCreatePortSection(HANDLE, ULONG, HANDLE, SIZE_T, PALPC_HANDLE, PSIZE_T);
NTSTATUS NtAlpcCreateResourceReserve(HANDLE, ULONG, SIZE_T, PALPC_HANDLE);
NTSTATUS NtAlpcDeleteResourceReserve(HANDLE, ULONG, ALPC_HANDLE);
NTSTATUS NtAlpcDeletePortSection(HANDLE, ULONG, ALPC_HANDLE);
NTSTATUS NtAlpcOpenSenderProcess(PHANDLE, HANDLE, PPORT_MESSAGE, ULONG, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtAlpcOpenSenderThread(PHANDLE, HANDLE, PPORT_MESSAGE, ULONG, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtAlpcImpersonateClientOfPort(HANDLE, PPORT_MESSAGE, ULONG);
NTSTATUS NtAlpcQueryInformationMessage(HANDLE, PPORT_MESSAGE, ALPC_MESSAGE_INFORMATION_CLASS, PVOID, ULONG, ULONG *);
NTSTATUS Rc95Wow64Dispatch(ULONG, const ULONG *, ULONG);

typedef struct { NTSTATUS Status; SIZE_T Information; } IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;
typedef struct { ULONG Mode; } FILE_MODE_INFORMATION;
typedef enum {
    FileBasicInformation=4, FileStandardInformation, FileInternalInformation, FileEaInformation,
    FileAccessInformation, FileNameInformation, FileRenameInformation, FileNamesInformation=12,
    FileDispositionInformation, FilePositionInformation, FileModeInformation=16, FileAlignmentInformation,
    FileAllocationInformation=19, FileEndOfFileInformation, FileAlternateNameInformation,
    FileCompletionInformation=30, FileNetworkOpenInformation=34
} FILE_INFORMATION_CLASS;
typedef enum {
    FileFsVolumeInformation=1, FileFsLabelInformation, FileFsSizeInformation, FileFsDeviceInformation,
    FileFsAttributeInformation, FileFsControlInformation, FileFsFullSizeInformation
} FS_INFORMATION_CLASS;
typedef struct { LARGE_INTEGER Times[4]; ULONG FileAttributes; } FILE_BASIC_INFORMATION;
typedef enum { KeyBasicInformation, KeyNodeInformation, KeyFullInformation, KeyNameInformation,
               KeyCachedInformation } KEY_INFORMATION_CLASS;
typedef struct { HANDLE Port; PVOID Key; } FILE_COMPLETION_INFORMATION;
typedef enum { KeyValueBasicInformation, KeyValueFullInformation, KeyValuePartialInformation } KEY_VALUE_INFORMATION_CLASS;
typedef struct { WCHAR NtSystemRoot[260]; } TEST_SHARED;
extern TEST_SHARED TestShared;
#define SharedUserData (&TestShared)
NTSTATUS NtFlushVirtualMemory(HANDLE, PVOID *, PSIZE_T, PIO_STATUS_BLOCK);
NTSTATUS NtCancelIoFile(HANDLE, PIO_STATUS_BLOCK);
NTSTATUS NtCancelIoFileEx(HANDLE, PIO_STATUS_BLOCK, PIO_STATUS_BLOCK);
NTSTATUS NtDeviceIoControlFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, ULONG, PVOID, ULONG, PVOID, ULONG);
NTSTATUS NtFsControlFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, ULONG, PVOID, ULONG, PVOID, ULONG);
NTSTATUS NtRc95AlpcOpenPortSection(HANDLE, ALPC_HANDLE, ULONG, PHANDLE);
NTSTATUS NtRc95AlpcOfferHandle(HANDLE, PALPC_CONTEXT_ATTR, HANDLE, ULONG);
NTSTATUS NtRc95AlpcRedeemHandle(HANDLE, PPORT_MESSAGE, ULONG, PHANDLE);
NTSTATUS NtRc95AlpcRevokeHandle(HANDLE, PALPC_CONTEXT_ATTR);
NTSTATUS NtRc95AlpcOfferSection(HANDLE, PALPC_CONTEXT_ATTR, ALPC_HANDLE, ULONG);
NTSTATUS NtRc95AlpcRevokeSecurity(HANDLE, PALPC_CONTEXT_ATTR);
NTSTATUS NtRc95AlpcAckCompletion(HANDLE, ULONG);
NTSTATUS NtRc95AlpcSendWithGrant(HANDLE, ULONG, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES,
    PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER, HANDLE, ULONG, ULONG);
NTSTATUS NtRc95AlpcQueryCompletions(HANDLE, PVOID, ULONG, PULONG);
NTSTATUS NtRc95AlpcAckCompletions(HANDLE, ULONG, ULONG);
NTSTATUS NtRc95AlpcCreateCompletionSnapshot(HANDLE, PHANDLE);
NTSTATUS NtRc95AlpcOpenCompletionList(HANDLE, PHANDLE);
NTSTATUS NtRc95AlpcQueryPortSection(HANDLE, ALPC_HANDLE, PVOID);
NTSTATUS NtRc95AlpcRevokeRequestCapabilities(HANDLE, PALPC_CONTEXT_ATTR, ULONG);
NTSTATUS NtRc95AlpcCloseCompletionList(HANDLE);
NTSTATUS NtRc95AlpcMapSectionView(HANDLE, ALPC_HANDLE, ULONG, ULONG, PVOID);
NTSTATUS NtRc95AlpcQuerySectionView(HANDLE, ULONG, PVOID);
NTSTATUS NtRc95AlpcDeleteSectionView(HANDLE, ULONG);
NTSTATUS NtRc95AlpcAcceptSectionGrant(HANDLE, PPORT_MESSAGE, ULONG, PVOID);
NTSTATUS NtRc95AlpcCreateSecurityContext(HANDLE, PULONG);
NTSTATUS NtRc95AlpcQuerySecurityContext(HANDLE, ULONG, PVOID);
NTSTATUS NtRc95AlpcRevokeSecurityContext(HANDLE, ULONG);
NTSTATUS NtRc95AlpcDeleteSecurityContext(HANDLE, ULONG);
NTSTATUS NtRc95AlpcSendWithSecurity(HANDLE, ULONG, PPORT_MESSAGE, PALPC_MESSAGE_ATTRIBUTES,
    PPORT_MESSAGE, PSIZE_T, PALPC_MESSAGE_ATTRIBUTES, PLARGE_INTEGER, ULONG);
NTSTATUS NtOpenFile(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
NTSTATUS NtCreateFile(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
NTSTATUS NtDuplicateObject(HANDLE, HANDLE, HANDLE, PHANDLE, ULONG, ULONG, ULONG);
NTSTATUS NtQueryInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
NTSTATUS NtQueryVolumeInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FS_INFORMATION_CLASS);
NTSTATUS NtQueryDirectoryFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG,
                              FILE_INFORMATION_CLASS, BOOLEAN, PUNICODE_STRING, BOOLEAN);
NTSTATUS NtFlushBuffersFile(HANDLE, PIO_STATUS_BLOCK);
NTSTATUS NtQueryKey(HANDLE, KEY_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtEnumerateKey(HANDLE, ULONG, KEY_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtEnumerateValueKey(HANDLE, ULONG, KEY_VALUE_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtSetInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
NTSTATUS NtReadFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, PLARGE_INTEGER, ULONG *);
NTSTATUS NtWriteFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, PLARGE_INTEGER, ULONG *);
NTSTATUS NtOpenKey(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtCreateKey(PHANDLE, ULONG, POBJECT_ATTRIBUTES, ULONG, PUNICODE_STRING, ULONG, ULONG *);
NTSTATUS NtDeleteKey(HANDLE);
NTSTATUS NtDeleteValueKey(HANDLE, PUNICODE_STRING);
NTSTATUS NtQueryValueKey(HANDLE, PUNICODE_STRING, KEY_VALUE_INFORMATION_CLASS, PVOID, ULONG, ULONG *);
NTSTATUS NtSetValueKey(HANDLE, PUNICODE_STRING, ULONG, ULONG, PVOID, ULONG);
NTSTATUS NtDelayExecution(BOOLEAN, PLARGE_INTEGER);

int RtlValidAcl(PACL);

typedef enum { NotificationEvent, SynchronizationEvent } EVENT_TYPE;
typedef enum { EventBasicInformation } EVENT_INFORMATION_CLASS;
typedef enum { NotificationTimer, SynchronizationTimer } TIMER_TYPE;
typedef enum { TimerBasicInformation } TIMER_INFORMATION_CLASS;
typedef enum { MutantBasicInformation, MutantOwnerInformation } MUTANT_INFORMATION_CLASS;
typedef struct { LONG CurrentCount; BOOLEAN OwnedByCaller, AbandonedState; } MUTANT_BASIC_INFORMATION;
typedef struct { LARGE_INTEGER TimeRemaining; BOOLEAN SignalState; } TIMER_BASIC_INFORMATION;
NTSTATUS NtCreateMutant(PHANDLE, ULONG, POBJECT_ATTRIBUTES, BOOLEAN);
NTSTATUS NtOpenMutant(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtQueryMutant(HANDLE, MUTANT_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtReleaseMutant(HANDLE, LONG *);
NTSTATUS NtCreateTimer(PHANDLE, ULONG, POBJECT_ATTRIBUTES, TIMER_TYPE);
NTSTATUS NtOpenTimer(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtQueryTimer(HANDLE, TIMER_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtSetTimer(HANDLE, PLARGE_INTEGER, PVOID, PVOID, BOOLEAN, LONG, BOOLEAN *);
NTSTATUS NtCancelTimer(HANDLE, BOOLEAN *);
#define STATUS_TIMER_RESOLUTION_NOT_SET ((NTSTATUS)0xc0000245)
#define PAGE_READONLY 2u
#define PAGE_READWRITE 4u
#define SECTION_QUERY 1u
#define SECTION_MAP_WRITE 2u
#define SECTION_MAP_READ 4u
NTSTATUS NtSignalAndWaitForSingleObject(HANDLE, HANDLE, BOOLEAN, PLARGE_INTEGER);
NTSTATUS NtQuerySystemTime(PLARGE_INTEGER);
NTSTATUS NtQueryPerformanceCounter(PLARGE_INTEGER, PLARGE_INTEGER);
NTSTATUS NtQueryTimerResolution(PULONG, PULONG, PULONG);
NTSTATUS NtSetTimerResolution(ULONG, BOOLEAN, PULONG);
NTSTATUS NtYieldExecution(void);
typedef enum { SemaphoreBasicInformation } SEMAPHORE_INFORMATION_CLASS;
typedef enum { IoCompletionBasicInformation } IO_COMPLETION_INFORMATION_CLASS;
typedef enum { WaitAll, WaitAny } WAIT_TYPE;
typedef struct { EVENT_TYPE EventType; LONG EventState; } EVENT_BASIC_INFORMATION;
typedef struct { LONG CurrentCount, MaximumCount; } SEMAPHORE_BASIC_INFORMATION;
typedef struct { LONG Depth; } IO_COMPLETION_BASIC_INFORMATION;
NTSTATUS NtCreateEvent(PHANDLE, ULONG, POBJECT_ATTRIBUTES, EVENT_TYPE, BOOLEAN);
NTSTATUS NtOpenEvent(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtSetEvent(HANDLE, LONG *);
NTSTATUS NtResetEvent(HANDLE, LONG *);
NTSTATUS NtClearEvent(HANDLE);
NTSTATUS NtQueryEvent(HANDLE, EVENT_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtCreateSemaphore(PHANDLE, ULONG, POBJECT_ATTRIBUTES, LONG, LONG);
NTSTATUS NtOpenSemaphore(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtReleaseSemaphore(HANDLE, LONG, LONG *);
NTSTATUS NtQuerySemaphore(HANDLE, SEMAPHORE_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtWaitForMultipleObjects(ULONG, HANDLE *, WAIT_TYPE, BOOLEAN, PLARGE_INTEGER);
NTSTATUS NtCreateIoCompletion(PHANDLE, ULONG, POBJECT_ATTRIBUTES, ULONG);
NTSTATUS NtOpenIoCompletion(PHANDLE, ULONG, POBJECT_ATTRIBUTES);
NTSTATUS NtQueryIoCompletion(HANDLE, IO_COMPLETION_INFORMATION_CLASS, PVOID, ULONG, PULONG);
NTSTATUS NtSetIoCompletion(HANDLE, PVOID, PVOID, NTSTATUS, ULONG);
NTSTATUS NtRemoveIoCompletion(HANDLE, PVOID *, PVOID *, PIO_STATUS_BLOCK, PLARGE_INTEGER);
