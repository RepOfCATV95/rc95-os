/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         RC95-OS Kernel
 * FILE:            ntoskrnl/ex/time.c
 * PURPOSE:         Time and Timezone Management
 * PROGRAMMERS:     Eric Kohl
 *                  Thomas Weidenmueller
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#define TICKSPERMINUTE  600000000

/* GLOBALS ******************************************************************/

/* Note: Bias[minutes] = UTC - local time */
RTL_TIME_ZONE_INFORMATION ExpTimeZoneInfo;
RTL_DYNAMIC_TIME_ZONE_INFORMATION ExpDynamicTimeZoneInfo;
ULONG ExpLastTimeZoneBias = -1;
LARGE_INTEGER ExpTimeZoneBias;
ULONG ExpAltTimeZoneBias;
ULONG ExpTimeZoneId;
ULONG ExpTickCountMultiplier;
ERESOURCE ExpTimeRefreshLock;
ULONG ExpKernelResolutionCount = 0;
ULONG ExpTimerResolutionCount = 0;

/* FUNCTIONS ****************************************************************/

/* Internal RTL helper resolves the registry database rule for a year. */
NTSTATUS NTAPI
RtlpQueryDynamicTimeZoneYear(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Info, ULONG Year,
                            PRTL_TIME_ZONE_INFORMATION Rule);

static BOOLEAN
ExpValidZoneDate(PTIME_FIELDS Date)
{
    LARGE_INTEGER Time;
    if (!Date->Month) return TRUE;
    if (Date->Month < 1 || Date->Month > 12 || Date->Hour < 0 || Date->Hour > 23 ||
        Date->Minute < 0 || Date->Minute > 59 || Date->Second < 0 || Date->Second > 59 ||
        Date->Milliseconds < 0 || Date->Milliseconds > 999)
        return FALSE;
    if (Date->Year) return RtlTimeFieldsToTime(Date, &Time);
    return Date->Day >= 1 && Date->Day <= 5 && Date->Weekday >= 0 && Date->Weekday <= 6;
}

static BOOLEAN
ExpValidZoneBias(LONG Bias, LONG Adjustment)
{
    LONGLONG Total = (LONGLONG)Bias + Adjustment;
    return Total >= -1440 && Total <= 1440;
}

static NTSTATUS
ExpResolveTimeZone(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic,
                   PLARGE_INTEGER Now, BOOLEAN Utc,
                   PRTL_TIME_ZONE_INFORMATION Rule, PULONG Id, PLARGE_INTEGER Bias)
{
    TIME_FIELDS Year;
    LARGE_INTEGER Local = *Now, Standard, Daylight;
    LONGLONG StandardBias, DaylightBias;
    NTSTATUS Status;

    if (!ExpValidZoneBias(Dynamic->Bias, Dynamic->StandardBias))
        return STATUS_INVALID_PARAMETER;
    if (Utc)
        Local.QuadPart -= ((LONGLONG)Dynamic->Bias + Dynamic->StandardBias) * TICKSPERMINUTE;
    if (Local.QuadPart < 0) Local.QuadPart = 0;
    RtlTimeToTimeFields(&Local, &Year);
    Status = RtlpQueryDynamicTimeZoneYear(Dynamic, Year.Year, Rule);
    if (!NT_SUCCESS(Status)) return Status;

    if (!ExpValidZoneBias(Rule->Bias, Rule->StandardBias) ||
        !ExpValidZoneBias(Rule->Bias, Rule->DaylightBias)) return STATUS_INVALID_PARAMETER;
    StandardBias = ((LONGLONG)Rule->Bias + Rule->StandardBias) * TICKSPERMINUTE;
    DaylightBias = ((LONGLONG)Rule->Bias + Rule->DaylightBias) * TICKSPERMINUTE;
    if (Utc)
    {
        TIME_FIELDS EffectiveYear;
        Local.QuadPart = Now->QuadPart - StandardBias;
        if (Local.QuadPart < 0) Local.QuadPart = 0;
        RtlTimeToTimeFields(&Local, &EffectiveYear);
        if (EffectiveYear.Year != Year.Year)
        {
            Status = RtlpQueryDynamicTimeZoneYear(Dynamic, EffectiveYear.Year, Rule);
            if (!NT_SUCCESS(Status)) return Status;
            if (!ExpValidZoneBias(Rule->Bias, Rule->StandardBias) ||
                !ExpValidZoneBias(Rule->Bias, Rule->DaylightBias)) return STATUS_INVALID_PARAMETER;
            StandardBias = ((LONGLONG)Rule->Bias + Rule->StandardBias) * TICKSPERMINUTE;
            DaylightBias = ((LONGLONG)Rule->Bias + Rule->DaylightBias) * TICKSPERMINUTE;
            Local.QuadPart = Now->QuadPart - StandardBias;
        }
    }

    if (!Rule->StandardDate.Month && !Rule->DaylightDate.Month)
    {
        *Id = TIME_ZONE_ID_UNKNOWN;
        Bias->QuadPart = (LONGLONG)Rule->Bias * TICKSPERMINUTE;
        return STATUS_SUCCESS;
    }
    if (!Rule->StandardDate.Month || !Rule->DaylightDate.Month ||
        !ExpValidZoneDate(&Rule->StandardDate) || !ExpValidZoneDate(&Rule->DaylightDate) ||
        !(Rule->StandardDate.Year ? RtlTimeFieldsToTime(&Rule->StandardDate, &Standard) :
          RtlCutoverTimeToSystemTime(&Rule->StandardDate, &Standard, &Local, TRUE)) ||
        !(Rule->DaylightDate.Year ? RtlTimeFieldsToTime(&Rule->DaylightDate, &Daylight) :
          RtlCutoverTimeToSystemTime(&Rule->DaylightDate, &Daylight, &Local, TRUE)))
        return STATUS_INVALID_PARAMETER;

    /* The start of daylight time is expressed in standard local time;
     * the end is expressed in daylight local time. Compare in UTC. */
    if (Utc)
    {
        Daylight.QuadPart += StandardBias;
        Standard.QuadPart += DaylightBias;
    }
    if (Daylight.QuadPart < Standard.QuadPart ?
        (Now->QuadPart >= Daylight.QuadPart && Now->QuadPart < Standard.QuadPart) :
        (Now->QuadPart >= Daylight.QuadPart || Now->QuadPart < Standard.QuadPart))
    {
        *Id = TIME_ZONE_ID_DAYLIGHT;
        Bias->QuadPart = DaylightBias;
    }
    else
    {
        *Id = TIME_ZONE_ID_STANDARD;
        Bias->QuadPart = StandardBias;
    }
    return STATUS_SUCCESS;
}

static VOID
ExpPublishTimeZone(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic,
                   PRTL_TIME_ZONE_INFORMATION Rule, ULONG Id, LARGE_INTEGER Bias)
{
    ULONG PreviousBias = ExpLastTimeZoneBias;
    ExpTimeZoneInfo = *Rule;
    ExpDynamicTimeZoneInfo = *Dynamic;
    RtlCopyMemory(&ExpDynamicTimeZoneInfo, Rule, sizeof(*Rule));
    ExpTimeZoneId = Id;
    ExpTimeZoneBias = Bias;
    ExpLastTimeZoneBias = (ULONG)(LONG)(Bias.QuadPart / TICKSPERMINUTE);
    KiWriteSystemTime(&SharedUserData->TimeZoneBias, Bias);
    SharedUserData->TimeZoneId = Id;
    if (PreviousBias != ExpLastTimeZoneBias)
    {
        NTSTATUS Status = RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                                               L"TimeZoneInformation",
                                               L"ActiveTimeBias", REG_DWORD,
                                               &ExpLastTimeZoneBias,
                                               sizeof(ExpLastTimeZoneBias));
        if (!NT_SUCCESS(Status))
            DPRINT("Unable to save active time zone bias: %lx\n", Status);
    }
}

static NTSTATUS
ExpRefreshTimeZoneAtUtc(PLARGE_INTEGER Now, PBOOLEAN Changed)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic;
    RTL_TIME_ZONE_INFORMATION Rule;
    LARGE_INTEGER Bias;
    ULONG Id;
    NTSTATUS Status;

    *Changed = FALSE;
    Status = RtlQueryDynamicTimeZoneInformation(&Dynamic);
    if (!NT_SUCCESS(Status)) return Status;
    Status = ExpResolveTimeZone(&Dynamic, Now, TRUE, &Rule, &Id, &Bias);
    if (!NT_SUCCESS(Status)) return Status;
    *Changed = Id != ExpTimeZoneId || Bias.QuadPart != ExpTimeZoneBias.QuadPart;
    ExpPublishTimeZone(&Dynamic, &Rule, Id, Bias);
    return STATUS_SUCCESS;
}

static VOID
ExpWriteTimeZoneRtc(PLARGE_INTEGER Now)
{
    LARGE_INTEGER Local = *Now;
    TIME_FIELDS Fields;
    if (!ExpRealTimeIsUniversal)
        Local.QuadPart -= ExpTimeZoneBias.QuadPart;
    RtlTimeToTimeFields(&Local, &Fields);
    HalSetRealTimeClock(&Fields);
}

/* Periodic passive-level refresh, one work item in flight. This handles
 * year rollover and DST changes without resetting the running UTC clock. */
static KTIMER ExpZoneTimer;
static KDPC ExpZoneDpc;
static WORK_QUEUE_ITEM ExpZoneWork;

static VOID
NTAPI
ExpZoneRefreshWorker(PVOID Context)
{
    LARGE_INTEGER Now, Due;
    BOOLEAN Changed;
    UNREFERENCED_PARAMETER(Context);
    ExAcquireTimeRefreshLock(TRUE);
    KeQuerySystemTime(&Now);
    if (NT_SUCCESS(ExpRefreshTimeZoneAtUtc(&Now, &Changed)) && Changed)
        ExpWriteTimeZoneRtc(&Now);
    ExReleaseTimeRefreshLock();
    if (Changed) PoNotifySystemTimeSet();
    Due.QuadPart = -TICKSPERMINUTE;
    KeSetTimer(&ExpZoneTimer, Due, &ExpZoneDpc);
}

static VOID
NTAPI
ExpZoneRefreshDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    ExQueueWorkItem(&ExpZoneWork, DelayedWorkQueue);
}

static VOID
ExpStartTimeZoneRefresh(VOID)
{
    LARGE_INTEGER Due;
    KeInitializeTimer(&ExpZoneTimer);
    KeInitializeDpc(&ExpZoneDpc, ExpZoneRefreshDpc, NULL);
    ExInitializeWorkItem(&ExpZoneWork, ExpZoneRefreshWorker, NULL);
    Due.QuadPart = -TICKSPERMINUTE;
    KeSetTimer(&ExpZoneTimer, Due, &ExpZoneDpc);
}

/*++
 * @name ExAcquireTimeRefreshLock
 *
 *     The ExReleaseTimeRefreshLock routine acquires the system-wide lock used
 *     to synchronize clock interrupt frequency changes.
 *
 * @param Wait
 *        If TRUE, the system will block the caller thread waiting for the lock
 *        to become available. If FALSE, the routine will fail if the lock has
 *        already been acquired.
 *
 * @return Boolean value indicating success or failure of the lock acquisition.
 *
 * @remarks None.
 *
 *--*/
BOOLEAN
NTAPI
ExAcquireTimeRefreshLock(IN BOOLEAN Wait)
{
    /* Block APCs */
    KeEnterCriticalRegion();

    /* Attempt lock acquisition */
    if (!(ExAcquireResourceExclusiveLite(&ExpTimeRefreshLock, Wait)))
    {
        /* Lock was not acquired, enable APCs and fail */
        KeLeaveCriticalRegion();
        return FALSE;
    }

    /* Lock has been acquired */
    return TRUE;
}

/*++
 * @name ExReleaseTimeRefreshLock
 *
 *     The ExReleaseTimeRefreshLock routine releases the system-wide lock used
 *     to synchronize clock interrupt frequency changes.
 *
 * @param None.
 *
 * @return None.
 *
 * @remarks None.
 *
 *--*/
VOID
NTAPI
ExReleaseTimeRefreshLock(VOID)
{
    /* Release the lock and re-enable APCs */
    ExReleaseResourceLite(&ExpTimeRefreshLock);
    KeLeaveCriticalRegion();
}

/*++
 * @name ExSetTimerResolution
 * @exported
 *
 *     The KiInsertQueueApc routine modifies the frequency at which the system
 *     clock interrupts.
 *
 * @param DesiredTime
 *        Specifies the amount of time that should elapse between each timer
 *        interrupt, in 100-nanosecond units.
 *
 *        This parameter is ignored if SetResolution is FALSE.
 *
 * @param SetResolution
 *        If TRUE, the call is a request to set the clock interrupt frequency to
 *        the value specified by DesiredTime. If FALSE, the call is a request to
 *        restore the clock interrupt frequency to the system's default value.
 *
 * @return New timer resolution, in 100-nanosecond ticks.
 *
 * @remarks (1) The clock frequency is changed only if the DesiredTime value is
 *              less than the current setting.
 *
 *          (2) The routine just returns the current setting if the DesiredTime
 *              value is greater than what is currently set.
 *
 *          (3) If the DesiredTime value is less than the system clock can
 *              support, the routine uses the smallest resolution the system can
 *              support, and returns that value.
 *
 *          (4) If multiple drivers have attempted to change the clock interrupt
 *              frequency, the system will only restore the default frequency
 *              once ALL drivers have called the routine with SetResolution set
 *              to FALSE.
 *
 *          NB. This routine synchronizes with IRP_MJ_POWER requests through the
 *              TimeRefreshLock.
 *
 *--*/
/* Serialize clock changes with the existing power/time-refresh lock.
 * Retain the smallest requested increment until the last request goes away;
 * the kernel request group and each process each contribute one reference. */
static ULONG
ExpApplyTimerResolutionLocked(ULONG DesiredTime, BOOLEAN SetResolution)
{
    ULONG Current = KeTimeIncrement;
    if (SetResolution)
    {
        if (DesiredTime < KeMinimumIncrement) DesiredTime = KeMinimumIncrement;
        if (DesiredTime >= Current) return Current;
    }
    else
    {
        if (ExpTimerResolutionCount || Current == KeMaximumIncrement) return Current;
        DesiredTime = KeMaximumIncrement;
    }
    KeSetSystemAffinityThread(1);
    Current = HalSetTimeIncrement(DesiredTime);
    KeRevertToUserAffinityThread();
    KeTimeIncrement = Current;
    return Current;
}

ULONG
NTAPI
ExSetTimerResolution(IN ULONG DesiredTime,
                     IN BOOLEAN SetResolution)
{
    ULONG Current;
    ExAcquireTimeRefreshLock(TRUE);
    if (SetResolution)
    {
        if (ExpKernelResolutionCount != MAXULONG)
        {
            if (!ExpKernelResolutionCount++) ++ExpTimerResolutionCount;
        }
    }
    else if (ExpKernelResolutionCount && !--ExpKernelResolutionCount)
    {
        ASSERT(ExpTimerResolutionCount);
        --ExpTimerResolutionCount;
    }
    Current = ExpApplyTimerResolutionLocked(DesiredTime, SetResolution);
    ExReleaseTimeRefreshLock();
    return Current;
}

VOID
NTAPI
ExUpdateSystemTimeFromCmos(IN BOOLEAN UpdateInterruptTime,
                           IN ULONG MaxSepInSeconds)
{
    /* FIXME: TODO */
    return;
}

BOOLEAN
NTAPI
ExRefreshTimeZoneInformation(IN PLARGE_INTEGER CurrentBootTime)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic;
    RTL_TIME_ZONE_INFORMATION Rule;
    LARGE_INTEGER CurrentTime, Bias, OldBias = ExpTimeZoneBias;
    ULONG Id;
    NTSTATUS Status;

    Status = RtlQueryDynamicTimeZoneInformation(&Dynamic);
    if (NT_SUCCESS(Status))
        Status = ExpResolveTimeZone(&Dynamic, CurrentBootTime, ExpRealTimeIsUniversal,
                                    &Rule, &Id, &Bias);
    if (!NT_SUCCESS(Status))
    {
        ExpStartTimeZoneRefresh();
        return FALSE;
    }

    ExpPublishTimeZone(&Dynamic, &Rule, Id, Bias);
    if (!ExpRealTimeIsUniversal)
    {
        KeBootTime.QuadPart += Bias.QuadPart - OldBias.QuadPart;
        KeQuerySystemTime(&CurrentTime);
        CurrentTime.QuadPart += Bias.QuadPart - OldBias.QuadPart;
        KiWriteSystemTime(&SharedUserData->SystemTime, CurrentTime);
    }
    ExpStartTimeZoneRefresh();
    return TRUE;
}

NTSTATUS
ExpSetDynamicTimeZoneInformation(PRTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic)
{
    RTL_TIME_ZONE_INFORMATION Rule;
    LARGE_INTEGER Now, Bias;
    ULONG Id;
    NTSTATUS Status;

    ExAcquireTimeRefreshLock(TRUE);
    KeQuerySystemTime(&Now);
    Status = ExpResolveTimeZone(Dynamic, &Now, TRUE, &Rule, &Id, &Bias);
    if (NT_SUCCESS(Status))
        Status = RtlSetDynamicTimeZoneInformation(Dynamic);
    if (NT_SUCCESS(Status))
    {
        ExpPublishTimeZone(Dynamic, &Rule, Id, Bias);
        ExpWriteTimeZoneRtc(&Now);
    }
    ExReleaseTimeRefreshLock();
    if (NT_SUCCESS(Status)) PoNotifySystemTimeSet();
    return Status;
}

NTSTATUS
ExpSetTimeZoneInformation(PRTL_TIME_ZONE_INFORMATION TimeZoneInformation)
{
    RTL_DYNAMIC_TIME_ZONE_INFORMATION Dynamic;
    RtlZeroMemory(&Dynamic, sizeof(Dynamic));
    RtlCopyMemory(&Dynamic, TimeZoneInformation, sizeof(*TimeZoneInformation));
    Dynamic.DynamicDaylightTimeDisabled = TRUE;
    return ExpSetDynamicTimeZoneInformation(&Dynamic);
}

/*
 * FUNCTION: Sets the system time.
 * PARAMETERS:
 *        NewTime - Points to a variable that specified the new time
 *        of day in the standard time format.
 *        OldTime - Optionally points to a variable that receives the
 *        old time of day in the standard time format.
 * RETURNS: Status
 */
NTSTATUS
NTAPI
NtSetSystemTime(IN PLARGE_INTEGER SystemTime,
                OUT PLARGE_INTEGER PreviousTime OPTIONAL)
{
    LARGE_INTEGER OldSystemTime;
    LARGE_INTEGER NewSystemTime;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Changed;

    PAGED_CODE();

    /* Refresh the active zone without stepping the UTC clock. */
    if (!SystemTime)
    {
        if (!SeSinglePrivilegeCheck(SeSystemtimePrivilege, PreviousMode))
            return STATUS_PRIVILEGE_NOT_HELD;
        ExAcquireTimeRefreshLock(TRUE);
        KeQuerySystemTime(&NewSystemTime);
        Status = ExpRefreshTimeZoneAtUtc(&NewSystemTime, &Changed);
        if (NT_SUCCESS(Status) && Changed) ExpWriteTimeZoneRtc(&NewSystemTime);
        ExReleaseTimeRefreshLock();
        if (NT_SUCCESS(Status) && Changed) PoNotifySystemTimeSet();
        return Status;
    }

    /* Check if we were called from user-mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Verify the time pointers */
            NewSystemTime = ProbeForReadLargeInteger(SystemTime);
            if (PreviousTime) ProbeForWriteLargeInteger(PreviousTime);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Reuse the pointer */
        NewSystemTime = *SystemTime;
    }

    /* Make sure we have permission to change the time */
    if (!SeSinglePrivilegeCheck(SeSystemtimePrivilege, PreviousMode))
    {
        DPRINT1("NtSetSystemTime: Caller requires the "
                "SeSystemtimePrivilege privilege!\n");
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    if (NewSystemTime.HighPart & 0xF0000000)
        return STATUS_INVALID_PARAMETER;

    ExAcquireTimeRefreshLock(TRUE);
    KeSetSystemTime(&NewSystemTime, &OldSystemTime, FALSE, NULL);
    ExpRefreshTimeZoneAtUtc(&NewSystemTime, &Changed);
    ExpWriteTimeZoneRtc(&NewSystemTime);
    ExReleaseTimeRefreshLock();
    PoNotifySystemTimeSet();

    /* Check if caller wanted previous time */
    if (PreviousTime)
    {
        /* Enter SEH Block for return */
        _SEH2_TRY
        {
            /* Return the previous time */
            *PreviousTime = OldSystemTime;
        }
        _SEH2_EXCEPT(ExSystemExceptionFilter())
        {
            /* Get the exception code */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Return status */
    return Status;
}

/*
 * FUNCTION: Retrieves the system time.
 * PARAMETERS:
 *          CurrentTime - Points to a variable that receives the current
 *          time of day in the standard time format.
 */
NTSTATUS
NTAPI
NtQuerySystemTime(OUT PLARGE_INTEGER SystemTime)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PAGED_CODE();

    /* Check if we were called from user-mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Verify the time pointer */
            ProbeForWriteLargeInteger(SystemTime);

            /*
             * It's safe to pass the pointer directly to KeQuerySystemTime
             * as it's just a basic copy to this pointer. If it raises an
             * exception nothing dangerous can happen!
             */
            KeQuerySystemTime(SystemTime);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Query the time directly */
        KeQuerySystemTime(SystemTime);
    }

    /* Return success */
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
VOID
NTAPI
ExLocalTimeToSystemTime(PLARGE_INTEGER LocalTime,
                        PLARGE_INTEGER SystemTime)
{
    SystemTime->QuadPart = LocalTime->QuadPart + ExpTimeZoneBias.QuadPart;
}

/*
 * @implemented
 */
VOID
NTAPI
ExSystemTimeToLocalTime(PLARGE_INTEGER SystemTime,
                        PLARGE_INTEGER LocalTime)
{
    LocalTime->QuadPart = SystemTime->QuadPart - ExpTimeZoneBias.QuadPart;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtQueryTimerResolution(OUT PULONG MinimumResolution,
                       OUT PULONG MaximumResolution,
                       OUT PULONG ActualResolution)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

    /* Check if the call came from user-mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Probe the parameters */
            ProbeForWriteUlong(MinimumResolution);
            ProbeForWriteUlong(MaximumResolution);
            ProbeForWriteUlong(ActualResolution);

            /*
             * Set the parameters to the actual values.
             *
             * NOTE:
             * MinimumResolution corresponds to the biggest time increment and
             * MaximumResolution corresponds to the smallest time increment.
             */
            *MinimumResolution = KeMaximumIncrement;
            *MaximumResolution = KeMinimumIncrement;
            *ActualResolution  = KeTimeIncrement;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Set the parameters to the actual values */
        *MinimumResolution = KeMaximumIncrement;
        *MaximumResolution = KeMinimumIncrement;
        *ActualResolution  = KeTimeIncrement;
    }

    /* Return success */
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtSetTimerResolution(IN ULONG DesiredResolution,
                     IN BOOLEAN SetResolution,
                     OUT PULONG CurrentResolution)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PEPROCESS Process = PsGetCurrentProcess();
    ULONG NewResolution;

    /* Check if the call came from user-mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Probe the parameter */
            ProbeForWriteUlong(CurrentResolution);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Process requests do not acquire or release a driver's reference.
     * Update the flag and aggregate under the same lock, even when an
     * output pointer later faults. Repeated set is a single process vote. */
    ExAcquireTimeRefreshLock(TRUE);
    Status = STATUS_SUCCESS;
    if (SetResolution)
    {
        if (!Process->SetTimerResolution)
        {
            ++ExpTimerResolutionCount;
            Process->SetTimerResolution = TRUE;
        }
    }
    else if (Process->SetTimerResolution)
    {
        ASSERT(ExpTimerResolutionCount);
        --ExpTimerResolutionCount;
        Process->SetTimerResolution = FALSE;
    }
    else Status = STATUS_TIMER_RESOLUTION_NOT_SET;
    NewResolution = NT_SUCCESS(Status) ? ExpApplyTimerResolutionLocked(DesiredResolution, SetResolution) :
                                          KeTimeIncrement;
    ExReleaseTimeRefreshLock();

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            *CurrentResolution = NewResolution;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        *CurrentResolution = NewResolution;
    }

    return Status;
}

/* EOF */
