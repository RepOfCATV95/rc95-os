/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    AMD64 native service bridge for captured 32-bit guest calls
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntdll.h>
#include <ndk/alpcfuncs.h>
#include <reactos/rc95wow64.h>

/* Verify the existing RC95 native declarations at build time; the guest
 * layouts and operation numbers in rc95wow64.h are RC95-private. */
C_ASSERT(sizeof(ULONG) == sizeof(uint32_t));
C_ASSERT(sizeof(PORT_MESSAGE) == sizeof(RC95_WOW64_MESSAGE64));
C_ASSERT(FIELD_OFFSET(PORT_MESSAGE, ClientId) ==
         offsetof(RC95_WOW64_MESSAGE64, ProcessId));
C_ASSERT(FIELD_OFFSET(PORT_MESSAGE, MessageId) ==
         offsetof(RC95_WOW64_MESSAGE64, MessageId));
C_ASSERT(FIELD_OFFSET(PORT_MESSAGE, ClientViewSize) ==
         offsetof(RC95_WOW64_MESSAGE64, ViewOrCallback));
C_ASSERT(RC95_WOW64_ALPC_LIMIT == RC95_ALPC_INLINE_LIMIT);
C_ASSERT(RC95_WOW64_CONTEXT_ATTRIBUTE == ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
C_ASSERT(sizeof(RC95_WOW64_MESSAGE32) == 24);
C_ASSERT(sizeof(RC95_WOW64_CONTEXT32) == 20);
C_ASSERT(sizeof(RC95_WOW64_NAME32) == 8);
C_ASSERT(sizeof(RC95_WOW64_OBJECT32) == 24);
C_ASSERT(sizeof(RC95_WOW64_QOS32) == 12);
C_ASSERT(sizeof(RC95_WOW64_PORT32) == 44);
C_ASSERT(sizeof(RC95_WOW64_MEMORY32) == 28);
C_ASSERT(sizeof(RC95_WOW64_ALPC_BASIC32) == 12);
C_ASSERT(sizeof(RC95_WOW64_COMPLETION32) == 8);

typedef struct _WOW64_NATIVE_ATTRIBUTES
{
    ALPC_MESSAGE_ATTRIBUTES Header;
    ALPC_CONTEXT_ATTR Context;
} WOW64_NATIVE_ATTRIBUTES;

C_ASSERT(FIELD_OFFSET(WOW64_NATIVE_ATTRIBUTES, Context) == sizeof(ALPC_MESSAGE_ATTRIBUTES));
C_ASSERT(sizeof(SECURITY_QUALITY_OF_SERVICE) == 12);

static NTSTATUS Wow64ProbeSyncOutput(ULONG Address, ULONG Length);

static NTSTATUS
Wow64ReadGuest(ULONG Address, PVOID Buffer, SIZE_T Length)
{
    if (!Length) return STATUS_SUCCESS;
    if (!Rc95Wow64GuestRange(Address, Length)) return STATUS_ACCESS_VIOLATION;
    _SEH2_TRY
    {
        RtlCopyMemory(Buffer, UlongToPtr(Address), Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64WriteGuest(ULONG Address, CONST VOID *Buffer, SIZE_T Length)
{
    if (!Length) return STATUS_SUCCESS;
    if (!Rc95Wow64GuestRange(Address, Length)) return STATUS_ACCESS_VIOLATION;
    _SEH2_TRY
    {
        RtlCopyMemory(UlongToPtr(Address), Buffer, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return STATUS_SUCCESS;
}

static HANDLE
Wow64Handle(ULONG Value)
{
    return (HANDLE)(ULONG_PTR)Rc95Wow64Handle(Value);
}

static NTSTATUS
Wow64QueryProcess(const ULONG *Args)
{
    ULONG_PTR Peb32;
    ULONG Value;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[1], sizeof(Value))) return STATUS_ACCESS_VIOLATION;
    Status = NtQueryInformationProcess(Wow64Handle(Args[0]), ProcessWow64Information,
                                       &Peb32, sizeof(Peb32), NULL);
    if (!NT_SUCCESS(Status)) return Status;
    if (Peb32 > RC95_WOW64_USER_LIMIT) return STATUS_INTEGER_OVERFLOW;
    Value = (ULONG)Peb32;
    return Wow64WriteGuest(Args[1], &Value, sizeof(Value));
}

static NTSTATUS
Wow64TransferMemory(const ULONG *Args, BOOLEAN Write)
{
    SIZE_T Count = 0;
    ULONG Count32;
    NTSTATUS Status, CopyStatus;

    if ((Args[3] && (!Rc95Wow64GuestRange(Args[1], Args[3]) ||
                     !Rc95Wow64GuestRange(Args[2], Args[3]))) ||
        (Args[4] && !Rc95Wow64GuestRange(Args[4], sizeof(Count32))))
        return STATUS_ACCESS_VIOLATION;

    if (Write)
        Status = NtWriteVirtualMemory(Wow64Handle(Args[0]), UlongToPtr(Args[1]),
                                      UlongToPtr(Args[2]), Args[3], &Count);
    else
        Status = NtReadVirtualMemory(Wow64Handle(Args[0]), UlongToPtr(Args[1]),
                                     UlongToPtr(Args[2]), Args[3], &Count);

    if (Args[4] && (NT_SUCCESS(Status) || Status == STATUS_PARTIAL_COPY))
    {
        if (Count > Args[3]) return STATUS_INTEGER_OVERFLOW;
        Count32 = (ULONG)Count;
        CopyStatus = Wow64WriteGuest(Args[4], &Count32, sizeof(Count32));
        if (!NT_SUCCESS(CopyStatus)) return CopyStatus;
    }
    return Status;
}

/* Capture the two in/out 32-bit VM slots without aliasing native SIZE_Ts. */
static NTSTATUS
Wow64CaptureRegion(ULONG BaseSlot, ULONG SizeSlot, PVOID *Base, PSIZE_T Size)
{
    ULONG Base32, Size32;
    NTSTATUS Status;

    if (!Rc95Wow64Disjoint(BaseSlot, sizeof(ULONG), SizeSlot, sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ReadGuest(BaseSlot, &Base32, sizeof(Base32));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ReadGuest(SizeSlot, &Size32, sizeof(Size32));
    if (!NT_SUCCESS(Status)) return Status;
    /* Native operations consume in/out slots; catch read-only destinations
     * before mutating VM state. Concurrent unmap is still the caller's race. */
    Status = Wow64ProbeSyncOutput(BaseSlot, sizeof(Base32));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(SizeSlot, sizeof(Size32));
    if (!NT_SUCCESS(Status)) return Status;
    *Base = UlongToPtr(Base32);
    *Size = Size32;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64PublishRegion(ULONG BaseSlot, ULONG SizeSlot, PVOID Base, SIZE_T Size)
{
    ULONG Base32, Size32;
    NTSTATUS Status;

    if ((ULONG_PTR)Base > RC95_WOW64_USER_LIMIT || Size > MAXULONG ||
        (Size && !Rc95Wow64GuestRange(PtrToUlong(Base), Size)))
        return STATUS_INTEGER_OVERFLOW;
    Base32 = PtrToUlong(Base);
    Size32 = (ULONG)Size;
    Status = Wow64WriteGuest(BaseSlot, &Base32, sizeof(Base32));
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64WriteGuest(SizeSlot, &Size32, sizeof(Size32));
}

static NTSTATUS
Wow64AllocateMemory(const ULONG *Args)
{
    HANDLE Process = Wow64Handle(Args[0]);
    PVOID Base;
    SIZE_T Size, ReleaseSize = 0;
    NTSTATUS Status;

    Status = Wow64CaptureRegion(Args[1], Args[3], &Base, &Size);
    if (!NT_SUCCESS(Status)) return Status;
    /* Only ordinary reserve/commit allocations are supported for now.
     * A blind commit must reserve too so failed publication can roll back. */
    if (Args[2] > 21 || !Size || Size > MAXULONG ||
        (Args[4] & ~(MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN)) ||
        !(Args[4] & (MEM_RESERVE | MEM_COMMIT)) ||
        (!Base && !(Args[4] & MEM_RESERVE)) ||
        !Rc95Wow64RoundedRange(PtrToUlong(Base), (ULONG)Size, 4096))
        return STATUS_INVALID_PARAMETER;

    Status = NtAllocateVirtualMemory(Process, &Base, max(33u, 32u + Args[2]),
                                     &Size, Args[4], Args[5]);
    if (!NT_SUCCESS(Status)) return Status;

    Status = Wow64PublishRegion(Args[1], Args[3], Base, Size);
    /* A failed publication must not leak a newly reserved region. Do not
     * release pre-existing reservations on a commit-only operation. */
    if (!NT_SUCCESS(Status) && (Args[4] & MEM_RESERVE))
        NtFreeVirtualMemory(Process, &Base, &ReleaseSize, MEM_RELEASE);
    return Status;
}

static NTSTATUS
Wow64FreeMemory(const ULONG *Args)
{
    PVOID Base;
    SIZE_T Size;
    NTSTATUS Status;

    Status = Wow64CaptureRegion(Args[1], Args[2], &Base, &Size);
    if (!NT_SUCCESS(Status)) return Status;
    if (Size > MAXULONG) return STATUS_INTEGER_OVERFLOW;
    if (!Rc95Wow64GuestRange(PtrToUlong(Base), 1) ||
        (Args[3] != MEM_RELEASE && Args[3] != MEM_DECOMMIT) ||
        (Args[3] == MEM_RELEASE ? Size != 0 :
         !Rc95Wow64RoundedRange(PtrToUlong(Base), (ULONG)Size, 4096)))
        return STATUS_INVALID_PARAMETER;
    Status = NtFreeVirtualMemory(Wow64Handle(Args[0]), &Base, &Size, Args[3]);
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64PublishRegion(Args[1], Args[2], Base, Size);
}

static NTSTATUS
Wow64ProtectMemory(const ULONG *Args)
{
    PVOID Base;
    SIZE_T Size;
    ULONG Old;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[4], sizeof(Old)) ||
        !Rc95Wow64Disjoint(Args[4], sizeof(Old), Args[1], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(Args[4], sizeof(Old), Args[2], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureRegion(Args[1], Args[2], &Base, &Size);
    if (!NT_SUCCESS(Status)) return Status;
    if (Size > MAXULONG || !Base ||
        !Rc95Wow64RoundedRange(PtrToUlong(Base), (ULONG)Size, 4096))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(Args[4], sizeof(Old));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtProtectVirtualMemory(Wow64Handle(Args[0]), &Base, &Size, Args[3], &Old);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64PublishRegion(Args[1], Args[2], Base, Size);
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64WriteGuest(Args[4], &Old, sizeof(Old));
}

static NTSTATUS
Wow64QueryMemory(const ULONG *Args)
{
    MEMORY_BASIC_INFORMATION Native;
    RC95_WOW64_MEMORY32 Guest;
    SIZE_T Returned = 0, Limit;
    ULONG Required = sizeof(Guest);
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[1], 1)) return STATUS_ACCESS_VIOLATION;
    if (Args[4] && (!Rc95Wow64GuestRange(Args[4], sizeof(Required)) ||
        !Rc95Wow64Disjoint(Args[2], min(Args[3], Required), Args[4], sizeof(Required))))
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&Native, sizeof(Native));
    Status = NtQueryVirtualMemory(Wow64Handle(Args[0]), UlongToPtr(Args[1]),
                                  MemoryBasicInformation, &Native, sizeof(Native), &Returned);
    if (!NT_SUCCESS(Status)) return Status;
    if (Returned != sizeof(Native) || (ULONG_PTR)Native.BaseAddress > Args[1] ||
        (ULONG_PTR)Native.AllocationBase > RC95_WOW64_USER_LIMIT ||
        !Native.RegionSize)
        return STATUS_INTEGER_OVERFLOW;

    /* A native free region can extend past the guest ceiling. Report only
     * the part visible to the private 32-bit address space. */
    Limit = (SIZE_T)RC95_WOW64_USER_LIMIT + 1 - (ULONG_PTR)Native.BaseAddress;
    Guest.BaseAddress = PtrToUlong(Native.BaseAddress);
    Guest.AllocationBase = PtrToUlong(Native.AllocationBase);
    Guest.AllocationProtect = Native.AllocationProtect;
    Guest.RegionSize = (ULONG)min(Native.RegionSize, Limit);
    if ((SIZE_T)(Args[1] - Guest.BaseAddress) >= Guest.RegionSize)
        return STATUS_INVALID_PARAMETER;
    Guest.State = Native.State;
    Guest.Protect = Native.Protect;
    Guest.Type = Native.Type;
    if (Args[4])
    {
        Status = Wow64WriteGuest(Args[4], &Required, sizeof(Required));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Args[3] < Required) return STATUS_INFO_LENGTH_MISMATCH;
    return Wow64WriteGuest(Args[2], &Guest, sizeof(Guest));
}

static NTSTATUS
Wow64Wait(const ULONG *Args)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (Args[1] > TRUE) return STATUS_INVALID_PARAMETER;
    if (Args[2])
    {
        Status = Wow64ReadGuest(Args[2], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }
    return NtWaitForSingleObject(Wow64Handle(Args[0]), (BOOLEAN)Args[1],
                                 Args[2] ? &Timeout : NULL);
}

static NTSTATUS
Wow64CaptureName(ULONG Address, PUNICODE_STRING Name)
{
    RC95_WOW64_NAME32 Guest;
    NTSTATUS Status;

    Status = Wow64ReadGuest(Address, &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if ((Guest.Length | Guest.MaximumLength) & 1 ||
        Guest.Length > Guest.MaximumLength)
        return STATUS_INVALID_PARAMETER;
    if (Guest.MaximumLength && !Rc95Wow64GuestRange(Guest.Buffer, Guest.MaximumLength))
        return STATUS_ACCESS_VIOLATION;
    Name->Length = Guest.Length;
    Name->MaximumLength = Guest.MaximumLength;
    Name->Buffer = UlongToPtr(Guest.Buffer);
    return STATUS_SUCCESS;
}

/* Self-relative security descriptors contain offsets, not pointers.
 * Capture a bounded native snapshot; reject absolute descriptors and
 * overlapping/misaligned components. Native object creation still performs
 * its normal access checks against the captured SD. */
#define WOW_SD_BYTES 4096u
typedef struct _WOW_SD_RELATIVE
{
    UCHAR Revision, Sbz1;
    USHORT Control;
    ULONG Offset[4]; /* Owner, Group, Sacl, Dacl */
} WOW_SD_RELATIVE;
C_ASSERT(sizeof(WOW_SD_RELATIVE) == 20);

static NTSTATUS
Wow64CaptureSecurity(ULONG Address, PULONG Store)
{
    WOW_SD_RELATIVE Sd;
    ULONG i, j, Size[4] = {0}, Offset;
    UCHAR Header[8], *Buffer = (UCHAR *)Store;
    NTSTATUS Status = Wow64ReadGuest(Address, &Sd, sizeof(Sd));
    if (!NT_SUCCESS(Status)) return Status;
    if (!(Sd.Control & SE_SELF_RELATIVE)) return STATUS_NOT_SUPPORTED;
    if (Sd.Revision != SECURITY_DESCRIPTOR_REVISION ||
        (!(Sd.Control & SE_SACL_PRESENT) && Sd.Offset[2]) ||
        (!(Sd.Control & SE_DACL_PRESENT) && Sd.Offset[3]))
        return STATUS_INVALID_SECURITY_DESCR;
    RtlZeroMemory(Store, WOW_SD_BYTES);
    RtlCopyMemory(Store, &Sd, sizeof(Sd));
    for (i = 0; i < 4; ++i)
    {
        Offset = Sd.Offset[i];
        if (!Offset) continue; /* includes a present NULL ACL */
        if (Offset < sizeof(Sd) || (Offset & 3) || Offset > WOW_SD_BYTES - sizeof(Header) ||
            !Rc95Wow64GuestRange(Address, Offset + sizeof(Header)))
            return STATUS_INVALID_SECURITY_DESCR;
        Status = Wow64ReadGuest(Address + Offset, Header, sizeof(Header));
        if (!NT_SUCCESS(Status)) return Status;
        if (i < 2)
        {
            if (Header[0] != SID_REVISION || Header[1] > SID_MAX_SUB_AUTHORITIES)
                return STATUS_INVALID_SECURITY_DESCR;
            Size[i] = 8 + Header[1] * sizeof(ULONG);
        }
        else Size[i] = Header[2] | ((ULONG)Header[3] << 8);
        if (Size[i] < sizeof(Header) || Size[i] > WOW_SD_BYTES - Offset ||
            !Rc95Wow64GuestRange(Address, Offset + Size[i]))
            return STATUS_INVALID_SECURITY_DESCR;
        for (j = 0; j < i; ++j)
            if (Size[j] && !Rc95Wow64Disjoint(Offset, Size[i], Sd.Offset[j], Size[j]))
                return STATUS_INVALID_SECURITY_DESCR;
        Status = Wow64ReadGuest(Address + Offset, Buffer + Offset, Size[i]);
        if (!NT_SUCCESS(Status)) return Status;
        if (RtlCompareMemory(Header, Buffer + Offset, sizeof(Header)) != sizeof(Header))
            return STATUS_INVALID_SECURITY_DESCR;
        if (i < 2 ? !RtlValidSid(Buffer + Offset) : !RtlValidAcl((PACL)(Buffer + Offset)))
            return STATUS_INVALID_SECURITY_DESCR;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64CaptureObject(ULONG Address, POBJECT_ATTRIBUTES Object, PUNICODE_STRING Name,
                   SECURITY_QUALITY_OF_SERVICE *Qos, PULONG Sd)
{
    RC95_WOW64_OBJECT32 Guest;
    NTSTATUS Status;

    RtlZeroMemory(Object, sizeof(*Object));
    if (!Address) return STATUS_SUCCESS;
    Status = Wow64ReadGuest(Address, &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if (Guest.Length != sizeof(Guest)) return STATUS_INVALID_PARAMETER;
    if (Guest.SecurityDescriptor)
    {
        Status = Wow64CaptureSecurity(Guest.SecurityDescriptor, Sd);
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Guest.SecurityQos)
    {
        RC95_WOW64_QOS32 GuestQos;
        Status = Wow64ReadGuest(Guest.SecurityQos, &GuestQos, sizeof(GuestQos));
        if (!NT_SUCCESS(Status)) return Status;
        if (GuestQos.Length != sizeof(GuestQos) || GuestQos.Reserved ||
            GuestQos.ImpersonationLevel > 3 || GuestQos.ContextTrackingMode > 1 ||
            GuestQos.EffectiveOnly > 1)
            return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(Qos, sizeof(*Qos));
        Qos->Length = sizeof(*Qos);
        Qos->ImpersonationLevel = (SECURITY_IMPERSONATION_LEVEL)GuestQos.ImpersonationLevel;
        Qos->ContextTrackingMode = GuestQos.ContextTrackingMode;
        Qos->EffectiveOnly = GuestQos.EffectiveOnly;
    }
    if (Guest.ObjectName)
    {
        Status = Wow64CaptureName(Guest.ObjectName, Name);
        if (!NT_SUCCESS(Status)) return Status;
    }
    InitializeObjectAttributes(Object, Guest.ObjectName ? Name : NULL,
                               Guest.Attributes, Wow64Handle(Guest.RootDirectory), Guest.SecurityDescriptor ? Sd : NULL);
    if (Guest.SecurityQos) Object->SecurityQualityOfService = Qos;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64CapturePort(ULONG Address, PALPC_PORT_ATTRIBUTES Port)
{
    RC95_WOW64_PORT32 Guest;
    NTSTATUS Status;
    SIZE_T Limit;

    if (!Address) return STATUS_SUCCESS;
    Status = Wow64ReadGuest(Address, &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if (Guest.Reserved || (Guest.QosLength && (Guest.QosLength != 12 ||
        Guest.ImpersonationLevel > 3 || Guest.ContextTrackingMode > 1 || Guest.EffectiveOnly > 1)) ||
        (!Guest.QosLength && (Guest.ImpersonationLevel || Guest.ContextTrackingMode || Guest.EffectiveOnly)))
        return STATUS_INVALID_PARAMETER;

    Limit = Rc95Wow64NativeCapacity(Guest.MaxMessageLength);
    if (Guest.MaxMessageLength &&
        (!Limit || Limit - sizeof(RC95_WOW64_MESSAGE64) +
                   sizeof(RC95_WOW64_MESSAGE32) != Guest.MaxMessageLength))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Port, sizeof(*Port));
    Port->Flags = Guest.Flags;
    Port->SecurityQos.Length = Guest.QosLength ? sizeof(Port->SecurityQos) : 0;
    Port->SecurityQos.ImpersonationLevel = (SECURITY_IMPERSONATION_LEVEL)Guest.ImpersonationLevel;
    Port->SecurityQos.ContextTrackingMode = Guest.ContextTrackingMode;
    Port->SecurityQos.EffectiveOnly = Guest.EffectiveOnly;
    Port->MaxMessageLength = Limit;
    Port->MemoryBandwidth = Guest.MemoryBandwidth;
    Port->MaxPoolUsage = Guest.MaxPoolUsage;
    Port->MaxSectionSize = Guest.MaxSectionSize;
    Port->MaxViewSize = Guest.MaxViewSize;
    Port->MaxTotalSectionSize = Guest.MaxTotalSectionSize;
    Port->DupObjectTypes = Guest.DupObjectTypes;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64PublishHandle(ULONG Address, HANDLE Handle)
{
    ULONG Value = PtrToUlong(Handle);
    NTSTATUS Status;

    if (Wow64Handle(Value) != Handle)
        Status = STATUS_INTEGER_OVERFLOW;
    else
        Status = Wow64WriteGuest(Address, &Value, sizeof(Value));
    if (!NT_SUCCESS(Status)) NtClose(Handle);
    return Status;
}

static NTSTATUS
Wow64CreateSection(const ULONG *Args, BOOLEAN Open)
{
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name;
    LARGE_INTEGER Maximum;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[0], sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
    Status = Wow64CaptureObject(Args[2], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    if (Open)
    {
        if (!Args[2]) return STATUS_INVALID_PARAMETER;
        Status = NtOpenSection(&Handle, Args[1], &Object);
    }
    else
    {
        if (Args[3])
        {
            Status = Wow64ReadGuest(Args[3], &Maximum, sizeof(Maximum));
            if (!NT_SUCCESS(Status)) return Status;
        }
        Status = NtCreateSection(&Handle, Args[1], Args[2] ? &Object : NULL,
                                 Args[3] ? &Maximum : NULL, Args[4], Args[5],
                                 Wow64Handle(Args[6]));
    }
    if (!NT_SUCCESS(Status)) return Status;
    {
        NTSTATUS CopyStatus = Wow64PublishHandle(Args[0], Handle);
        return NT_SUCCESS(CopyStatus) ? Status : CopyStatus;
    }
}

static NTSTATUS
Wow64MapSection(const ULONG *Args)
{
    PVOID Base;
    SIZE_T Size;
    LARGE_INTEGER Offset;
    HANDLE Process = Wow64Handle(Args[1]);
    NTSTATUS Status, NativeStatus;

    Status = Wow64CaptureRegion(Args[2], Args[6], &Base, &Size);
    if (!NT_SUCCESS(Status)) return Status;
    if (Size > MAXULONG || Args[3] > 21 ||
        (Args[8] & ~(MEM_TOP_DOWN | MEM_RESERVE)) ||
        (Args[7] != ViewShare && Args[7] != ViewUnmap) ||
        (Base && !Rc95Wow64GuestRange(PtrToUlong(Base), 1)) ||
        (Size && !Rc95Wow64RoundedRange(PtrToUlong(Base), (ULONG)Size, 4096)) ||
        (Args[4] && !Rc95Wow64RoundedRange(0, Args[4], 4096)) ||
        (Size && Args[4] > Size))
        return STATUS_INVALID_PARAMETER;
    if (Args[5])
    {
        if (!Rc95Wow64Disjoint(Args[5], sizeof(Offset), Args[2], sizeof(ULONG)) ||
            !Rc95Wow64Disjoint(Args[5], sizeof(Offset), Args[6], sizeof(ULONG)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ReadGuest(Args[5], &Offset, sizeof(Offset));
        if (!NT_SUCCESS(Status)) return Status;
        if (Offset.QuadPart < 0) return STATUS_INVALID_PARAMETER;
    }
    NativeStatus = NtMapViewOfSection(Wow64Handle(Args[0]), Process, &Base,
                    max(33u, 32u + Args[3]), Args[4], Args[5] ? &Offset : NULL,
                    &Size, (SECTION_INHERIT)Args[7], Args[8], Args[9]);
    if (!NT_SUCCESS(NativeStatus)) return NativeStatus;

    if (!Base || !Size)
        Status = STATUS_INVALID_PARAMETER;
    else
        Status = Wow64PublishRegion(Args[2], Args[6], Base, Size);
    if (NT_SUCCESS(Status) && Args[5])
        Status = Wow64WriteGuest(Args[5], &Offset, sizeof(Offset));
    if (!NT_SUCCESS(Status))
    {
        /* A successful map is a new view; undo it if publication failed. */
        NtUnmapViewOfSection(Process, Base);
        return Status;
    }
    return NativeStatus;
}

static NTSTATUS
Wow64CreatePort(const ULONG *Args)
{
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name;
    ALPC_PORT_ATTRIBUTES Port;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[0], sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
    Status = Wow64CaptureObject(Args[1], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CapturePort(Args[2], &Port);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtAlpcCreatePort(&Handle, Args[1] ? &Object : NULL, Args[2] ? &Port : NULL);
    if (Status != STATUS_SUCCESS) return Status;
    return Wow64PublishHandle(Args[0], Handle);
}

static NTSTATUS
Wow64CaptureMessage(ULONG Address, SIZE_T Capacity, PPORT_MESSAGE *Message)
{
    RC95_WOW64_MESSAGE32 Guest;
    RC95_WOW64_MESSAGE64 Header;
    PPORT_MESSAGE Native;
    NTSTATUS Status;

    *Message = NULL;
    if (!Address) return STATUS_SUCCESS;
    if (Capacity < sizeof(Guest)) return STATUS_INVALID_PARAMETER;
    Status = Wow64ReadGuest(Address, &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if (!Rc95Wow64WidenMessage(&Guest, Capacity, &Header))
        return STATUS_INVALID_PARAMETER;
    if (!Rc95Wow64GuestRange(Address, Guest.TotalLength))
        return STATUS_ACCESS_VIOLATION;

    Native = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Header.TotalLength);
    if (!Native) return STATUS_NO_MEMORY;
    RtlCopyMemory(Native, &Header, sizeof(Header));
    Status = Wow64ReadGuest(Address + (ULONG)sizeof(Guest), Native + 1, Guest.DataLength);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Native);
        return Status;
    }
    *Message = Native;
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64CaptureAttributes(ULONG Address, WOW64_NATIVE_ATTRIBUTES *Native)
{
    RC95_WOW64_ATTRIBUTES32 Guest;
    NTSTATUS Status;

    RtlZeroMemory(Native, sizeof(*Native));
    if (!Address) return STATUS_SUCCESS;
    Status = Wow64ReadGuest(Address, &Guest, offsetof(RC95_WOW64_ATTRIBUTES32, Context));
    if (!NT_SUCCESS(Status)) return Status;
    if (Guest.AllocatedAttributes & ~RC95_WOW64_CONTEXT_ATTRIBUTE)
        return STATUS_NOT_SUPPORTED;
    if (!Rc95Wow64ValidAttributes(Guest.AllocatedAttributes, Guest.ValidAttributes))
        return STATUS_INVALID_PARAMETER;

    if (Guest.AllocatedAttributes &&
        !Rc95Wow64GuestRange(Address, sizeof(Guest))) return STATUS_ACCESS_VIOLATION;
    Native->Header.AllocatedAttributes = Guest.AllocatedAttributes;
    /* RC95 inline transport uses context attributes as outputs only. */
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64PublishAttributes(ULONG Address, const WOW64_NATIVE_ATTRIBUTES *Native,
                       ULONG GuestAllocated)
{
    RC95_WOW64_CONTEXT32 Guest;
    ULONG Valid = Native->Header.ValidAttributes, Clear = 0;
    NTSTATUS Status;

    if (!Address) return STATUS_SUCCESS;
    if (!Rc95Wow64ValidAttributes(Native->Header.AllocatedAttributes, Valid))
        return STATUS_INVALID_PARAMETER;
    Valid &= GuestAllocated;
    Status = Wow64WriteGuest(Address + (ULONG)offsetof(RC95_WOW64_ATTRIBUTES32, ValidAttributes),
                             &Clear, sizeof(Clear));
    if (!NT_SUCCESS(Status)) return Status;
    if (Valid)
    {
        if ((ULONG_PTR)Native->Context.PortContext > MAXULONG ||
            (ULONG_PTR)Native->Context.MessageContext > MAXULONG)
            return STATUS_INTEGER_OVERFLOW;
        Guest.PortContext = PtrToUlong(Native->Context.PortContext);
        Guest.MessageContext = PtrToUlong(Native->Context.MessageContext);
        Guest.Sequence = Native->Context.Sequence;
        Guest.MessageId = Native->Context.MessageId;
        Guest.CallbackId = Native->Context.CallbackId;
        Status = Wow64WriteGuest(Address + (ULONG)offsetof(RC95_WOW64_ATTRIBUTES32, Context),
                                 &Guest, sizeof(Guest));
        if (!NT_SUCCESS(Status)) return Status;
    }
    return Wow64WriteGuest(Address + (ULONG)offsetof(RC95_WOW64_ATTRIBUTES32, ValidAttributes),
                           &Valid, sizeof(Valid));
}

static NTSTATUS
Wow64CancelMessage(const ULONG *Args)
{
    RC95_WOW64_CONTEXT32 Guest;
    ALPC_CONTEXT_ATTR Native;
    NTSTATUS Status;

    Status = Wow64ReadGuest(Args[2], &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Native, sizeof(Native));
    Native.PortContext = UlongToPtr(Guest.PortContext);
    Native.MessageContext = UlongToPtr(Guest.MessageContext);
    Native.Sequence = Guest.Sequence;
    Native.MessageId = Guest.MessageId;
    Native.CallbackId = Guest.CallbackId;
    return NtAlpcCancelMessage(Wow64Handle(Args[0]), Args[1], &Native);
}

static NTSTATUS
Wow64CopyReceive(ULONG Address, ULONG LengthAddress, ULONG GuestCapacity,
                 PPORT_MESSAGE Native, SIZE_T NativeCapacity,
                 SIZE_T NativeLength, NTSTATUS Status)
{
    RC95_WOW64_MESSAGE64 Header;
    RC95_WOW64_MESSAGE32 Guest;
    uint32_t Required;
    NTSTATUS CopyStatus;

    if (!Rc95Wow64GuestRequired(NativeLength, &Required))
        return STATUS_INVALID_PARAMETER;
    if (Status == STATUS_SUCCESS)
    {
        if (NativeLength > NativeCapacity || Required > GuestCapacity ||
            NativeLength < sizeof(Header))
            return STATUS_INVALID_PARAMETER;

        RtlCopyMemory(&Header, Native, sizeof(Header));
        if (Header.TotalLength != NativeLength ||
            !Rc95Wow64NarrowMessage(&Header, NativeLength, &Guest))
            return STATUS_INTEGER_OVERFLOW;
        CopyStatus = Wow64WriteGuest(Address, &Guest, sizeof(Guest));
        if (NT_SUCCESS(CopyStatus))
            CopyStatus = Wow64WriteGuest(Address + (ULONG)sizeof(Guest), Native + 1,
                                         Required - sizeof(Guest));
        if (!NT_SUCCESS(CopyStatus)) return CopyStatus;
    }
    CopyStatus = Wow64WriteGuest(LengthAddress, &Required, sizeof(Required));
    return NT_SUCCESS(CopyStatus) ? Status : CopyStatus;
}

static NTSTATUS
Wow64ConnectPort(const ULONG *Args)
{
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name, ObjectName;
    ALPC_PORT_ATTRIBUTES Port;
    WOW64_NATIVE_ATTRIBUTES OutAttributes, InAttributes;
    LARGE_INTEGER Timeout;
    PPORT_MESSAGE Captured = NULL, Message = NULL;
    ULONG GuestCapacity = 0;
    SIZE_T NativeCapacity = 0, NativeLength;
    HANDLE Handle = NULL;
    ULONG SidBuffer[(SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    NTSTATUS Status, CopyStatus;

    if (!Rc95Wow64GuestRange(Args[0], sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
    if (!!Args[6] != !!Args[7]) return STATUS_INVALID_PARAMETER;
    if (Args[5])
    {
        SID Header;
        SIZE_T SidLength;
        Status = Wow64ReadGuest(Args[5], &Header, FIELD_OFFSET(SID, SubAuthority));
        if (!NT_SUCCESS(Status)) return Status;
        if (Header.Revision != SID_REVISION || Header.SubAuthorityCount > SID_MAX_SUB_AUTHORITIES)
            return STATUS_INVALID_SID;
        SidLength = FIELD_OFFSET(SID, SubAuthority) + Header.SubAuthorityCount * sizeof(ULONG);
        Status = Wow64ReadGuest(Args[5], SidBuffer, SidLength);
        if (!NT_SUCCESS(Status)) return Status;
        if (((SID *)SidBuffer)->Revision != Header.Revision ||
            ((SID *)SidBuffer)->SubAuthorityCount != Header.SubAuthorityCount ||
            !RtlValidSid(SidBuffer))
            return STATUS_INVALID_SID;
    }
    Status = Wow64CaptureName(Args[1], &Name);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureObject(Args[2], &Object, &ObjectName, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CapturePort(Args[3], &Port);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureAttributes(Args[8], &OutAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureAttributes(Args[9], &InAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    if (Args[10])
    {
        Status = Wow64ReadGuest(Args[10], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Args[6])
    {
        Status = Wow64ReadGuest(Args[7], &GuestCapacity, sizeof(GuestCapacity));
        if (!NT_SUCCESS(Status)) return Status;
        NativeCapacity = Rc95Wow64NativeCapacity(GuestCapacity);
        if (!NativeCapacity) return STATUS_INVALID_PARAMETER;
        if (!Rc95Wow64GuestRange(Args[6], min(GuestCapacity, RC95_WOW64_ALPC_LIMIT)))
            return STATUS_ACCESS_VIOLATION;
        Status = Wow64CaptureMessage(Args[6], GuestCapacity, &Captured);
        if (!NT_SUCCESS(Status)) return Status;
        NativeLength = (USHORT)Captured->u1.s1.TotalLength;
        if (NativeLength > NativeCapacity)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }
        Message = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, NativeCapacity);
        if (!Message)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }
        RtlCopyMemory(Message, Captured, NativeLength);
    }
    NativeLength = NativeCapacity;
    Status = NtAlpcConnectPort(&Handle, &Name, Args[2] ? &Object : NULL,
                               Args[3] ? &Port : NULL, Args[4], Args[5] ? SidBuffer : NULL, Message,
                               Message ? &NativeLength : NULL,
                               Args[8] ? &OutAttributes.Header : NULL,
                               Args[9] ? &InAttributes.Header : NULL,
                               Args[10] ? &Timeout : NULL);
    if (Message && (Status == STATUS_SUCCESS || Status == STATUS_BUFFER_TOO_SMALL))
        Status = Wow64CopyReceive(Args[6], Args[7], GuestCapacity, Message,
                                  NativeCapacity, NativeLength, Status);
    CopyStatus = Wow64PublishAttributes(Args[8], &OutAttributes,
                                         OutAttributes.Header.AllocatedAttributes);
    if (NT_SUCCESS(CopyStatus))
        CopyStatus = Wow64PublishAttributes(Args[9], &InAttributes,
                                             InAttributes.Header.AllocatedAttributes);
    if (Status == STATUS_SUCCESS)
    {
        if (NT_SUCCESS(CopyStatus))
        {
            Status = Wow64PublishHandle(Args[0], Handle);
            Handle = NULL; /* publication owns rollback */
        }
        else Status = CopyStatus;
    }

Cleanup:
    if (Handle) NtClose(Handle);
    if (Captured) RtlFreeHeap(RtlGetProcessHeap(), 0, Captured);
    if (Message) RtlFreeHeap(RtlGetProcessHeap(), 0, Message);
    return Status;
}

static NTSTATUS
Wow64AcceptPort(const ULONG *Args)
{
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name;
    ALPC_PORT_ATTRIBUTES Port;
    WOW64_NATIVE_ATTRIBUTES Attributes;
    PPORT_MESSAGE Request = NULL;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (Args[8] > TRUE || !Args[6]) return STATUS_INVALID_PARAMETER;
    if (!Rc95Wow64GuestRange(Args[0], sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
    Status = Wow64CaptureObject(Args[3], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CapturePort(Args[4], &Port);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureAttributes(Args[7], &Attributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureMessage(Args[6], RC95_WOW64_ALPC_LIMIT, &Request);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtAlpcAcceptConnectPort(&Handle, Wow64Handle(Args[1]), Args[2],
                                     Args[3] ? &Object : NULL, Args[4] ? &Port : NULL,
                                     UlongToPtr(Args[5]), Request,
                                     Args[7] ? &Attributes.Header : NULL, (BOOLEAN)Args[8]);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Request);
    if (Status == STATUS_SUCCESS && Args[8])
        Status = Wow64PublishHandle(Args[0], Handle);
    return Status;
}

static NTSTATUS Wow64CaptureMessageHeader(ULONG, PPORT_MESSAGE);

static NTSTATUS
Wow64SendReceive(const ULONG *Args, ULONG Operation)
{
    PPORT_MESSAGE Send = NULL, Receive = NULL;
    WOW64_NATIVE_ATTRIBUTES SendAttributes, ReceiveAttributes;
    LARGE_INTEGER Timeout;
    ULONG GuestCapacity = 0, GuestSendMask, GuestReceiveMask;
    SIZE_T NativeCapacity = 0, NativeLength = 0;
    NTSTATUS Status, NativeStatus, SendStatus, ReceiveStatus;
    BOOLEAN Extended = Operation == Rc95Wow64AlpcSendWithGrant;
    BOOLEAN ExplicitSecurity = Operation == Rc95Wow64AlpcSendWithSecurity;

    if (Args[1] & ALPC_MSGFLG_RELEASE_MESSAGE)
    {
        PORT_MESSAGE Header;
        if (Extended || ExplicitSecurity || Args[1] != ALPC_MSGFLG_RELEASE_MESSAGE || !Args[2] ||
            Args[3] || Args[4] || Args[5] || Args[6] || Args[7]) return STATUS_INVALID_PARAMETER;
        Status = Wow64CaptureMessageHeader(Args[2], &Header);
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSendWaitReceivePort(Wow64Handle(Args[0]), Args[1], &Header,
                                         NULL, NULL, NULL, NULL, NULL);
    }
    if (!!Args[4] != !!Args[5] ||
        (ExplicitSecurity && (!Args[8] || !Args[2] || (Args[1] & ALPC_MSGFLG_REPLY_MESSAGE))) ||
        (Extended && (!!Args[8] != !!Args[9] ||
                      (Args[10] & ~RC95_ALPC_SEND_POLICY_MASK) ||
                      ((Args[10] & RC95_ALPC_SEND_SECTION_GRANT) && !Args[8]))))
        return STATUS_INVALID_PARAMETER;
    if (Args[7])
    {
        Status = Wow64ReadGuest(Args[7], &Timeout, sizeof(Timeout));
        if (!NT_SUCCESS(Status)) return Status;
    }

    Status = Wow64CaptureAttributes(Args[3], &SendAttributes);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureAttributes(Args[6], &ReceiveAttributes);
    if (!NT_SUCCESS(Status)) return Status;

    GuestSendMask = SendAttributes.Header.AllocatedAttributes;
    GuestReceiveMask = ReceiveAttributes.Header.AllocatedAttributes;
    if (Args[3] && Args[6] &&
        !Rc95Wow64Disjoint(Args[3], GuestSendMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8,
                           Args[6], GuestReceiveMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8))
        return STATUS_INVALID_PARAMETER;

    if (Args[4])
    {
        Status = Wow64ReadGuest(Args[5], &GuestCapacity, sizeof(GuestCapacity));
        if (!NT_SUCCESS(Status)) return Status;
        if (!Rc95Wow64GuestRange(Args[4], min(GuestCapacity, RC95_WOW64_ALPC_LIMIT)))
            return STATUS_ACCESS_VIOLATION;
        if (!Rc95Wow64Disjoint(Args[4], min(GuestCapacity, RC95_WOW64_ALPC_LIMIT),
                               Args[5], sizeof(ULONG)) ||
            (Args[3] && !Rc95Wow64Disjoint(Args[3], GuestSendMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8,
                                          Args[4], min(GuestCapacity, RC95_WOW64_ALPC_LIMIT))) ||
            (Args[6] && !Rc95Wow64Disjoint(Args[6], GuestReceiveMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8,
                                          Args[4], min(GuestCapacity, RC95_WOW64_ALPC_LIMIT))) ||
            (Args[3] && !Rc95Wow64Disjoint(Args[3], GuestSendMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8,
                                          Args[5], sizeof(ULONG))) ||
            (Args[6] && !Rc95Wow64Disjoint(Args[6], GuestReceiveMask ? sizeof(RC95_WOW64_ATTRIBUTES32) : 8,
                                          Args[5], sizeof(ULONG))))
            return STATUS_INVALID_PARAMETER;
        NativeCapacity = Rc95Wow64NativeCapacity(GuestCapacity);
        Receive = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                                  max(NativeCapacity, sizeof(PORT_MESSAGE)));
        if (!Receive) return STATUS_NO_MEMORY;
        NativeLength = NativeCapacity;
    }

    Status = Wow64CaptureMessage(Args[2], RC95_WOW64_ALPC_LIMIT, &Send);
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* Ask the native transport for context even without a guest attribute
     * buffer. If a subsequent guest copy fails, these opaque IDs let us
     * retract undelivered sends or cancel outstanding received requests. */
    if (Send) SendAttributes.Header.AllocatedAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    if (Receive) ReceiveAttributes.Header.AllocatedAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    if (Extended)
        NativeStatus = NtRc95AlpcSendWithGrant(Wow64Handle(Args[0]), Args[1], Send,
                            Send || Args[3] ? &SendAttributes.Header : NULL,
                            Receive, Receive ? &NativeLength : NULL,
                            Receive || Args[6] ? &ReceiveAttributes.Header : NULL,
                            Args[7] ? &Timeout : NULL,
                            (Args[10] & RC95_ALPC_SEND_SECTION_GRANT) ? UlongToPtr(Args[8]) : Wow64Handle(Args[8]),
                            Args[9], Args[10]);
    else if (ExplicitSecurity)
        NativeStatus = NtRc95AlpcSendWithSecurity(Wow64Handle(Args[0]), Args[1], Send,
                            Send || Args[3] ? &SendAttributes.Header : NULL,
                            Receive, Receive ? &NativeLength : NULL,
                            Receive || Args[6] ? &ReceiveAttributes.Header : NULL,
                            Args[7] ? &Timeout : NULL, Args[8]);
    else
        NativeStatus = NtAlpcSendWaitReceivePort(Wow64Handle(Args[0]), Args[1], Send,
                                            Send || Args[3] ? &SendAttributes.Header : NULL,
                                            Receive, Receive ? &NativeLength : NULL,
                                            Receive || Args[6] ? &ReceiveAttributes.Header : NULL,
                                            Args[7] ? &Timeout : NULL);
    Status = NativeStatus;

    if (Receive && (Status == STATUS_SUCCESS || Status == STATUS_BUFFER_TOO_SMALL))
        Status = Wow64CopyReceive(Args[4], Args[5], GuestCapacity, Receive,
                                  NativeCapacity, NativeLength, Status);

    SendStatus = Wow64PublishAttributes(Args[3], &SendAttributes, GuestSendMask);
    ReceiveStatus = Wow64PublishAttributes(Args[6], &ReceiveAttributes, GuestReceiveMask);
    if (!NT_SUCCESS(SendStatus) && Send &&
        !(Args[1] & ALPC_MSGFLG_REPLY_MESSAGE) &&
        SendAttributes.Header.ValidAttributes == ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
        NtAlpcCancelMessage(Wow64Handle(Args[0]), 0, &SendAttributes.Context);

    if (NativeStatus == STATUS_SUCCESS &&
        (!NT_SUCCESS(Status) || !NT_SUCCESS(ReceiveStatus)) && Receive &&
        ReceiveAttributes.Header.ValidAttributes == ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
        NtAlpcCancelMessage(Wow64Handle(Args[0]), 0, &ReceiveAttributes.Context);

    if (Status == STATUS_SUCCESS || Status == STATUS_BUFFER_TOO_SMALL)
    {
        if (!NT_SUCCESS(SendStatus)) Status = SendStatus;
        else if (!NT_SUCCESS(ReceiveStatus)) Status = ReceiveStatus;
    }

Cleanup:
    if (Send) RtlFreeHeap(RtlGetProcessHeap(), 0, Send);
    if (Receive) RtlFreeHeap(RtlGetProcessHeap(), 0, Receive);
    return Status;
}

static NTSTATUS
Wow64QueryPort(const ULONG *Args)
{
    ALPC_BASIC_INFORMATION Basic;
    ALPC_PORT_ATTRIBUTES Port;
    RC95_WOW64_ALPC_BASIC32 GuestBasic;
    RC95_WOW64_PORT32 GuestPort;
    RC95_ALPC_RESOURCE_INFORMATION Resources;
    RC95_ALPC_QUEUE_INFORMATION Queue;
    RC95_ALPC_REQUEST_INFORMATION Requests;
    RC95_ALPC_REPLY_INFORMATION Replies;
    RC95_ALPC_SECTION_INFORMATION Sections;
    RC95_ALPC_COMPLETION_INFORMATION Completion;
    PVOID Guest;
    ULONG Required, Returned = 0;
    NTSTATUS Status;

    if (Args[1] == AlpcBasicInformation)
    {
        Required = sizeof(GuestBasic);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), AlpcBasicInformation,
                                        &Basic, sizeof(Basic), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != sizeof(Basic) || (ULONG_PTR)Basic.PortContext > MAXULONG)
            return STATUS_INTEGER_OVERFLOW;
        GuestBasic.Flags = Basic.Flags;
        GuestBasic.SequenceNo = Basic.SequenceNo;
        GuestBasic.PortContext = PtrToUlong(Basic.PortContext);
        Guest = &GuestBasic;
    }
    else if (Args[1] == AlpcPortInformation)
    {
        Required = sizeof(GuestPort);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), AlpcPortInformation,
                                        &Port, sizeof(Port), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != sizeof(Port) || Port.MemoryBandwidth > MAXULONG ||
            Port.MaxPoolUsage > MAXULONG || Port.MaxSectionSize > MAXULONG ||
            Port.MaxViewSize > MAXULONG || Port.MaxTotalSectionSize > MAXULONG)
            return STATUS_INTEGER_OVERFLOW;
        RtlZeroMemory(&GuestPort, sizeof(GuestPort));
        if (!Rc95Wow64GuestRequired(Port.MaxMessageLength, &GuestPort.MaxMessageLength))
            return STATUS_INTEGER_OVERFLOW;
        GuestPort.Flags = Port.Flags;
        GuestPort.QosLength = Port.SecurityQos.Length;
        GuestPort.ImpersonationLevel = Port.SecurityQos.ImpersonationLevel;
        GuestPort.ContextTrackingMode = Port.SecurityQos.ContextTrackingMode;
        GuestPort.EffectiveOnly = Port.SecurityQos.EffectiveOnly;
        GuestPort.MemoryBandwidth = (ULONG)Port.MemoryBandwidth;
        GuestPort.MaxPoolUsage = (ULONG)Port.MaxPoolUsage;
        GuestPort.MaxSectionSize = (ULONG)Port.MaxSectionSize;
        GuestPort.MaxViewSize = (ULONG)Port.MaxViewSize;
        GuestPort.MaxTotalSectionSize = (ULONG)Port.MaxTotalSectionSize;
        GuestPort.DupObjectTypes = Port.DupObjectTypes;
        Guest = &GuestPort;
    }
    else if (Args[1] == RC95_ALPC_QUEUE_INFORMATION_CLASS)
    {
        Required = sizeof(Queue);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Queue, sizeof(Queue), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Queue;
    }
    else if (Args[1] == RC95_ALPC_REQUEST_INFORMATION_CLASS)
    {
        Required = sizeof(Requests);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Requests, sizeof(Requests), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Requests;
    }
    else if (Args[1] == RC95_ALPC_REPLY_INFORMATION_CLASS)
    {
        Required = sizeof(Replies);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Replies, sizeof(Replies), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Replies;
    }
    else if (Args[1] == RC95_ALPC_SECTION_INFORMATION_CLASS)
    {
        Required = sizeof(Sections);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Sections, sizeof(Sections), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Sections;
    }
    else if (Args[1] == RC95_ALPC_COMPLETION_INFORMATION_CLASS)
    {
        Required = sizeof(Completion);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Completion, sizeof(Completion), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Completion;
    }
    else if (Args[1] == RC95_ALPC_RESOURCE_INFORMATION_CLASS)
    {
        Required = sizeof(Resources);
        Status = NtAlpcQueryInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                        &Resources, sizeof(Resources), &Returned);
        if (!NT_SUCCESS(Status)) return Status;
        if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
        Guest = &Resources;
    }
    else return STATUS_INVALID_INFO_CLASS;

    if (Args[4])
    {
        if (!Rc95Wow64Disjoint(Args[2], min(Args[3], Required), Args[4], sizeof(Required)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64WriteGuest(Args[4], &Required, sizeof(Required));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (Args[3] < Required) return STATUS_INFO_LENGTH_MISMATCH;
    return Wow64WriteGuest(Args[2], Guest, Required);
}

static NTSTATUS
Wow64SetPort(const ULONG *Args)
{
    ALPC_PORT_ATTRIBUTES Port;
    ALPC_PORT_ASSOCIATE_COMPLETION_PORT Association;
    RC95_WOW64_COMPLETION32 Guest;
    RC95_ALPC_QUEUE_INFORMATION Queue;
    RC95_ALPC_REQUEST_INFORMATION Requests;
    RC95_ALPC_REPLY_INFORMATION Replies;
    RC95_ALPC_SECTION_INFORMATION Sections;
    NTSTATUS Status;

    if (Args[1] == AlpcPortInformation)
    {
        if (!Args[2] || Args[3] != sizeof(RC95_WOW64_PORT32))
            return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64CapturePort(Args[2], &Port);
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSetInformation(Wow64Handle(Args[0]), AlpcPortInformation, &Port, sizeof(Port));
    }
    if (Args[1] == RC95_ALPC_QUEUE_INFORMATION_CLASS)
    {
        if (Args[3] != sizeof(Queue)) return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64ReadGuest(Args[2], &Queue, sizeof(Queue));
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSetInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                    &Queue, sizeof(Queue));
    }
    if (Args[1] == RC95_ALPC_REQUEST_INFORMATION_CLASS)
    {
        if (Args[3] != sizeof(Requests)) return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64ReadGuest(Args[2], &Requests, sizeof(Requests));
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSetInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                    &Requests, sizeof(Requests));
    }
    if (Args[1] == RC95_ALPC_REPLY_INFORMATION_CLASS)
    {
        if (Args[3] != sizeof(Replies)) return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64ReadGuest(Args[2], &Replies, sizeof(Replies));
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSetInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                    &Replies, sizeof(Replies));
    }
    if (Args[1] == RC95_ALPC_SECTION_INFORMATION_CLASS)
    {
        if (Args[3] != sizeof(Sections)) return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64ReadGuest(Args[2], &Sections, sizeof(Sections));
        if (!NT_SUCCESS(Status)) return Status;
        return NtAlpcSetInformation(Wow64Handle(Args[0]), (ALPC_PORT_INFORMATION_CLASS)Args[1],
                                    &Sections, sizeof(Sections));
    }
    if (Args[1] == AlpcAssociateCompletionPortInformation)
    {
        if (Args[3] != sizeof(Guest)) return STATUS_INFO_LENGTH_MISMATCH;
        Status = Wow64ReadGuest(Args[2], &Guest, sizeof(Guest));
        if (!NT_SUCCESS(Status)) return Status;
        Association.CompletionKey = UlongToPtr(Guest.CompletionKey);
        Association.CompletionPort = Wow64Handle(Guest.CompletionPort);
        return NtAlpcSetInformation(Wow64Handle(Args[0]), AlpcAssociateCompletionPortInformation,
                                    &Association, sizeof(Association));
    }
    return STATUS_INVALID_INFO_CLASS;
}

static NTSTATUS
Wow64CreatePortSection(const ULONG *Args)
{
    HANDLE Port = Wow64Handle(Args[0]);
    ALPC_HANDLE Section;
    SIZE_T Actual;
    ULONG Section32, Actual32;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[4], sizeof(ULONG)) ||
        !Rc95Wow64GuestRange(Args[5], sizeof(ULONG)) ||
        !Rc95Wow64Disjoint(Args[4], sizeof(ULONG), Args[5], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(Args[4], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ProbeSyncOutput(Args[5], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtAlpcCreatePortSection(Port, Args[1], Wow64Handle(Args[2]),
                                     Args[3], &Section, &Actual);
    if (!NT_SUCCESS(Status)) return Status;
    /* ALPC resource IDs are unsigned opaque tokens, not object handles. */
    if ((ULONG_PTR)Section > MAXULONG || Actual > MAXULONG)
        Status = STATUS_INTEGER_OVERFLOW;
    else
    {
        Section32 = PtrToUlong(Section);
        Actual32 = (ULONG)Actual;
        Status = Wow64WriteGuest(Args[5], &Actual32, sizeof(Actual32));
        if (NT_SUCCESS(Status))
            Status = Wow64WriteGuest(Args[4], &Section32, sizeof(Section32));
    }
    if (!NT_SUCCESS(Status)) NtAlpcDeletePortSection(Port, 0, Section);
    return Status;
}

static NTSTATUS
Wow64CaptureMessageHeader(ULONG Address, PPORT_MESSAGE Message)
{
    RC95_WOW64_MESSAGE32 Guest;
    RC95_WOW64_MESSAGE64 Native;
    NTSTATUS Status;

    Status = Wow64ReadGuest(Address, &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if (!Rc95Wow64WidenMessage(&Guest, RC95_WOW64_ALPC_LIMIT, &Native))
        return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(Message, &Native, sizeof(Native));
    return STATUS_SUCCESS;
}

static NTSTATUS
Wow64OpenSender(const ULONG *Args, BOOLEAN Thread)
{
    PORT_MESSAGE Message;
    OBJECT_ATTRIBUTES Object;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    UNICODE_STRING Name;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (!Rc95Wow64GuestRange(Args[0], sizeof(ULONG))) return STATUS_ACCESS_VIOLATION;
    Status = Wow64CaptureMessageHeader(Args[2], &Message);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64CaptureObject(Args[5], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    if (Thread)
        Status = NtAlpcOpenSenderThread(&Handle, Wow64Handle(Args[1]), &Message,
                                       Args[3], Args[4], Args[5] ? &Object : NULL);
    else
        Status = NtAlpcOpenSenderProcess(&Handle, Wow64Handle(Args[1]), &Message,
                                        Args[3], Args[4], Args[5] ? &Object : NULL);
    if (Status != STATUS_SUCCESS) return Status;
    return Wow64PublishHandle(Args[0], Handle);
}

static NTSTATUS
Wow64Impersonate(const ULONG *Args)
{
    PORT_MESSAGE Message;
    NTSTATUS Status = Wow64CaptureMessageHeader(Args[1], &Message);
    if (!NT_SUCCESS(Status)) return Status;
    return NtAlpcImpersonateClientOfPort(Wow64Handle(Args[0]), &Message, Args[2]);
}

static NTSTATUS
Wow64QueryMessage(const ULONG *Args)
{
    PORT_MESSAGE Message;
    ULONG Data[(SECURITY_MAX_SID_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    ULONG Required = 0, Capacity = min(Args[4], (ULONG)sizeof(Data));
    NTSTATUS Status, CopyStatus;

    if (Args[2] != AlpcMessageSidInformation && Args[2] != AlpcMessageTokenModifiedIdInformation &&
        Args[2] != RC95_ALPC_MESSAGE_STATE_CLASS &&
        Args[2] != RC95_ALPC_MESSAGE_GRANT_CLASS)
        return STATUS_INVALID_INFO_CLASS;
    Status = Wow64CaptureMessageHeader(Args[1], &Message);
    if (!NT_SUCCESS(Status)) return Status;
    if (Args[5] && !Rc95Wow64Disjoint(Args[3], Capacity, Args[5], sizeof(Required)))
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Data, sizeof(Data));
    Status = NtAlpcQueryInformationMessage(Wow64Handle(Args[0]), &Message,
                (ALPC_MESSAGE_INFORMATION_CLASS)Args[2], Data, Capacity, &Required);
    if (Status != STATUS_SUCCESS && Status != STATUS_BUFFER_TOO_SMALL) return Status;
    if (Required > sizeof(Data)) return STATUS_INTEGER_OVERFLOW;
    if (Args[5])
    {
        CopyStatus = Wow64WriteGuest(Args[5], &Required, sizeof(Required));
        if (!NT_SUCCESS(CopyStatus)) return CopyStatus;
    }
    if (Status != STATUS_SUCCESS) return Status;
    if (Required > Capacity) return STATUS_BUFFER_TOO_SMALL;
    return Wow64WriteGuest(Args[3], Data, Required);
}

#include "io.h"
#include "sync.h"

/* Flush/cache and working-set operations use native SIZE_T locals. No
 * zero-size implicit whole-region operation may exceed the guest ceiling. */
static NTSTATUS
Wow64MemoryOperation(ULONG Op, const ULONG *A)
{
    HANDLE Process = Wow64Handle(A[0]);
    PVOID Base;
    SIZE_T Size;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status, Copy;
    if (Op == Rc95Wow64FlushInstructionCache)
    {
        if ((!A[1] && A[2]) || (A[1] && !Rc95Wow64GuestRange(A[1], A[2])))
            return STATUS_INVALID_PARAMETER;
        return NtFlushInstructionCache(Process, UlongToPtr(A[1]), A[2]);
    }
    if (Op == Rc95Wow64FlushVirtualMemory &&
        (!Rc95Wow64Disjoint(A[1], sizeof(ULONG), A[3], sizeof(RC95_WOW64_IOSB32)) ||
         !Rc95Wow64Disjoint(A[2], sizeof(ULONG), A[3], sizeof(RC95_WOW64_IOSB32))))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureRegion(A[1], A[2], &Base, &Size);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Base || !Rc95Wow64RoundedRange(PtrToUlong(Base), (ULONG)Size, 4096))
        return STATUS_INVALID_PARAMETER;
    if (Op == Rc95Wow64FlushVirtualMemory)
    {
        Status = Wow64ProbeSyncOutput(A[3], sizeof(RC95_WOW64_IOSB32));
        if (!NT_SUCCESS(Status)) return Status;
        Io.Status = STATUS_PENDING;
        Io.Information = 0;
        Status = NtFlushVirtualMemory(Process, &Base, &Size, &Io);
        if (Io.Status == STATUS_PENDING) Io.Status = Status;
        /* Some native implementations report the unsupported flush only
         * via the IOSB. Never turn that failure into guest success. */
        if (NT_SUCCESS(Status) && !NT_SUCCESS(Io.Status)) Status = Io.Status;
        Copy = Wow64IoStatus(A[3], &Io);
        if (!NT_SUCCESS(Copy)) return Copy;
    }
    else
    {
        if (A[3] != MAP_PROCESS && A[3] != MAP_SYSTEM &&
            A[3] != (MAP_PROCESS | MAP_SYSTEM)) return STATUS_INVALID_PARAMETER;
        Status = Op == Rc95Wow64LockVirtualMemory ?
                    NtLockVirtualMemory(Process, &Base, &Size, A[3]) :
                    NtUnlockVirtualMemory(Process, &Base, &Size, A[3]);
    }
    if (!NT_SUCCESS(Status)) return Status;
    Copy = Wow64PublishRegion(A[1], A[2], Base, Size);
    return NT_SUCCESS(Copy) ? Status : Copy;
}

static NTSTATUS
Wow64QuerySection(const ULONG *A)
{
    SECTION_BASIC_INFORMATION Native;
    RC95_WOW64_SECTION_BASIC32 Guest;
    SIZE_T Returned = 0;
    ULONG Required = sizeof(Guest);
    NTSTATUS Status;
    if (A[1] != SectionBasicInformation) return STATUS_INVALID_INFO_CLASS;
    if (A[4])
    {
        if (!Rc95Wow64Disjoint(A[2], min(A[3], Required), A[4], sizeof(ULONG)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ProbeSyncOutput(A[4], sizeof(ULONG));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (A[3] < Required)
    {
        if (A[4])
        {
            Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
            if (!NT_SUCCESS(Status)) return Status;
        }
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (!Rc95Wow64GuestRange(A[2], Required)) return STATUS_ACCESS_VIOLATION;
    RtlZeroMemory(&Native, sizeof(Native));
    Status = NtQuerySection(Wow64Handle(A[0]), SectionBasicInformation,
                            &Native, sizeof(Native), &Returned);
    if (!NT_SUCCESS(Status)) return Status;
    if (Returned != sizeof(Native) || Native.Size.QuadPart < 0 ||
        (ULONG_PTR)Native.BaseAddress > RC95_WOW64_USER_LIMIT)
        return STATUS_INTEGER_OVERFLOW;
    Guest.BaseAddress = PtrToUlong(Native.BaseAddress);
    Guest.Attributes = Native.Attributes;
    Guest.SizeLow = (ULONG)Native.Size.QuadPart;
    Guest.SizeHigh = (ULONG)((uint64_t)Native.Size.QuadPart >> 32);
    Status = Wow64WriteGuest(A[2], &Guest, sizeof(Guest));
    if (NT_SUCCESS(Status) && A[4]) Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
    return Status;
}

/* Use native access checks, capture optional output before side effects. */
static NTSTATUS
Wow64ChangeSuspend(ULONG Op, const ULONG *A)
{
    ULONG Previous = 0;
    NTSTATUS Status;
    if (A[1])
    {
        Status = Wow64ProbeSyncOutput(A[1], sizeof(Previous));
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = Op == Rc95Wow64SuspendThread ?
             NtSuspendThread(Wow64Handle(A[0]), &Previous) :
             NtResumeThread(Wow64Handle(A[0]), &Previous);
    if (!NT_SUCCESS(Status) || !A[1]) return Status;
    return Wow64WriteGuest(A[1], &Previous, sizeof(Previous));
}

/* Only scalar classes with verified RC95 native widths are permitted.
 * Never forward thread binding, token or arbitrary pointer-bearing classes. */
static NTSTATUS
Wow64SetClient(ULONG Op, const ULONG *A)
{
    ULONG Value;
    ULONG_PTR Wide;
    BOOLEAN Thread = Op == Rc95Wow64SetInformationThread;
    BOOLEAN Widen = FALSE;
    NTSTATUS Status;
    if (Thread)
    {
        if (A[1] == ThreadAffinityMask || A[1] == ThreadPriorityBoost) Widen = TRUE;
        else if (A[1] != ThreadPriority && A[1] != ThreadBasePriority)
            return STATUS_INVALID_INFO_CLASS;
    }
    else
    {
        if (A[1] == ProcessAffinityMask) Widen = TRUE;
        else if (A[1] != ProcessPriorityBoost && A[1] != ProcessDefaultHardErrorMode)
            return STATUS_INVALID_INFO_CLASS;
    }
    if (A[3] != sizeof(Value)) return STATUS_INFO_LENGTH_MISMATCH;
    Status = Wow64ReadGuest(A[2], &Value, sizeof(Value));
    if (!NT_SUCCESS(Status)) return Status;
    if ((Thread && A[1] == ThreadPriorityBoost) ||
        (!Thread && A[1] == ProcessPriorityBoost))
    {
        if (Value > TRUE) return STATUS_INVALID_PARAMETER;
    }
    if (((Thread && A[1] == ThreadAffinityMask) ||
         (!Thread && A[1] == ProcessAffinityMask)) && !Value)
        return STATUS_INVALID_PARAMETER;
    Wide = Value;
    if (Thread)
        return NtSetInformationThread(Wow64Handle(A[0]), (THREADINFOCLASS)A[1],
                                      Widen ? (PVOID)&Wide : (PVOID)&Value,
                                      Widen ? sizeof(Wide) : sizeof(Value));
    return NtSetInformationProcess(Wow64Handle(A[0]), (PROCESSINFOCLASS)A[1],
                                   Widen ? (PVOID)&Wide : (PVOID)&Value,
                                   Widen ? sizeof(Wide) : sizeof(Value));
}

/* RC95 RTL translates the public WOW64_CONTEXT only while the thread is
 * actually in compatibility mode. Pin identity, reject self/native-only
 * threads and balance an additional suspension around the operation. */
static NTSTATUS
Wow64ContextThread(ULONG Op, const ULONG *A)
{
    WOW64_CONTEXT Context;
    RC95_WOW64_THREAD_BASIC32 Target, Current;
    HANDLE Thread = NULL;
    ULONG Returned = 0, Previous = 0;
    NTSTATUS Status, Resume;
    C_ASSERT(sizeof(WOW64_CONTEXT) == 716);
    Status = Wow64ReadGuest(A[1], &Context, sizeof(Context));
    if (!NT_SUCCESS(Status)) return Status;
    if (Op == Rc95Wow64GetContextThread)
    {
        Status = Wow64WriteGuest(A[1], &Context, sizeof(Context));
        if (!NT_SUCCESS(Status)) return Status;
    }
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &Thread, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtQueryInformationThread(Thread, (THREADINFOCLASS)RC95_WOW64_THREAD_BASIC32_CLASS,
                                      &Target, sizeof(Target), &Returned);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Returned != sizeof(Target)) { Status = STATUS_INFO_LENGTH_MISMATCH; goto Done; }
    Status = NtQueryInformationThread(NtCurrentThread(), (THREADINFOCLASS)RC95_WOW64_THREAD_BASIC32_CLASS,
                                      &Current, sizeof(Current), &Returned);
    if (!NT_SUCCESS(Status)) goto Done;
    if (Returned != sizeof(Current)) { Status = STATUS_INFO_LENGTH_MISMATCH; goto Done; }
    if (Target.ProcessId == Current.ProcessId && Target.ThreadId == Current.ThreadId)
    { Status = STATUS_INVALID_PARAMETER; goto Done; }
    Status = NtSuspendThread(Thread, &Previous);
    if (!NT_SUCCESS(Status)) goto Done;
    _SEH2_TRY
    {
        Status = Op == Rc95Wow64GetContextThread ?
                 RtlWow64GetThreadContext(Thread, &Context) :
                 RtlWow64SetThreadContext(Thread, &Context);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Status = _SEH2_GetExceptionCode(); }
    _SEH2_END;
    Resume = NtResumeThread(Thread, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = Resume;
        if (NT_SUCCESS(Status) && Op == Rc95Wow64GetContextThread)
            Status = Wow64WriteGuest(A[1], &Context, sizeof(Context));
    }
Done:
    NtClose(Thread);
    return Status;
}

/* Open process/thread IDs are integer tokens, not sign-extended handles.
 * The native object manager enforces access; named objects are excluded. */
static NTSTATUS
Wow64OpenClient(const ULONG *A, BOOLEAN Thread)
{
    RC95_WOW64_CLIENT_ID32 Guest;
    CLIENT_ID Client;
    OBJECT_ATTRIBUTES Object;
    UNICODE_STRING Name;
    SECURITY_QUALITY_OF_SERVICE Qos;
    ULONG Sd[WOW_SD_BYTES / sizeof(ULONG)];
    HANDLE Handle = NULL;
    NTSTATUS Status;
    if (!A[2] || !A[3] ||
        !Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[2], sizeof(RC95_WOW64_OBJECT32)) ||
        !Rc95Wow64Disjoint(A[0], sizeof(ULONG), A[3], sizeof(Guest)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureObject(A[2], &Object, &Name, &Qos, Sd);
    if (!NT_SUCCESS(Status)) return Status;
    if (Object.ObjectName || Object.RootDirectory) return STATUS_NOT_SUPPORTED;
    Status = Wow64ReadGuest(A[3], &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    if ((Thread && !Guest.ThreadId) || (!Thread && (!Guest.ProcessId || Guest.ThreadId)))
        return STATUS_INVALID_PARAMETER;
    Client.UniqueProcess = UlongToPtr(Guest.ProcessId);
    Client.UniqueThread = UlongToPtr(Guest.ThreadId);
    Status = Wow64ProbeSyncOutput(A[0], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Thread ? NtOpenThread(&Handle, A[1], &Object, &Client) :
                      NtOpenProcess(&Handle, A[1], &Object, &Client);
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64PublishHandle(A[0], Handle);
}

static NTSTATUS
Wow64QueryClient(const ULONG *A, BOOLEAN Thread)
{
    union
    {
        RC95_WOW64_PROCESS_BASIC32 Process;
        RC95_WOW64_THREAD_BASIC32 Thread;
        KERNEL_USER_TIMES Times;
        ULONG Value;
    } Guest;
    PROCESS_BASIC_INFORMATION Basic;
    ULONG_PTR Peb32 = 0;
    ULONG Required, Returned = 0;
    HANDLE Handle = NULL;
    NTSTATUS Status;
    if (Thread)
    {
        if (A[1] == ThreadBasicInformation) Required = sizeof(Guest.Thread);
        else if (A[1] == ThreadTimes) Required = sizeof(Guest.Times);
        else if (A[1] == ThreadPriorityBoost) Required = sizeof(ULONG);
        else return STATUS_INVALID_INFO_CLASS;
    }
    else
    {
        switch (A[1])
        {
            case ProcessBasicInformation: Required = sizeof(Guest.Process); break;
            case ProcessTimes: Required = sizeof(Guest.Times); break;
            case ProcessWow64Information:
            case ProcessHandleCount:
            case ProcessPriorityBoost:
            case ProcessDefaultHardErrorMode:
            case ProcessSessionInformation: Required = sizeof(ULONG); break;
            default: return STATUS_INVALID_INFO_CLASS;
        }
    }
    if (A[4])
    {
        if (A[3] && !Rc95Wow64Disjoint(A[2], min(A[3], Required), A[4], sizeof(ULONG)))
            return STATUS_INVALID_PARAMETER;
        Status = Wow64ProbeSyncOutput(A[4], sizeof(ULONG));
        if (!NT_SUCCESS(Status)) return Status;
    }
    if (A[3] < Required)
    {
        if (A[4])
        {
            Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
            if (!NT_SUCCESS(Status)) return Status;
        }
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (!Rc95Wow64GuestRange(A[2], Required)) return STATUS_ACCESS_VIOLATION;
    RtlZeroMemory(&Guest, sizeof(Guest));
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &Handle, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    if (Thread)
        Status = NtQueryInformationThread(Handle,
                    (THREADINFOCLASS)(A[1] == ThreadBasicInformation ?
                        RC95_WOW64_THREAD_BASIC32_CLASS : A[1]),
                    &Guest, Required, &Returned);
    else if (A[1] == ProcessBasicInformation || A[1] == ProcessWow64Information)
    {
        Status = NtQueryInformationProcess(Handle, ProcessWow64Information,
                                           &Peb32, sizeof(Peb32), NULL);
        if (NT_SUCCESS(Status))
        {
            if (Peb32 > RC95_WOW64_USER_LIMIT) Status = STATUS_INTEGER_OVERFLOW;
            else if (A[1] == ProcessWow64Information) Guest.Value = (ULONG)Peb32;
            else if (!Peb32) Status = STATUS_NOT_SUPPORTED;
            else
            {
                Status = NtQueryInformationProcess(Handle, ProcessBasicInformation,
                                                   &Basic, sizeof(Basic), NULL);
                if (NT_SUCCESS(Status))
                {
                    if (Basic.UniqueProcessId > MAXULONG || Basic.InheritedFromUniqueProcessId > MAXULONG)
                        Status = STATUS_INTEGER_OVERFLOW;
                    else
                    {
                        Guest.Process.ExitStatus = Basic.ExitStatus;
                        Guest.Process.Peb = (ULONG)Peb32;
                        Guest.Process.AffinityMask = (ULONG)Basic.AffinityMask;
                        Guest.Process.BasePriority = Basic.BasePriority;
                        Guest.Process.ProcessId = (ULONG)Basic.UniqueProcessId;
                        Guest.Process.ParentProcessId = (ULONG)Basic.InheritedFromUniqueProcessId;
                    }
                }
            }
        }
        Returned = Required;
    }
    else
        Status = NtQueryInformationProcess(Handle, (PROCESSINFOCLASS)A[1],
                                           &Guest, Required, &Returned);
    NtClose(Handle);
    if (!NT_SUCCESS(Status)) return Status;
    if (Returned != Required) return STATUS_INFO_LENGTH_MISMATCH;
    Status = Wow64WriteGuest(A[2], &Guest, Required);
    if (NT_SUCCESS(Status) && A[4])
        Status = Wow64WriteGuest(A[4], &Required, sizeof(Required));
    return Status;
}

static NTSTATUS
Wow64AlpcCompletion(ULONG Operation, const ULONG *A)
{
    RC95_ALPC_COMPLETION_RECORD Records[RC95_ALPC_COMPLETION_LIMIT];
    ULONG Returned = 0;
    HANDLE Handle = NULL;
    NTSTATUS Status;
    if (Operation == Rc95Wow64AlpcAckCompletions)
        return NtRc95AlpcAckCompletions(Wow64Handle(A[0]), A[1], A[2]);
    if (Operation == Rc95Wow64AlpcCreateCompletionSnapshot || Operation == Rc95Wow64AlpcOpenCompletionList)
    {
        Status = Wow64ProbeSyncOutput(A[1], sizeof(ULONG));
        if (!NT_SUCCESS(Status)) return Status;
        Status = Operation == Rc95Wow64AlpcOpenCompletionList ?
            NtRc95AlpcOpenCompletionList(Wow64Handle(A[0]), &Handle) :
            NtRc95AlpcCreateCompletionSnapshot(Wow64Handle(A[0]), &Handle);
        if (!NT_SUCCESS(Status)) return Status;
        return Wow64PublishHandle(A[1], Handle);
    }
    if (!A[2] || A[2] > RC95_ALPC_COMPLETION_LIMIT ||
        !Rc95Wow64GuestRange(A[1], A[2] * sizeof(Records[0])) ||
        !Rc95Wow64Disjoint(A[1], A[2] * sizeof(Records[0]), A[3], sizeof(ULONG)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(A[3], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(Records, sizeof(Records));
    Status = NtRc95AlpcQueryCompletions(Wow64Handle(A[0]), Records, A[2], &Returned);
    if (!NT_SUCCESS(Status)) return Status;
    if (Returned > A[2]) return STATUS_INTEGER_OVERFLOW;
    if (Returned)
    {
        Status = Wow64WriteGuest(A[1], Records, Returned * sizeof(Records[0]));
        if (!NT_SUCCESS(Status)) return Status;
    }
    return Wow64WriteGuest(A[3], &Returned, sizeof(Returned));
}

/* Use an operation-owned duplicate so a guest output fault cannot make
 * rollback target a replacement port handle. All view records are fixed
 * width on the wire, but still copied through the checked guest boundary. */
static BOOLEAN
Wow64ValidAlpcView(const RC95_ALPC_VIEW_INFORMATION *Info)
{
    return Info->Id && Info->SectionId && !Info->Reserved && Info->Size &&
           Info->Size <= RC95_ALPC_SECTION_CAPACITY && !(Info->Size & 4095u) &&
           !(Info->Base & 4095u) &&
           (Info->Protection == PAGE_READONLY || Info->Protection == PAGE_READWRITE) &&
           Rc95Wow64GuestRange(Info->Base, Info->Size);
}

static NTSTATUS
Wow64AlpcView(ULONG Operation, const ULONG *A)
{
    RC95_ALPC_VIEW_INFORMATION Info;
    NTSTATUS Status;
    HANDLE Port;
    if (Operation == Rc95Wow64AlpcDeleteSectionView)
        return NtRc95AlpcDeleteSectionView(Wow64Handle(A[0]), A[1]);
    if (Operation == Rc95Wow64AlpcQuerySectionView)
    {
        if (!Rc95Wow64GuestRange(A[2], sizeof(Info))) return STATUS_ACCESS_VIOLATION;
        RtlZeroMemory(&Info, sizeof(Info));
        Status = NtRc95AlpcQuerySectionView(Wow64Handle(A[0]), A[1], &Info);
        if (!NT_SUCCESS(Status)) return Status;
        if (!Wow64ValidAlpcView(&Info) || Info.Id != A[1]) return STATUS_INVALID_PARAMETER;
        return Wow64WriteGuest(A[2], &Info, sizeof(Info));
    }
    Status = Wow64ReadGuest(A[4], &Info, sizeof(Info));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64WriteGuest(A[4], &Info, sizeof(Info));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &Port, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Info, sizeof(Info));
    Status = NtRc95AlpcMapSectionView(Port, UlongToPtr(A[1]), A[2], A[3], &Info);
    if (NT_SUCCESS(Status))
    {
        if (!Wow64ValidAlpcView(&Info) || Info.SectionId != A[1] || Info.Protection != A[2])
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = Wow64WriteGuest(A[4], &Info, sizeof(Info));
        if (!NT_SUCCESS(Status) && Info.Id)
            NtRc95AlpcDeleteSectionView(Port, Info.Id);
    }
    NtClose(Port);
    return Status;
}

/* Security IDs are opaque scalars, never narrowed token handles.
 * Keep the operation's duplicate alive through the copy/rollback. */
static NTSTATUS
Wow64AlpcSecurity(ULONG Operation, const ULONG *A)
{
    RC95_ALPC_SECURITY_CONTEXT_INFO Info;
    HANDLE Port = NULL;
    ULONG Id = 0;
    NTSTATUS Status;
    if (Operation == Rc95Wow64AlpcRevokeSecurityContext)
        return NtRc95AlpcRevokeSecurityContext(Wow64Handle(A[0]), A[1]);
    if (Operation == Rc95Wow64AlpcDeleteSecurityContext)
        return NtRc95AlpcDeleteSecurityContext(Wow64Handle(A[0]), A[1]);
    if (Operation == Rc95Wow64AlpcQuerySecurityContext)
    {
        if (!Rc95Wow64GuestRange(A[2], sizeof(Info))) return STATUS_ACCESS_VIOLATION;
        RtlZeroMemory(&Info, sizeof(Info));
        Status = NtRc95AlpcQuerySecurityContext(Wow64Handle(A[0]), A[1], &Info);
        if (!NT_SUCCESS(Status)) return Status;
        if (Info.Id != A[1] || Info.Reserved ||
            (Info.State != RC95_ALPC_SECURITY_ACTIVE && Info.State != RC95_ALPC_SECURITY_REVOKED) ||
            (Info.State == RC95_ALPC_SECURITY_REVOKED && Info.OutstandingRequests))
            return STATUS_INVALID_PARAMETER;
        return Wow64WriteGuest(A[2], &Info, sizeof(Info));
    }
    Status = Wow64ProbeSyncOutput(A[1], sizeof(Id));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &Port, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtRc95AlpcCreateSecurityContext(Port, &Id);
    if (NT_SUCCESS(Status))
    {
        Status = Id ? Wow64WriteGuest(A[1], &Id, sizeof(Id)) : STATUS_INVALID_PARAMETER;
        if (!NT_SUCCESS(Status) && Id) NtRc95AlpcDeleteSecurityContext(Port, Id);
    }
    NtClose(Port);
    return Status;
}

static NTSTATUS
Wow64AlpcAcceptSectionGrant(const ULONG *A)
{
    PORT_MESSAGE Message;
    RC95_ALPC_ACCEPTED_SECTION_INFO Info;
    HANDLE Port = NULL;
    NTSTATUS Status;
    if ((A[2] & ~RC95_ALPC_SECTION_READ_ONLY) ||
        !Rc95Wow64Disjoint(A[1], sizeof(RC95_WOW64_MESSAGE32), A[3], sizeof(Info)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64CaptureMessageHeader(A[1], &Message);
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64ReadGuest(A[3], &Info, sizeof(Info));
    if (!NT_SUCCESS(Status)) return Status;
    Status = Wow64WriteGuest(A[3], &Info, sizeof(Info));
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Info, sizeof(Info));
    Status = NtDuplicateObject(NtCurrentProcess(), Wow64Handle(A[0]), NtCurrentProcess(),
                               &Port, 0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtRc95AlpcAcceptSectionGrant(Port, &Message, A[2], &Info);
    if (NT_SUCCESS(Status))
    {
        if (!Info.Id || !Info.Size || Info.Size > RC95_ALPC_SECTION_CAPACITY || Info.Flags != A[2] ||
            Info.Access != (SECTION_QUERY | SECTION_MAP_READ |
                            ((A[2] & RC95_ALPC_SECTION_READ_ONLY) ? 0 : SECTION_MAP_WRITE)))
            Status = STATUS_INVALID_PARAMETER;
        else Status = Wow64WriteGuest(A[3], &Info, sizeof(Info));
        if (!NT_SUCCESS(Status) && Info.Id) NtAlpcDeletePortSection(Port, 0, UlongToPtr(Info.Id));
    }
    NtClose(Port);
    return Status;
}

static NTSTATUS
Wow64AlpcCapability(ULONG Operation, const ULONG *A)
{
    HANDLE Handle = NULL;
    ALPC_CONTEXT_ATTR Context;
    RC95_WOW64_CONTEXT32 Guest;
    PORT_MESSAGE Message;
    NTSTATUS Status;

    if (Operation == Rc95Wow64AlpcOpenPortSection ||
        Operation == Rc95Wow64AlpcRedeemHandle)
    {
        if (Operation == Rc95Wow64AlpcRedeemHandle)
        {
            if (!Rc95Wow64Disjoint(A[1], sizeof(RC95_WOW64_MESSAGE32), A[3], sizeof(ULONG)))
                return STATUS_INVALID_PARAMETER;
            Status = Wow64CaptureMessageHeader(A[1], &Message);
            if (!NT_SUCCESS(Status)) return Status;
        }
        Status = Wow64ProbeSyncOutput(A[3], sizeof(ULONG));
        if (!NT_SUCCESS(Status)) return Status;
        if (Operation == Rc95Wow64AlpcOpenPortSection)
            Status = NtRc95AlpcOpenPortSection(Wow64Handle(A[0]), UlongToPtr(A[1]), A[2], &Handle);
        else
            Status = NtRc95AlpcRedeemHandle(Wow64Handle(A[0]), &Message, A[2], &Handle);
        if (Status != STATUS_SUCCESS) return Status;
        return Wow64PublishHandle(A[3], Handle);
    }
    if (Operation == Rc95Wow64AlpcQueryPortSection)
    {
        RC95_ALPC_PORT_SECTION_INFO Info;
        if (!Rc95Wow64GuestRange(A[2], sizeof(Info))) return STATUS_ACCESS_VIOLATION;
        Status = NtRc95AlpcQueryPortSection(Wow64Handle(A[0]), UlongToPtr(A[1]), &Info);
        if (!NT_SUCCESS(Status)) return Status;
        return Wow64WriteGuest(A[2], &Info, sizeof(Info));
    }
    if (Operation == Rc95Wow64AlpcCloseCompletionList)
        return NtRc95AlpcCloseCompletionList(Wow64Handle(A[0]));
    if (Operation == Rc95Wow64AlpcAckCompletion)
        return NtRc95AlpcAckCompletion(Wow64Handle(A[0]), A[1]);
    Status = Wow64ReadGuest(A[1], &Guest, sizeof(Guest));
    if (!NT_SUCCESS(Status)) return Status;
    RtlZeroMemory(&Context, sizeof(Context));
    Context.PortContext = UlongToPtr(Guest.PortContext);
    Context.MessageContext = UlongToPtr(Guest.MessageContext);
    Context.Sequence = Guest.Sequence;
    Context.MessageId = Guest.MessageId;
    Context.CallbackId = Guest.CallbackId;
    if (Operation == Rc95Wow64AlpcOfferHandle)
        return NtRc95AlpcOfferHandle(Wow64Handle(A[0]), &Context, Wow64Handle(A[2]), A[3]);
    if (Operation == Rc95Wow64AlpcOfferSection)
        return NtRc95AlpcOfferSection(Wow64Handle(A[0]), &Context, UlongToPtr(A[2]), A[3]);
    if (Operation == Rc95Wow64AlpcRevokeRequestCapabilities)
        return NtRc95AlpcRevokeRequestCapabilities(Wow64Handle(A[0]), &Context, A[2]);
    if (Operation == Rc95Wow64AlpcRevokeSecurity)
        return NtRc95AlpcRevokeSecurity(Wow64Handle(A[0]), &Context);
    return NtRc95AlpcRevokeHandle(Wow64Handle(A[0]), &Context);
}

/* Restrict destination to the issuing process, so handle rollback after a
 * guest output fault is safe. Source process/handle access is enforced by
 * NtDuplicateObject, not inferred from the numeric guest handles. */
static NTSTATUS
Wow64DuplicateObject(const ULONG *A)
{
    HANDLE Duplicate = NULL;
    NTSTATUS Status;
    if (A[2] != MAXULONG || (A[5] & ~OBJ_INHERIT) ||
        (A[6] & ~(DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS)))
        return STATUS_NOT_SUPPORTED;
    Status = Wow64ProbeSyncOutput(A[3], sizeof(ULONG));
    if (!NT_SUCCESS(Status)) return Status;
    Status = NtDuplicateObject(Wow64Handle(A[0]), Wow64Handle(A[1]), NtCurrentProcess(),
                               &Duplicate, A[4], A[5], A[6]);
    if (!NT_SUCCESS(Status)) return Status;
    return Wow64PublishHandle(A[3], Duplicate);
}

NTSTATUS
Wow64CancelFileEx(const ULONG *A, PIO_STATUS_BLOCK Selector)
{
    IO_STATUS_BLOCK Io;
    NTSTATUS Status, Copy;
    RC95_WOW64_IOSB32 Preflight;
    if (A[1] && !Rc95Wow64Disjoint(A[1], sizeof(Preflight), A[2], sizeof(Preflight)))
        return STATUS_INVALID_PARAMETER;
    Status = Wow64ProbeSyncOutput(A[2], sizeof(Preflight));
    if (!NT_SUCCESS(Status)) return Status;
    Io.Status = STATUS_PENDING; Io.Information = 0;
    Status = NtCancelIoFileEx(Wow64Handle(A[0]), Selector, &Io);
    if (Io.Status == STATUS_PENDING) Io.Status = Status;
    Copy = Wow64IoStatus(A[2], &Io);
    return NT_SUCCESS(Copy) ? Status : Copy;
}

/* Native CPU provider entry point, not a Windows WOW64 export or syscall.
 * Arguments is a native pointer to captured guest argument slots. All memory
 * referenced by slots is guest memory and is checked before use. Calls run
 * with the caller's ordinary user-mode kernel access checks. */
NTSTATUS NTAPI
Rc95Wow64DispatchInternal(ULONG Operation, const ULONG *Arguments, ULONG ArgumentCount, BOOLEAN Redirect)
{
    ULONG Slots[RC95_WOW64_MAX_ARGS], Version = RC95_WOW64_ABI_VERSION;
    unsigned Expected = Rc95Wow64ArgumentCount(Operation);

    if (Operation == Rc95Wow64YieldExecution)
        return ArgumentCount ? STATUS_INVALID_PARAMETER : NtYieldExecution();
    if (!Expected) return STATUS_NOT_IMPLEMENTED;
    if (!Arguments || Expected != ArgumentCount) return STATUS_INVALID_PARAMETER;
    _SEH2_TRY
    {
        RtlCopyMemory(Slots, Arguments, Expected * sizeof(ULONG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    switch (Operation)
    {
        case Rc95Wow64QueryAbi:
            return Wow64WriteGuest(Slots[0], &Version, sizeof(Version));
        case Rc95Wow64Close:
            return NtClose(Wow64Handle(Slots[0]));
        case Rc95Wow64QueryProcess:
            return Wow64QueryProcess(Slots);
        case Rc95Wow64ReadMemory:
        case Rc95Wow64WriteMemory:
            return Wow64TransferMemory(Slots, Operation == Rc95Wow64WriteMemory);
        case Rc95Wow64AlpcDisconnect:
            return NtAlpcDisconnectPort(Wow64Handle(Slots[0]), Slots[1]);
        case Rc95Wow64AlpcCancel:
            return Wow64CancelMessage(Slots);
        case Rc95Wow64AlpcSendReceive:
        case Rc95Wow64AlpcSendWithGrant:
        case Rc95Wow64AlpcSendWithSecurity:
            return Wow64SendReceive(Slots, Operation);
        case Rc95Wow64AlpcQueryCompletions:
        case Rc95Wow64AlpcAckCompletions:
        case Rc95Wow64AlpcCreateCompletionSnapshot:
        case Rc95Wow64AlpcOpenCompletionList:
            return Wow64AlpcCompletion(Operation, Slots);
        case Rc95Wow64OpenProcess:
        case Rc95Wow64OpenThread:
            return Wow64OpenClient(Slots, Operation == Rc95Wow64OpenThread);
        case Rc95Wow64QueryInformationProcess:
        case Rc95Wow64QueryInformationThread:
            return Wow64QueryClient(Slots, Operation == Rc95Wow64QueryInformationThread);
        case Rc95Wow64AlpcCreate:
            return Wow64CreatePort(Slots);
        case Rc95Wow64AlpcConnect:
            return Wow64ConnectPort(Slots);
        case Rc95Wow64AlpcAccept:
            return Wow64AcceptPort(Slots);
        case Rc95Wow64FlushInstructionCache:
        case Rc95Wow64FlushVirtualMemory:
        case Rc95Wow64LockVirtualMemory:
        case Rc95Wow64UnlockVirtualMemory:
            return Wow64MemoryOperation(Operation, Slots);
        case Rc95Wow64QuerySection:
            return Wow64QuerySection(Slots);
        case Rc95Wow64SuspendThread:
        case Rc95Wow64ResumeThread:
            return Wow64ChangeSuspend(Operation, Slots);
        case Rc95Wow64SetInformationThread:
        case Rc95Wow64SetInformationProcess:
            return Wow64SetClient(Operation, Slots);
        case Rc95Wow64GetContextThread:
        case Rc95Wow64SetContextThread:
            return Wow64ContextThread(Operation, Slots);
        case Rc95Wow64AllocateMemory:
            return Wow64AllocateMemory(Slots);
        case Rc95Wow64FreeMemory:
            return Wow64FreeMemory(Slots);
        case Rc95Wow64ProtectMemory:
            return Wow64ProtectMemory(Slots);
        case Rc95Wow64QueryMemory:
            return Wow64QueryMemory(Slots);
        case Rc95Wow64QueryVirtualMemory:
        {
            ULONG Basic[5] = {Slots[0], Slots[1], Slots[3], Slots[4], Slots[5]};
            if (Slots[2] != MemoryBasicInformation) return STATUS_INVALID_INFO_CLASS;
            return Wow64QueryMemory(Basic);
        }
        case Rc95Wow64Wait:
            return Wow64Wait(Slots);
        case Rc95Wow64CreateMutant:
        case Rc95Wow64OpenMutant:
        case Rc95Wow64CreateTimer:
        case Rc95Wow64OpenTimer:
        case Rc95Wow64CreateEvent:
        case Rc95Wow64OpenEvent:
        case Rc95Wow64CreateSemaphore:
        case Rc95Wow64OpenSemaphore:
        case Rc95Wow64CreateIoCompletion:
        case Rc95Wow64OpenIoCompletion:
            return Wow64SyncCreate(Slots, Operation);
        case Rc95Wow64SetEvent:
        case Rc95Wow64ResetEvent:
        case Rc95Wow64ClearEvent:
        case Rc95Wow64ReleaseSemaphore:
        case Rc95Wow64ReleaseMutant:
            return Wow64SyncChange(Slots, Operation);
        case Rc95Wow64SetTimer:
        case Rc95Wow64CancelTimer:
            return Wow64TimerChange(Slots, Operation);
        case Rc95Wow64QueryMutant:
        case Rc95Wow64QueryTimer:
            return Wow64QueryMutexTimer(Slots, Operation);
        case Rc95Wow64QueryEvent:
        case Rc95Wow64QuerySemaphore:
        case Rc95Wow64QueryIoCompletion:
            return Wow64SyncQuery(Slots, Operation);
        case Rc95Wow64WaitMultiple:
            return Wow64WaitMultiple(Slots);
        case Rc95Wow64SignalAndWait:
            return Wow64SignalAndWait(Slots);
        case Rc95Wow64QuerySystemTime:
        case Rc95Wow64QueryPerformanceCounter:
        case Rc95Wow64QueryTimerResolution:
        case Rc95Wow64SetTimerResolution:
            return Wow64NativeTime(Slots, Operation);
        case Rc95Wow64SetIoCompletion:
            return NtSetIoCompletion(Wow64Handle(Slots[0]), UlongToPtr(Slots[1]),
                                     UlongToPtr(Slots[2]), (NTSTATUS)Slots[3], Slots[4]);
        case Rc95Wow64RemoveIoCompletion:
            return Wow64RemoveCompletion(Slots);
        case Rc95Wow64AlpcQueryPort:
            return Wow64QueryPort(Slots);
        case Rc95Wow64AlpcSetPort:
            return Wow64SetPort(Slots);
        case Rc95Wow64AlpcCreateSection:
            return Wow64CreatePortSection(Slots);
        case Rc95Wow64AlpcCreateReserve:
        {
            ALPC_HANDLE Id;
            ULONG Id32;
            NTSTATUS Status;
            HANDLE Port = Wow64Handle(Slots[0]);
            SIZE_T NativeSize = Rc95Wow64NativeCapacity(Slots[2]);
            if (!NativeSize || Slots[2] > RC95_WOW64_ALPC_LIMIT -
                (sizeof(RC95_WOW64_MESSAGE64) - sizeof(RC95_WOW64_MESSAGE32)) ||
                !Rc95Wow64GuestRange(Slots[3], sizeof(ULONG)))
                return STATUS_INVALID_PARAMETER;
            Status = NtAlpcCreateResourceReserve(Port, Slots[1], NativeSize, &Id);
            if (!NT_SUCCESS(Status)) return Status;
            if ((ULONG_PTR)Id > MAXULONG) Status = STATUS_INTEGER_OVERFLOW;
            else
            {
                Id32 = PtrToUlong(Id);
                Status = Wow64WriteGuest(Slots[3], &Id32, sizeof(Id32));
            }
            if (!NT_SUCCESS(Status)) NtAlpcDeleteResourceReserve(Port, 0, Id);
            return Status;
        }
        case Rc95Wow64AlpcDeleteReserve:
            return NtAlpcDeleteResourceReserve(Wow64Handle(Slots[0]), Slots[1], UlongToPtr(Slots[2]));
        case Rc95Wow64AlpcDeleteSection:
            return NtAlpcDeletePortSection(Wow64Handle(Slots[0]), Slots[1], UlongToPtr(Slots[2]));
        case Rc95Wow64AlpcImpersonate:
            return Wow64Impersonate(Slots);
        case Rc95Wow64AlpcOpenSenderProcess:
        case Rc95Wow64AlpcOpenSenderThread:
            return Wow64OpenSender(Slots, Operation == Rc95Wow64AlpcOpenSenderThread);
        case Rc95Wow64AlpcAcceptSectionGrant:
            return Wow64AlpcAcceptSectionGrant(Slots);
        case Rc95Wow64AlpcCreateSecurityContext:
        case Rc95Wow64AlpcQuerySecurityContext:
        case Rc95Wow64AlpcRevokeSecurityContext:
        case Rc95Wow64AlpcDeleteSecurityContext:
            return Wow64AlpcSecurity(Operation, Slots);
        case Rc95Wow64AlpcMapSectionView:
        case Rc95Wow64AlpcQuerySectionView:
        case Rc95Wow64AlpcDeleteSectionView:
            return Wow64AlpcView(Operation, Slots);
        case Rc95Wow64AlpcQueryPortSection:
        case Rc95Wow64AlpcRevokeRequestCapabilities:
        case Rc95Wow64AlpcCloseCompletionList:
        case Rc95Wow64AlpcOpenPortSection:
        case Rc95Wow64AlpcOfferHandle:
        case Rc95Wow64AlpcRedeemHandle:
        case Rc95Wow64AlpcRevokeHandle:
        case Rc95Wow64AlpcOfferSection:
        case Rc95Wow64AlpcRevokeSecurity:
        case Rc95Wow64AlpcAckCompletion:
            return Wow64AlpcCapability(Operation, Slots);
        case Rc95Wow64AlpcQueryMessage:
            return Wow64QueryMessage(Slots);
        case Rc95Wow64CreateSection:
        case Rc95Wow64OpenSection:
            return Wow64CreateSection(Slots, Operation == Rc95Wow64OpenSection);
        case Rc95Wow64MapSection:
            return Wow64MapSection(Slots);
        case Rc95Wow64UnmapSection:
            if (!Rc95Wow64GuestRange(Slots[1], 1)) return STATUS_ACCESS_VIOLATION;
            return NtUnmapViewOfSection(Wow64Handle(Slots[0]), UlongToPtr(Slots[1]));
        case Rc95Wow64DeviceIoControl:
        case Rc95Wow64FsControl:
            return Wow64ControlFile(Slots, Operation == Rc95Wow64FsControl);
        case Rc95Wow64CancelIoFileEx:
            if (Slots[1] && !Rc95Wow64GuestRange(Slots[1], sizeof(RC95_WOW64_IOSB32)))
                return STATUS_INVALID_PARAMETER;
            return Wow64CancelFileEx(Slots, (PIO_STATUS_BLOCK)UlongToPtr(Slots[1]));
        case Rc95Wow64DuplicateObject:
            return Wow64DuplicateObject(Slots);
        case Rc95Wow64SetInformationFile:
            return Wow64SetInformationFile(Slots);
        case Rc95Wow64QueryInformationFile:
        case Rc95Wow64QueryVolumeInformationFile:
        case Rc95Wow64QueryDirectoryFile:
        case Rc95Wow64FlushBuffersFile:
            return Wow64FileInformation(Slots, Operation);
        case Rc95Wow64CancelIoFile:
        {
            IO_STATUS_BLOCK Io = {0};
            NTSTATUS Status, Copy;
            if (!Rc95Wow64GuestRange(Slots[1], sizeof(RC95_WOW64_IOSB32)))
                return STATUS_INVALID_PARAMETER;
            Status = Wow64ProbeSyncOutput(Slots[1], sizeof(RC95_WOW64_IOSB32));
            if (!NT_SUCCESS(Status)) return Status;
            Status = NtCancelIoFile(Wow64Handle(Slots[0]), &Io);
            Copy = Wow64IoStatus(Slots[1], &Io);
            return NT_SUCCESS(Copy) ? Status : Copy;
        }
        case Rc95Wow64OpenFile:
        case Rc95Wow64CreateFile:
            return Wow64OpenFile(Slots, Operation == Rc95Wow64CreateFile, Redirect);
        case Rc95Wow64ReadFile:
        case Rc95Wow64WriteFile:
            return Wow64FileTransfer(Slots, Operation == Rc95Wow64WriteFile);
        case Rc95Wow64OpenKey:
        case Rc95Wow64CreateKey:
            return Wow64OpenKey(Slots, Operation == Rc95Wow64CreateKey);
        case Rc95Wow64EnumerateKey:
        case Rc95Wow64EnumerateValueKey:
        case Rc95Wow64QueryKey:
            return Wow64KeyInformation(Slots, Operation);
        case Rc95Wow64QueryValueKey:
        case Rc95Wow64SetValueKey:
        case Rc95Wow64DeleteValueKey:
            return Wow64ValueKey(Slots, Operation);
        case Rc95Wow64DeleteKey:
            return NtDeleteKey(Wow64Handle(Slots[0]));
        case Rc95Wow64DelayExecution:
        {
            LARGE_INTEGER Delay;
            NTSTATUS Status;
            if (Slots[0] > TRUE) return STATUS_INVALID_PARAMETER;
            Status = Wow64ReadGuest(Slots[1], &Delay, sizeof(Delay));
            if (!NT_SUCCESS(Status)) return Status;
            return NtDelayExecution((BOOLEAN)Slots[0], &Delay);
        }
        default:
            return STATUS_NOT_IMPLEMENTED;
    }
}

NTSTATUS NTAPI
Rc95Wow64Dispatch(ULONG Operation, const ULONG *Arguments, ULONG ArgumentCount)
{
    return Rc95Wow64DispatchInternal(Operation, Arguments, ArgumentCount, TRUE);
}
