/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IPI code for x64
 * COPYRIGHT:   Copyright 2023 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

extern KSPIN_LOCK KiReverseStallIpiLock;

/*
 * Serialized broadcast rendezvous. The initiator holds the reverse stall lock
 * until every remote processor has completed its callback.
 *
 * Do not use PRCB->IpiFrozen for the request bits on AMD64: that field is
 * owned by the debugger's NMI freeze state machine on this architecture.
 */
#ifdef CONFIG_SMP
static struct
{
    PKIPI_BROADCAST_WORKER Function;
    ULONG_PTR Argument;
    KAFFINITY Targets;
    volatile LONG Arrived;
    volatile LONG Release;
    volatile LONG Completed;
} KiGenericRendezvous;

static volatile LONG KiGenericRequest[MAXIMUM_PROCESSORS];

static VOID
KiIpiGenericTarget(VOID)
{
    PKPRCB Prcb = KeGetCurrentPrcb();
    ULONG Cpu = KeGetCurrentProcessorNumber();

    if (Cpu >= RTL_NUMBER_OF(KiGenericRequest))
        return;

    if (!InterlockedExchange(&KiGenericRequest[Cpu], 0))
        return;

    KeMemoryBarrier();
    ASSERT((KiGenericRendezvous.Targets & Prcb->SetMember) != 0);

    InterlockedIncrement(&KiGenericRendezvous.Arrived);
    while (InterlockedCompareExchange(&KiGenericRendezvous.Release, 0, 0) == 0)
        YieldProcessor();

    KiGenericRendezvous.Function(KiGenericRendezvous.Argument);
    InterlockedIncrement(&KiGenericRendezvous.Completed);
}
#endif

VOID
NTAPI
KiIpiInterruptHandler(VOID)
{
#ifdef CONFIG_SMP
    KiIpiGenericTarget();
#endif
}

VOID
FASTCALL
KiIpiSend(
    _In_ KAFFINITY TargetSet,
    _In_ ULONG IpiRequest)
{
    if (IpiRequest == IPI_APC)
    {
        HalSendSoftwareInterrupt(TargetSet, APC_LEVEL);
    }
    else if (IpiRequest == IPI_DPC)
    {
        HalSendSoftwareInterrupt(TargetSet, DISPATCH_LEVEL);
    }
    else if (IpiRequest == IPI_FREEZE)
    {
        /* The AMD64 debugger freeze mechanism uses NMIs. */
        HalSendNMI(TargetSet);
    }
    else if (IpiRequest == IPI_SYNCH_REQUEST)
    {
        HalRequestIpi(TargetSet);
    }
    else
    {
        ASSERT(FALSE);
    }
}

ULONG_PTR
NTAPI
KeIpiGenericCall(
    _In_ PKIPI_BROADCAST_WORKER Function,
    _In_ ULONG_PTR Argument)
{
    ULONG_PTR Result;
    KIRQL OldIrql, IpiOldIrql;
#ifdef CONFIG_SMP
    KAFFINITY Targets;
    ULONG Index;
    LONG Count = 0;
#endif

    ASSERT(Function != NULL);
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    KeAcquireSpinLockAtDpcLevel(&KiReverseStallIpiLock);

#ifdef CONFIG_SMP
    Targets = KeActiveProcessors & ~KeGetCurrentPrcb()->SetMember;

    KiGenericRendezvous.Function = Function;
    KiGenericRendezvous.Argument = Argument;
    KiGenericRendezvous.Targets = Targets;
    KiGenericRendezvous.Arrived = 0;
    KiGenericRendezvous.Release = 0;
    KiGenericRendezvous.Completed = 0;

    /* Publish request state before sending the single multicast IPI. */
    for (Index = 0; Index < KeNumberProcessors; ++Index)
    {
        PKPRCB Target = KiProcessorBlock[Index];
        if (Target != NULL && (Targets & Target->SetMember))
        {
            ASSERT(Index < RTL_NUMBER_OF(KiGenericRequest));
            InterlockedExchange(&KiGenericRequest[Index], 1);
            ++Count;
        }
    }

    if (Count != 0)
    {
        KeMemoryBarrier();
        HalRequestIpi(Targets);
        while (InterlockedCompareExchange(&KiGenericRendezvous.Arrived, 0, 0) != Count)
            YieldProcessor();
    }
#endif

    /* Release all targets only after every processor has arrived. */
    KeRaiseIrql(IPI_LEVEL, &IpiOldIrql);
#ifdef CONFIG_SMP
    InterlockedExchange(&KiGenericRendezvous.Release, 1);
#endif
    Result = Function(Argument);

#ifdef CONFIG_SMP
    while (InterlockedCompareExchange(&KiGenericRendezvous.Completed, 0, 0) != Count)
        YieldProcessor();
    KiGenericRendezvous.Targets = 0;
    KeMemoryBarrier();
#endif

    KeLowerIrql(IpiOldIrql);
    KeReleaseSpinLockFromDpcLevel(&KiReverseStallIpiLock);
    KeLowerIrql(OldIrql);
    return Result;
}
