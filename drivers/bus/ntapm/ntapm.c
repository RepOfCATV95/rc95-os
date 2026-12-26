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

#define APM_INSTALLATION_CHECK 0x5300
#define APM_CONNECT_REAL_MODE  0x5301
#define APM_DISCONNECT         0x5304
#define APM_SET_POWER_STATE    0x5307
#define APM_ENABLE             0x5308
#define APM_GET_POWER_STATUS   0x530A
#define APM_GET_EVENT          0x530B
#define APM_DRIVER_VERSION     0x530E
#define APM_ENGAGE             0x530F

#define APM_ALL_DEVICES        0x0001
#define APM_STATE_REJECTED     0x0005

#define APM_EVENT_STANDBY_REQUEST      0x0001
#define APM_EVENT_SUSPEND_REQUEST      0x0002
#define APM_EVENT_NORMAL_RESUME        0x0003
#define APM_EVENT_CRITICAL_RESUME      0x0004
#define APM_EVENT_BATTERY_LOW          0x0005
#define APM_EVENT_STATUS_CHANGE        0x0006
#define APM_EVENT_USER_STANDBY         0x0009
#define APM_EVENT_USER_SUSPEND         0x000A
#define APM_EVENT_STANDBY_RESUME       0x000B
#define APM_EVENT_CAPABILITIES_CHANGE  0x000C

#define LOW_PRIVATE_END   0x90000  /* 64K aligned, at or below any EBDA */
#define LOW_END           0x100000
#define REFRESH_INTERVAL  5        /* seconds */
#define MAX_EVENTS        16       /* per poll, in case a BIOS never says "none" */

typedef struct _APM_REGS
{
    USHORT Ax, Bx, Cx, Dx;
} APM_REGS;

typedef struct _APM_LOW_MEMORY
{
    PVOID Bda;          /* system mapping of physical page 0 */
    PVOID Private;      /* 0 .. LOW_PRIVATE_END */
    PVOID Physical;     /* LOW_PRIVATE_END .. LOW_END */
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
    if (Base != NULL)
    {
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
    return STATUS_SUCCESS;

Fail:
    ApmUnmapLowMemory(Low);
    return Status;
}

/*
 * Returns STATUS_SUCCESS if the BIOS cleared carry. Regs holds the output registers
 * either way. Only the APM thread may call this.
 */
static
NTSTATUS
ApmCall(
    _In_ const APM_LOW_MEMORY *Low,
    _Inout_ APM_REGS *Regs)
{
    volatile ULONG *Target = (volatile ULONG *)ApmLowBase;
    const ULONG *Source = Low->Bda;
    CONTEXT Context;
    NTSTATUS Status;
    ULONG i;

    /* Refresh our copy of the interrupt vectors and BIOS data area */
    for (i = 0; i < PAGE_SIZE / sizeof(ULONG); i++)
        Target[i] = Source[i];

    RtlZeroMemory(&Context, sizeof(Context));
    Context.Eax = Regs->Ax;
    Context.Ebx = Regs->Bx;
    Context.Ecx = Regs->Cx;
    Context.Edx = Regs->Dx;

    _SEH2_TRY
    {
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

    return (Context.EFlags & 1) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

static
NTSTATUS
ApmSimpleCall(
    _In_ const APM_LOW_MEMORY *Low,
    _In_ USHORT Function,
    _In_ USHORT Bx,
    _In_ USHORT Cx)
{
    APM_REGS Regs = { Function, Bx, Cx, 0 };

    return ApmCall(Low, &Regs);
}

/* Checks for the BIOS, connects, and returns the negotiated version (0x0102 = 1.2) */
static
NTSTATUS
ApmConnect(
    _In_ const APM_LOW_MEMORY *Low,
    _Out_ PUSHORT Version)
{
    APM_REGS Regs = { APM_INSTALLATION_CHECK, 0, 0, 0 };
    NTSTATUS Status;
    USHORT BiosVersion;

    Status = ApmCall(Low, &Regs);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Regs.Bx != 0x504D) /* "PM" */
        return STATUS_NO_SUCH_DEVICE;

    BiosVersion = Regs.Ax;

    /* Drop any connection left behind by the boot loader. Fails if there is none. */
    ApmSimpleCall(Low, APM_DISCONNECT, 0, 0);

    Status = ApmSimpleCall(Low, APM_CONNECT_REAL_MODE, 0, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    *Version = 0x0100;
    if (BiosVersion >= 0x0101)
    {
        Regs.Ax = APM_DRIVER_VERSION;
        Regs.Bx = 0;
        Regs.Cx = min(BiosVersion, 0x0102);
        if (NT_SUCCESS(ApmCall(Low, &Regs)))
            *Version = Regs.Ax;
    }

    /* Both are best effort: power status can be read without them */
    ApmSimpleCall(Low, APM_ENABLE, APM_ALL_DEVICES, 1);
    if (*Version >= 0x0101)
        ApmSimpleCall(Low, APM_ENGAGE, APM_ALL_DEVICES, 1);

    return STATUS_SUCCESS;
}

static
VOID
ApmQueryStatus(
    _In_ const APM_LOW_MEMORY *Low,
    _In_ USHORT Version,
    _Inout_ PNTAPM_POWER_STATUS Status)
{
    APM_REGS Regs = { APM_GET_POWER_STATUS, APM_ALL_DEVICES, 0, 0 };
    UCHAR AcLine, Battery, Flags, Percent;
    BOOLEAN WasPresent = Status->BatteryPresent;
    BOOLEAN FlagsKnown;

    Status->Valid = NT_SUCCESS(ApmCall(Low, &Regs));
    if (!Status->Valid)
        return;

    AcLine = Regs.Bx >> 8;
    Battery = Regs.Bx & 0xFF;
    Flags = Regs.Cx >> 8;
    Percent = Regs.Cx & 0xFF;

    /* APM 1.0 has no flag byte; 0xFF means the flags are unknown. */
    FlagsKnown = (Version >= 0x0101 && Flags != 0xFF);
    if (!FlagsKnown)
        Flags = 0;

    Status->AcOnline = (AcLine == 1);
    if (FlagsKnown)
        Status->BatteryPresent = !(Flags & 0x80);
    else if (Battery <= 3 || Percent <= 100)
        Status->BatteryPresent = TRUE;
    else
    {
        /* Do not invent a battery or change its tag on an unknown reading. */
        Status->Valid = FALSE;
        Status->Percent = BATTERY_UNKNOWN_CAPACITY;
        Status->SecondsRemaining = BATTERY_UNKNOWN_TIME;
        return;
    }

    Status->Charging = Status->BatteryPresent &&
                       (Battery == 3 || (Flags & 0x08));
    Status->Discharging = Status->BatteryPresent && !Status->Charging &&
                          (AcLine == 0 || AcLine == 2); /* 2 = on backup power */
    Status->Critical = Status->BatteryPresent &&
                       (Battery == 2 || (Flags & 0x04));
    Status->Percent = (Status->BatteryPresent && Percent <= 100) ?
                      Percent : BATTERY_UNKNOWN_CAPACITY;

    Status->SecondsRemaining = BATTERY_UNKNOWN_TIME;
    if (Status->BatteryPresent && Version >= 0x0101 && Regs.Dx != 0xFFFF)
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

    KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
    Changed = !RtlEqualMemory(&Pdo->Status, Status, sizeof(*Status));
    Pdo->Status = *Status;
    KeReleaseSpinLock(&Pdo->StatusLock, Irql);

    if (!Changed)
        return;

    KeWaitForSingleObject(&Pdo->CallbackMutex, Executive, KernelMode, FALSE, NULL);
    if (Pdo->Callback)
        Pdo->Callback(Pdo->CallbackContext);
    KeReleaseMutex(&Pdo->CallbackMutex, FALSE);
}

/* Drains the BIOS event queue. Returns TRUE if the power status should be read again. */
static
BOOLEAN
ApmHandleEvents(
    _In_ const APM_LOW_MEMORY *Low,
    _In_ USHORT Version)
{
    BOOLEAN Refresh = FALSE;
    ULONG i;

    for (i = 0; i < MAX_EVENTS; i++)
    {
        APM_REGS Regs = { APM_GET_EVENT, 0, 0, 0 };

        if (!NT_SUCCESS(ApmCall(Low, &Regs)))
            break;

        switch (Regs.Bx)
        {
            case APM_EVENT_STANDBY_REQUEST:
            case APM_EVENT_SUSPEND_REQUEST:
            case APM_EVENT_USER_STANDBY:
            case APM_EVENT_USER_SUSPEND:
                /*
                 * Suspend is not wired into the power manager, so devices would not be
                 * saved. Refuse. APM 1.0 has no way to refuse.
                 */
                if (Version >= 0x0101)
                    ApmSimpleCall(Low, APM_SET_POWER_STATE, APM_ALL_DEVICES, APM_STATE_REJECTED);
                break;

            case APM_EVENT_NORMAL_RESUME:
            case APM_EVENT_CRITICAL_RESUME:
            case APM_EVENT_BATTERY_LOW:
            case APM_EVENT_STATUS_CHANGE:
            case APM_EVENT_STANDBY_RESUME:
            case APM_EVENT_CAPABILITIES_CHANGE:
                Refresh = TRUE;
                break;
        }
    }

    return Refresh;
}

static
VOID
NTAPI
ApmThread(
    _In_ PVOID Context)
{
    PNTAPM_FDO Fdo = Context;
    PNTAPM_PDO Pdo = Fdo->ChildPdo->DeviceExtension;
    NTAPM_POWER_STATUS Current;
    APM_LOW_MEMORY Low;
    LARGE_INTEGER Interval;
    USHORT Version = 0;
    ULONG Seconds = 0;
    NTSTATUS Status;

    RtlZeroMemory(&Current, sizeof(Current));
    Current.Percent = BATTERY_UNKNOWN_CAPACITY;
    Current.SecondsRemaining = BATTERY_UNKNOWN_TIME;

    /* Keep tags distinct across PnP stop/start of the same battery PDO. */
    {
        KIRQL Irql;

        KeAcquireSpinLock(&Pdo->StatusLock, &Irql);
        Current.BatteryTag = Pdo->Status.BatteryTag;
        KeReleaseSpinLock(&Pdo->StatusLock, Irql);
    }

    Status = ApmMapLowMemory(&Low);
    if (NT_SUCCESS(Status))
    {
        Status = ApmConnect(&Low, &Version);
        if (NT_SUCCESS(Status))
        {
            ApmQueryStatus(&Low, Version, &Current);
            ApmPublishStatus(Pdo, &Current);
        }
    }

    Fdo->StartStatus = Status;
    KeSetEvent(&Fdo->StartedEvent, IO_NO_INCREMENT, FALSE);

    if (NT_SUCCESS(Status))
    {
        /* The specification asks for events to be polled at least once a second */
        Interval.QuadPart = -10000000LL;
        while (KeWaitForSingleObject(&Fdo->StopEvent, Executive, KernelMode, FALSE,
                                     &Interval) == STATUS_TIMEOUT)
        {
            if (ApmHandleEvents(&Low, Version) || ++Seconds >= REFRESH_INTERVAL)
            {
                ApmQueryStatus(&Low, Version, &Current);
                ApmPublishStatus(Pdo, &Current);
                Seconds = 0;
            }
        }

        ApmSimpleCall(&Low, APM_DISCONNECT, 0, 0);

        /* Nothing refreshes the status from here on */
        Current.Valid = FALSE;
        ApmPublishStatus(Pdo, &Current);
    }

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

    /* APM is uniprocessor only, and must stay out of the way of ACPI */
    if (Processors & (Processors - 1))
        return STATUS_NOT_SUPPORTED;

    if (ApmHasFirmwareBus(L"ACPI BIOS") || !ApmHasFirmwareBus(L"APM"))
        return STATUS_NOT_SUPPORTED;

    KeClearEvent(&Fdo->StopEvent);
    KeClearEvent(&Fdo->StartedEvent);

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL,
                                  ApmThread, Fdo);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode,
                                       (PVOID *)&Fdo->Thread, NULL);
    if (!NT_SUCCESS(Status))
    {
        KeSetEvent(&Fdo->StopEvent, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(Thread, FALSE, NULL);
        ZwClose(Thread);
        return Status;
    }
    ZwClose(Thread);

    KeWaitForSingleObject(&Fdo->StartedEvent, Executive, KernelMode, FALSE, NULL);
    Status = Fdo->StartStatus;
    if (!NT_SUCCESS(Status))
        ApmStop(Fdo);

    return Status;
}

VOID
ApmStop(
    _In_ PNTAPM_FDO Fdo)
{
    if (!Fdo->Thread)
        return;

    KeSetEvent(&Fdo->StopEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Fdo->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Fdo->Thread);
    Fdo->Thread = NULL;
}
