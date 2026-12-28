/*
 * PROJECT:         RC95-OS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ex/efi.c
 * PURPOSE:         I/O Functions for EFI Machines
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#if defined(_M_IX86) || defined(_M_AMD64)
#include <reactos/rc95ldr/efiruntime.h>
#ifdef _M_IX86
#define RC95_EFIHAL_IMPLEMENTATION
#include <reactos/rc95ldr/efihal.h>
#undef RC95_EFIHAL_IMPLEMENTATION
#include <reactos/rc95ldr/efihal_policy.h>
#endif

/* IA-32 UEFI uses cdecl; AMD64 uses the Microsoft x64 calling convention.
 * The converted pointers are captured before loader storage is reclaimed.
 * Only a successfully transitioned, executable runtime-code pointer is used. */
typedef ULONG_PTR (__cdecl *RC95_EFI_GET_VARIABLE)(PWSTR, LPGUID, PULONG, PSIZE_T, PVOID);
typedef ULONG_PTR (__cdecl *RC95_EFI_SET_VARIABLE)(PWSTR, LPGUID, ULONG, SIZE_T, PVOID);
typedef ULONG_PTR (__cdecl *RC95_EFI_NEXT_VARIABLE)(PSIZE_T, PWSTR, LPGUID);
typedef ULONG_PTR (__cdecl *RC95_EFI_QUERY_VARIABLE)(ULONG, PULONGLONG, PULONGLONG, PULONGLONG);

typedef ULONG_PTR (__cdecl *RC95_EFI_GET_TIME)(PRC95_KERNEL_EFI_TIME, PVOID);
typedef ULONG_PTR (__cdecl *RC95_EFI_SET_TIME)(PRC95_KERNEL_EFI_TIME);
typedef ULONG_PTR (__cdecl *RC95_EFI_GET_WAKE)(PBOOLEAN, PBOOLEAN, PRC95_KERNEL_EFI_TIME);
typedef ULONG_PTR (__cdecl *RC95_EFI_SET_WAKE)(BOOLEAN, PRC95_KERNEL_EFI_TIME);
typedef ULONG_PTR (__cdecl *RC95_EFI_HIGH_COUNT)(PULONG);
typedef VOID (__cdecl *RC95_EFI_RESET)(ULONG, ULONG_PTR, SIZE_T, PVOID);
C_ASSERT(sizeof(RC95_KERNEL_EFI_TIME) == 16);

static BOOLEAN ExpEfiMapped;
static BOOLEAN ExpEfiInitialized;
static KMUTEX ExpEfiRuntimeMutex;
/* Keep HAL alarm programming and enable/disable atomic independently of
 * the mutex which serializes all firmware calls. */
#ifdef _M_IX86
static KMUTEX ExpEfiHalWakeMutex;
static RC95_KERNEL_EFI_TIME ExpEfiHalWakeTime;
static BOOLEAN ExpEfiHalWakeTimeValid;
static BOOLEAN ExpEfiHalWakeEnabled;
#endif
static ULONG_PTR ExpEfiFunctions[14];

BOOLEAN NTAPI
KiRc95HasEfiRuntimeMapping(VOID)
{
    return ExpEfiMapped;
}

VOID NTAPI
KiRc95CaptureEfiRuntime(const VOID *NativeLoaderBlock)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block = NativeLoaderBlock;
    const UCHAR *Map, *Table;
    ULONG_PTR Address;
    ULONG HeaderSize, i;
    ULONGLONG Signature;
#ifdef _M_AMD64
    const int Amd64 = 1;
    const ULONGLONG BootBase = RC95LDR_RC95_AMD64_BOOT_BASE;
    const ULONGLONG BootLimit = RC95LDR_RC95_AMD64_BOOT_LIMIT;
    const ULONG RuntimeFlag = RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME;
    const ULONG MinSize = RC95_EFI_AMD64_RUNTIME_MIN_SIZE;
#else
    const int Amd64 = 0;
    const ULONGLONG BootBase = RC95LDR_RC95_I386_BOOT_BASE;
    const ULONGLONG BootLimit = RC95LDR_RC95_I386_BOOT_LIMIT;
    const ULONG RuntimeFlag = RC95LDR_RC95_LOADER_BLOCK_I386_EFI_RUNTIME;
    const ULONG MinSize = RC95_EFI_RUNTIME_MIN_SIZE;
#endif

    if (!Block || !Block->FirmwareIsUefi ||
        !(Block->Flags & RuntimeFlag))
        return;
    /* Keep the reserved aperture even if the firmware returns a malformed
     * table. The MM must never recycle pages holding converted pointers. */
    ExpEfiMapped = TRUE;
    if (Block->FirmwareMap >= BootLimit ||
        Block->FirmwareMapSize > BootLimit - Block->FirmwareMap ||
        !Rc95EfiMapSizeValid(Block->FirmwareMapSize, Block->FirmwareMapDescriptorSize))
        return;
    Map = (const UCHAR *)(ULONG_PTR)(BootBase + Block->FirmwareMap);
    Address = (ULONG_PTR)Rc95EfiResolveRuntimeEx(Map, Block->FirmwareMapSize,
        Block->FirmwareMapDescriptorSize, Block->FirmwareServices,
        MinSize, 0, 0, Amd64);
    if (!Address) return;
    Table = (const UCHAR *)Address;
    RtlCopyMemory(&Signature, Table, sizeof(Signature));
    RtlCopyMemory(&HeaderSize, Table + 12, sizeof(HeaderSize));
    if (Signature != RC95_EFI_TABLE_SIGNATURE ||
        HeaderSize < MinSize)
        return;
    for (i = 0; i < RTL_NUMBER_OF(ExpEfiFunctions); ++i)
    {
        ULONG_PTR Function;
        ULONG Offset = RC95_EFI_HEADER_SIZE + i * sizeof(Function);
        /* SetVirtualAddressMap and ConvertPointer are never called again. */
        if (i == 4 || i == 5 || Offset + sizeof(Function) > HeaderSize)
            continue;
        if (!Rc95EfiResolveRuntimeEx(Map, Block->FirmwareMapSize,
                Block->FirmwareMapDescriptorSize, Block->FirmwareServices,
                Offset + sizeof(Function), 0, 0, Amd64))
            break;
        RtlCopyMemory(&Function, Table + Offset, sizeof(Function));
        ExpEfiFunctions[i] = (ULONG_PTR)Rc95EfiResolveRuntimeEx(Map, Block->FirmwareMapSize,
            Block->FirmwareMapDescriptorSize, Function, 1, 1, 1, Amd64);
    }
}

VOID
ExpInitializeEfiRuntime(VOID)
{
    KeInitializeMutex(&ExpEfiRuntimeMutex, 0);
#ifdef _M_IX86
    KeInitializeMutex(&ExpEfiHalWakeMutex, 0);
#endif
    ExpEfiInitialized = TRUE;
    if (KiRc95IsNativeUefiBoot())
        DPRINT1("EFI runtime: %s, variable services %s\n",
            ExpEfiMapped ? "virtual map installed" : "unavailable",
            ExpEfiFunctions[6] && ExpEfiFunctions[8] ? "ready" : "unavailable");
}

static NTSTATUS
ExpEfiStatus(ULONG_PTR Status)
{
    ULONGLONG Code = Rc95EfiErrorCode(Status, sizeof(Status) * 8u);
    if (!Code) return Status & ((ULONG_PTR)1 << (sizeof(Status) * 8u - 1u)) ?
        STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
    switch (Code)
    {
        case 2: return STATUS_INVALID_PARAMETER;
        case 3: return STATUS_NOT_SUPPORTED;
        case 5: return STATUS_BUFFER_TOO_SMALL;
        case 7: return STATUS_IO_DEVICE_ERROR;
        case 8: return STATUS_MEDIA_WRITE_PROTECTED;
        case 9: return STATUS_INSUFFICIENT_RESOURCES;
        case 14: return STATUS_VARIABLE_NOT_FOUND;
        case 15: case 26: return STATUS_ACCESS_DENIED;
        default: return STATUS_UNSUCCESSFUL;
    }
}

#ifdef _M_AMD64
/* Firmware is not a kernel C function. Preserve the complete enabled user
 * XSTATE (or legacy x87/SSE state) around the Microsoft x64 ABI call. IA-32
 * already has a real NT floating-state save/restore implementation. */
typedef struct _RC95_EFI_FLOAT_STATE
{
    PVOID Allocation;
    PVOID Aligned;
    ULONGLONG Mask;
} RC95_EFI_FLOAT_STATE, *PRC95_EFI_FLOAT_STATE;

/* Implement these instructions in the AMD64 assembler instead of requiring
 * compiler-specific XSAVE intrinsics or enabling XSAVE globally. */
ULONGLONG NTAPI ExpEfiReadXcr0(VOID);
VOID NTAPI ExpEfiXSave(PVOID Buffer, ULONGLONG Mask);
VOID NTAPI ExpEfiXRstor(PVOID Buffer, ULONGLONG Mask);
VOID NTAPI ExpEfiFxSave(PVOID Buffer);
VOID NTAPI ExpEfiFxRstor(PVOID Buffer);

static NTSTATUS
ExpEfiSaveState(PRC95_EFI_FLOAT_STATE State)
{
    ULONG Size = 512;
    State->Mask = 0;
    if (__readcr0() & 0xcu) return STATUS_NOT_SUPPORTED; /* EM or TS */
    if (__readcr4() & (1u << 18)) { /* OSXSAVE */
        int CpuInfo[4];
        State->Mask = ExpEfiReadXcr0();
        __cpuidex(CpuInfo, 0xd, 0);
        Size = (ULONG)CpuInfo[1];
        if (!(State->Mask & 1u) || Size < 576 || Size > 65536)
            return STATUS_NOT_SUPPORTED;
    }
    State->Allocation = ExAllocatePoolWithTag(NonPagedPool, Size + 63u, 'xsER');
    if (!State->Allocation) return STATUS_INSUFFICIENT_RESOURCES;
    State->Aligned = (PVOID)(((ULONG_PTR)State->Allocation + 63u) & ~(ULONG_PTR)63u);
    RtlZeroMemory(State->Aligned, Size);
    if (State->Mask)
        ExpEfiXSave(State->Aligned, State->Mask);
    else
        ExpEfiFxSave(State->Aligned);
    return STATUS_SUCCESS;
}

static VOID
ExpEfiRestoreState(PRC95_EFI_FLOAT_STATE State)
{
    if (State->Mask)
        ExpEfiXRstor(State->Aligned, State->Mask);
    else
        ExpEfiFxRstor(State->Aligned);
    ExFreePoolWithTag(State->Allocation, 'xsER');
}
#else
typedef KFLOATING_SAVE RC95_EFI_FLOAT_STATE, *PRC95_EFI_FLOAT_STATE;
#define ExpEfiSaveState KeSaveFloatingPointState
#define ExpEfiRestoreState KeRestoreFloatingPointState
#endif

static NTSTATUS
ExpEfiAcquire(ULONG Index, PRC95_EFI_FLOAT_STATE FloatingState)
{
    NTSTATUS Status;
    LARGE_INTEGER NoWait;
    PLARGE_INTEGER Timeout = NULL;
    if (!ExpEfiInitialized || !ExpEfiFunctions[Index])
        return STATUS_NOT_SUPPORTED;
#ifdef _M_IX86
    if (!KeI386NpxPresent) return STATUS_NOT_SUPPORTED;
#endif
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !(__readeflags() & 0x200u))
        return STATUS_INVALID_DEVICE_STATE;
    /* A shutdown/reset must not wait indefinitely behind firmware work. */
    if (Index == 10)
    {
        NoWait.QuadPart = 0;
        Timeout = &NoWait;
    }
    Status = KeWaitForSingleObject(&ExpEfiRuntimeMutex, Executive,
                                   KernelMode, FALSE, Timeout);
    if (Status != STATUS_SUCCESS)
        return Status == STATUS_TIMEOUT ? STATUS_DEVICE_BUSY : Status;
    Status = ExpEfiSaveState(FloatingState);
    if (!NT_SUCCESS(Status))
        KeReleaseMutex(&ExpEfiRuntimeMutex, FALSE);
    return Status;
}

static VOID
ExpEfiRelease(PRC95_EFI_FLOAT_STATE FloatingState)
{
    ExpEfiRestoreState(FloatingState);
    KeReleaseMutex(&ExpEfiRuntimeMutex, FALSE);
}

NTSTATUS
ExpEfiGetVariable(PWSTR Name, LPGUID Vendor, PVOID Value,
                  PULONG Length, PULONG Attributes)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(6, &FloatingState);
    ULONG_PTR EfiStatus;
    if (!NT_SUCCESS(Status)) return Status;
    {
        SIZE_T NativeLength = *Length;
        EfiStatus = ((RC95_EFI_GET_VARIABLE)ExpEfiFunctions[6])(
            Name, Vendor, Attributes, &NativeLength, Value);
        ExpEfiRelease(&FloatingState);
        Status = ExpEfiStatus(EfiStatus);
        if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_TOO_SMALL) {
            if (NativeLength > MAXULONG) return STATUS_INTEGER_OVERFLOW;
            *Length = (ULONG)NativeLength;
        }
        return Status;
    }
}

NTSTATUS
ExpEfiSetVariable(PWSTR Name, LPGUID Vendor, PVOID Value,
                  ULONG Length, ULONG Attributes)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(8, &FloatingState);
    ULONG_PTR EfiStatus;
    if (!NT_SUCCESS(Status)) return Status;
    EfiStatus = ((RC95_EFI_SET_VARIABLE)ExpEfiFunctions[8])(
        Name, Vendor, Attributes, Length, Value);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(EfiStatus);
}

NTSTATUS
ExpEfiGetNextVariableName(PULONG Length, PWSTR Name, LPGUID Vendor)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(7, &FloatingState);
    ULONG_PTR EfiStatus;
    if (!NT_SUCCESS(Status)) return Status;
    {
        SIZE_T NativeLength = *Length;
        EfiStatus = ((RC95_EFI_NEXT_VARIABLE)ExpEfiFunctions[7])(&NativeLength, Name, Vendor);
        ExpEfiRelease(&FloatingState);
        Status = ExpEfiStatus(EfiStatus);
        if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_TOO_SMALL) {
            if (NativeLength > MAXULONG) return STATUS_INTEGER_OVERFLOW;
            *Length = (ULONG)NativeLength;
        }
        return Status;
    }
}

NTSTATUS
ExpEfiQueryVariableInfo(ULONG Attributes, PULONGLONG MaximumStorage,
                       PULONGLONG RemainingStorage, PULONGLONG MaximumSize)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(13, &FloatingState);
    ULONG_PTR EfiStatus;
    if (!NT_SUCCESS(Status)) return Status;
    EfiStatus = ((RC95_EFI_QUERY_VARIABLE)ExpEfiFunctions[13])(
        Attributes, MaximumStorage, RemainingStorage, MaximumSize);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(EfiStatus);
}
NTSTATUS
ExpEfiGetTime(PRC95_KERNEL_EFI_TIME Time)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(0, &FloatingState);
    ULONG_PTR Result;
    if (!NT_SUCCESS(Status)) return Status;
    Result = ((RC95_EFI_GET_TIME)ExpEfiFunctions[0])(Time, NULL);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(Result);
}

NTSTATUS
ExpEfiSetTime(PRC95_KERNEL_EFI_TIME Time)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(1, &FloatingState);
    ULONG_PTR Result;
    if (!NT_SUCCESS(Status)) return Status;
    Result = ((RC95_EFI_SET_TIME)ExpEfiFunctions[1])(Time);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(Result);
}

NTSTATUS
ExpEfiGetWakeupTime(PBOOLEAN Enabled, PBOOLEAN Pending,
                    PRC95_KERNEL_EFI_TIME Time)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(2, &FloatingState);
    ULONG_PTR Result;
    if (!NT_SUCCESS(Status)) return Status;
    Result = ((RC95_EFI_GET_WAKE)ExpEfiFunctions[2])(Enabled, Pending, Time);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(Result);
}

NTSTATUS
ExpEfiSetWakeupTime(BOOLEAN Enabled, PRC95_KERNEL_EFI_TIME Time)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(3, &FloatingState);
    ULONG_PTR Result;
    if (!NT_SUCCESS(Status)) return Status;
    Result = ((RC95_EFI_SET_WAKE)ExpEfiFunctions[3])(Enabled, Time);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(Result);
}

NTSTATUS
ExpEfiGetNextHighMonotonicCount(PULONG Count)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status = ExpEfiAcquire(9, &FloatingState);
    ULONG_PTR Result;
    if (!NT_SUCCESS(Status)) return Status;
    Result = ((RC95_EFI_HIGH_COUNT)ExpEfiFunctions[9])(Count);
    ExpEfiRelease(&FloatingState);
    return ExpEfiStatus(Result);
}

NTSTATUS
ExpEfiResetSystem(ULONG ResetType)
{
    RC95_EFI_FLOAT_STATE FloatingState;
    NTSTATUS Status;
    if (ResetType > 2u) return STATUS_INVALID_PARAMETER;
    Status = ExpEfiAcquire(10, &FloatingState);
    if (!NT_SUCCESS(Status)) return Status;
    ((RC95_EFI_RESET)ExpEfiFunctions[10])(ResetType, 0, 0, NULL);
    ExpEfiRelease(&FloatingState);
    return STATUS_UNSUCCESSFUL; /* ResetSystem must not return. */
}
#ifdef _M_IX86
/* HAL time is the wall-clock calendar, not an independently converted UTC
 * timestamp. The executive applies RealTimeIsUniversal and the registry
 * time zone, so never apply EFI's bias a second time here. */
static BOOLEAN
ExpEfiHalEncodeTime(PTIME_FIELDS Fields, PRC95_KERNEL_EFI_TIME Time)
{
    RC95_KERNEL_EFI_TIME Previous;
    if (!Fields || Fields->Milliseconds < 0 || Fields->Milliseconds > 999 ||
        !Rc95EfiClockFieldsValid(Fields->Year, Fields->Month, Fields->Day,
            Fields->Hour, Fields->Minute, Fields->Second,
            (ULONG)Fields->Milliseconds * 1000000u))
        return FALSE;
    RtlZeroMemory(Time, sizeof(*Time));
    Time->Year = Fields->Year;
    Time->Month = (UCHAR)Fields->Month;
    Time->Day = (UCHAR)Fields->Day;
    Time->Hour = (UCHAR)Fields->Hour;
    Time->Minute = (UCHAR)Fields->Minute;
    Time->Second = (UCHAR)Fields->Second;
    Time->Nanosecond = (ULONG)Fields->Milliseconds * 1000000u;
    Time->TimeZone = RC95_EFI_UNSPECIFIED_TIMEZONE;
    /* HAL callers set only the calendar, not the firmware's time zone. */
    RtlZeroMemory(&Previous, sizeof(Previous));
    if (NT_SUCCESS(ExpEfiGetTime(&Previous)) &&
        Rc95EfiClockMetadataValid(Previous.TimeZone, Previous.Daylight))
    {
        Time->TimeZone = Previous.TimeZone;
        Time->Daylight = Previous.Daylight;
    }
    return TRUE;
}

BOOLEAN NTAPI
Rc95HalEfiIsNativeBoot(VOID)
{
    return KiRc95IsNativeUefiBoot();
}

NTSTATUS NTAPI
Rc95HalEfiQueryTime(PTIME_FIELDS Fields)
{
    RC95_KERNEL_EFI_TIME Time;
    TIME_FIELDS Candidate;
    LARGE_INTEGER Value;
    NTSTATUS Status;
    if (!Fields) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&Time, sizeof(Time));
    Status = ExpEfiGetTime(&Time);
    if (!NT_SUCCESS(Status)) return Status;
    if (!Rc95EfiClockFieldsValid(Time.Year, Time.Month, Time.Day, Time.Hour,
                                 Time.Minute, Time.Second, Time.Nanosecond))
        return STATUS_DATA_ERROR;
    RtlZeroMemory(&Candidate, sizeof(Candidate));
    Candidate.Year = Time.Year;
    Candidate.Month = Time.Month;
    Candidate.Day = Time.Day;
    Candidate.Hour = Time.Hour;
    Candidate.Minute = Time.Minute;
    Candidate.Second = Time.Second;
    Candidate.Milliseconds = (CSHORT)(Time.Nanosecond / 1000000u);
    if (!RtlTimeFieldsToTime(&Candidate, &Value))
        return STATUS_DATA_ERROR;
    /* Calculate weekday instead of treating the RTC's missing field as zero. */
    RtlTimeToTimeFields(&Value, Fields);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
Rc95HalEfiSetTime(PTIME_FIELDS Fields)
{
    RC95_KERNEL_EFI_TIME Time;
    if (!ExpEfiInitialized || !ExpEfiFunctions[1])
        return STATUS_NOT_SUPPORTED;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !(__readeflags() & 0x200u))
        return STATUS_INVALID_DEVICE_STATE;
    if (!ExpEfiHalEncodeTime(Fields, &Time)) return STATUS_INVALID_PARAMETER;
    return ExpEfiSetTime(&Time);
}

static NTSTATUS
ExpEfiHalLockWake(VOID)
{
    if (!ExpEfiInitialized || !ExpEfiFunctions[3])
        return STATUS_NOT_SUPPORTED;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !(__readeflags() & 0x200u))
        return STATUS_INVALID_DEVICE_STATE;
    return KeWaitForSingleObject(&ExpEfiHalWakeMutex, Executive,
                                  KernelMode, FALSE, NULL);
}

NTSTATUS NTAPI
Rc95HalEfiSetWakeAlarm(PTIME_FIELDS Fields OPTIONAL)
{
    RC95_KERNEL_EFI_TIME Time;
    NTSTATUS Status = ExpEfiHalLockWake();
    if (!NT_SUCCESS(Status)) return Status;
    if (!Fields)
    {
        ExpEfiHalWakeTimeValid = FALSE;
        ExpEfiHalWakeEnabled = FALSE;
        Status = ExpEfiSetWakeupTime(FALSE, NULL);
    }
    else if (!ExpEfiHalEncodeTime(Fields, &Time))
        Status = STATUS_INVALID_PARAMETER;
    else
    {
        /* Programming an alarm is distinct from arming it. */
        Status = ExpEfiHalWakeEnabled ? ExpEfiSetWakeupTime(TRUE, &Time) :
                                       ExpEfiSetWakeupTime(FALSE, NULL);
        if (NT_SUCCESS(Status))
        {
            ExpEfiHalWakeTime = Time;
            ExpEfiHalWakeTimeValid = TRUE;
        }
    }
    KeReleaseMutex(&ExpEfiHalWakeMutex, FALSE);
    return Status;
}

NTSTATUS NTAPI
Rc95HalEfiSetWakeEnable(BOOLEAN Enable)
{
    NTSTATUS Status = ExpEfiHalLockWake();
    if (!NT_SUCCESS(Status)) return Status;
    if (!Enable)
        Status = ExpEfiSetWakeupTime(FALSE, NULL);
    else if (ExpEfiHalWakeTimeValid)
        Status = ExpEfiSetWakeupTime(TRUE, &ExpEfiHalWakeTime);
    else
        /* A fresh enable may precede programming. Do not arm an unknown
         * firmware alarm; the next SetWakeAlarm will arm the new value. */
        Status = ExpEfiSetWakeupTime(FALSE, NULL);
    if (NT_SUCCESS(Status))
        ExpEfiHalWakeEnabled = Enable;
    KeReleaseMutex(&ExpEfiHalWakeMutex, FALSE);
    return Status;
}

NTSTATUS NTAPI
Rc95HalEfiReset(ULONG ResetType)
{
    return ExpEfiResetSystem(ResetType);
}
#endif /* _M_IX86 HAL */
#endif /* x86 EFI runtime */

/* FUNCTIONS *****************************************************************/

NTSTATUS
NTAPI
NtAddBootEntry(IN PBOOT_ENTRY Entry,
               IN ULONG Id)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtAddDriverEntry(IN PEFI_DRIVER_ENTRY Entry,
                 IN ULONG Id)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtDeleteBootEntry(IN ULONG Id)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtDeleteDriverEntry(IN ULONG Id)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtEnumerateBootEntries(IN PVOID Buffer,
                       IN PULONG BufferLength)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtEnumerateDriverEntries(IN PVOID Buffer,
                        IN PULONG BufferLength)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtModifyBootEntry(IN PBOOT_ENTRY BootEntry)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtModifyDriverEntry(IN PEFI_DRIVER_ENTRY DriverEntry)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtQueryBootEntryOrder(IN PULONG Ids,
                      IN PULONG Count)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtQueryDriverEntryOrder(IN PULONG Ids,
                        IN PULONG Count)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtQueryBootOptions(IN PBOOT_OPTIONS BootOptions,
                   IN PULONG BootOptionsLength)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtSetBootEntryOrder(IN PULONG Ids,
                    IN PULONG Count)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtSetDriverEntryOrder(IN PULONG Ids,
                      IN PULONG Count)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtSetBootOptions(IN PBOOT_OPTIONS BootOptions,
                 IN ULONG FieldsToChange)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
NtTranslateFilePath(PFILE_PATH InputFilePath,
                    ULONG OutputType,
                    PFILE_PATH OutputFilePath,
                    ULONG OutputFilePathLength)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

/* EOF */
