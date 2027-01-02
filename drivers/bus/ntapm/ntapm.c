/*
 * PROJECT:    RC95-OS NT APM Support Driver
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    APM BIOS access and event polling
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * Written against the Advanced Power Management BIOS Interface Specification 1.2.
 * The real mode interface is used, called through Ke386CallBios from a system thread.
 * That thread maps the first megabyte into the System process while it runs.
 */

#include "ntapm.h"
#include <ndk/kefuncs.h>

C_ASSERT(NTAPM_STATUS_CAP_STANDBY == NTAPM_CAP_STANDBY &&
         NTAPM_STATUS_CAP_SUSPEND == NTAPM_CAP_SUSPEND &&
         NTAPM_STATUS_CAP_HIBERNATE == NTAPM_CAP_HIBERNATE &&
         NTAPM_STATUS_CAP_RTC_STANDBY == NTAPM_CAP_RTC_STANDBY &&
         NTAPM_STATUS_CAP_RTC_SUSPEND == NTAPM_CAP_RTC_SUSPEND);

#define APM_INSTALLATION_CHECK 0x5300
#define APM_CONNECT_REAL_MODE  0x5301
#define APM_DISCONNECT         0x5304
#define APM_CPU_IDLE           0x5305
#define APM_CPU_BUSY           0x5306
#define APM_INSTALL_IDLE_SLOWS 0x0004
#define APM_SET_POWER_STATE    0x5307
#define APM_ENABLE             0x5308
#define APM_GET_POWER_STATUS   0x530A
#define APM_GET_EVENT          0x530B
#define APM_DRIVER_VERSION     0x530E
#define APM_ENGAGE             0x530F
#define APM_GET_CAPABILITIES   0x5310
#define APM_RESUME_TIMER       0x5311
#define APM_RESUME_ON_RING     0x5312
#define APM_TIMER_REQUESTS     0x5313

/* APM BIOS carry-set error byte (AH), distinct from a V86 transport error. */
#define APM_ERROR_DISABLED       0x01
#define APM_ERROR_NOT_CONNECTED  0x03
#define APM_ERROR_BAD_DEVICE     0x08
#define APM_ERROR_RANGE          0x09
#define APM_ERROR_NOT_ENGAGED    0x0A
#define APM_ERROR_UNSUPPORTED    0x0B
#define APM_ERROR_TIMER_DISABLED 0x0C
#define APM_ERROR_STATE_FAILED   0x0D
#define APM_ERROR_NO_EVENTS      0x80
#define APM_ERROR_NO_FUNCTION    0x86
#define APM_ERROR_NONE           0x100 /* outside the BIOS byte range */

/* APM 1.2: resume-on-ring and timer requests, device ID 0 (BIOS). */
#define APM_SWITCH_DISABLE    0x0000
#define APM_SWITCH_ENABLE     0x0001
#define APM_SWITCH_QUERY      0x0002

#define APM_ALL_DEVICES        0x0001
#define APM_10_ENABLE_ALL      0xFFFF /* APM 1.0 Enable Power Management */
#define APM_BATTERY_DEVICE     0x8000 /* APM 1.2, low byte is one-based slot */
#define APM_STATE_STANDBY      0x0001
#define APM_STATE_SUSPEND      0x0002
#define APM_STATE_OFF          0x0003
#define APM_CAP_GLOBAL_STANDBY 0x0001
#define APM_CAP_GLOBAL_SUSPEND 0x0002
#define APM_CAP_STANDBY_TIMER  0x0004
#define APM_CAP_SUSPEND_TIMER  0x0008
#define APM_CAP_STANDBY_RING   0x0010
#define APM_CAP_SUSPEND_RING   0x0020
#define APM_STATE_PROCESSING   0x0004
#define APM_STATE_REJECTED     0x0005

#define APM_AC_OFFLINE         0x00
#define APM_AC_ONLINE          0x01
#define APM_AC_BACKUP          0x02
#define APM_BATTERY_CRITICAL   0x02
#define APM_BATTERY_CHARGING   0x03
#define APM_BATTERY_ABSENT     0x04 /* APM 1.2 */
#define APM_BATTERY_UNKNOWN    0xFF
#define APM_BATTERY_FLAG_CRITICAL 0x04
#define APM_BATTERY_FLAG_CHARGING 0x08
#define APM_BATTERY_FLAG_ABSENT   0x80

#define APM_EVENT_STANDBY_REQUEST      0x0001
#define APM_EVENT_SUSPEND_REQUEST      0x0002
#define APM_EVENT_NORMAL_RESUME        0x0003
#define APM_EVENT_CRITICAL_RESUME      0x0004
#define APM_EVENT_BATTERY_LOW          0x0005
#define APM_EVENT_STATUS_CHANGE        0x0006
#define APM_EVENT_UPDATE_TIME          0x0007
#define APM_EVENT_CRITICAL_SUSPEND     0x0008
#define APM_EVENT_USER_STANDBY         0x0009
#define APM_EVENT_USER_SUSPEND         0x000A
#define APM_EVENT_STANDBY_RESUME       0x000B
#define APM_EVENT_CAPABILITIES_CHANGE  0x000C

#define LOW_PRIVATE_END   0x90000  /* 64K aligned, at or below any EBDA */
#define LOW_END           0x100000
#define REFRESH_INTERVAL  5        /* seconds */
#define MAX_EVENTS        16       /* per poll, in case a BIOS never says "none" */
#define RESUME_EVENT_POLLS 5       /* suppress the expected post-transition event */
#define RECOVERY_INTERVAL 30       /* worker ticks between recovery attempts */

typedef struct _APM_REGS
{
    USHORT Ax, Bx, Cx, Dx, Si, Di;
} APM_REGS;

typedef struct _APM_LOW_MEMORY
{
    PVOID Bda;          /* system mapping of physical page 0 */
    PVOID Private;      /* 0 .. LOW_PRIVATE_END */
    PVOID Physical;     /* LOW_PRIVATE_END .. LOW_END */
    BOOLEAN ConnectionLost; /* sticky across all BIOS operations */
    USHORT ManagementError; /* explicit disabled/disengaged response */
    USHORT InstallationFlags;
    BOOLEAN IdleHintsFailed;
} APM_LOW_MEMORY;

/* Volatile so the compiler cannot treat the copy to address 0 as undefined */
static volatile ULONG_PTR ApmLowBase = 0;

static
VOID
ApmUnmapLowMemory(
    _Inout_ APM_LOW_MEMORY *Low)
{
    SIZE_T Size = 0;

    if (Low->Physical)
        ZwUnmapViewOfSection(NtCurrentProcess(), Low->Physical);

    if (Low->Private)
        ZwFreeVirtualMemory(NtCurrentProcess(), &Low->Private, &Size, MEM_RELEASE);

    if (Low->Bda)
        MmUnmapIoSpace(Low->Bda, PAGE_SIZE);

    RtlZeroMemory(Low, sizeof(*Low));
}

static
NTSTATUS
ApmMapLowMemory(
    _Out_ APM_LOW_MEMORY *Low)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\PhysicalMemory");
    OBJECT_ATTRIBUTES Attributes;
    PHYSICAL_ADDRESS Address;
    LARGE_INTEGER Offset;
    HANDLE Section;
    PVOID Base;
    SIZE_T Size;
    NTSTATUS Status;

    RtlZeroMemory(Low, sizeof(*Low));

    Address.QuadPart = 0;
    Low->Bda = MmMapIoSpace(Address, PAGE_SIZE, MmCached);
    if (!Low->Bda)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* A base of 1 rounds down to page 0 */
    Base = (PVOID)1;
    Size = LOW_PRIVATE_END - 1;
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* ZwFreeVirtualMemory rejects NULL, so remember the base as 1 */
    Low->Private = (PVOID)1;
    if (Base != NULL || Size != LOW_PRIVATE_END)
    {
        if (Base != NULL)
            Low->Private = Base;
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Fail;
    }

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    Status = ZwOpenSection(&Section, SECTION_ALL_ACCESS, &Attributes);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Base = (PVOID)LOW_PRIVATE_END;
    Offset.QuadPart = LOW_PRIVATE_END;
    Size = LOW_END - LOW_PRIVATE_END;
    Status = ZwMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, Size, &Offset, &Size,
                                ViewUnmap, 0, PAGE_EXECUTE_READWRITE);
    ZwClose(Section);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Low->Physical = Base;
    if (Base != (PVOID)LOW_PRIVATE_END ||
        Offset.QuadPart != LOW_PRIVATE_END ||
        Size != LOW_END - LOW_PRIVATE_END)
    {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto Fail;
    }

    return STATUS_SUCCESS;

Fail:
    ApmUnmapLowMemory(Low);
    return Status;
}

/* Translate only errors reported by BIOS with carry set. */
static
NTSTATUS
ApmDecodeError(
    _In_ USHORT Function,
    _In_ USHORT Error)
{
    switch (Error)
    {
        case APM_ERROR_DISABLED:
        case APM_ERROR_NOT_ENGAGED:
            return STATUS_DEVICE_NOT_READY;
        case APM_ERROR_NOT_CONNECTED:
            return STATUS_DEVICE_NOT_CONNECTED;
        case APM_ERROR_BAD_DEVICE:
            return STATUS_NO_SUCH_DEVICE;
        case APM_ERROR_RANGE:
            return STATUS_INVALID_PARAMETER;
        case APM_ERROR_UNSUPPORTED:
        case APM_ERROR_NO_FUNCTION:
            return STATUS_NOT_SUPPORTED;
        case APM_ERROR_NO_EVENTS:
            if (Function == APM_GET_EVENT)
                return STATUS_NO_MORE_ENTRIES;
            break;
        case APM_ERROR_STATE_FAILED:
            return STATUS_DEVICE_POWER_FAILURE;
    }
    return STATUS_UNSUCCESSFUL;
}

/*
 * Returns STATUS_SUCCESS if the BIOS cleared carry. BiosError is a sentinel
 * unless carry was set by the BIOS itself. Only the worker may call this.
 */
static
NTSTATUS
ApmCallEx(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_REGS *Regs,
    _Out_ PUSHORT BiosError)
{
    volatile ULONG *Target = (volatile ULONG *)ApmLowBase;
    const ULONG *Source = Low->Bda;
    CONTEXT Context;
    NTSTATUS Status;
    ULONG i;
    USHORT Function = Regs->Ax;

    *BiosError = APM_ERROR_NONE;
    /* Only connection establishment may run after explicit BIOS connection loss. */
    if (Low->ConnectionLost && Function != APM_INSTALLATION_CHECK &&
        Function != APM_CONNECT_REAL_MODE)
    {
        *BiosError = APM_ERROR_NOT_CONNECTED;
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    RtlZeroMemory(&Context, sizeof(Context));
    Context.Eax = Regs->Ax;
    Context.Ebx = Regs->Bx;
    Context.Ecx = Regs->Cx;
    Context.Edx = Regs->Dx;
    Context.Esi = Regs->Si;
    Context.Edi = Regs->Di;

    _SEH2_TRY
    {
        /* Refresh the interrupt vectors and BIOS data area inside SEH. */
        for (i = 0; i < PAGE_SIZE / sizeof(ULONG); i++)
            Target[i] = Source[i];

        Status = Ke386CallBios(0x15, &Context);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        return Status;

    Regs->Ax = (USHORT)Context.Eax;
    Regs->Bx = (USHORT)Context.Ebx;
    Regs->Cx = (USHORT)Context.Ecx;
    Regs->Dx = (USHORT)Context.Edx;
    Regs->Si = (USHORT)Context.Esi;
    Regs->Di = (USHORT)Context.Edi;

    if (!(Context.EFlags & 1))
    {
        if (Function == APM_CONNECT_REAL_MODE)
        {
            Low->ConnectionLost = FALSE;
            Low->ManagementError = APM_ERROR_NONE;
        }
        else if (Function == APM_DISCONNECT)
            Low->ConnectionLost = TRUE;
        return STATUS_SUCCESS;
    }

    *BiosError = Regs->Ax >> 8;
    if (*BiosError == APM_ERROR_NOT_CONNECTED &&
        Function != APM_INSTALLATION_CHECK)
        Low->ConnectionLost = TRUE;
    if (*BiosError == APM_ERROR_DISABLED || *BiosError == APM_ERROR_NOT_ENGAGED)
        Low->ManagementError = *BiosError;
    return ApmDecodeError(Function, *BiosError);
}

static
NTSTATUS
ApmCall(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_REGS *Regs)
{
    USHORT BiosError;

    return ApmCallEx(Low, Regs, &BiosError);
}

static
NTSTATUS
ApmSimpleCall(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Function,
    _In_ USHORT Bx,
    _In_ USHORT Cx)
{
    APM_REGS Regs = { Function, Bx, Cx, 0, 0, 0 };

    return ApmCall(Low, &Regs);
}

/* One wait-wake IRP on the platform FDO; not a battery/device wake DDI. */
static
ULONG
ApmWakeBit(
    _In_ SYSTEM_POWER_STATE State)
{
    if (State == PowerSystemSleeping1)
        return NTAPM_CAP_RTC_STANDBY;
    if (State == PowerSystemSleeping2)
        return NTAPM_CAP_RTC_SUSPEND;
    return 0;
}

static
VOID
NTAPI
ApmCancelWaitWake(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PNTAPM_FDO Fdo = DeviceObject->DeviceExtension;

    ASSERT(Fdo->WakeIrp == Irp);
    Fdo->WakeIrp = NULL;
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

NTSTATUS
ApmQueueWaitWake(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ PIRP Irp)
{
    KIRQL Irql;
    NTSTATUS Status;
    ULONG Bit = ApmWakeBit(IoGetCurrentIrpStackLocation(Irp)->Parameters.WaitWake.PowerState);

    IoAcquireCancelSpinLock(&Irql);
    if (Irp->Cancel)
        Status = STATUS_CANCELLED;
    else if (Fdo->WakeStopping)
        Status = STATUS_DEVICE_NOT_READY;
    else if (!(Fdo->WakeMask & Bit))
        Status = STATUS_NOT_SUPPORTED;
    else if (Fdo->WakeIrp)
        Status = STATUS_DEVICE_BUSY;
    else
    {
        if (++Fdo->WakeGeneration == 0)
            ++Fdo->WakeGeneration;
        Fdo->WakeIrp = Irp;
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, ApmCancelWaitWake);
        IoReleaseCancelSpinLock(Irql);
        return STATUS_PENDING;
    }
    IoReleaseCancelSpinLock(Irql);

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Cancel routine and the worker compete only under the cancel spin lock. */
static
VOID
ApmCompleteWake(
    _In_ PNTAPM_FDO Fdo,
    _In_ ULONG Generation,
    _In_ NTSTATUS Status)
{
    PIRP Irp = NULL;
    KIRQL Irql;

    IoAcquireCancelSpinLock(&Irql);
    if (Fdo->WakeIrp && (!Generation || Fdo->WakeGeneration == Generation))
    {
        Irp = Fdo->WakeIrp;
        Fdo->WakeIrp = NULL;
        IoSetCancelRoutine(Irp, NULL);
    }
    IoReleaseCancelSpinLock(Irql);

    if (Irp)
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static
ULONG
ApmWakeGeneration(
    _In_ PNTAPM_FDO Fdo,
    _In_ SYSTEM_POWER_STATE State)
{
    KIRQL Irql;
    ULONG Generation = 0;

    IoAcquireCancelSpinLock(&Irql);
    if (Fdo->WakeIrp &&
        IoGetCurrentIrpStackLocation(Fdo->WakeIrp)->Parameters.WaitWake.PowerState >= State)
        Generation = Fdo->WakeGeneration;
    IoReleaseCancelSpinLock(Irql);
    return Generation;
}

static
VOID
ApmPublishWakeMask(
    _In_ PNTAPM_FDO Fdo,
    _In_ ULONG Mask,
    _In_ BOOLEAN Stop)
{
    KIRQL Irql;
    ULONG Generation = 0;

    IoAcquireCancelSpinLock(&Irql);
    if (Stop)
        Fdo->WakeStopping = TRUE;
    Fdo->WakeMask = Fdo->WakeStopping ? 0 : Mask;
    if (Fdo->WakeIrp &&
        !(Fdo->WakeMask & ApmWakeBit(
            IoGetCurrentIrpStackLocation(Fdo->WakeIrp)->Parameters.WaitWake.PowerState)))
        Generation = Fdo->WakeGeneration;
    IoReleaseCancelSpinLock(Irql);

    if (Generation)
        ApmCompleteWake(Fdo, Generation, STATUS_DEVICE_NOT_READY);
}

/*
 * Stop accepting new requests during a synchronized provider callback.
 * Do not complete the existing IRP here: completion routines may re-enter
 * the power manager while it is waiting for this BIOS worker.
 */
static
VOID
ApmSuppressWakeRequests(
    _In_ PNTAPM_FDO Fdo)
{
    KIRQL Irql;

    IoAcquireCancelSpinLock(&Irql);
    Fdo->WakeMask = 0;
    IoReleaseCancelSpinLock(Irql);
}

/* APM 1.2 5311h: CL=0 disable, 1 query, 2 set; RTC date/time is BCD. */
typedef struct _APM_ALARM
{
    APM_REGS Registers;
    LARGE_INTEGER Deadline;
    ULONG WakeGeneration;
    BOOLEAN Owned;
    BOOLEAN SleepReturned;
} APM_ALARM;

static
USHORT
ApmBcd(
    _In_ USHORT Value)
{
    USHORT Result = 0, Shift = 0;

    while (Value && Shift < 16)
    {
        Result |= (Value % 10) << Shift;
        Value /= 10;
        Shift += 4;
    }
    return Result;
}

static
NTSTATUS
ApmQueryAlarm(
    _Inout_ APM_LOW_MEMORY *Low,
    _Out_ APM_REGS *Regs,
    _Out_ PBOOLEAN Enabled)
{
    USHORT Error;
    NTSTATUS Status;

    RtlZeroMemory(Regs, sizeof(*Regs));
    Regs->Ax = APM_RESUME_TIMER;
    Regs->Cx = 1;
    Status = ApmCallEx(Low, Regs, &Error);
    *Enabled = NT_SUCCESS(Status);
    if (Error == APM_ERROR_TIMER_DISABLED)
        return STATUS_SUCCESS;
    return Status;
}

static
BOOLEAN
ApmSameAlarm(
    _In_ const APM_REGS *A,
    _In_ const APM_REGS *B)
{
    return (A->Cx & 0xFF00) == (B->Cx & 0xFF00) &&
           A->Dx == B->Dx && A->Si == B->Si && A->Di == B->Di;
}

/* Never replace an existing foreign alarm, even if the dates coincide. */
static
NTSTATUS
ApmArmAlarm(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ SYSTEM_POWER_STATE State,
    _Inout_ APM_ALARM *Alarm)
{
    APM_REGS Current;
    BOOLEAN Enabled;
    LARGE_INTEGER Now, Local;
    TIME_FIELDS Time;
    NTSTATUS Status;

    if (Alarm->Owned)
        return STATUS_DEVICE_BUSY;
    if (!(Fdo->SleepCapabilities & ApmWakeBit(State)))
        return STATUS_NOT_SUPPORTED;

    Status = ApmQueryAlarm(Low, &Current, &Enabled);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Enabled)
        return STATUS_DEVICE_BUSY;

    KeQuerySystemTime(&Now);
    if (!Fdo->ResumeAlarmSeconds || Fdo->ResumeAlarmSeconds > NTAPM_MAX_RESUME_ALARM_SECONDS ||
        Now.QuadPart < 0 ||
        Now.QuadPart > 0x7FFFFFFFFFFFFFFFLL -
                       (86401LL * 10000000LL))
        return STATUS_INVALID_PARAMETER;
    /* Round up to a whole second: never arm earlier than requested. */
    Alarm->Deadline.QuadPart = ((Now.QuadPart + 9999999LL) / 10000000LL +
                                Fdo->ResumeAlarmSeconds) * 10000000LL;
    ExSystemTimeToLocalTime(&Alarm->Deadline, &Local);
    RtlTimeToTimeFields(&Local, &Time);
    if (Time.Year < 1980 || Time.Year > 2099)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Alarm->Registers, sizeof(Alarm->Registers));
    Alarm->Registers.Ax = APM_RESUME_TIMER;
    Alarm->Registers.Cx = (USHORT)((ApmBcd(Time.Second) << 8) | 2);
    Alarm->Registers.Dx = (USHORT)((ApmBcd(Time.Hour) << 8) | ApmBcd(Time.Minute));
    Alarm->Registers.Si = (USHORT)((ApmBcd(Time.Month) << 8) | ApmBcd(Time.Day));
    Alarm->Registers.Di = ApmBcd(Time.Year);
    Alarm->WakeGeneration = ApmWakeGeneration(Fdo, State);
    Alarm->SleepReturned = FALSE;

    /* Even a failed write may alter the timer. Retain its identifying value. */
    Alarm->Owned = TRUE;
    Current = Alarm->Registers;
    Status = ApmCall(Low, &Current);
    if (NT_SUCCESS(Status))
    {
        Status = ApmQueryAlarm(Low, &Current, &Enabled);
        if (NT_SUCCESS(Status) && (!Enabled || !ApmSameAlarm(&Current, &Alarm->Registers)))
            Status = STATUS_DEVICE_DATA_ERROR;
    }
    return Status;
}

static
VOID
ApmDisarmAlarm(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_ALARM *Alarm)
{
    APM_REGS Current;
    BOOLEAN Enabled;
    NTSTATUS Status;

    if (!Alarm->Owned)
        return;

    Status = ApmQueryAlarm(Low, &Current, &Enabled);
    if (!NT_SUCCESS(Status))
        return;

    if (Enabled && ApmSameAlarm(&Current, &Alarm->Registers))
    {
        Status = ApmSimpleCall(Low, APM_RESUME_TIMER, 0, 0);
        if (!NT_SUCCESS(Status))
            return;
        Status = ApmQueryAlarm(Low, &Current, &Enabled);
        if (!NT_SUCCESS(Status) ||
            (Enabled && ApmSameAlarm(&Current, &Alarm->Registers)))
            return;
    }

    Alarm->Owned = FALSE;
}

typedef struct _APM_SWITCH_POLICY
{
    BOOLEAN Requested;
    BOOLEAN OriginalKnown;
    BOOLEAN OriginalEnabled;
    BOOLEAN RestoreRequired;
} APM_SWITCH_POLICY;

/* Both APM 1.2 switches use CX=0/1/2 to disable, enable and query. */
static
NTSTATUS
ApmQueryFirmwareSwitch(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Function,
    _Out_ PBOOLEAN Enabled)
{
    APM_REGS Regs = { Function, 0, APM_SWITCH_QUERY, 0, 0, 0 };
    NTSTATUS Status;

    Status = ApmCall(Low, &Regs);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Regs.Cx != APM_SWITCH_ENABLE && Regs.Cx != APM_SWITCH_DISABLE)
        return STATUS_DEVICE_DATA_ERROR;

    *Enabled = (Regs.Cx == APM_SWITCH_ENABLE);
    return STATUS_SUCCESS;
}

static
NTSTATUS
ApmSetFirmwareSwitch(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Function,
    _In_ BOOLEAN Enabled)
{
    BOOLEAN Actual;
    NTSTATUS Status;

    Status = ApmSimpleCall(Low, Function, 0,
                           Enabled ? APM_SWITCH_ENABLE : APM_SWITCH_DISABLE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ApmQueryFirmwareSwitch(Low, Function, &Actual);
    if (NT_SUCCESS(Status) && Actual != Enabled)
        Status = STATUS_DEVICE_DATA_ERROR;
    return Status;
}

/* Record the original setting once; unsupported firmware remains nonfatal. */
static
VOID
ApmApplySwitchPolicy(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_SWITCH_POLICY *Policy,
    _In_ USHORT Function,
    _In_ BOOLEAN Desired)
{
    BOOLEAN Enabled;
    NTSTATUS Status;

    if (!Policy->Requested)
        return;

    Status = ApmQueryFirmwareSwitch(Low, Function, &Enabled);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("APM: cannot query switch 0x%04x: 0x%08lx\n", Function, Status);
        return;
    }

    if (!Policy->OriginalKnown)
    {
        Policy->OriginalKnown = TRUE;
        Policy->OriginalEnabled = Enabled;
    }

    if (Enabled == Desired)
        return;

    /* A BIOS can report failure after changing its setting. */
    Policy->RestoreRequired = TRUE;
    Status = ApmSetFirmwareSwitch(Low, Function, Desired);
    if (!NT_SUCCESS(Status))
        DPRINT1("APM: cannot set switch 0x%04x: 0x%08lx\n", Function, Status);
}

static
VOID
ApmRestoreSwitchPolicy(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_SWITCH_POLICY *Policy,
    _In_ USHORT Function)
{
    NTSTATUS Status;

    if (!Policy->OriginalKnown || !Policy->RestoreRequired)
        return;

    Status = ApmSetFirmwareSwitch(Low, Function, Policy->OriginalEnabled);
    if (!NT_SUCCESS(Status))
        DPRINT1("APM: cannot restore switch 0x%04x: 0x%08lx\n", Function, Status);
    else
        Policy->RestoreRequired = FALSE;
}

/*
 * Ring wake is an independent firmware opt-in, not an NT wait-wake promise.
 * Only enable it when the BIOS advertises resume on ring from a global
 * sleep state. Capability loss or an unsuccessful query prohibits new writes.
 */
static
VOID
ApmApplyRingPolicy(
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_SWITCH_POLICY *Policy)
{
    APM_REGS Regs = { APM_GET_CAPABILITIES, 0, 0, 0, 0, 0 };

    if (!Policy->Requested || !NT_SUCCESS(ApmCall(Low, &Regs)) ||
        !(Regs.Cx & (APM_CAP_STANDBY_RING | APM_CAP_SUSPEND_RING)))
        return;

    ApmApplySwitchPolicy(Low, Policy, APM_RESUME_ON_RING, TRUE);
}

static
VOID
ApmApplyFirmwarePolicies(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _In_ BOOLEAN ManagementReady,
    _Inout_ APM_SWITCH_POLICY *TimerPolicy,
    _Inout_ APM_SWITCH_POLICY *RingPolicy)
{
    if (Version < 0x0102 || !ManagementReady || Low->ConnectionLost ||
        Low->ManagementError != APM_ERROR_NONE)
        return;

    /* Timer-based requests are distinct from wake and alarm timers. */
    ApmApplySwitchPolicy(Low, TimerPolicy, APM_TIMER_REQUESTS, FALSE);
    if (Low->ConnectionLost || Low->ManagementError != APM_ERROR_NONE)
        return;
    ApmApplyRingPolicy(Low, RingPolicy);
}

/* APM 1.0 uses FFFFh for the all-device enable function. */
static
NTSTATUS
ApmEnableManagement(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version)
{
    NTSTATUS Status;

    Status = ApmSimpleCall(Low, APM_ENABLE,
                           Version == 0x0100 ? APM_10_ENABLE_ALL : APM_ALL_DEVICES,
                           1);
    if (NT_SUCCESS(Status) && Version >= 0x0101)
        Status = ApmSimpleCall(Low, APM_ENGAGE, APM_ALL_DEVICES, 1);
    if (NT_SUCCESS(Status))
        Low->ManagementError = APM_ERROR_NONE;

    return Status;
}

/* Checks for the BIOS, connects, and returns the negotiated version (0x0102 = 1.2) */
static
NTSTATUS
ApmConnect(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ BOOLEAN InitialConnection,
    _Out_ PUSHORT Version,
    _Out_ PBOOLEAN ManagementReady)
{
    APM_REGS Regs = { APM_INSTALLATION_CHECK, 0, 0, 0, 0, 0 };
    NTSTATUS Status;
    USHORT BiosVersion, RequestedVersion, InstallationFlags;

    *Version = 0;
    *ManagementReady = FALSE;
    Status = ApmCall(Low, &Regs);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Regs.Bx != 0x504D) /* "PM" */
        return STATUS_NO_SUCH_DEVICE;

    BiosVersion = Regs.Ax;
    InstallationFlags = Regs.Cx;
    if (BiosVersion < 0x0100 || (BiosVersion >> 8) != 1)
        return STATUS_NOT_SUPPORTED;

    /*
     * Only initial boot may discard a boot-loader connection. Recovery must
     * never disconnect a connection that may now belong to someone else.
     */
    if (InitialConnection)
    {
        /* This explicit boot/resume cleanup is the sole disconnect exception. */
        Low->ConnectionLost = FALSE;
        ApmSimpleCall(Low, APM_DISCONNECT, 0, 0);
    }

    Low->ConnectionLost = TRUE;

    Status = ApmSimpleCall(Low, APM_CONNECT_REAL_MODE, 0, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Low->InstallationFlags = InstallationFlags;
    Low->IdleHintsFailed = FALSE;
    *Version = 0x0100;
    if (BiosVersion >= 0x0101)
    {
        Regs.Ax = APM_DRIVER_VERSION;
        Regs.Bx = 0;
        RequestedVersion = min(BiosVersion, 0x0102);
        Regs.Cx = RequestedVersion;
        Regs.Dx = 0;
        if (NT_SUCCESS(ApmCall(Low, &Regs)) &&
            Regs.Ax >= 0x0100 && (Regs.Ax >> 8) == 1)
        {
            /* Never enable newer protocol features than both sides requested. */
            *Version = min(Regs.Ax, RequestedVersion);
        }
    }

    /*
     * Continue to report batteries if enable/engage fails, but do not
     * advertise optional state-changing policies on an unready connection.
     * Power-off remains a best-effort final-shutdown operation.
     */
    Status = ApmEnableManagement(Low, *Version);
    if (Low->ConnectionLost)
        return STATUS_DEVICE_NOT_CONNECTED;
    *ManagementReady = NT_SUCCESS(Status);

    if (!*ManagementReady)
        DPRINT1("APM: enable/engage failed; optional firmware policies disabled\n");

    return STATUS_SUCCESS;
}

/* A failed sample invalidates readings, not battery identity. */
static
VOID
ApmInvalidateStatus(
    _Inout_ PNTAPM_POWER_STATUS Status)
{
    Status->Valid = FALSE;
    Status->AcOnline = FALSE;
    Status->Discharging = FALSE;
    Status->Charging = FALSE;
    Status->Critical = FALSE;
    Status->Percent = BATTERY_UNKNOWN_CAPACITY;
    Status->SecondsRemaining = BATTERY_UNKNOWN_TIME;
}

static
VOID
ApmQueryStatus(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _In_ ULONG BatterySlot,
    _Inout_ PNTAPM_POWER_STATUS Status)
{
    APM_REGS Regs = { APM_GET_POWER_STATUS, APM_ALL_DEVICES, 0, 0, 0, 0 };
    UCHAR AcLine, Battery, Flags, Percent;
    BOOLEAN WasPresent = Status->BatteryPresent;
    BOOLEAN FlagsKnown;

    if (BatterySlot)
    {
        if (Version < 0x0102 || BatterySlot > NTAPM_MAX_BATTERIES)
        {
            ApmInvalidateStatus(Status);
            return;
        }
        Regs.Bx = (USHORT)(APM_BATTERY_DEVICE | BatterySlot);
    }

    if (!NT_SUCCESS(ApmCall(Low, &Regs)))
    {
        ApmInvalidateStatus(Status);
        return;
    }

    AcLine = Regs.Bx >> 8;
    Battery = Regs.Bx & 0xFF;
    Flags = Regs.Cx >> 8;
    Percent = Regs.Cx & 0xFF;

    /* APM 1.0 has no flag byte; 0xFF means the flags are unknown. */
    FlagsKnown = (Version >= 0x0101 && Flags != APM_BATTERY_UNKNOWN);
    if (!FlagsKnown)
        Flags = 0;

    /* Explicit absence wins over stale percentage or charging flags. */
    if ((Version >= 0x0102 && Battery == APM_BATTERY_ABSENT) ||
        (FlagsKnown && (Flags & APM_BATTERY_FLAG_ABSENT)))
    {
        Status->BatteryPresent = FALSE;
    }
    else if (FlagsKnown || Battery <= APM_BATTERY_CHARGING || Percent <= 100)
    {
        Status->BatteryPresent = TRUE;
    }
    else
    {
        /* Unknown is not a physical removal. Preserve the last battery tag. */
        ApmInvalidateStatus(Status);
        return;
    }

    Status->Valid = TRUE;
    Status->AcOnline = (AcLine == APM_AC_ONLINE);
    Status->Charging = Status->BatteryPresent &&
                       (Battery == APM_BATTERY_CHARGING ||
                        (Flags & APM_BATTERY_FLAG_CHARGING));
    Status->Discharging = Status->BatteryPresent && !Status->Charging &&
                          (AcLine == APM_AC_OFFLINE || AcLine == APM_AC_BACKUP);
    Status->Critical = Status->BatteryPresent &&
                       (Battery == APM_BATTERY_CRITICAL ||
                        (Flags & APM_BATTERY_FLAG_CRITICAL));
    Status->Percent = (Status->BatteryPresent && Percent <= 100) ?
                      Percent : BATTERY_UNKNOWN_CAPACITY;

    Status->SecondsRemaining = BATTERY_UNKNOWN_TIME;
    if (Status->Discharging && Version >= 0x0101 && Regs.Dx != 0xFFFF)
        Status->SecondsRemaining = (Regs.Dx & 0x7FFF) * ((Regs.Dx & 0x8000) ? 60 : 1);

    if (Status->BatteryPresent && !WasPresent)
    {
        if (++Status->BatteryTag == BATTERY_TAG_INVALID)
            ++Status->BatteryTag;
    }
}

/* Publishes a new status to the battery PDO, and tells its driver if anything changed */
static
VOID
ApmPublishStatus(
    _In_ PNTAPM_PDO Pdo,
    _In_ const NTAPM_POWER_STATUS *Status)
{
    KIRQL Irql;
    BOOLEAN Changed;

    KeWaitForSingleObject(&Pdo->CallbackMutex, Executive, KernelMode, FALSE, NULL);
    if (!Pdo->Removed)
    {
        KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
        Changed = !RtlEqualMemory(&Pdo->Status, Status, sizeof(*Status));
        Pdo->Status = *Status;
        KeReleaseSpinLock(&Pdo->StatusLock, Irql);

        if (Changed && Pdo->Callback)
            Pdo->Callback(Pdo->CallbackContext);
    }
    KeReleaseMutex(&Pdo->CallbackMutex, FALSE);
}

/*
 * Probe every numbered slot before exposing individual PDOs. Old or incomplete
 * firmware falls back to the aggregate battery; never enumerate both forms.
 */
static
ULONG
ApmDiscoverBatterySlots(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version)
{
    APM_REGS Regs = { APM_GET_CAPABILITIES, 0, 0, 0, 0, 0 };
    NTAPM_POWER_STATUS Probe;
    ULONG Count, Slot;

    if (Version < 0x0102 || !NT_SUCCESS(ApmCall(Low, &Regs)))
        return 0;

    Count = Regs.Bx & 0xFF;
    if (!Count || Count > NTAPM_MAX_BATTERIES)
        return 0;

    for (Slot = 1; Slot <= Count; ++Slot)
    {
        RtlZeroMemory(&Probe, sizeof(Probe));
        ApmQueryStatus(Low, Version, Slot, &Probe);
        if (!Probe.Valid)
            return 0;
    }
    return Count;
}

/* All battery samples are taken on the one firmware worker, never on an IRP. */
static
VOID
ApmRefreshBatteries(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _In_ BOOLEAN ResetIdentity,
    _In_ BOOLEAN Invalidate)
{
    ULONG Index;

    for (Index = 0; Index < Fdo->ChildCount; ++Index)
    {
        PNTAPM_PDO Pdo = Fdo->ChildPdos[Index]->DeviceExtension;
        NTAPM_POWER_STATUS Current;
        KIRQL Irql;

        KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
        Current = Pdo->Status;
        KeReleaseSpinLock(&Pdo->StatusLock, Irql);

        if (ResetIdentity)
            Current.BatteryPresent = FALSE;
        if (Invalidate)
            ApmInvalidateStatus(&Current);
        else
            ApmQueryStatus(Low, Version, Pdo->BatterySlot, &Current);

        ApmPublishStatus(Pdo, &Current);
    }
}

typedef struct _APM_PENDING_SLEEP
{
    BOOLEAN Pending;
    BOOLEAN FirmwareAccepted;
} APM_PENDING_SLEEP;

typedef struct _APM_EVENT_MONITOR
{
    ULONG Failures;
    ULONG ReconnectPolls;
    ULONG ManagementPolls;
    BOOLEAN RecoverManagement;
    BOOLEAN RecoverConnection;
    BOOLEAN ConnectionLost;
} APM_EVENT_MONITOR;

typedef struct _APM_RESUME_TRACKER
{
    ULONG ExpectedPolls;
    BOOLEAN CriticalSuspendSeen;
    BOOLEAN TimeUpdatePending;
} APM_RESUME_TRACKER;

/*
 * The normal NT-coordinated transition already reconciles the RTC. A BIOS
 * may instead resume without that transition, or explicitly request a clock
 * update. Treat these notifications as advisory, not as proof devices slept.
 */
static
VOID
ApmNoteResume(
    _Inout_ APM_RESUME_TRACKER *Resume,
    _In_ USHORT Event)
{
    if (Event == APM_EVENT_CRITICAL_SUSPEND)
    {
        Resume->CriticalSuspendSeen = TRUE;
        Resume->ExpectedPolls = 0;
        return;
    }

    if (Event == APM_EVENT_UPDATE_TIME)
    {
        if (!Resume->ExpectedPolls || Resume->CriticalSuspendSeen)
            Resume->TimeUpdatePending = TRUE;
        return;
    }

    if (!Resume->ExpectedPolls || Resume->CriticalSuspendSeen ||
        Event == APM_EVENT_CRITICAL_RESUME)
    {
        Resume->TimeUpdatePending = TRUE;
        DPRINT1("APM: unsolicited or critical resume; requesting RTC reconciliation\n");
    }
    Resume->ExpectedPolls = 0;
    Resume->CriticalSuspendSeen = FALSE;
}

static
VOID
ApmServiceTimeUpdate(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_RESUME_TRACKER *Resume)
{
    NTSTATUS Status;

    if (!Resume->TimeUpdatePending)
        return;

    Status = PoQueueLegacyTimeUpdate(Fdo->Self);
    if (Status == STATUS_DEVICE_BUSY || Status == STATUS_INSUFFICIENT_RESOURCES)
        return; /* Retry when the current power action has completed. */

    Resume->TimeUpdatePending = FALSE;
    if (!NT_SUCCESS(Status))
        DPRINT1("APM: time update not queued: 0x%08lx\n", Status);
}

/*
 * The BIOS owns a pending request until SET POWER STATE accepts or rejects
 * it. APM 1.2 asks us to report "last request processing" while NT performs
 * its potentially lengthy application and device queries. Polling this
 * kernel request never waits on the power manager or its provider mutex.
 */
static
BOOLEAN
ApmServiceSleepRequest(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_PENDING_SLEEP *Sleep,
    _In_ BOOLEAN Connected)
{
    NTSTATUS Status;

    if (!Sleep->Pending)
        return FALSE;

    Status = PoPollLegacySleep(Fdo->Self);
    if (Status == STATUS_PENDING)
    {
        if (Connected && !Sleep->FirmwareAccepted)
            ApmSimpleCall(Low, APM_SET_POWER_STATE, APM_ALL_DEVICES,
                          APM_STATE_PROCESSING);
        return FALSE;
    }

    if (!NT_SUCCESS(Status))
        DPRINT1("APM firmware sleep request failed: 0x%08lx\n", Status);

    /*
     * A failed D0 restoration or resume notification is not a BIOS veto:
     * if firmware already accepted the sleep, do not reject it afterward.
     */
    if (Connected && !Sleep->FirmwareAccepted)
        ApmSimpleCall(Low, APM_SET_POWER_STATE, APM_ALL_DEVICES,
                      APM_STATE_REJECTED);

    Sleep->Pending = FALSE;
    Sleep->FirmwareAccepted = FALSE;
    return TRUE;
}

static
VOID
ApmRefreshSleepCapabilities(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version);

/* An explicit BIOS AH=03h means we no longer own a usable connection. */
static
VOID
ApmMarkConnectionLost(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ APM_EVENT_MONITOR *Monitor)
{
    if (Monitor->ConnectionLost)
        return;

    Low->ConnectionLost = TRUE;
    Monitor->ConnectionLost = TRUE;
    Monitor->ReconnectPolls = 0;
    Monitor->ManagementPolls = 0;
    Fdo->ManagementReady = FALSE;
    Fdo->EventPollingHealthy = FALSE;
    ApmSuppressWakeRequests(Fdo);
    ApmRefreshSleepCapabilities(Fdo, Low, Version);
    DPRINT1("APM: firmware connection lost\n");
}

/*
 * APM 1.x GET EVENT normally ends with AH=80h. Neither transport failure
 * nor another BIOS error is equivalent to an empty queue. Withdraw sleep
 * capabilities immediately; battery polling and final power-off continue.
 * Explicit connection loss is latched; only an opt-in reconnect can clear it.
 */
static
VOID
ApmRecordEventResult(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ APM_EVENT_MONITOR *Monitor,
    _In_ NTSTATUS Status,
    _In_ USHORT BiosError)
{
    if (NT_SUCCESS(Status) ||
        (Status == STATUS_NO_MORE_ENTRIES && BiosError == APM_ERROR_NO_EVENTS))
    {
        if (!Fdo->EventPollingHealthy)
        {
            if (Monitor->Failures)
                DPRINT1("APM: BIOS event polling restored\n");
            Fdo->EventPollingHealthy = TRUE;
            ApmRefreshSleepCapabilities(Fdo, Low, Version);
        }
        Monitor->Failures = 0;
        return;
    }

    if (BiosError == APM_ERROR_NOT_CONNECTED)
    {
        ApmMarkConnectionLost(Fdo, Low, Version, Monitor);
        return;
    }

    if (Fdo->EventPollingHealthy || !Monitor->Failures)
    {
        DPRINT1("APM: GET EVENT failed: status 0x%08lx, BIOS error 0x%03x\n",
                Status, BiosError);
        Fdo->EventPollingHealthy = FALSE;
        ApmRefreshSleepCapabilities(Fdo, Low, Version);
    }

    if (Monitor->Failures < RECOVERY_INTERVAL)
        ++Monitor->Failures;
}

/*
 * Observe explicit firmware errors from every operation, not only GET EVENT.
 * Wait-wake completion is left to the normal worker loop.
 */
static
VOID
ApmObserveFirmwareFault(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ APM_EVENT_MONITOR *Monitor)
{
    if (Low->ConnectionLost)
    {
        ApmMarkConnectionLost(Fdo, Low, Version, Monitor);
        return;
    }

    if (Low->ManagementError != APM_ERROR_NONE && Fdo->ManagementReady)
    {
        Fdo->ManagementReady = FALSE;
        ApmSuppressWakeRequests(Fdo);
        ApmRefreshSleepCapabilities(Fdo, Low, Version);
    }
}

/* Count worker ticks, not individual events in a continuously full queue. */
static
VOID
ApmRecoverManagement(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ APM_EVENT_MONITOR *Monitor,
    _In_ BOOLEAN SleepPending)
{
    NTSTATUS Status;

    if (Low->ConnectionLost || Low->ManagementError == APM_ERROR_NONE)
    {
        Monitor->ManagementPolls = 0;
        return;
    }

    if (!Monitor->RecoverManagement || SleepPending)
        return;

    if (++Monitor->ManagementPolls < RECOVERY_INTERVAL)
        return;

    Monitor->ManagementPolls = 0;
    if (Low->ManagementError == APM_ERROR_DISABLED)
        Status = ApmEnableManagement(Low, Version);
    else if (Low->ManagementError == APM_ERROR_NOT_ENGAGED && Version >= 0x0101)
        Status = ApmSimpleCall(Low, APM_ENGAGE, APM_ALL_DEVICES, 1);
    else
        return;

    if (NT_SUCCESS(Status))
        Low->ManagementError = APM_ERROR_NONE;
    Fdo->ManagementReady = NT_SUCCESS(Status);
    Fdo->EventPollingHealthy = FALSE;
    ApmObserveFirmwareFault(Fdo, Low, Version, Monitor);
    ApmRefreshSleepCapabilities(Fdo, Low, Version);
    DPRINT1("APM: firmware management recovery: 0x%08lx\n", Status);
}

/*
 * The worker owns recovery and version changes. No protocol calls are sent
 * on a lost connection except a fresh installation check and connect attempt.
 * Never disconnect an existing connection to force the recovery to succeed.
 */
static
BOOLEAN
ApmTryReconnect(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ PUSHORT Version,
    _Inout_ APM_EVENT_MONITOR *Monitor,
    _In_ BOOLEAN SleepPending)
{
    USHORT NewVersion;
    BOOLEAN Ready;
    NTSTATUS Status;

    if (!Monitor->ConnectionLost)
        return TRUE;

    if (!Monitor->RecoverConnection || SleepPending)
        return FALSE;

    if (++Monitor->ReconnectPolls < RECOVERY_INTERVAL)
        return FALSE;

    Monitor->ReconnectPolls = 0;
    Status = ApmConnect(Low, FALSE, &NewVersion, &Ready);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("APM: reconnect failed: 0x%08lx\n", Status);
        return FALSE;
    }

    *Version = NewVersion;
    Fdo->ManagementReady = Ready;
    Fdo->EventPollingHealthy = FALSE;
    Monitor->ConnectionLost = FALSE;
    Monitor->Failures = 0;
    Monitor->ManagementPolls = 0;
    DPRINT1("APM: reconnected, negotiated version 0x%04x\n", NewVersion);
    /* No sleep capabilities until the new connection passes GET EVENT. */
    return TRUE;
}

/* Drains the BIOS event queue. Returns TRUE if the power status should be read again. */
static
BOOLEAN
ApmHandleEvents(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ APM_PENDING_SLEEP *Sleep,
    _Inout_ APM_RESUME_TRACKER *Resume,
    _Inout_ APM_EVENT_MONITOR *Monitor,
    _Inout_ APM_SWITCH_POLICY *TimerPolicy,
    _Inout_ APM_SWITCH_POLICY *RingPolicy)
{
    BOOLEAN Refresh = FALSE;
    ULONG i;

    for (i = 0; i < MAX_EVENTS; i++)
    {
        APM_REGS Regs = { APM_GET_EVENT, 0, 0, 0, 0, 0 };
        USHORT BiosError;
        NTSTATUS Status;
        BOOLEAN WasHealthy = Fdo->EventPollingHealthy;

        Status = ApmCallEx(Low, &Regs, &BiosError);
        ApmRecordEventResult(Fdo, Low, Version, Monitor, Status, BiosError);
        ApmObserveFirmwareFault(Fdo, Low, Version, Monitor);
        if (!WasHealthy && Fdo->EventPollingHealthy)
        {
            ApmApplyFirmwarePolicies(Low, Version, Fdo->ManagementReady,
                                     TimerPolicy, RingPolicy);
            Refresh = TRUE;
        }

        ApmObserveFirmwareFault(Fdo, Low, Version, Monitor);
        if (Monitor->ConnectionLost)
            return TRUE;

        if (!NT_SUCCESS(Status))
            break;

        switch (Regs.Bx)
        {
            case APM_EVENT_STANDBY_REQUEST:
            case APM_EVENT_SUSPEND_REQUEST:
            case APM_EVENT_USER_STANDBY:
            case APM_EVENT_USER_SUSPEND:
            {
                SYSTEM_POWER_STATE State;
                ULONG Capability;
                Status = STATUS_NOT_SUPPORTED;

                /* Duplicate notifications refer to the outstanding BIOS request. */
                if (Sleep->Pending)
                    return Refresh;

                if (Regs.Bx == APM_EVENT_STANDBY_REQUEST ||
                    Regs.Bx == APM_EVENT_USER_STANDBY)
                {
                    State = PowerSystemSleeping1;
                    Capability = NTAPM_CAP_STANDBY;
                }
                else
                {
                    State = PowerSystemSleeping2;
                    Capability = NTAPM_CAP_SUSPEND;
                }

                if (Version >= 0x0102 && (Fdo->SleepCapabilities & Capability))
                    Status = PoQueueLegacySleep(Fdo->Self, State);

                if (NT_SUCCESS(Status))
                {
                    Sleep->Pending = TRUE;
                    Sleep->FirmwareAccepted = FALSE;
                    ApmSimpleCall(Low, APM_SET_POWER_STATE, APM_ALL_DEVICES,
                                  APM_STATE_PROCESSING);
                    ApmObserveFirmwareFault(Fdo, Low, Version, Monitor);
                    /* Yield to the power manager's preparation request. */
                    return Refresh || Monitor->ConnectionLost;
                }

                /* No policy approval, unsupported sleep, or another power action. */
                if (Version >= 0x0101)
                    ApmSimpleCall(Low, APM_SET_POWER_STATE, APM_ALL_DEVICES,
                                  APM_STATE_REJECTED);
                break;
            }

            case APM_EVENT_CRITICAL_SUSPEND:
                /*
                 * Firmware may suspend without waiting for policy approval.
                 * Do not pretend we can veto it or start a second transition.
                 */
                DPRINT1("APM: critical suspend notification\n");
                ApmNoteResume(Resume, Regs.Bx);
                Refresh = TRUE;
                break;

            case APM_EVENT_UPDATE_TIME:
                ApmNoteResume(Resume, Regs.Bx);
                break;

            case APM_EVENT_CRITICAL_RESUME:
            case APM_EVENT_NORMAL_RESUME:
            case APM_EVENT_STANDBY_RESUME:
            case APM_EVENT_CAPABILITIES_CHANGE:
                if (Regs.Bx != APM_EVENT_CAPABILITIES_CHANGE)
                    ApmNoteResume(Resume, Regs.Bx);
                ApmApplyFirmwarePolicies(Low, Version, Fdo->ManagementReady,
                                     TimerPolicy, RingPolicy);

                /*
                 * Update before consuming another queued sleep request.
                 * Firmware can gain or lose global states at runtime.
                 */
                ApmRefreshSleepCapabilities(Fdo, Low, Version);
                Refresh = TRUE;
                break;

            case APM_EVENT_BATTERY_LOW:
            case APM_EVENT_STATUS_CHANGE:
                Refresh = TRUE;
                break;
        }

        ApmObserveFirmwareFault(Fdo, Low, Version, Monitor);
        if (Monitor->ConnectionLost)
            return TRUE;
    }

    return Refresh;
}

/* Parse one policy snapshot before the worker can issue firmware calls. */
static const NTAPM_POLICY_DEFINITION ApmPolicyDefinitions[NtApmPolicyCount] =
{
    NTAPM_POLICY_TABLE(NTAPM_POLICY_ENTRY)
};

static
NTSTATUS
ApmLoadPolicy(
    _Out_ ULONG Values[NtApmPolicyCount])
{
    UNICODE_STRING Path = RTL_CONSTANT_STRING(NTAPM_NATIVE_PARAMETERS_KEY);
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;
    ULONG Index, Length, Value;
    ULONG Buffer[(sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG) +
                  sizeof(ULONG) - 1) / sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Buffer;
    NTSTATUS Status;

    for (Index = 0; Index < NtApmPolicyCount; ++Index)
        Values[Index] = ApmPolicyDefinitions[Index].DefaultValue;

    InitializeObjectAttributes(&Attributes, &Path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        return Status;

    for (Index = 0; Index < NtApmPolicyCount; ++Index)
    {
        RtlInitUnicodeString(&Name, ApmPolicyDefinitions[Index].Name);
        Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation,
                                 Info, sizeof(Buffer), &Length);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
            continue;

        if (Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW)
        {
            Values[Index] = 0;
            continue;
        }

        if (!NT_SUCCESS(Status))
        {
            ZwClose(Key);
            return Status;
        }

        Value = 0;
        if (Info->Type == REG_DWORD && Info->DataLength == sizeof(Value) &&
            Length >= FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(Value))
        {
            RtlCopyMemory(&Value, Info->Data, sizeof(Value));
        }
        Values[Index] = NtApmNormalizePolicyValue(Value,
                                                  ApmPolicyDefinitions[Index].MaximumValue);
    }

    ZwClose(Key);
    return STATUS_SUCCESS;
}

static
ULONG
ApmQuerySleepCapabilities(
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _In_ ULONG AlarmSeconds)
{
    APM_REGS Regs = { APM_GET_CAPABILITIES, 0, 0, 0, 0, 0 };
    ULONG Capabilities = 0;

    /* Earlier APM BIOS versions cannot report these capabilities reliably. */
    if (Version < 0x0102 || !NT_SUCCESS(ApmCall(Low, &Regs)))
    {
        return 0;
    }

    if (Regs.Cx & APM_CAP_GLOBAL_STANDBY)
        Capabilities |= NTAPM_CAP_STANDBY;
    if (Regs.Cx & APM_CAP_GLOBAL_SUSPEND)
        Capabilities |= NTAPM_CAP_SUSPEND;

    if (AlarmSeconds && (Capabilities & NTAPM_CAP_STANDBY) &&
        (Regs.Cx & APM_CAP_STANDBY_TIMER))
        Capabilities |= NTAPM_CAP_RTC_STANDBY;
    if (AlarmSeconds && (Capabilities & NTAPM_CAP_SUSPEND) &&
        (Regs.Cx & APM_CAP_SUSPEND_TIMER))
        Capabilities |= NTAPM_CAP_RTC_SUSPEND;

    return Capabilities;
}

/*
 * The opt-in is sampled at start. Refresh the live firmware mask on the BIOS
 * thread, and fail closed if GET CAPABILITIES fails; the next refresh retries.
 * A zero mask is not an unregister, so PowerSystemWorking can still release
 * a polling hold after a state disappears during a transition.
 */
static
VOID
ApmRefreshSleepCapabilities(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _In_ USHORT Version)
{
    ULONG Capabilities = 0;
    NTSTATUS Status;

    if (!Fdo->SleepPolicyEnabled && !Fdo->HibernationPolicyEnabled)
        return;

    if (!Low->ConnectionLost && Low->ManagementError == APM_ERROR_NONE &&
        Fdo->EventPollingHealthy && Fdo->ManagementReady)
    {
        if (Fdo->SleepPolicyEnabled)
            Capabilities = ApmQuerySleepCapabilities(Low, Version, Fdo->ResumeAlarmSeconds);

        /* APM power-off, not BIOS suspend, is the final S4 operation. */
        if (!Low->ConnectionLost && Low->ManagementError == APM_ERROR_NONE &&
            Fdo->HibernationPolicyEnabled && Version >= 0x0100)
            Capabilities |= NTAPM_CAP_HIBERNATE;
    }
    Status = PoUpdateLegacySleepCapabilities(Fdo->Self, Capabilities);
    Fdo->SleepCapabilities = NT_SUCCESS(Status) ? Capabilities : 0;
}

/* All firmware requests execute on the worker that owns the mappings. */
static
NTSTATUS
NTAPI
ApmRequestPowerState(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG Operation)
{
    PNTAPM_FDO Fdo = DeviceObject->DeviceExtension;
    PVOID Events[2];
    NTSTATUS Status;

    PAGED_CODE();
    /* Registration prevents ApmStop from releasing the thread reference. */
    if (!Fdo->Thread)
        return STATUS_DEVICE_NOT_CONNECTED;

    Events[0] = &Fdo->PowerOffComplete;
    Events[1] = Fdo->Thread;
    KeClearEvent(&Fdo->PowerOffComplete);
    Fdo->RequestedPowerState = Operation;
    KeSetEvent(&Fdo->PowerOffEvent, IO_NO_INCREMENT, FALSE);
    Status = KeWaitForMultipleObjects(RTL_NUMBER_OF(Events),
                                      Events, WaitAny, Executive,
                                      KernelMode, FALSE, NULL, NULL);
    if (Status == STATUS_WAIT_0)
        return Fdo->PowerOffStatus;

    return STATUS_DEVICE_NOT_CONNECTED;
}

static
NTSTATUS
NTAPI
ApmPowerOff(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return ApmRequestPowerState(DeviceObject, PowerSystemShutdown);
}

/* Existing kernel export; counts are cumulative scheduler clock ticks. */
NTKERNELAPI
VOID
NTAPI
ExGetCurrentProcessorCounts(
    _Out_ PULONG IdleTime,
    _Out_ PULONG KernelAndUserTime,
    _Out_ PULONG ProcessorNumber);

typedef struct _APM_IDLE_SAMPLE
{
    ULONG Idle;
    ULONG Total;
    BOOLEAN Valid;
} APM_IDLE_SAMPLE;

/*
 * Advisory CPU-idle notification from the PASSIVE_LEVEL firmware owner,
 * never from the scheduler idle thread. Slow-clock BIOSes cannot be used
 * here: they require a busy notification before arbitrary work resumes.
 */
static
VOID
ApmServiceCpuIdle(
    _In_ PNTAPM_FDO Fdo,
    _Inout_ APM_LOW_MEMORY *Low,
    _Inout_ APM_IDLE_SAMPLE *Sample,
    _In_ BOOLEAN SleepPending)
{
    ULONG Idle, Total, Processor, IdleDelta, TotalDelta;
    NTSTATUS IdleStatus, BusyStatus = STATUS_DEVICE_NOT_CONNECTED;

    if (!Fdo->Policy[NtApmCpuIdleHints] || SleepPending ||
        Low->ConnectionLost || Low->IdleHintsFailed ||
        (Low->InstallationFlags & APM_INSTALL_IDLE_SLOWS) ||
        !Fdo->ManagementReady || !Fdo->EventPollingHealthy ||
        Low->ManagementError != APM_ERROR_NONE)
    {
        Sample->Valid = FALSE;
        return;
    }

    ExGetCurrentProcessorCounts(&Idle, &Total, &Processor);
    IdleDelta = Idle - Sample->Idle;
    TotalDelta = Total - Sample->Total;
    Sample->Idle = Idle;
    Sample->Total = Total;
    if (!Sample->Valid || Processor != 0)
    {
        Sample->Valid = (Processor == 0);
        return;
    }

    /* Require a substantial sample with at least 90 percent idle ticks. */
    if (TotalDelta < 16 || IdleDelta > TotalDelta ||
        (ULONGLONG)IdleDelta * 10 < (ULONGLONG)TotalDelta * 9)
        return;

    IdleStatus = ApmSimpleCall(Low, APM_CPU_IDLE, 0, 0);
    /* Pair even a failed idle call if the connection still exists. */
    if (!Low->ConnectionLost)
        BusyStatus = ApmSimpleCall(Low, APM_CPU_BUSY, 0, 0);

    if (!NT_SUCCESS(IdleStatus) || !NT_SUCCESS(BusyStatus))
    {
        Low->IdleHintsFailed = TRUE;
        Sample->Valid = FALSE;
        DPRINT1("APM: CPU idle/busy hints disabled for this connection\n");
    }
}

/* Publish only cached information; the query path never invokes the BIOS. */
static
VOID
ApmPublishPlatformStatus(
    _In_ PNTAPM_FDO Fdo,
    _In_ USHORT Version,
    _In_ BOOLEAN Connected,
    _In_ BOOLEAN Paused,
    _In_ BOOLEAN AlarmOwned)
{
    KIRQL Irql;
    ULONG Flags = 0;

    if (Connected)
    {
        Flags |= NTAPM_STATUS_CONNECTED;
        if (Fdo->ManagementReady)
            Flags |= NTAPM_STATUS_MANAGEMENT;
        if (Fdo->EventPollingHealthy)
            Flags |= NTAPM_STATUS_EVENTS;
    }
    if (Paused)
        Flags |= NTAPM_STATUS_PAUSED;
    if (AlarmOwned)
        Flags |= NTAPM_STATUS_ALARM_OWNED;

    KeAcquireSpinLock(&Fdo->PlatformLock, &Irql);
    Fdo->PlatformStatus.Flags =
        (Fdo->PlatformStatus.Flags & (NTAPM_STATUS_STARTED | NTAPM_STATUS_POWER_OFF)) | Flags;
    Fdo->PlatformStatus.FirmwareVersion = Connected ? Version : 0;
    Fdo->PlatformStatus.Capabilities = Connected ? Fdo->SleepCapabilities : 0;
    Fdo->PlatformStatus.BatteryPdoCount = Fdo->ChildCount;
    KeReleaseSpinLock(&Fdo->PlatformLock, Irql);
}

static
VOID
NTAPI
ApmThread(
    _In_ PVOID Context)
{
    PNTAPM_FDO Fdo = Context;
    APM_LOW_MEMORY Low;
    LARGE_INTEGER Interval;
    USHORT Version = 0;
    ULONG Seconds = 0;
    ULONG CapabilitySeconds = REFRESH_INTERVAL;
    NTSTATUS Status, WaitStatus;
    PVOID Events[2];
    BOOLEAN PollingPaused = FALSE;
    BOOLEAN HibernationPaused = FALSE;
    BOOLEAN ManagementReady = FALSE;
    APM_PENDING_SLEEP Sleep = {FALSE, FALSE};
    APM_RESUME_TRACKER Resume = {0, FALSE, FALSE};
    APM_EVENT_MONITOR Monitor = {0};
    APM_ALARM Alarm = {0};
    APM_IDLE_SAMPLE IdleSample = {0};
    ULONG WakeCompletionGeneration = 0;
    APM_SWITCH_POLICY TimerPolicy = {FALSE, FALSE, FALSE, FALSE};
    APM_SWITCH_POLICY RingPolicy = {FALSE, FALSE, FALSE, FALSE};
    BOOLEAN RefreshPolicies = FALSE;

    Events[0] = &Fdo->StopEvent;
    Events[1] = &Fdo->PowerOffEvent;

    Status = ApmMapLowMemory(&Low);
    if (NT_SUCCESS(Status))
    {
        Status = ApmConnect(&Low, TRUE, &Version, &ManagementReady);
        if (NT_SUCCESS(Status))
        {
            ULONG IndividualCount = 0;

            if (!Fdo->ChildCount && Fdo->Policy[NtApmIndividualBatteries])
                IndividualCount = ApmDiscoverBatterySlots(&Low, Version);

            Status = ApmCreateBatteryChildren(Fdo,
                                             IndividualCount ? IndividualCount : 1,
                                             IndividualCount != 0);
            if (!NT_SUCCESS(Status) && IndividualCount)
            {
                /* Partial slot enumeration was rolled back by the bus. */
                ApmLogError(Fdo->Self, Status, 4);
                Status = ApmCreateBatteryChildren(Fdo, 1, FALSE);
            }
            if (!NT_SUCCESS(Status))
                ApmSimpleCall(&Low, APM_DISCONNECT, 0, 0);
        }
        if (NT_SUCCESS(Status))
        {
            Fdo->ManagementReady = ManagementReady;
            /* Preserve requested policy across firmware readiness and version changes. */
            Monitor.RecoverConnection = (Fdo->Policy[NtApmRecoverConnection] != 0);
            Monitor.RecoverManagement = (Fdo->Policy[NtApmRecoverManagement] != 0);
            TimerPolicy.Requested = (Fdo->Policy[NtApmDisableSleepTimer] != 0);
            RingPolicy.Requested = (Fdo->Policy[NtApmWakeOnRing] != 0);
            ApmApplyFirmwarePolicies(&Low, Version, Fdo->ManagementReady,
                                     &TimerPolicy, &RingPolicy);
            ApmRefreshBatteries(Fdo, &Low, Version, TRUE, FALSE);
            ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);
        }
    }

    ApmPublishPlatformStatus(Fdo, Version,
                             NT_SUCCESS(Status) && !Low.ConnectionLost && !Monitor.ConnectionLost,
                             FALSE, FALSE);
    Fdo->StartStatus = Status;
    KeSetEvent(&Fdo->StartedEvent, IO_NO_INCREMENT, FALSE);

    if (NT_SUCCESS(Status))
    {
        /* The specification asks for events to be polled at least once a second */
        Interval.QuadPart = -10000000LL;
        for (;;)
        {
            WaitStatus = KeWaitForMultipleObjects(RTL_NUMBER_OF(Events),
                                                  Events, WaitAny, Executive,
                                                  KernelMode, FALSE, &Interval, NULL);
            if (WaitStatus == STATUS_WAIT_0)
                break;

            if (WaitStatus == STATUS_WAIT_1)
            {
                APM_REGS Regs = { APM_SET_POWER_STATE, APM_ALL_DEVICES, 0, 0, 0, 0 };
                USHORT BiosError;
                ULONG Operation = Fdo->RequestedPowerState & ~NTAPM_OP_NO_WAKE;

                IdleSample.Valid = FALSE;
                KeClearEvent(&Fdo->PowerOffEvent);
                ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);
                switch (Operation)
                {
                    case PowerSystemUnspecified:
                        /* Check once more while devices are still working. */
                        ApmRefreshSleepCapabilities(Fdo, &Low, Version);
                        if (PollingPaused || Monitor.ConnectionLost ||
                            !(Fdo->SleepCapabilities & (NTAPM_CAP_STANDBY | NTAPM_CAP_SUSPEND)))
                        {
                            Status = STATUS_NOT_SUPPORTED;
                            break;
                        }
                        ApmSuppressWakeRequests(Fdo);
                        PollingPaused = TRUE;
                        Status = STATUS_SUCCESS;
                        break;

                    case PowerSystemSleeping1:
                    case PowerSystemSleeping2:
                        if (!PollingPaused || HibernationPaused || Monitor.ConnectionLost ||
                            !(Fdo->SleepCapabilities &
                              (Operation == PowerSystemSleeping1 ?
                               NTAPM_CAP_STANDBY : NTAPM_CAP_SUSPEND)))
                        {
                            Status = STATUS_NOT_SUPPORTED;
                            break;
                        }

                        if (Alarm.Owned)
                        {
                            Status = STATUS_DEVICE_BUSY;
                            break;
                        }

                        if (Fdo->ResumeAlarmSeconds &&
                            !(Fdo->RequestedPowerState & NTAPM_OP_NO_WAKE))
                        {
                            Status = ApmArmAlarm(Fdo, &Low, (SYSTEM_POWER_STATE)Operation,
                                                 &Alarm);
                            if (!NT_SUCCESS(Status))
                                break;
                        }

                        Regs.Cx = Operation == PowerSystemSleeping1 ?
                                  APM_STATE_STANDBY : APM_STATE_SUSPEND;
                        Status = ApmCallEx(&Low, &Regs, &BiosError);
                        if (BiosError == APM_ERROR_NOT_CONNECTED)
                            ApmMarkConnectionLost(Fdo, &Low, Version, &Monitor);
                        if (NT_SUCCESS(Status))
                        {
                            if (Sleep.Pending)
                                Sleep.FirmwareAccepted = TRUE;
                            Resume.ExpectedPolls = RESUME_EVENT_POLLS;
                            Resume.CriticalSuspendSeen = FALSE;
                            Alarm.SleepReturned = Alarm.Owned;
                        }
                        /*
                         * Revalidate event access after every attempted firmware
                         * transition, including a BIOS error. Working is still
                         * permitted while the advertised sleep mask is zero.
                         */
                        Fdo->EventPollingHealthy = FALSE;
                        ApmRefreshSleepCapabilities(Fdo, &Low, Version);
                        /* Polling stays paused until NT has restored the device tree. */
                        break;

                    case NTAPM_OP_HIBER_PREPARE:
                        ApmRefreshSleepCapabilities(Fdo, &Low, Version);
                        if (!(Fdo->SleepCapabilities & NTAPM_CAP_HIBERNATE) ||
                            Sleep.Pending || PollingPaused || Monitor.ConnectionLost ||
                            Alarm.Owned)
                        {
                            Status = STATUS_DEVICE_NOT_READY;
                            break;
                        }

                        ApmSuppressWakeRequests(Fdo);
                        HibernationPaused = TRUE;
                        PollingPaused = TRUE;
                        Status = STATUS_SUCCESS;
                        break;

                    case PowerSystemHibernate:
                        if (!HibernationPaused || !PollingPaused ||
                            !(Fdo->SleepCapabilities & NTAPM_CAP_HIBERNATE) ||
                            Monitor.ConnectionLost)
                        {
                            Status = STATUS_DEVICE_NOT_READY;
                            break;
                        }

                        Regs.Cx = APM_STATE_OFF;
                        Status = ApmCallEx(&Low, &Regs, &BiosError);
                        if (BiosError == APM_ERROR_NOT_CONNECTED)
                            ApmMarkConnectionLost(Fdo, &Low, Version, &Monitor);
                        if (NT_SUCCESS(Status))
                            Status = STATUS_UNSUCCESSFUL;
                        break;

                    case NTAPM_OP_HIBER_RESUME:
                    {
                        USHORT NewVersion;
                        BOOLEAN Ready;

                        if (!HibernationPaused)
                        {
                            Status = STATUS_INVALID_DEVICE_STATE;
                            break;
                        }

                        /*
                         * Memory was restored after a cold boot. The saved
                         * connection cannot be assumed to survive that boot.
                         * Reacquire it just as on initial driver start.
                         */
                        ApmMarkConnectionLost(Fdo, &Low, Version, &Monitor);
                        Status = ApmConnect(&Low, TRUE, &NewVersion, &Ready);
                        if (NT_SUCCESS(Status))
                        {
                            Version = NewVersion;
                            Monitor.ConnectionLost = FALSE;
                            Monitor.Failures = 0;
                            Monitor.ManagementPolls = 0;
                            Monitor.ReconnectPolls = 0;
                            Fdo->ManagementReady = Ready;
                            if (!Ready)
                                Status = STATUS_DEVICE_NOT_READY;
                        }
                        RtlZeroMemory(&Resume, sizeof(Resume));
                        /* Release polling even when reconnect fails. */
                        HibernationPaused = FALSE;
                        PollingPaused = FALSE;
                        Seconds = REFRESH_INTERVAL;
                        CapabilitySeconds = REFRESH_INTERVAL;
                        RefreshPolicies = TRUE;
                        break;
                    }

                    case PowerSystemWorking:
                        if (Alarm.Owned)
                        {
                            LARGE_INTEGER Now;

                            KeQuerySystemTime(&Now);
                            if (Alarm.SleepReturned && Alarm.WakeGeneration &&
                                Now.QuadPart >= Alarm.Deadline.QuadPart)
                                WakeCompletionGeneration = Alarm.WakeGeneration;
                            Alarm.SleepReturned = FALSE;
                            if (!Monitor.ConnectionLost && Version >= 0x0102)
                                ApmDisarmAlarm(&Low, &Alarm);
                        }
                        HibernationPaused = FALSE;
                        PollingPaused = FALSE;
                        Seconds = REFRESH_INTERVAL;
                        CapabilitySeconds = REFRESH_INTERVAL;
                        RefreshPolicies = TRUE;
                        Status = STATUS_SUCCESS;
                        break;

                    case PowerSystemShutdown:
                        if (!Monitor.ConnectionLost && Version >= 0x0102)
                            ApmDisarmAlarm(&Low, &Alarm);
                        if (Monitor.ConnectionLost)
                        {
                            Status = STATUS_DEVICE_NOT_CONNECTED;
                            break;
                        }
                        Regs.Cx = APM_STATE_OFF;
                        Status = ApmCallEx(&Low, &Regs, &BiosError);
                        if (BiosError == APM_ERROR_NOT_CONNECTED)
                            ApmMarkConnectionLost(Fdo, &Low, Version, &Monitor);
                        /* Successful firmware power-off never returns. */
                        if (NT_SUCCESS(Status))
                            Status = STATUS_UNSUCCESSFUL;
                        break;

                    default:
                        Status = STATUS_NOT_SUPPORTED;
                        break;
                }

                ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);
                ApmPublishPlatformStatus(Fdo, Version,
                                         !Low.ConnectionLost && !Monitor.ConnectionLost,
                                         PollingPaused, Alarm.Owned);
                Fdo->PowerOffStatus = Status;
                KeSetEvent(&Fdo->PowerOffComplete, IO_NO_INCREMENT, FALSE);
                continue;
            }

            if (WaitStatus != STATUS_TIMEOUT)
                break;

            /*
             * Respond to a pending firmware request even while battery and
             * event polling are paused for the device transition.
             */
            ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);

            if (ApmServiceSleepRequest(Fdo, &Low, &Sleep, !Monitor.ConnectionLost))
                Seconds = REFRESH_INTERVAL;

            ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);

            if (PollingPaused)
            {
                IdleSample.Valid = FALSE;
                ApmPublishPlatformStatus(Fdo, Version, !Low.ConnectionLost && !Monitor.ConnectionLost,
                                         TRUE, Alarm.Owned);
                continue;
            }

            /*
             * The power manager has received PowerOffComplete by now.
             * Complete outside the synchronous provider callback, so a
             * client completion routine can safely issue power requests.
             */
            if (WakeCompletionGeneration)
            {
                ApmCompleteWake(Fdo, WakeCompletionGeneration, STATUS_SUCCESS);
                WakeCompletionGeneration = 0;
            }

            if (Monitor.ConnectionLost)
                IdleSample.Valid = FALSE;
            if (!ApmTryReconnect(Fdo, &Low, &Version, &Monitor, Sleep.Pending))
            {
                ApmPublishWakeMask(Fdo, 0, FALSE);
                /* Unknown readings are not evidence of physical battery removal. */
                ApmRefreshBatteries(Fdo, &Low, Version, FALSE, TRUE);
                ApmPublishPlatformStatus(Fdo, Version, FALSE, FALSE, Alarm.Owned);
                continue;
            }

            ApmRecoverManagement(Fdo, &Low, Version, &Monitor, Sleep.Pending);

            if (Alarm.Owned && Version >= 0x0102)
                ApmDisarmAlarm(&Low, &Alarm);

            /* Keep a deferred resume refresh until the connection is usable. */
            if (RefreshPolicies && Fdo->EventPollingHealthy &&
                Fdo->ManagementReady && !Low.ConnectionLost &&
                Low.ManagementError == APM_ERROR_NONE)
            {
                ApmApplyFirmwarePolicies(&Low, Version, TRUE, &TimerPolicy, &RingPolicy);
                RefreshPolicies = Low.ConnectionLost || Low.ManagementError != APM_ERROR_NONE;
            }

            if (++CapabilitySeconds >= REFRESH_INTERVAL)
            {
                ApmRefreshSleepCapabilities(Fdo, &Low, Version);
                CapabilitySeconds = 0;
            }

            if (ApmHandleEvents(Fdo, &Low, Version, &Sleep, &Resume,
                                &Monitor, &TimerPolicy, &RingPolicy) ||
                ++Seconds >= REFRESH_INTERVAL)
            {
                ApmRefreshBatteries(Fdo, &Low, Version, FALSE,
                                    Monitor.ConnectionLost);
                Seconds = 0;
            }

            ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);
            if (Low.ConnectionLost)
            {
                ApmRefreshBatteries(Fdo, &Low, Version, FALSE, TRUE);
            }

            ApmPublishWakeMask(Fdo,
                               Fdo->SleepCapabilities &
                               (NTAPM_CAP_RTC_STANDBY | NTAPM_CAP_RTC_SUSPEND),
                               FALSE);

            /* Give queued sleep requests priority over advisory clock work. */
            ApmServiceTimeUpdate(Fdo, &Resume);
            ApmServiceCpuIdle(Fdo, &Low, &IdleSample, Sleep.Pending || Alarm.Owned || Resume.ExpectedPolls != 0);
            ApmObserveFirmwareFault(Fdo, &Low, Version, &Monitor);
            ApmPublishPlatformStatus(Fdo, Version, !Low.ConnectionLost && !Monitor.ConnectionLost,
                                     FALSE, Alarm.Owned);
            if (Resume.ExpectedPolls)
                --Resume.ExpectedPolls;
        }

        if (Low.ConnectionLost)
            ApmMarkConnectionLost(Fdo, &Low, Version, &Monitor);
        ApmPublishWakeMask(Fdo, 0, TRUE);
        if (!Monitor.ConnectionLost && Version >= 0x0102)
            ApmDisarmAlarm(&Low, &Alarm);
        if (Alarm.Owned)
            DPRINT1("APM: could not verify timer cleanup before worker exit\n");

        /* Withdraw sleep states even if the thread exits before PnP stop. */
        if (Fdo->SleepPolicyEnabled || Fdo->HibernationPolicyEnabled)
            PoUpdateLegacySleepCapabilities(Fdo->Self, 0);

        /* If the thread exits unexpectedly, do not strand a shutdown caller. */
        Fdo->PowerOffStatus = STATUS_DEVICE_NOT_CONNECTED;
        KeSetEvent(&Fdo->PowerOffComplete, IO_NO_INCREMENT, FALSE);

        /* Do not leave a firmware request in processing state on stop. */
        if (!Monitor.ConnectionLost && Sleep.Pending && !Sleep.FirmwareAccepted)
            ApmSimpleCall(&Low, APM_SET_POWER_STATE, APM_ALL_DEVICES,
                          APM_STATE_REJECTED);

        /* Restore only a known setting, before releasing the BIOS connection. */
        if (!Monitor.ConnectionLost)
        {
            if (Version >= 0x0102)
            {
                ApmRestoreSwitchPolicy(&Low, &RingPolicy, APM_RESUME_ON_RING);
                ApmRestoreSwitchPolicy(&Low, &TimerPolicy, APM_TIMER_REQUESTS);
            }
            else if (RingPolicy.RestoreRequired || TimerPolicy.RestoreRequired)
            {
                DPRINT1("APM: downgraded protocol; original firmware switches could not be restored\n");
            }
            ApmSimpleCall(&Low, APM_DISCONNECT, 0, 0);
        }
        else if (RingPolicy.RestoreRequired || TimerPolicy.RestoreRequired)
        {
            DPRINT1("APM: connection lost; original firmware switches could not be restored\n");
        }

        /* Nothing refreshes the status from here on */
        ApmRefreshBatteries(Fdo, &Low, Version, FALSE, TRUE);
    }

    ApmPublishPlatformStatus(Fdo, 0, FALSE, FALSE, FALSE);
    ApmUnmapLowMemory(&Low);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Looks for a firmware bus key that the boot loader created with this identifier */
static
BOOLEAN
ApmHasFirmwareBus(
    _In_ PCWSTR Identifier)
{
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"Identifier");
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 64 * sizeof(WCHAR)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Buffer;
    UNICODE_STRING Wanted, Found, KeyName;
    OBJECT_ATTRIBUTES Attributes;
    WCHAR Path[128];
    HANDLE Key;
    ULONG i, Length;
    NTSTATUS Status;

    RtlInitUnicodeString(&Wanted, Identifier);

    for (i = 0; i < 16; i++)
    {
        RtlStringCbPrintfW(Path, sizeof(Path),
                           L"\\Registry\\Machine\\HARDWARE\\DESCRIPTION\\System\\"
                           L"MultifunctionAdapter\\%lu", i);
        RtlInitUnicodeString(&KeyName, Path);
        InitializeObjectAttributes(&Attributes, &KeyName,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

        if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes)))
            continue;

        Status = ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation,
                                 Info, sizeof(Buffer), &Length);
        ZwClose(Key);

        if (!NT_SUCCESS(Status) || Info->Type != REG_SZ || Info->DataLength < sizeof(WCHAR))
            continue;

        Found.Buffer = (PWCH)Info->Data;
        Found.Length = Found.MaximumLength = (USHORT)(Info->DataLength - sizeof(WCHAR));
        if (RtlEqualUnicodeString(&Found, &Wanted, TRUE))
            return TRUE;
    }

    return FALSE;
}

NTSTATUS
ApmStart(
    _In_ PNTAPM_FDO Fdo)
{
    KAFFINITY Processors = KeQueryActiveProcessors();
    HANDLE Thread;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    /* PnP serializes starts; do not launch a second BIOS worker. */
    if (Fdo->Thread)
        return STATUS_SUCCESS;

    /* APM is uniprocessor only, and must stay out of the way of ACPI */
    if (!Processors || (Processors & (Processors - 1)))
        return STATUS_NOT_SUPPORTED;

    if (ApmHasFirmwareBus(L"ACPI BIOS") || !ApmHasFirmwareBus(L"APM"))
        return STATUS_NOT_SUPPORTED;

    Status = ApmLoadPolicy(Fdo->Policy);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Fdo->Policy[NtApmEnabled])
    {
        /* Inactive bus: no BIOS connection, battery polling or power provider.
         * Existing PDOs from a PnP stop retain their identities until removal.
         * A reboot is required to apply a changed battery topology. */
        ApmPublishWakeMask(Fdo, 0, TRUE);
        Fdo->SleepPolicyEnabled = FALSE;
        Fdo->HibernationPolicyEnabled = FALSE;
        Fdo->ResumeAlarmSeconds = 0;
        Fdo->SleepCapabilities = 0;
        return STATUS_SUCCESS;
    }

    KeClearEvent(&Fdo->StopEvent);
    KeClearEvent(&Fdo->StartedEvent);
    KeInitializeEvent(&Fdo->PowerOffEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Fdo->PowerOffComplete, NotificationEvent, FALSE);
    Fdo->PowerOffStatus = STATUS_DEVICE_NOT_CONNECTED;
    Fdo->SleepCapabilities = 0;
    Fdo->EventPollingHealthy = FALSE;
    Fdo->ManagementReady = FALSE;
    /* Sleep remains experimental and requires a separate opt-in. */
    Fdo->SleepPolicyEnabled = (Fdo->Policy[NtApmLegacySleep] != 0);
    Fdo->HibernationPolicyEnabled = (Fdo->Policy[NtApmLegacyHibernation] != 0);
    Fdo->ResumeAlarmSeconds = Fdo->Policy[NtApmResumeAlarm];
    {
        KIRQL Irql;
        IoAcquireCancelSpinLock(&Irql);
        Fdo->WakeStopping = FALSE;
        Fdo->WakeMask = 0;
        IoReleaseCancelSpinLock(Irql);
    }

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL,
                                  ApmThread, Fdo);
    if (!NT_SUCCESS(Status))
    {
        ApmPublishWakeMask(Fdo, 0, TRUE);
        return Status;
    }

    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode,
                                       (PVOID *)&Fdo->Thread, NULL);
    if (!NT_SUCCESS(Status))
    {
        KeSetEvent(&Fdo->StopEvent, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(Thread, FALSE, NULL);
        ZwClose(Thread);
        ApmPublishWakeMask(Fdo, 0, TRUE);
        return Status;
    }
    ZwClose(Thread);

    KeWaitForSingleObject(&Fdo->StartedEvent, Executive, KernelMode, FALSE, NULL);
    Status = Fdo->StartStatus;
    if (!NT_SUCCESS(Status))
    {
        ApmStop(Fdo);
        return Status;
    }

    Status = PoRegisterLegacyPowerOff(Fdo->Self, ApmPowerOff);
    if (NT_SUCCESS(Status))
    {
        Fdo->PowerOffRegistered = TRUE;
        if (Fdo->SleepPolicyEnabled || Fdo->HibernationPolicyEnabled)
        {
            /* The BIOS worker publishes the live mask on its next poll. */
            Status = PoRegisterLegacySleep(Fdo->Self, 0,
                                           ApmRequestPowerState);
            if (!NT_SUCCESS(Status))
                ApmLogError(Fdo->Self, Status, 3);
        }
    }
    else
    {
        /* Battery reporting remains useful even without a power-off provider. */
        ApmLogError(Fdo->Self, Status, 2);
    }

    return STATUS_SUCCESS;
}

VOID
ApmStop(
    _In_ PNTAPM_FDO Fdo)
{
    ApmPublishWakeMask(Fdo, 0, TRUE);

    /* Unregister before signaling the worker or deleting the FDO. */
    if (Fdo->PowerOffRegistered)
    {
        PoUnregisterLegacyPowerOff(Fdo->Self);
        Fdo->PowerOffRegistered = FALSE;
    }

    if (!Fdo->Thread)
        return;

    KeSetEvent(&Fdo->StopEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Fdo->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Fdo->Thread);
    Fdo->Thread = NULL;
}
