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
#define DUPLICATE_SAME_ACCESS 2
#define FILE_SYNCHRONOUS_IO_ALERT 0x10
#define FILE_SYNCHRONOUS_IO_NONALERT 0x20
#define KEY_WOW64_32KEY 0x200
#define KEY_WOW64_64KEY 0x100
#define NtCurrentProcess() ((HANDLE)(uintptr_t)UINTPTR_MAX)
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

enum { ProcessWow64Information = 26, MemoryBasicInformation = 0 };
NTSTATUS NtQueryInformationProcess(HANDLE, int, PVOID, ULONG, ULONG *);
NTSTATUS NtReadVirtualMemory(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtWriteVirtualMemory(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
NTSTATUS NtClose(HANDLE);
NTSTATUS NtAllocateVirtualMemory(HANDLE, PVOID *, ULONG_PTR, PSIZE_T, ULONG, ULONG);
NTSTATUS NtFreeVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG);
NTSTATUS NtProtectVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG, ULONG *);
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
typedef enum { FileModeInformation = 16 } FILE_INFORMATION_CLASS;
typedef enum { KeyValueBasicInformation, KeyValueFullInformation, KeyValuePartialInformation } KEY_VALUE_INFORMATION_CLASS;
typedef struct { WCHAR NtSystemRoot[260]; } TEST_SHARED;
extern TEST_SHARED TestShared;
#define SharedUserData (&TestShared)
NTSTATUS NtCancelIoFile(HANDLE, PIO_STATUS_BLOCK);
NTSTATUS NtOpenFile(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
NTSTATUS NtCreateFile(PHANDLE, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
NTSTATUS NtDuplicateObject(HANDLE, HANDLE, HANDLE, PHANDLE, ULONG, ULONG, ULONG);
NTSTATUS NtQueryInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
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
