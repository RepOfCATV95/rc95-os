/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ke/ipi.c
 * PURPOSE:         Inter-Processor Packet Interface
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

extern KSPIN_LOCK KiReverseStallIpiLock;

/* PRIVATE FUNCTIONS *********************************************************/

#ifndef _M_AMD64

#if defined(_M_IX86) && defined(CONFIG_SMP)
/* Serialized generic-call rendezvous. The initiator owns this storage until
 * every target has returned from its callback. No allocation at IPI_LEVEL. */
static struct {
    PKIPI_BROADCAST_WORKER Function;
    ULONG_PTR Argument;
    KAFFINITY Targets;
    volatile LONG Arrived;
    volatile LONG Release;
    volatile LONG Completed;
} KiGenericRendezvous;

static BOOLEAN
KiServiceGenericRendezvous(PKPRCB Prcb)
{
    if (!(KiGenericRendezvous.Targets & Prcb->SetMember))
        return FALSE;
    InterlockedIncrement(&KiGenericRendezvous.Arrived);
    while (!InterlockedCompareExchange(&KiGenericRendezvous.Release,0,0))
        YieldProcessor();
    KiGenericRendezvous.Function(KiGenericRendezvous.Argument);
    InterlockedIncrement(&KiGenericRendezvous.Completed);
    return TRUE;
}
#endif


VOID
NTAPI
KiIpiGenericCallTarget(IN PKIPI_CONTEXT PacketContext,
                       IN PVOID BroadcastFunction,
                       IN PVOID Argument,
                       IN PVOID Count)
{
    /* FIXME: TODO */
    ASSERTMSG("Not yet implemented\n", FALSE);
}

VOID
FASTCALL
KiIpiSend(IN KAFFINITY TargetProcessors,
          IN ULONG IpiRequest)
{
#if defined(_M_IX86) && defined(CONFIG_SMP)
    ULONG Index;

    if (TargetProcessors == 0)
        return;

    ASSERT(IpiRequest == IPI_APC ||
           IpiRequest == IPI_DPC ||
           IpiRequest == IPI_FREEZE);

    /* Set request bits on every destination before ringing the APIC. */
    for (Index = 0; Index < KeNumberProcessors; ++Index)
    {
        PKPRCB TargetPrcb = KiProcessorBlock[Index];

        if (TargetPrcb != NULL &&
            (TargetProcessors & TargetPrcb->SetMember))
        {
            InterlockedBitTestAndSet((PLONG)&TargetPrcb->IpiFrozen,
                                     IpiRequest);
        }
    }

    KeMemoryBarrier();
    HalRequestIpi(TargetProcessors);
#else
    UNREFERENCED_PARAMETER(TargetProcessors);
    UNREFERENCED_PARAMETER(IpiRequest);
    ASSERTMSG("KiIpiSend is not implemented for this architecture\n", FALSE);
#endif
}

VOID
NTAPI
KiIpiSendPacket(IN KAFFINITY TargetProcessors,
                IN PKIPI_WORKER WorkerFunction,
                IN PKIPI_BROADCAST_WORKER BroadcastFunction,
                IN ULONG_PTR Context,
                IN PULONG Count)
{
    /* FIXME: TODO */
    ASSERTMSG("Not yet implemented\n", FALSE);
}

VOID
FASTCALL
KiIpiSignalPacketDone(IN PKIPI_CONTEXT PacketContext)
{
    /* FIXME: TODO */
    ASSERTMSG("Not yet implemented\n", FALSE);
}

VOID
FASTCALL
KiIpiSignalPacketDoneAndStall(IN PKIPI_CONTEXT PacketContext,
                              IN volatile PULONG ReverseStall)
{
    /* FIXME: TODO */
    ASSERTMSG("Not yet implemented\n", FALSE);
}

#if 0
VOID
NTAPI
KiIpiSendRequest(IN KAFFINITY TargetSet,
                 IN ULONG IpiRequest)
{
#ifdef CONFIG_SMP
    LONG i;
    PKPRCB Prcb;
    KAFFINITY Current;

    for (i = 0, Current = 1; i < KeNumberProcessors; i++, Current <<= 1)
    {
        if (TargetSet & Current)
        {
            /* Get the PRCB for this CPU */
            Prcb = KiProcessorBlock[i];

            InterlockedBitTestAndSet((PLONG)&Prcb->IpiFrozen, IpiRequest);
            HalRequestIpi(i);
        }
    }
#endif
}

VOID
NTAPI
KiIpiSendPacket(IN KAFFINITY TargetSet,
                IN PKIPI_BROADCAST_WORKER WorkerRoutine,
                IN ULONG_PTR Argument,
                IN ULONG Count,
                IN BOOLEAN Synchronize)
{
#ifdef CONFIG_SMP
    KAFFINITY Processor;
    LONG i;
    PKPRCB Prcb, CurrentPrcb;
    KIRQL oldIrql;

    ASSERT(KeGetCurrentIrql() == SYNCH_LEVEL);

    CurrentPrcb = KeGetCurrentPrcb();
    (void)InterlockedExchangeUL(&CurrentPrcb->TargetSet, TargetSet);
    (void)InterlockedExchangeUL(&CurrentPrcb->WorkerRoutine, (ULONG_PTR)WorkerRoutine);
    (void)InterlockedExchangePointer(&CurrentPrcb->CurrentPacket[0], Argument);
    (void)InterlockedExchangeUL(&CurrentPrcb->CurrentPacket[1], Count);
    (void)InterlockedExchangeUL(&CurrentPrcb->CurrentPacket[2], Synchronize ? 1 : 0);

    for (i = 0, Processor = 1; i < KeNumberProcessors; i++, Processor <<= 1)
    {
        if (TargetSet & Processor)
        {
            Prcb = KiProcessorBlock[i];
            while (0 != InterlockedCompareExchangeUL(&Prcb->SignalDone, (LONG)CurrentPrcb, 0));
            InterlockedBitTestAndSet((PLONG)&Prcb->IpiFrozen, IPI_SYNCH_REQUEST);
            if (Processor != CurrentPrcb->SetMember)
            {
                HalRequestIpi(i);
            }
        }
    }
    if (TargetSet & CurrentPrcb->SetMember)
    {
        KeRaiseIrql(IPI_LEVEL, &oldIrql);
        KiIpiServiceRoutine(NULL, NULL);
        KeLowerIrql(oldIrql);
    }
#endif
}
#endif

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
BOOLEAN
NTAPI
KiIpiServiceRoutine(IN PKTRAP_FRAME TrapFrame,
                    IN PKEXCEPTION_FRAME ExceptionFrame)
{
#ifdef CONFIG_SMP
    PKPRCB Prcb;
    ASSERT(KeGetCurrentIrql() == IPI_LEVEL);

    Prcb = KeGetCurrentPrcb();

    if (InterlockedBitTestAndReset((PLONG)&Prcb->IpiFrozen, IPI_APC))
    {
        HalRequestSoftwareInterrupt(APC_LEVEL);
    }

    if (InterlockedBitTestAndReset((PLONG)&Prcb->IpiFrozen, IPI_DPC))
    {
        Prcb->DpcInterruptRequested = TRUE;
        HalRequestSoftwareInterrupt(DISPATCH_LEVEL);
    }

#if defined(_M_IX86)
    if (InterlockedBitTestAndReset((PLONG)&Prcb->IpiFrozen, IPI_FREEZE))
    {
        (void)KiI386ProcessorFreezeHandler();
    }
#endif

    if (InterlockedBitTestAndReset((PLONG)&Prcb->IpiFrozen, IPI_SYNCH_REQUEST))
    {
#if defined(_M_IX86)
        if (KiServiceGenericRendezvous(Prcb))
            return TRUE;
#endif
#if defined(_M_ARM) || defined(_M_AMD64)
        DbgBreakPoint();
#else
        (void)InterlockedDecrementUL(&Prcb->SignalDone->CurrentPacket[1]);
        if (InterlockedCompareExchangeUL(&Prcb->SignalDone->CurrentPacket[2], 0, 0))
        {
            while (0 != InterlockedCompareExchangeUL(&Prcb->SignalDone->CurrentPacket[1], 0, 0));
        }
        ((VOID (NTAPI*)(PVOID))(Prcb->SignalDone->WorkerRoutine))(Prcb->SignalDone->CurrentPacket[0]);
        InterlockedBitTestAndReset((PLONG)&Prcb->SignalDone->TargetSet, KeGetCurrentProcessorNumber());
        if (InterlockedCompareExchangeUL(&Prcb->SignalDone->CurrentPacket[2], 0, 0))
        {
            while (0 != InterlockedCompareExchangeUL(&Prcb->SignalDone->TargetSet, 0, 0));
        }
        (void)InterlockedExchangePointer((PVOID*)&Prcb->SignalDone, NULL);
#endif // _M_ARM
    }
#endif
   return TRUE;
}

/*
 * @implemented
 */
ULONG_PTR
NTAPI
KeIpiGenericCall(IN PKIPI_BROADCAST_WORKER Function,
                 IN ULONG_PTR Argument)
{
    ULONG_PTR Status;
    KIRQL OldIrql, OldIrql2;
#if defined(_M_IX86) && defined(CONFIG_SMP)
    KAFFINITY Affinity;
    ULONG Index;
    LONG Count=0;
    PKPRCB Prcb;
#endif
#if defined(_X86PAE_) || (defined(_M_IX86) && defined(CONFIG_SMP))
    /* Memory manager shootdowns may originate under the PFN lock at
       SYNCH_LEVEL. Never lower IRQL just to acquire the rendezvous lock. */
    OldIrql = KeGetCurrentIrql();
    ASSERT(OldIrql <= SYNCH_LEVEL);
    if (OldIrql < DISPATCH_LEVEL)
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
#else
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
#endif
    KeAcquireSpinLockAtDpcLevel(&KiReverseStallIpiLock);
#if defined(_M_IX86) && defined(CONFIG_SMP)
    Prcb=KeGetCurrentPrcb();
    Affinity=KeActiveProcessors & ~Prcb->SetMember;
    KiGenericRendezvous.Function=Function;
    KiGenericRendezvous.Argument=Argument;
    KiGenericRendezvous.Targets=Affinity;
    KiGenericRendezvous.Arrived=0;
    KiGenericRendezvous.Release=0;
    KiGenericRendezvous.Completed=0;
    KeMemoryBarrier();
    for(Index=0;Index<KeNumberProcessors;++Index)
    {
        PKPRCB Target=KiProcessorBlock[Index];
        if(Target && (Affinity & Target->SetMember))
        {
            ++Count;
            InterlockedBitTestAndSet((PLONG)&Target->IpiFrozen,IPI_SYNCH_REQUEST);
        }
    }
    if(Affinity)
    {
        KeMemoryBarrier();
        HalRequestIpi(Affinity);
        while(InterlockedCompareExchange(&KiGenericRendezvous.Arrived,0,0)!=Count)
            YieldProcessor();
    }
#endif
    KeRaiseIrql(IPI_LEVEL,&OldIrql2);
#if defined(_M_IX86) && defined(CONFIG_SMP)
    InterlockedExchange(&KiGenericRendezvous.Release,1);
#endif
    Status=Function(Argument);
#if defined(_M_IX86) && defined(CONFIG_SMP)
    while(InterlockedCompareExchange(&KiGenericRendezvous.Completed,0,0)!=Count)
        YieldProcessor();
    KiGenericRendezvous.Targets=0;
    KeMemoryBarrier();
#endif
    KeLowerIrql(OldIrql2);
    KeReleaseSpinLockFromDpcLevel(&KiReverseStallIpiLock);
    KeLowerIrql(OldIrql);
    return Status;
}

#endif // !_M_AMD64
