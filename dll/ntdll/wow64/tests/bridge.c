/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Exercise production WOW64 thunk code with mock native services
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>
#include <ntdll.h>
#include <reactos/rc95wow64.h>

TEST_SHARED TestShared = {{'C',':','\\','R','C','9','5',0}};
static WCHAR LastPath[512];
static unsigned LastAccess;
static void RecordName(POBJECT_ATTRIBUTES Object, ULONG Access)
{
    assert(Object->ObjectName->Length < sizeof(LastPath));
    memset(LastPath, 0, sizeof(LastPath));
    memcpy(LastPath, Object->ObjectName->Buffer, Object->ObjectName->Length);
    LastAccess = Access;
}
NTSTATUS NtCancelIoFile(HANDLE File, PIO_STATUS_BLOCK Io)
{
    (void)File;
    Io->Status = STATUS_SUCCESS;
    Io->Information = 0;
    return STATUS_SUCCESS;
}
NTSTATUS NtOpenFile(PHANDLE H, ULONG A, POBJECT_ATTRIBUTES O, PIO_STATUS_BLOCK I, ULONG S, ULONG M)
{
    (void)S; assert(M == FILE_SYNCHRONOUS_IO_NONALERT);
    RecordName(O,A); *H=(HANDLE)(uintptr_t)0x400; I->Status=0; I->Information=1; return 0;
}
NTSTATUS NtCreateFile(PHANDLE H, ULONG A, POBJECT_ATTRIBUTES O, PIO_STATUS_BLOCK I, PLARGE_INTEGER Z, ULONG F, ULONG S, ULONG D, ULONG M, PVOID E, ULONG L)
{ (void)Z; (void)F; (void)D; (void)E; (void)L; return NtOpenFile(H,A,O,I,S,M); }
NTSTATUS NtDuplicateObject(HANDLE P,HANDLE H,HANDLE T,PHANDLE O,ULONG A,ULONG B,ULONG F)
{ (void)P;(void)T;(void)A;(void)B;assert(F==DUPLICATE_SAME_ACCESS);*O=H;return 0; }
NTSTATUS NtQueryInformationFile(HANDLE H,PIO_STATUS_BLOCK I,PVOID O,ULONG L,FILE_INFORMATION_CLASS C)
{ (void)H;(void)I;assert(L==sizeof(FILE_MODE_INFORMATION)&&C==FileModeInformation);((FILE_MODE_INFORMATION *)O)->Mode=FILE_SYNCHRONOUS_IO_NONALERT;return 0; }
NTSTATUS NtReadFile(HANDLE H,HANDLE E,PVOID A,PVOID C,PIO_STATUS_BLOCK I,PVOID B,ULONG N,PLARGE_INTEGER O,ULONG *K)
{ (void)H;(void)E;(void)A;(void)C;(void)O;(void)K;memset(B,0x5a,N);I->Status=0;I->Information=N;return 0; }
NTSTATUS NtWriteFile(HANDLE H,HANDLE E,PVOID A,PVOID C,PIO_STATUS_BLOCK I,PVOID B,ULONG N,PLARGE_INTEGER O,ULONG *K)
{ (void)H;(void)E;(void)A;(void)C;(void)B;(void)O;(void)K;I->Status=0;I->Information=N;return 0; }
NTSTATUS NtOpenKey(PHANDLE H,ULONG A,POBJECT_ATTRIBUTES O)
{ RecordName(O,A);*H=(HANDLE)(uintptr_t)0x400;return 0; }
NTSTATUS NtCreateKey(PHANDLE H,ULONG A,POBJECT_ATTRIBUTES O,ULONG T,PUNICODE_STRING C,ULONG F,ULONG *D)
{ (void)T;(void)C;(void)F;if(D)*D=1;return NtOpenKey(H,A,O); }
NTSTATUS NtDeleteKey(HANDLE H) { (void)H;return 0; }
NTSTATUS NtDeleteValueKey(HANDLE H,PUNICODE_STRING N) { (void)H;(void)N;return 0; }
NTSTATUS NtQueryValueKey(HANDLE H,PUNICODE_STRING N,KEY_VALUE_INFORMATION_CLASS C,PVOID D,ULONG L,ULONG *R)
{ (void)H;(void)N;(void)C;*R=4;if(L<4)return STATUS_BUFFER_TOO_SMALL;memset(D,0x71,4);return 0; }
NTSTATUS NtSetValueKey(HANDLE H,PUNICODE_STRING N,ULONG T,ULONG Y,PVOID D,ULONG L)
{ (void)H;(void)N;(void)T;(void)Y;assert(L==0||D);return 0; }
NTSTATUS NtDelayExecution(BOOLEAN A,PLARGE_INTEGER I) { (void)A;(void)I;return 0; }

static unsigned Calls, Closes;
static uintptr_t NextHandle = 0x400;
static uintptr_t GuestPeb = 0x12340000;
static uintptr_t ContextValue = 0x12345678;

typedef struct
{
    RC95_WOW64_MESSAGE32 Header;
    ULONG Data;
} MESSAGE;
typedef struct
{
    ALPC_MESSAGE_ATTRIBUTES Header;
    ALPC_CONTEXT_ATTR Context;
} NATIVE_ATTRIBUTES;

NTSTATUS NtClose(HANDLE Handle)
{
    assert(Handle != NULL);
    ++Closes;
    return STATUS_SUCCESS;
}
NTSTATUS NtQueryInformationProcess(HANDLE Handle, int Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    (void)Returned;
    assert((uintptr_t)Handle == UINTPTR_MAX && Class == ProcessWow64Information && Size == sizeof(ULONG_PTR));
    *(ULONG_PTR *)Output = GuestPeb;
    ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtReadVirtualMemory(HANDLE Handle, PVOID Base, PVOID Buffer, SIZE_T Length, PSIZE_T Count)
{
    assert((uintptr_t)Handle == UINTPTR_MAX);
    memcpy(Buffer, Base, Length); *Count = Length; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtWriteVirtualMemory(HANDLE Handle, PVOID Base, PVOID Buffer, SIZE_T Length, PSIZE_T Count)
{
    return NtReadVirtualMemory(Handle, Buffer, Base, Length, Count);
}
int RtlValidSid(PSID Value)
{
    SID *S = Value;
    return S->Revision == SID_REVISION && S->SubAuthorityCount <= SID_MAX_SUB_AUTHORITIES;
}
int RtlValidAcl(PACL A) { return A->Revision == 2 && A->AclSize >= 8 && A->AceCount == 0; }
NTSTATUS NtAlpcCreatePort(PHANDLE Handle, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port)
{
    assert(Object && Object->Length == sizeof(*Object));
    assert(Object->ObjectName->Length == 4 && Object->ObjectName->Buffer[0] == 'X');
    assert(Port && Port->MaxMessageLength == 44);
    if (Object->SecurityDescriptor)
    {
        const unsigned char *D = Object->SecurityDescriptor;
        assert(D[0] == 1 && *(const ULONG *)(D + 16) == 20 && D[20] == 2);
    }
    if (Object->SecurityQualityOfService)
    {
        SECURITY_QUALITY_OF_SERVICE *Qos = Object->SecurityQualityOfService;
        assert(Qos->Length == sizeof(*Qos) && Qos->ImpersonationLevel == 2 &&
               Qos->ContextTrackingMode == 1 && Qos->EffectiveOnly == 1);
    }
    *Handle = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
static void CheckMessage(PPORT_MESSAGE Message)
{
    assert(Message->u1.s1.TotalLength == 44 && Message->u1.s1.DataLength == 4);
    assert(*(ULONG *)(Message + 1) == 0xabcdef01);
}
static void Context(PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    NATIVE_ATTRIBUTES *A = (NATIVE_ATTRIBUTES *)Attributes;
    if (A && A->Header.AllocatedAttributes)
    {
        A->Header.ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
        A->Context.PortContext = (void *)ContextValue;
        A->Context.MessageContext = (void *)(uintptr_t)7;
        A->Context.MessageId = A->Context.Sequence = 7;
    }
}
static NTSTATUS Reply(PPORT_MESSAGE Message, PSIZE_T Length)
{
    if (!Message) return STATUS_SUCCESS;
    if (*Length < 44)
    {
        *Length = 44;
        return STATUS_BUFFER_TOO_SMALL;
    }
    memset(Message, 0, 44);
    Message->u1.s1.TotalLength = 44; Message->u1.s1.DataLength = 4;
    Message->u2.s2.Type = 2; Message->MessageId = 7;
    *(ULONG *)(Message + 1) = 0x10203040;
    *Length = 44;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcConnectPort(PHANDLE Handle, PUNICODE_STRING Name, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port, ULONG Flags, PSID RequiredSid, PPORT_MESSAGE Message, PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES Out, PALPC_MESSAGE_ATTRIBUTES In, PLARGE_INTEGER Timeout)
{
    NTSTATUS Status;
    (void)Object; (void)Port; (void)Flags; (void)Timeout;
    assert(Name->Length == 4 && Name->Buffer[0] == 'X');
    assert(RequiredSid && RtlValidSid(RequiredSid));
    CheckMessage(Message); ++Calls;
    Status = Reply(Message, Length);
    if (Status == STATUS_SUCCESS) *Handle = (HANDLE)NextHandle;
    Context(Out); Context(In);
    return Status;
}
NTSTATUS NtAlpcAcceptConnectPort(PHANDLE Handle, HANDLE Listener, ULONG Flags, POBJECT_ATTRIBUTES Object, PALPC_PORT_ATTRIBUTES Port, PVOID PortContext, PPORT_MESSAGE Request, PALPC_MESSAGE_ATTRIBUTES Attributes, BOOLEAN Accept)
{
    (void)Listener; (void)Flags; (void)Object; (void)Port; (void)PortContext; (void)Attributes;
    CheckMessage(Request); ++Calls;
    if (Accept) *Handle = (HANDLE)NextHandle;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcSendWaitReceivePort(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send, PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length, PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout)
{
    (void)Port; (void)Flags; (void)Timeout;
    if (Send) CheckMessage(Send);
    ++Calls;
    Context(SendAttributes);
    if (Receive && *Length >= 44) Context(ReceiveAttributes);
    return Reply(Receive, Length);
}
NTSTATUS NtAlpcDisconnectPort(HANDLE Port, ULONG Flags)
{
    assert((uintptr_t)Port == 0x400 && Flags == 0); ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcCancelMessage(HANDLE Port, ULONG Flags, PALPC_CONTEXT_ATTR ContextAttr)
{
    assert((uintptr_t)Port == 0x400 && Flags == 0 && ContextAttr->MessageId == 7); ++Calls;
    return STATUS_SUCCESS;
}

static uintptr_t Allocation = 0x20000;
static uintptr_t SectionId = 0x80000001u;
static unsigned Releases, SectionDeletes;

NTSTATUS NtAllocateVirtualMemory(HANDLE Process, PVOID *Base, ULONG_PTR ZeroBits, PSIZE_T Size, ULONG Type, ULONG Protect)
{
    assert((uintptr_t)Process == UINTPTR_MAX && ZeroBits == 33);
    assert(Type == (MEM_RESERVE | MEM_COMMIT) && Protect == 4);
    *Base = (PVOID)Allocation;
    *Size = (*Size + 4095) & ~(SIZE_T)4095;
    ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtFreeVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG Type)
{
    assert((uintptr_t)Process == UINTPTR_MAX && *Base == (PVOID)Allocation);
    assert(*Size == 0 && Type == MEM_RELEASE);
    ++Calls; ++Releases;
    return STATUS_SUCCESS;
}
NTSTATUS NtProtectVirtualMemory(HANDLE Process, PVOID *Base, PSIZE_T Size, ULONG New, ULONG *Old)
{
    assert((uintptr_t)Process == UINTPTR_MAX && *Base == (PVOID)Allocation && *Size == 4096 && New == 2);
    *Old = 4; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtQueryVirtualMemory(HANDLE Process, PVOID Address, int Class, PVOID Output, SIZE_T Size, PSIZE_T Returned)
{
    MEMORY_BASIC_INFORMATION *Info = Output;
    assert((uintptr_t)Process == UINTPTR_MAX && Class == MemoryBasicInformation && Size == sizeof(*Info));
    Info->BaseAddress = Info->AllocationBase = Address;
    Info->RegionSize = UINT64_C(0x100000000);
    Info->Protect = Info->AllocationProtect = 4;
    Info->State = MEM_COMMIT; Info->Type = 0x20000;
    *Returned = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtWaitForSingleObject(HANDLE Handle, BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    assert((uintptr_t)Handle == 0x400 && !Alertable && Timeout && Timeout->QuadPart == -1);
    ++Calls; return 0x102;
}
NTSTATUS NtAlpcQueryInformation(HANDLE Handle, ALPC_PORT_INFORMATION_CLASS Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    assert((uintptr_t)Handle == 0x400);
    if (Class == AlpcBasicInformation)
    {
        ALPC_BASIC_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->PortContext = (PVOID)ContextValue;
        Info->SequenceNo = 9;
    }
    else if ((unsigned)Class == RC95_ALPC_RESOURCE_INFORMATION_CLASS)
    {
        RC95_ALPC_RESOURCE_INFORMATION *Info = Output;
        assert(Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->Reservations = 1;
        Info->RetiredReservations = 2;
        Info->ReservedNativeBytes = 192;
    }
    else
    {
        ALPC_PORT_ATTRIBUTES *Info = Output;
        assert(Class == AlpcPortInformation && Size == sizeof(*Info));
        memset(Info, 0, sizeof(*Info));
        Info->MaxMessageLength = 44;
        Info->MaxSectionSize = 4096;
        Info->MaxTotalSectionSize = 8192;
    }
    *Returned = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcSetInformation(HANDLE Handle, ALPC_PORT_INFORMATION_CLASS Class, PVOID Input, ULONG Size)
{
    assert((uintptr_t)Handle == 0x400);
    if (Class == AlpcPortInformation)
    {
        ALPC_PORT_ATTRIBUTES *Port = Input;
        assert(Size == sizeof(*Port) && Port->MaxMessageLength == 44);
    }
    else
    {
        ALPC_PORT_ASSOCIATE_COMPLETION_PORT *Port = Input;
        assert(Class == AlpcAssociateCompletionPortInformation && Size == sizeof(*Port));
        assert((uintptr_t)Port->CompletionPort == 0x500 && (uintptr_t)Port->CompletionKey == 0xf0000000);
    }
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtAlpcCreatePortSection(HANDLE Port, ULONG Flags, HANDLE Section, SIZE_T Size, PALPC_HANDLE Id, PSIZE_T Actual)
{
    assert((uintptr_t)Port == 0x400 && !Flags && !Section && Size == 4096);
    *Id = (ALPC_HANDLE)SectionId; *Actual = Size; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcCreateResourceReserve(HANDLE Port, ULONG Flags, SIZE_T Size, PALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && Size == 64);
    *Id = (ALPC_HANDLE)SectionId; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcDeleteResourceReserve(HANDLE Port, ULONG Flags, ALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && (uintptr_t)Id == SectionId);
    ++SectionDeletes; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcDeletePortSection(HANDLE Port, ULONG Flags, ALPC_HANDLE Id)
{
    assert((uintptr_t)Port == 0x400 && !Flags && (uintptr_t)Id == SectionId);
    ++SectionDeletes; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcOpenSenderProcess(PHANDLE Out, HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    assert((uintptr_t)Port == 0x400 && !Flags && Access == 1 && !Object);
    assert(Message->MessageId == 7 && Message->u1.s1.TotalLength == 44);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtAlpcOpenSenderThread(PHANDLE Out, HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    return NtAlpcOpenSenderProcess(Out, Port, Message, Flags, Access, Object);
}
NTSTATUS NtAlpcImpersonateClientOfPort(HANDLE Port, PPORT_MESSAGE Message, ULONG Flags)
{
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7 && !Flags);
    ++Calls; return STATUS_SUCCESS;
}
NTSTATUS NtAlpcQueryInformationMessage(HANDLE Port, PPORT_MESSAGE Message, ALPC_MESSAGE_INFORMATION_CLASS Class, PVOID Output, ULONG Size, ULONG *Returned)
{
    assert((uintptr_t)Port == 0x400 && Message->MessageId == 7 && Class == AlpcMessageTokenModifiedIdInformation);
    *Returned = 8; ++Calls;
    if (Size < 8) return STATUS_BUFFER_TOO_SMALL;
    memset(Output, 0x5a, 8);
    return STATUS_SUCCESS;
}

static uintptr_t Mapped = 0x30000;
static unsigned Unmaps;
NTSTATUS NtCreateSection(PHANDLE Out, ULONG Access, POBJECT_ATTRIBUTES Object, PLARGE_INTEGER Size, ULONG Protect, ULONG Attributes, HANDLE File)
{
    assert(Access == 1 && !Object && Size && Size->QuadPart == 4096 && Protect == 4 && Attributes == 0x8000000 && !File);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtOpenSection(PHANDLE Out, ULONG Access, POBJECT_ATTRIBUTES Object)
{
    assert(Access == 1 && Object && Object->ObjectName);
    *Out = (HANDLE)NextHandle; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtMapViewOfSection(HANDLE Section, HANDLE Process, PVOID *Base, ULONG_PTR ZeroBits, SIZE_T Commit, PLARGE_INTEGER Offset, PSIZE_T Size, SECTION_INHERIT Inherit, ULONG Type, ULONG Protect)
{
    assert((uintptr_t)Section == 0x400 && (uintptr_t)Process == UINTPTR_MAX && ZeroBits == 33);
    assert(!Commit && Offset && Offset->QuadPart == 0 && *Size == 4096 && Inherit == ViewUnmap && !Type && Protect == 4);
    *Base = (PVOID)Mapped; ++Calls;
    return STATUS_SUCCESS;
}
NTSTATUS NtUnmapViewOfSection(HANDLE Process, PVOID Base)
{
    assert((uintptr_t)Process == UINTPTR_MAX && Base == (PVOID)Mapped);
    ++Calls; ++Unmaps;
    return STATUS_SUCCESS;
}

static void Init(MESSAGE *Message)
{
    memset(Message, 0, sizeof(*Message));
    Message->Header.TotalLength = sizeof(*Message);
    Message->Header.DataLength = sizeof(Message->Data);
    Message->Data = 0xabcdef01;
}

int main(void)
{
    unsigned char *Memory = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    ULONG Slots[RC95_WOW64_MAX_ARGS] = {0}, *Output, *Length;
    RC95_WOW64_NAME32 *Name;
    RC95_WOW64_OBJECT32 *Object;
    RC95_WOW64_PORT32 *Port;
    RC95_WOW64_QOS32 *Qos;
    RC95_WOW64_ATTRIBUTES32 *Attributes;
    MESSAGE *Send, *Receive;
    SID *ServerSid;
    unsigned Before;

    assert(Memory != MAP_FAILED && (uintptr_t)Memory + 4095 <= RC95_WOW64_USER_LIMIT);
    Output = (ULONG *)(Memory + 0);
    Length = (ULONG *)(Memory + 4);
    Send = (MESSAGE *)(Memory + 32);
    Receive = (MESSAGE *)(Memory + 96);
    Attributes = (RC95_WOW64_ATTRIBUTES32 *)(Memory + 160);
    Name = (RC95_WOW64_NAME32 *)(Memory + 224);
    Object = (RC95_WOW64_OBJECT32 *)(Memory + 256);
    Port = (RC95_WOW64_PORT32 *)(Memory + 320);
    ServerSid = (SID *)(Memory + 400);
    Qos = (RC95_WOW64_QOS32 *)(Memory + 512);
    Name->Length = Name->MaximumLength = 4;
    Name->Buffer = PtrToUlong(Memory + 480);
    ((uint16_t *)(Memory + 480))[0] = 'X';
    Object->Length = sizeof(*Object);
    Object->ObjectName = PtrToUlong(Name);
    Port->MaxMessageLength = 28;
    Attributes->AllocatedAttributes = RC95_WOW64_CONTEXT_ATTRIBUTE;
    ServerSid->Revision = SID_REVISION;
    ServerSid->SubAuthorityCount = 1;
    Init(Send);

    Slots[0] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryAbi, Slots, 1) == STATUS_SUCCESS && *Output == RC95_WOW64_ABI_VERSION);
    Slots[0] = 0xffffffff; Slots[1] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryProcess, Slots, 2) == STATUS_SUCCESS && *Output == GuestPeb);
    GuestPeb = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryProcess, Slots, 2) == STATUS_INTEGER_OVERFLOW);
    Slots[1] = PtrToUlong(&Send->Data); Slots[2] = PtrToUlong(&Receive->Data);
    Slots[3] = 4; Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64ReadMemory, Slots, 5) == STATUS_SUCCESS && Receive->Data == Send->Data && *Length == 4);
    Slots[2] = RC95_WOW64_USER_LIMIT; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64ReadMemory, Slots, 5) == STATUS_ACCESS_VIOLATION && Calls == Before);

    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = PtrToUlong(Object); Slots[2] = PtrToUlong(Port);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS && *Output == NextHandle);
    NextHandle = UINT64_C(0x100000000);
    Before = Closes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INTEGER_OVERFLOW && Closes == Before + 1);
    NextHandle = 0x400;
    Object->SecurityDescriptor = PtrToUlong(Memory + 1800);
    memset(Memory + 1800, 0, 32);
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_NOT_SUPPORTED && Calls == Before);
    /* Relative SD, one empty ACL at offset 20, no native pointers. */
    Memory[1800] = 1;
    *(USHORT *)(Memory + 1802) = SE_SELF_RELATIVE | SE_DACL_PRESENT;
    *(ULONG *)(Memory + 1816) = 20;
    Memory[1820] = 2;
    *(USHORT *)(Memory + 1822) = 8;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS);
    *(ULONG *)(Memory + 1816) = 4092;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_SECURITY_DESCR);
    Object->SecurityDescriptor = 0;
    Qos->Length = sizeof(*Qos); Qos->ImpersonationLevel = 2;
    Qos->ContextTrackingMode = Qos->EffectiveOnly = 1;
    Object->SecurityQos = PtrToUlong(Qos);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_SUCCESS);
    Qos->ImpersonationLevel = 4; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Qos->ImpersonationLevel = 2; Qos->Reserved = 1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Qos->Reserved = 0; Object->SecurityQos = 0;
    Port->QosLength = 12; Port->ImpersonationLevel = 4;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreate, Slots, 3) == STATUS_INVALID_PARAMETER && Calls == Before);
    Port->QosLength = Port->ImpersonationLevel = 0;

    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = PtrToUlong(Name);
    Slots[5] = PtrToUlong(ServerSid); Slots[6] = PtrToUlong(Send); Slots[7] = PtrToUlong(Length);
    *Length = 24; Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcConnect, Slots, 11) == STATUS_INVALID_PARAMETER && Calls == Before);
    *Length = sizeof(*Send);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcConnect, Slots, 11) == STATUS_SUCCESS && *Length == sizeof(*Send) && Send->Data == 0x10203040);
    Init(Send);
    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = 0x400; Slots[6] = PtrToUlong(Send); Slots[8] = 1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAccept, Slots, 9) == STATUS_SUCCESS);
    Slots[8] = 0; *Output = 0xdeadbeef;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcAccept, Slots, 9) == STATUS_SUCCESS && *Output == 0xdeadbeef);

    memset(Slots, 0, sizeof(Slots)); Slots[0] = 0x400; Slots[2] = PtrToUlong(Send);
    Slots[4] = PtrToUlong(Receive); Slots[5] = PtrToUlong(Length); Slots[6] = PtrToUlong(Attributes);
    *Length = 24; Receive->Data = 0xdeadbeef;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_BUFFER_TOO_SMALL);
    assert(*Length == sizeof(*Receive) && Receive->Data == 0xdeadbeef);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_SUCCESS);
    assert(Receive->Data == 0x10203040 && Receive->Header.TotalLength == 28);
    assert(Attributes->Context.MessageId == 7 && Attributes->ValidAttributes == RC95_WOW64_CONTEXT_ATTRIBUTE);

    ContextValue = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSendReceive, Slots, 8) == STATUS_INTEGER_OVERFLOW);
    assert(Attributes->ValidAttributes == 0);
    ContextValue = 0x12345678;
    Slots[2] = PtrToUlong(&Attributes->Context);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCancel, Slots, 3) == STATUS_SUCCESS);
    Slots[1] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDisconnect, Slots, 2) == STATUS_SUCCESS);
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDisconnect, Slots, 1) == STATUS_INVALID_PARAMETER);
    assert(Rc95Wow64Dispatch(999, Slots, 1) == STATUS_NOT_IMPLEMENTED && Calls == Before);
    /* VM slots are native-sized only inside the bridge; aliases and
     * invalid rounding must fail before any native syscall. */
    memset(Slots, 0, sizeof(Slots));
    Slots[0] = UINT32_MAX; Slots[1] = PtrToUlong(Output);
    Slots[3] = PtrToUlong(Length); Slots[4] = MEM_RESERVE | MEM_COMMIT; Slots[5] = 4;
    *Output = 0; *Length = 17;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_SUCCESS);
    assert(*Output == Allocation && *Length == 4096);
    Before = Calls; Slots[3] = Slots[1];
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[3] = PtrToUlong(Length); *Output = RC95_WOW64_USER_LIMIT; *Length = 2;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INVALID_PARAMETER && Calls == Before);
    *Output = 0; *Length = 4096; Allocation = UINT64_C(0x100000000);
    Before = Releases;
    assert(Rc95Wow64Dispatch(Rc95Wow64AllocateMemory, Slots, 6) == STATUS_INTEGER_OVERFLOW && Releases == Before + 1);
    Allocation = 0x20000; *Output = Allocation;
    Slots[2] = PtrToUlong(Length); Slots[3] = 2; Slots[4] = PtrToUlong(Memory + 16);
    assert(Rc95Wow64Dispatch(Rc95Wow64ProtectMemory, Slots, 5) == STATUS_SUCCESS);
    assert(*(ULONG *)(Memory + 16) == 4);
    *Length = 0; Slots[3] = MEM_RELEASE;
    assert(Rc95Wow64Dispatch(Rc95Wow64FreeMemory, Slots, 4) == STATUS_SUCCESS);
    Slots[1] = 0x20000; Slots[2] = PtrToUlong(Memory + 512); Slots[3] = 0; Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryMemory, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
    assert(*Length == sizeof(RC95_WOW64_MEMORY32));
    Slots[3] = *Length;
    assert(Rc95Wow64Dispatch(Rc95Wow64QueryMemory, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_WOW64_MEMORY32 *)(Memory + 512))->RegionSize == RC95_WOW64_USER_LIMIT + 1 - 0x20000);
    Slots[0] = 0x400; Slots[1] = 0; Slots[2] = PtrToUlong(Memory + 600);
    *(int64_t *)(Memory + 600) = -1;
    assert(Rc95Wow64Dispatch(Rc95Wow64Wait, Slots, 3) == 0x102);

    Slots[1] = AlpcBasicInformation; Slots[2] = PtrToUlong(Memory + 640);
    Slots[3] = sizeof(RC95_WOW64_ALPC_BASIC32); Slots[4] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_WOW64_ALPC_BASIC32 *)(Memory + 640))->PortContext == ContextValue);
    ContextValue = UINT64_C(0x100000000);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INTEGER_OVERFLOW);
    ContextValue = 0x12345678;
    Slots[1] = AlpcPortInformation; Slots[2] = PtrToUlong(Port); Slots[3] = sizeof(*Port);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS && Port->MaxMessageLength == 28);
    Slots[1] = RC95_ALPC_RESOURCE_INFORMATION_CLASS;
    Slots[2] = PtrToUlong(Output); Slots[3] = sizeof(RC95_ALPC_RESOURCE_INFORMATION)-1;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INVALID_PARAMETER);
    Slots[2] = PtrToUlong(Memory + 1600);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_INFO_LENGTH_MISMATCH);
    Slots[3]++;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryPort, Slots, 5) == STATUS_SUCCESS);
    assert(((RC95_ALPC_RESOURCE_INFORMATION *)(Memory + 1600))->RetiredReservations == 2);
    assert(((RC95_ALPC_RESOURCE_INFORMATION *)(Memory + 1600))->ReservedNativeBytes == 192);
    Slots[1] = AlpcPortInformation; Slots[2] = PtrToUlong(Port); Slots[3] = sizeof(*Port);

    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);
    Slots[1] = AlpcAssociateCompletionPortInformation; Slots[2] = PtrToUlong(Memory + 680); Slots[3] = 8;
    ((RC95_WOW64_COMPLETION32 *)(Memory + 680))->CompletionKey = 0xf0000000u;
    ((RC95_WOW64_COMPLETION32 *)(Memory + 680))->CompletionPort = 0x500;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcSetPort, Slots, 4) == STATUS_SUCCESS);

    Slots[1] = Slots[2] = 0; Slots[3] = 4096; Slots[4] = PtrToUlong(Output); Slots[5] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSection, Slots, 6) == STATUS_SUCCESS && *Output == SectionId && *Length == 4096);
    Slots[2] = *Output;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteSection, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = 0; SectionId = UINT64_C(0x100000000); Before = SectionDeletes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateSection, Slots, 6) == STATUS_INTEGER_OVERFLOW && SectionDeletes == Before + 1);
    SectionId = 0x80000001u;
    Slots[0] = 0x400; Slots[1] = 0; Slots[2] = 48; Slots[3] = PtrToUlong(Output);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_SUCCESS && *Output == SectionId);
    Slots[2] = *Output;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcDeleteReserve, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = 48; SectionId = UINT64_C(0x100000000); Before = SectionDeletes;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_INTEGER_OVERFLOW && SectionDeletes == Before + 1);
    SectionId = 0x80000001u;
    Slots[2] = RC95_WOW64_ALPC_LIMIT;
    Before = Calls;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcCreateReserve, Slots, 4) == STATUS_INVALID_PARAMETER && Calls == Before);
    Slots[0] = PtrToUlong(Output); Slots[1] = 0x400; Slots[2] = PtrToUlong(Receive);
    Slots[3] = 0; Slots[4] = 1; Slots[5] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenSenderProcess, Slots, 6) == STATUS_SUCCESS && *Output == NextHandle);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcOpenSenderThread, Slots, 6) == STATUS_SUCCESS);
    Slots[0] = 0x400; Slots[1] = PtrToUlong(Receive); Slots[2] = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcImpersonate, Slots, 3) == STATUS_SUCCESS);
    Slots[2] = AlpcMessageTokenModifiedIdInformation; Slots[3] = PtrToUlong(Memory + 700);
    Slots[4] = 4; Slots[5] = PtrToUlong(Length);
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_BUFFER_TOO_SMALL && *Length == 8);
    Slots[4] = 8;
    assert(Rc95Wow64Dispatch(Rc95Wow64AlpcQueryMessage, Slots, 6) == STATUS_SUCCESS && *(ULONG *)(Memory + 700) == 0x5a5a5a5a);
    memset(Slots, 0, sizeof(Slots));
    Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[3] = PtrToUlong(Memory + 720);
    *(int64_t *)(Memory + 720) = 4096; Slots[4] = 4; Slots[5] = 0x8000000;
    assert(Rc95Wow64Dispatch(Rc95Wow64CreateSection, Slots, 7) == STATUS_SUCCESS && *Output == NextHandle);
    Slots[2] = PtrToUlong(Object);
    assert(Rc95Wow64Dispatch(Rc95Wow64OpenSection, Slots, 3) == STATUS_SUCCESS);
    Slots[0] = 0x400; Slots[1] = UINT32_MAX; Slots[2] = PtrToUlong(Output); Slots[3] = Slots[4] = 0;
    Slots[5] = PtrToUlong(Memory + 720); *(int64_t *)(Memory + 720) = 0;
    Slots[6] = PtrToUlong(Length); Slots[7] = ViewUnmap; Slots[8] = 0; Slots[9] = 4;
    *Output = 0; *Length = 4096;
    assert(Rc95Wow64Dispatch(Rc95Wow64MapSection, Slots, 10) == STATUS_SUCCESS && *Output == Mapped);
    Mapped = UINT64_C(0x100000000); Before = Unmaps; *Output = 0;
    assert(Rc95Wow64Dispatch(Rc95Wow64MapSection, Slots, 10) == STATUS_INTEGER_OVERFLOW && Unmaps == Before + 1);
    Mapped = 0x30000; Slots[0] = UINT32_MAX; Slots[1] = Mapped;
    assert(Rc95Wow64Dispatch(Rc95Wow64UnmapSection, Slots, 2) == STATUS_SUCCESS);
    /* Native service receives a stable, rewritten counted name and no
     * native-sized IO_STATUS_BLOCK leaks over adjacent guest storage. */
    {
        const char *FilePath = "\\??\\C:\\RC95\\System32\\sample.dll";
        const char *KeyPath = "\\Registry\\Machine\\Software\\Test";
        const char *ExpectedFile = "\\??\\C:\\RC95\\SysWOW64\\sample.dll";
        const char *ExpectedKey = "\\Registry\\Machine\\Software\\Wow6432Node\\Test";
        WCHAR *Text = (WCHAR *)(Memory + 1024);
        RC95_WOW64_IOSB32 *Io = (RC95_WOW64_IOSB32 *)(Memory + 800);
        unsigned i;
        Name->Buffer = PtrToUlong(Text);
        Name->Length = Name->MaximumLength = strlen(FilePath) * 2;
        for (i = 0; FilePath[i]; ++i) Text[i] = FilePath[i];
        Object->SecurityQos = 0;
        memset(Slots, 0, sizeof(Slots));
        Slots[0] = PtrToUlong(Output); Slots[1] = SYNCHRONIZE;
        Slots[2] = PtrToUlong(Object); Slots[3] = PtrToUlong(Io);
        Slots[5] = FILE_SYNCHRONOUS_IO_NONALERT;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenFile, Slots, 6) == STATUS_SUCCESS);
        for (i = 0; ExpectedFile[i]; ++i) assert(LastPath[i] == ExpectedFile[i]);
        assert(!LastPath[i] && Io->Status == 0 && Io->Information == 1);
        Slots[3] = Slots[0];
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenFile, Slots, 6) == STATUS_INVALID_PARAMETER);
        memset(Slots, 0, sizeof(Slots));
        Slots[0] = 0x400; Slots[4] = PtrToUlong(Io); Slots[5] = PtrToUlong(Memory + 1500); Slots[6] = 16;
        assert(Rc95Wow64Dispatch(Rc95Wow64ReadFile, Slots, 9) == STATUS_SUCCESS && Io->Information == 16);
        assert(Memory[1500] == 0x5a && Memory[1515] == 0x5a);
        Slots[2] = 1;
        assert(Rc95Wow64Dispatch(Rc95Wow64ReadFile, Slots, 9) == STATUS_NOT_SUPPORTED);
        Name->Length = Name->MaximumLength = strlen(KeyPath) * 2;
        for (i = 0; KeyPath[i]; ++i) Text[i] = KeyPath[i];
        Slots[0] = PtrToUlong(Output); Slots[1] = 1; Slots[2] = PtrToUlong(Object);
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_SUCCESS);
        for (i = 0; ExpectedKey[i]; ++i) assert(LastPath[i] == ExpectedKey[i]);
        assert(!LastPath[i] && LastAccess == 1);
        Slots[1] |= KEY_WOW64_64KEY;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_SUCCESS);
        for (i = 0; KeyPath[i]; ++i) assert(LastPath[i] == KeyPath[i]);
        assert(!LastPath[i] && LastAccess == 1);
        Slots[1] |= KEY_WOW64_32KEY;
        assert(Rc95Wow64Dispatch(Rc95Wow64OpenKey, Slots, 3) == STATUS_INVALID_PARAMETER);
        Slots[0] = 0x400; Slots[1] = PtrToUlong(Name); Slots[2] = KeyValuePartialInformation;
        Slots[3] = PtrToUlong(Memory + 1600); Slots[4] = 2; Slots[5] = PtrToUlong(Length);
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryValueKey, Slots, 6) == STATUS_BUFFER_TOO_SMALL && *Length == 4);
        Slots[4] = 4;
        assert(Rc95Wow64Dispatch(Rc95Wow64QueryValueKey, Slots, 6) == STATUS_SUCCESS && Memory[1600] == 0x71);
    }
    assert(munmap(Memory, 4096) == 0);
    puts("WOW64 production thunk mock-service tests passed");
    return 0;
}
