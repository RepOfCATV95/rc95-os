/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ps/win32.c
 * PURPOSE:         Process Manager: Win32K Initialization and Support
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ****************************************************************/

#include <ntoskrnl.h>
#include <reactos/session/win32kdispatch.h>
#include <reactos/session/consoleroutekernel.h>
#include <winerror.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static WIN32_CALLOUTS_FPNS PspLegacyWin32kCallouts;
static volatile LONG PspLegacyCalloutsReady;
static volatile LONG PspLegacyRegistration;
extern PKWIN32_POWEREVENT_CALLOUT PopEventCallout;
extern PKWIN32_POWERSTATE_CALLOUT PopStateCallout;

static enum RC95_WIN32K_CONTEXT
PspCurrentWin32kContext(VOID)
{
    return Rc95Win32kContext(MmGetCurrentMappedSessionId(),
                             PsGetCurrentProcessSessionId(),
                             PsGetCurrentProcess()->ProcessInSession);
}

BOOLEAN
PspIsLegacyWin32kContext(VOID)
{
    return PspCurrentWin32kContext() == Rc95Win32kLegacy;
}

PWIN32_CALLOUTS_FPNS
PspGetWin32kCallouts(VOID)
{
    PWIN32_CALLOUTS_FPNS Callouts = NULL;
    if (PspIsLegacyWin32kContext())
    {
        if (InterlockedCompareExchange(&PspLegacyCalloutsReady, 0, 0))
            return &PspLegacyWin32kCallouts;
    }
    else
        MmGetSessionWin32kDispatch(NULL, &Callouts);
    return Callouts;
}

PKSERVICE_TABLE_DESCRIPTOR
PspGetWin32kServices(VOID)
{
    PKSERVICE_TABLE_DESCRIPTOR Services = NULL;
    if (PspIsLegacyWin32kContext())
    {
        if (InterlockedCompareExchange(&PspLegacyCalloutsReady, 0, 0) &&
            KeServiceDescriptorTableShadow[1].Base)
            return KeServiceDescriptorTableShadow;
    }
    else
        MmGetSessionWin32kDispatch(&Services, NULL);
    return Services;
}

#if RC95_VISTA_SP2_THREAD_LAYOUT && defined(_M_AMD64)
/* Vista AMD64 KTHREAD has no ServiceTable member. Resolve against the
 * owning address space, not a global shadow or a borrowed session. */
PVOID
PspGetThreadGuiServiceTable(PKTHREAD Thread)
{
    PKSERVICE_TABLE_DESCRIPTOR Services;

    if (Thread != KeGetCurrentThread() ||
        PsGetThreadProcess((PETHREAD)Thread) != PsGetCurrentProcess())
        return KeServiceDescriptorTable;

    Services = PspGetWin32kServices();
    return Services ? Services : KeServiceDescriptorTable;
}
#endif

BOOLEAN
PspCanDispatchWin32k(PKTHREAD Thread)
{
    return KiIsThreadGui(Thread) &&
           Rc95Win32kCanDispatch((ULONG_PTR)KiGetThreadServiceTable(Thread),
                                (ULONG_PTR)PspGetWin32kServices(),
                                PsGetThreadProcess((PETHREAD)Thread) == PsGetCurrentProcess());
}

VOID
PspFlushWin32kBatch(VOID)
{
    PWIN32_CALLOUTS_FPNS Callouts;
    PKTHREAD Thread = KeGetCurrentThread();

    if (!Thread->Win32Thread || !PspCanDispatchWin32k(Thread))
        return;
    Callouts = PspGetWin32kCallouts();
    if (Callouts && Callouts->BatchFlushRoutine)
        Callouts->BatchFlushRoutine();
}

VOID
PspExitWin32kThread(PETHREAD Thread, BOOLEAN Last)
{
    PWIN32_CALLOUTS_FPNS Callouts = PspGetWin32kCallouts();
    PEPROCESS Process = PsGetCurrentProcess();

    ASSERT(PsGetThreadProcess(Thread) == Process);
    if (Thread->Tcb.Win32Thread)
    {
        ASSERT(Callouts && Callouts->ThreadCallout);
        if (Callouts && Callouts->ThreadCallout)
            Callouts->ThreadCallout(Thread, PsW32ThreadCalloutExit);
    }
    if (Last && Process->Win32Process)
    {
        ASSERT(Callouts && Callouts->ProcessCallout);
        if (Callouts && Callouts->ProcessCallout)
            Callouts->ProcessCallout(Process, FALSE);
    }
    KiSetThreadServiceTable(&Thread->Tcb, FALSE);
}

/* PRIVATE FUNCTIONS *********************************************************/

NTSTATUS
NTAPI
PsConvertToGuiThread(VOID)
{
#ifndef _M_AMD64
    ULONG_PTR NewStack;
    PVOID OldStack;
#endif
    PETHREAD Thread = PsGetCurrentThread();
    PEPROCESS Process = PsGetCurrentProcess();
    NTSTATUS Status;
    PWIN32_CALLOUTS_FPNS Callouts;
    PKSERVICE_TABLE_DESCRIPTOR Services;
    PAGED_CODE();

    /* Validate the previous mode */
    if (KeGetPreviousMode() == KernelMode) return STATUS_INVALID_PARAMETER;

    /* Do not convert a thread while it is borrowing another process's
     * address space. A session-local service pointer is process-context bound. */
    if (PsGetThreadProcess(Thread) != Process)
        return STATUS_INVALID_PARAMETER;
    /* SMSS may create and detach sessions on the same process; it must not
     * retain a GUI thread's service table across those address-space changes. */
    if (Process->Vm.Flags.SessionLeader
#ifndef _M_AMD64
        && !MmIsCurrentSessionZero()
#endif
        )
        return STATUS_NOT_SUPPORTED;

    Callouts = PspGetWin32kCallouts();
    Services = PspGetWin32kServices();
    if (!Services || !Callouts || !Callouts->ProcessCallout || !Callouts->ThreadCallout)
        return PspIsLegacyWin32kContext() ? STATUS_ACCESS_DENIED : STATUS_NOT_SUPPORTED;

    /* Make sure it's not already win32 */
    if (KiIsThreadGui(&Thread->Tcb))
    {
        /* We're already a win32 thread */
        return STATUS_ALREADY_WIN32;
    }

#ifdef _M_AMD64
    /* The syscall assembly switches stacks before calling this worker. */
    if (!Thread->Tcb.LargeStack)
        return STATUS_INVALID_DEVICE_STATE;
#else
    /* Check if we don't already have a kernel-mode stack */
    if (!Thread->Tcb.LargeStack)
    {
        /* We don't create one */
        NewStack = (ULONG_PTR)MmCreateKernelStack(TRUE, 0);
        if (!NewStack)
        {
            /* Panic in user-mode */
            NtCurrentTeb()->LastErrorValue = ERROR_NOT_ENOUGH_MEMORY;
            return STATUS_NO_MEMORY;
        }

        /* We're about to switch stacks. Enter a guarded region */
        KeEnterGuardedRegion();

        /* Switch stacks */
        OldStack = KeSwitchKernelStack((PVOID)NewStack,
                                       (PVOID)(NewStack - KERNEL_STACK_SIZE));

        /* Leave the guarded region */
        KeLeaveGuardedRegion();

        /* Delete the old stack */
        MmDeleteKernelStack(OldStack, FALSE);
    }

#endif

    /* Always do the process callout! */
    Status = Callouts->ProcessCallout(Process, TRUE);
    if (!NT_SUCCESS(Status)) return Status;

    /* Set the new service table */
    KiSetThreadServiceTable(&Thread->Tcb, TRUE);
#if defined(_M_IX86) || (defined(_M_AMD64) && !RC95_VISTA_SP2_THREAD_LAYOUT)
    Thread->Tcb.ServiceTable = Services;
#endif
    ASSERT(Thread->Tcb.Win32Thread == 0);

    /* Tell Win32k about our thread */
    Status = Callouts->ThreadCallout(Thread, PsW32ThreadCalloutInitialize);
    if (!NT_SUCCESS(Status))
    {
        /* Revert our table */
        KiSetThreadServiceTable(&Thread->Tcb, FALSE);
    }

    /* Return status */
    return Status;
}

/* PUBLIC FUNCTIONS **********************************************************/

/* Publish the boot-only physical power hooks and compatibility callouts.
 * Neither a secondary image nor a duplicate registration may overwrite them. */
static VOID
PspPublishLegacyWin32kCallouts(const WIN32_CALLOUTS_FPNS *Callouts)
{
    PspLegacyWin32kCallouts = *Callouts;
    PopEventCallout = Callouts->PowerEventCallout;
    PopStateCallout = Callouts->PowerStateCallout;
    InterlockedExchange(&PspLegacyCalloutsReady, 1);
}

VOID
NTAPI
PsEstablishWin32Callouts(IN PWIN32_CALLOUTS_FPNS CalloutData)
{
    if (!CalloutData || !PspIsLegacyWin32kContext() ||
        InterlockedCompareExchange(&PspLegacyRegistration, 1, 0) != 0)
        return;
    PspPublishLegacyWin32kCallouts(CalloutData);
}

NTSTATUS
NTAPI
Rc95Win32kRegisterDispatch(PULONG_PTR Base, ULONG Limit, PUCHAR Number,
                          const WIN32_CALLOUTS_FPNS *Callouts)
{
    PAGED_CODE();

    if (!Base || !Number || !Rc95Win32kValidServiceCount(Limit) ||
        !Callouts || !Callouts->ProcessCallout || !Callouts->ThreadCallout ||
        !Callouts->BatchFlushRoutine || !Callouts->JobCallout ||
        !Callouts->DesktopOpenProcedure || !Callouts->DesktopCloseProcedure ||
        !Callouts->DesktopDeleteProcedure || !Callouts->DesktopOkToCloseProcedure ||
        !Callouts->WindowStationParseProcedure ||
        !Callouts->WindowStationDeleteProcedure || !Callouts->WindowStationOkToCloseProcedure)
        return STATUS_INVALID_PARAMETER;

    if (!PspIsLegacyWin32kContext())
        return MmRegisterSessionWin32kDispatch(Base, Limit, Number, Callouts);

    if (InterlockedCompareExchange(&PspLegacyRegistration, 1, 0) != 0)
        return STATUS_ALREADY_REGISTERED;
    if (!KeAddSystemServiceTable(Base, NULL, Limit, Number, 1))
    {
        InterlockedExchange(&PspLegacyRegistration, 0);
        return STATUS_UNSUCCESSFUL;
    }
    PspPublishLegacyWin32kCallouts(Callouts);
    return STATUS_SUCCESS;
}
