/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Multiprocessor hibernation CPU rendezvous and context capture
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntoskrnl.h>

#if defined(CONFIG_SMP) && (defined(_M_IX86) || defined(_M_AMD64))

#include <intrin.h>
#define NDEBUG
#include <debug.h>
#include "hibersmp.h"
#include <reactos/hibersmpformat.h>
#include <reactos/hiberapic.h>
extern RC95_HIBER_APIC_OPS PopHiberApicOps;

C_ASSERT(sizeof(RC95_HIBER_SMP_TABLE) == 40);
C_ASSERT(sizeof(RC95_HIBER_SMP_RECORD) == 2080);

#define POP_HIBER_SMP_TAG 'SbiH'
#define POP_HIBER_SMP_WAIT_US 5000000
#define POP_HIBER_SMP_POLL_US 50

/*
 * Each AP parks in a dedicated, pinned system thread rather than in an IPI
 * callback or an arbitrary interrupted driver. The captured continuation and
 * its stack remain live until the BSP releases the rendezvous. A halt in an
 * IPI handler would prevent the dispatcher and MM from completing preceding
 * cross-processor operations.
 */
typedef struct _POP_HIBER_CPU
{
    struct _POP_HIBER_SMP_CONTEXT *Parent;
    HANDLE Thread;
    ULONG Number;
    PKTHREAD ParkThread;
    RC95_HIBER_LOCAL_APIC LocalApic;
    ULONG ApicId;
    ULONGLONG ApicBase;
    volatile LONG Phase;
    KPROCESSOR_STATE State;
    UCHAR FxStorage[512 + 15];
    BOOLEAN HasFpu;
    BOOLEAN HasFx;
} POP_HIBER_CPU, *PPOP_HIBER_CPU;

typedef struct _POP_HIBER_SMP_CONTEXT
{
    ULONG ProcessorCount;
    KAFFINITY ActiveMask;
    KEVENT StartEvent;
    PVOID ImageTable;
    volatile LONG Freeze;
    volatile LONG Release;
    volatile LONG RestartPhase;
    POP_HIBER_CPU Cpu[ANYSIZE_ARRAY];
} POP_HIBER_SMP_CONTEXT;

static
LONG
PopHiberReadPhase(_In_ volatile LONG *Value)
{
    return InterlockedCompareExchange(Value, 0, 0);
}

static
VOID
NTAPI
PopHiberParkThread(_In_ PVOID Parameter)
{
    PPOP_HIBER_CPU Cpu = Parameter;
    PPOP_HIBER_SMP_CONTEXT Context = Cpu->Parent;
    KIRQL OldIrql;
    BOOLEAN Interrupts;
    ULONG_PTR Cr0;
    PUCHAR FxState;
    INT CpuInfo[4];

    /* Bind before signalling readiness. Otherwise a newly created worker
     * could still be waiting to run on the BSP when the BSP raises IRQL. */
    KeSetSystemAffinityThread((KAFFINITY)1 << Cpu->Number);
    if (KeGetCurrentProcessorNumber() != Cpu->Number)
    {
        InterlockedExchange(&Cpu->Phase, PopHiberCpuFailed);
        PsTerminateSystemThread(STATUS_INVALID_DEVICE_STATE);
        return;
    }

    Cpu->ParkThread=KeGetCurrentThread();
    InterlockedExchange(&Cpu->Phase, PopHiberCpuReady);

    /* Remain schedulable until the BSP has prepared the polled dump stack.
     * Holding APs at DISPATCH_LEVEL during storage setup would starve DPCs. */
    if (!NT_SUCCESS(KeWaitForSingleObject(&Context->StartEvent,
                                          Executive, KernelMode, FALSE, NULL)))
    {
        InterlockedExchange(&Cpu->Phase, PopHiberCpuFailed);
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }

    if (PopHiberReadPhase(&Context->Release))
        goto Exit;

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);

    if (PopHiberReadPhase(&Context->Freeze) &&
        !PopHiberReadPhase(&Context->Release))
    {
        Interrupts = KeDisableInterrupts();
        __cpuid(CpuInfo, 1);
        if (!(CpuInfo[3] & (1 << 5)) || !(CpuInfo[3] & (1 << 9)))
        {
            KeRestoreInterrupts(Interrupts);
            InterlockedExchange(&Cpu->Phase, PopHiberCpuFailed);
            KeLowerIrql(OldIrql);
            goto Exit;
        }
        Cpu->ApicBase = __readmsr(0x1b);
        Cpu->ApicId = ((ULONG)CpuInfo[1]) >> 24;
        if (!NT_SUCCESS(PopHiberApicOps.CaptureLocal(&Cpu->LocalApic)))
        {
            KeRestoreInterrupts(Interrupts);
            InterlockedExchange(&Cpu->Phase, PopHiberCpuFailed);
            KeLowerIrql(OldIrql);
            goto Exit;
        }
        KiSaveProcessorControlState(&Cpu->State);

        FxState = (PUCHAR)(((ULONG_PTR)Cpu->FxStorage + 15) & ~(ULONG_PTR)15);
        Cpu->HasFpu = !!KeI386NpxPresent;
#if defined(_M_AMD64)
        Cpu->HasFx = Cpu->HasFpu;
#else
        Cpu->HasFx = Cpu->HasFpu && KeI386FxsrPresent;
#endif
        if (Cpu->HasFpu)
        {
            Cr0 = __readcr0();
            __writecr0(Cr0 & ~(ULONG_PTR)(CR0_MP | CR0_EM | CR0_TS));
#if defined(_M_AMD64)
            _fxsave64(FxState);
#else
            Ke386SaveFpuState((PFX_SAVE_AREA)FxState);
            if (!Cpu->HasFx)
                Ke386RestoreFpuState((PFX_SAVE_AREA)FxState);
#endif
            __writecr0(Cr0);
        }

        /* Do not move this capture into a helper: the resume stack frame
         * must still exist when a secondary processor is restarted. */
        RtlCaptureContext(&Cpu->State.ContextFrame);
        if (PopHiberReadPhase(&Context->RestartPhase) == PopHiberRestartStaging)
        {
            NTSTATUS ResumeStatus;

            /* A separate HAL restart trampoline must already have installed
             * this CPU's CR3, descriptor tables, PCR/GS and live stack.
             * Never run the cold-boot scheduler initialization a second time. */
            if (KeGetCurrentProcessorNumber()!=Cpu->Number ||
                KeGetCurrentThread()!=Cpu->ParkThread ||
                KeGetCurrentIrql()!=DISPATCH_LEVEL ||
                (__readeflags()&EFLAGS_INTERRUPT_MASK))
                KeBugCheckEx(INTERNAL_POWER_ERROR,0,Cpu->Number,STATUS_INVALID_DEVICE_STATE,0);
            KiRestoreProcessorControlState(&Cpu->State);
            KiRestoreProcessorMsrState();
            Cr0=__readcr0();
            __writecr0(Cr0&~(ULONG_PTR)(CR0_MP|CR0_EM|CR0_TS));
#if defined(_M_AMD64)
            _fxrstor64(FxState);
#else
            Ke386RestoreFpuState((PFX_SAVE_AREA)FxState);
#endif
            __writecr0(Cr0);
            ResumeStatus=PopHiberApicOps.RestoreLocal(&Cpu->LocalApic,FALSE);
            if (!NT_SUCCESS(ResumeStatus))
                KeBugCheckEx(INTERNAL_POWER_ERROR,0,Cpu->Number,ResumeStatus,0);
            InterlockedExchange(&Cpu->Phase,PopHiberCpuRestored);
            while (PopHiberReadPhase(&Context->RestartPhase)==PopHiberRestartStaging)
                YieldProcessor();
            if (PopHiberReadPhase(&Context->RestartPhase)!=PopHiberRestartActivate)
                KeBugCheckEx(INTERNAL_POWER_ERROR,0,Cpu->Number,STATUS_UNSUCCESSFUL,0);
            ResumeStatus=PopHiberApicOps.RestoreLocal(&Cpu->LocalApic,TRUE);
            if (!NT_SUCCESS(ResumeStatus))
                KeBugCheckEx(INTERNAL_POWER_ERROR,0,Cpu->Number,ResumeStatus,0);
            InterlockedExchange(&Cpu->Phase,PopHiberCpuInterruptsReady);
            while (!PopHiberCanSchedule(PopHiberReadPhase(&Context->RestartPhase),
                                        PopHiberReadPhase(&Cpu->Phase)))
            {
                if (PopHiberReadPhase(&Context->RestartPhase)==PopHiberRestartFailed)
                    KeBugCheckEx(INTERNAL_POWER_ERROR,0,Cpu->Number,STATUS_UNSUCCESSFUL,0);
                YieldProcessor();
            }
        }
        else
        {
            InterlockedExchange(&Cpu->Phase, PopHiberCpuParked);
            while (!PopHiberReadPhase(&Context->Release))
                YieldProcessor();
        }

#if defined(_M_IX86)
        /* KiSaveProcessorControlState disables DR7 on IA-32. Undo that on
         * the live abort/thaw path; no reset of hardware is appropriate. */
        __writedr(7, Cpu->State.SpecialRegisters.KernelDr7);
#endif
        KeRestoreInterrupts(Interrupts);
    }

    KeLowerIrql(OldIrql);

Exit:
    KeRevertToUserAffinityThread();
    InterlockedExchange(&Cpu->Phase, PopHiberCpuExited);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* This is a bounded poll; it never waits on an event at raised IRQL. */
static
NTSTATUS
PopHiberWaitForProcessors(
    _In_ PPOP_HIBER_SMP_CONTEXT Context,
    _In_ POP_HIBER_CPU_PHASE Phase)
{
    ULONG Poll, Index;
    LONG Observed;
    BOOLEAN Complete;

    for (Poll = 0; Poll < POP_HIBER_SMP_WAIT_US / POP_HIBER_SMP_POLL_US; ++Poll)
    {
        Complete = TRUE;
        for (Index = 1; Index < Context->ProcessorCount; ++Index)
        {
            Observed = PopHiberReadPhase(&Context->Cpu[Index].Phase);
            if (Observed == PopHiberCpuFailed || Observed == PopHiberCpuExited)
                return STATUS_UNSUCCESSFUL;
            if (!PopHiberCpuReachedPhase(Observed, Phase))
                Complete = FALSE;
        }

        if (Complete)
            return KeActiveProcessors == Context->ActiveMask ?
                   STATUS_SUCCESS : STATUS_INVALID_DEVICE_STATE;

        KeStallExecutionProcessor(POP_HIBER_SMP_POLL_US);
    }

    return STATUS_IO_TIMEOUT;
}

VOID
NTAPI
PopHiberThawProcessors(_In_ PPOP_HIBER_SMP_CONTEXT Context)
{
    if (Context && PopHiberReadPhase(&Context->RestartPhase)==PopHiberRestartNone)
        InterlockedExchange(&Context->Release, 1);
}

/*
 * Call at PASSIVE_LEVEL after thawing and enabling interrupts. The handles
 * are kernel handles and keep each AP thread alive until its termination;
 * never free a rendezvous or its captured stacks on a timeout alone.
 */
VOID
NTAPI
PopHiberDestroyProcessorRendezvous(_In_opt_ PPOP_HIBER_SMP_CONTEXT Context)
{
    ULONG Index;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (!Context)
        return;

    if (PopHiberReadPhase(&Context->RestartPhase)!=PopHiberRestartNone &&
        PopHiberReadPhase(&Context->RestartPhase)!=PopHiberRestartReleased)
        KeBugCheckEx(INTERNAL_POWER_ERROR,0,0,STATUS_INVALID_DEVICE_STATE,0);
    PopHiberThawProcessors(Context);
    KeSetEvent(&Context->StartEvent, IO_NO_INCREMENT, FALSE);

    for (Index = 1; Index < Context->ProcessorCount; ++Index)
    {
        if (Context->Cpu[Index].Thread)
        {
            NTSTATUS Status = ZwWaitForSingleObject(Context->Cpu[Index].Thread,
                                                      FALSE, NULL);
            if (!NT_SUCCESS(Status))
            {
                /* A live AP may still dereference this context. Do not
                 * return to scheduling with an untracked parked CPU. */
                KeBugCheckEx(INTERNAL_POWER_ERROR, 0, Index, Status, 0);
            }
            ZwClose(Context->Cpu[Index].Thread);
        }
    }

    if (Context->ImageTable)
        ExFreePoolWithTag(Context->ImageTable, POP_HIBER_SMP_TAG);
    ExFreePoolWithTag(Context, POP_HIBER_SMP_TAG);
}

NTSTATUS
NTAPI
PopHiberPrepareProcessorRendezvous(_Outptr_ PPOP_HIBER_SMP_CONTEXT *Result)
{
    PPOP_HIBER_SMP_CONTEXT Context;
    OBJECT_ATTRIBUTES Attributes;
    ULONG Count = KeNumberProcessors;
    KAFFINITY Mask = KeActiveProcessors;
    ULONG Index;
    SIZE_T Size;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *Result = NULL;

    /* The initiating thread must stay on the BSP during rendezvous setup. */
    if (PopHiberApicOps.Version != RC95_HIBER_APIC_VERSION ||
        Count < 2 || !PopHiberValidateProcessorSet(Count, Mask, MAXIMUM_PROCESSORS) ||
        KeGetCurrentProcessorNumber() != 0 ||
        KeGetCurrentThread()->Affinity != 1)
        return STATUS_NOT_SUPPORTED;

    Size = FIELD_OFFSET(POP_HIBER_SMP_CONTEXT, Cpu) + Count * sizeof(POP_HIBER_CPU);
    Context = ExAllocatePoolWithTag(NonPagedPool, Size, POP_HIBER_SMP_TAG);
    if (!Context)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Context, Size);
    Context->ImageTable = ExAllocatePoolWithTag(NonPagedPool,
        Rc95HiberSmpTableSize(Count), POP_HIBER_SMP_TAG);
    if (!Context->ImageTable)
    {
        ExFreePoolWithTag(Context, POP_HIBER_SMP_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Context->ProcessorCount = Count;
    Context->ActiveMask = Mask;
    KeInitializeEvent(&Context->StartEvent, NotificationEvent, FALSE);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    for (Index = 1; Index < Count; ++Index)
    {
        Context->Cpu[Index].Parent = Context;
        Context->Cpu[Index].Number = Index;
        Status = PsCreateSystemThread(&Context->Cpu[Index].Thread,
                                      SYNCHRONIZE,
                                      &Attributes,
                                      NULL, NULL,
                                      PopHiberParkThread,
                                      &Context->Cpu[Index]);
        if (!NT_SUCCESS(Status))
        {
            PopHiberDestroyProcessorRendezvous(Context);
            return Status;
        }
    }

    Status = PopHiberWaitForProcessors(Context, PopHiberCpuReady);
    if (!NT_SUCCESS(Status))
    {
        PopHiberDestroyProcessorRendezvous(Context);
        return Status;
    }

    *Result = Context;
    return STATUS_SUCCESS;
}

/* The BSP's caller is responsible for using only the preallocated polled
 * snapshot path while this barrier is held, including on every error path. */
NTSTATUS
NTAPI
PopHiberParkProcessors(_In_ PPOP_HIBER_SMP_CONTEXT Context)
{
    NTSTATUS Status;
    INT CpuInfo[4];

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);
    if (!Context || KeGetCurrentIrql() != DISPATCH_LEVEL ||
        (__readeflags() & EFLAGS_INTERRUPT_MASK) ||
        KeGetCurrentProcessorNumber() != 0 ||
        (ULONG)KeNumberProcessors != Context->ProcessorCount ||
        KeActiveProcessors != Context->ActiveMask ||
        PopHiberReadPhase(&Context->Release))
        return STATUS_INVALID_DEVICE_STATE;

    if (InterlockedCompareExchange(&Context->Freeze, 1, 0) != 0)
        return STATUS_INVALID_DEVICE_STATE;

    __cpuid(CpuInfo, 1);
    if (!(CpuInfo[3] & (1 << 5)) || !(CpuInfo[3] & (1 << 9)))
    {
        PopHiberThawProcessors(Context);
        return STATUS_NOT_SUPPORTED;
    }
    Context->Cpu[0].ApicBase = __readmsr(0x1b);
    Context->Cpu[0].ApicId = ((ULONG)CpuInfo[1]) >> 24;
    KeSetEvent(&Context->StartEvent, IO_NO_INCREMENT, FALSE);
    Status = PopHiberWaitForProcessors(Context, PopHiberCpuParked);
    if (NT_SUCCESS(Status))
        Status=PopHiberApicOps.CaptureLocal(&Context->Cpu[0].LocalApic);
    if (NT_SUCCESS(Status))
        Status=PopHiberApicOps.CheckIo();
    if (!NT_SUCCESS(Status))
        PopHiberThawProcessors(Context);
    return Status;
}

/*
 * Record logical kernel order, with BSP first, for a future topology-bound
 * image contract. A duplicate or broadcast xAPIC ID is never resumable.
 * The caller must use a buffer allocated before parking the processors.
 */
NTSTATUS
NTAPI
PopHiberQueryParkedTopology(
    _In_ PPOP_HIBER_SMP_CONTEXT Context,
    _Out_writes_(Count) PULONG ApicIds,
    _In_ ULONG Count)
{
    ULONG Index, Previous;

    if (!Context || !ApicIds || Count != Context->ProcessorCount ||
        KeActiveProcessors != Context->ActiveMask ||
        !PopHiberReadPhase(&Context->Freeze) ||
        PopHiberReadPhase(&Context->Release))
        return STATUS_INVALID_DEVICE_STATE;

    for (Index = 0; Index < Count; ++Index)
    {
        ULONG Id;
        if (Index && PopHiberReadPhase(&Context->Cpu[Index].Phase) != PopHiberCpuParked)
            return STATUS_INVALID_DEVICE_STATE;

        Id = Context->Cpu[Index].ApicId;
        if (Id >= 0xff)
            return STATUS_NOT_SUPPORTED;
        for (Previous = 0; Previous < Index; ++Previous)
            if (Id == Context->Cpu[Previous].ApicId)
                return STATUS_DEVICE_DATA_ERROR;
        ApicIds[Index] = Id;
    }

    return STATUS_SUCCESS;
}

/* The following entry points are called only after a destructive resume has
 * restored RAM. On any failure the caller must stop, never cold boot or
 * release a subset of the previously running scheduler. */
NTSTATUS NTAPI
PopHiberBeginProcessorRestart(_In_ PPOP_HIBER_SMP_CONTEXT Context)
{
    NTSTATUS Status;
    if (!Context || KeGetCurrentProcessorNumber()!=0 ||
        KeGetCurrentIrql()!=DISPATCH_LEVEL ||
        (__readeflags()&EFLAGS_INTERRUPT_MASK) ||
        PopHiberApicOps.Version!=RC95_HIBER_APIC_VERSION ||
        !PopHiberReadPhase(&Context->Freeze) ||
        PopHiberReadPhase(&Context->Release) ||
        InterlockedCompareExchange(&Context->RestartPhase,PopHiberRestartStaging,
                                    PopHiberRestartNone)!=PopHiberRestartNone)
        return STATUS_INVALID_DEVICE_STATE;
    Status=PopHiberApicOps.RestoreIo(FALSE);
    if (NT_SUCCESS(Status))
        Status=PopHiberApicOps.RestoreLocal(&Context->Cpu[0].LocalApic,FALSE);
    if (!NT_SUCCESS(Status))
        InterlockedExchange(&Context->RestartPhase,PopHiberRestartFailed);
    return Status;
}

/* Read a parked AP's immutable context for the restart trampoline.
 * This does not start an AP or substitute for architectural MSR/PCR setup. */
NTSTATUS NTAPI
PopHiberQueryRestartState(_In_ PPOP_HIBER_SMP_CONTEXT Context,_In_ ULONG Number,
                         _Out_ PULONG ApicId,_Out_ PKPROCESSOR_STATE State)
{
    if (!Context||!ApicId||!State||!Number||Number>=Context->ProcessorCount||
        PopHiberReadPhase(&Context->RestartPhase)!=PopHiberRestartStaging||
        PopHiberReadPhase(&Context->Cpu[Number].Phase)!=PopHiberCpuParked)
        return STATUS_INVALID_DEVICE_STATE;
    *ApicId=Context->Cpu[Number].ApicId;
    RtlCopyMemory(State,&Context->Cpu[Number].State,sizeof(*State));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
PopHiberFinishProcessorRestart(_In_ PPOP_HIBER_SMP_CONTEXT Context)
{
    NTSTATUS Status;
    if (!Context||KeGetCurrentProcessorNumber()!=0||
        KeGetCurrentIrql()!=DISPATCH_LEVEL||(__readeflags()&EFLAGS_INTERRUPT_MASK)||
        PopHiberReadPhase(&Context->RestartPhase)!=PopHiberRestartStaging)
        return STATUS_INVALID_DEVICE_STATE;
    Status=PopHiberWaitForProcessors(Context,PopHiberCpuRestored);
    if (NT_SUCCESS(Status))
    {
        InterlockedExchange(&Context->RestartPhase,PopHiberRestartActivate);
        Status=PopHiberApicOps.RestoreLocal(&Context->Cpu[0].LocalApic,TRUE);
    }
    if (NT_SUCCESS(Status))
        Status=PopHiberWaitForProcessors(Context,PopHiberCpuInterruptsReady);
    if (NT_SUCCESS(Status))
        Status=PopHiberApicOps.RestoreIo(TRUE);
    InterlockedExchange(&Context->RestartPhase,NT_SUCCESS(Status)?
        PopHiberRestartReleased:PopHiberRestartFailed);
    return Status;
}

/* The low SIPI page and temporary paging root are shared. Do not start
 * the next AP until its predecessor has returned into the resident kernel. */
NTSTATUS NTAPI
PopHiberRestartProcessors(PPOP_HIBER_SMP_CONTEXT Context)
{
    ULONG Index;
    NTSTATUS Status = PopHiberBeginProcessorRestart(Context);
    if (!NT_SUCCESS(Status)) return Status;
    for (Index = 1; Index < Context->ProcessorCount; ++Index)
    {
        PPOP_HIBER_CPU Cpu = &Context->Cpu[Index];
        if (PopHiberReadPhase(&Cpu->Phase) != PopHiberCpuParked)
        {
            Status = STATUS_INVALID_DEVICE_STATE;
            break;
        }
        Status = PopHiberApicOps.RestartProcessor(Index, Cpu->ApicId,
            &Cpu->State, &Cpu->Phase, PopHiberCpuRestored);
        if (!NT_SUCCESS(Status)) break;
    }
    if (NT_SUCCESS(Status)) Status = PopHiberFinishProcessorRestart(Context);
    else InterlockedExchange(&Context->RestartPhase, PopHiberRestartFailed);
    return Status;
}


/* Encode parked AP contexts into the preallocated rendezvous table. */
NTSTATUS
NTAPI
PopHiberBuildProcessorTable(
    _In_ PPOP_HIBER_SMP_CONTEXT Context,
    _Outptr_ PVOID *Buffer,
    _Out_ PULONG Length)
{
    RC95_HIBER_SMP_TABLE *Table;
    RC95_HIBER_SMP_RECORD *Record;
    ULONG Ids[RC95_HIBER_SMP_MAX_CPUS], Index, Size;
    ULONGLONG Base;
    NTSTATUS Status;

    *Buffer = NULL;
    *Length = 0;
    if (!Context || KeGetCurrentIrql() != DISPATCH_LEVEL ||
        KeGetCurrentProcessorNumber() != 0 ||
        (__readeflags() & EFLAGS_INTERRUPT_MASK))
        return STATUS_INVALID_DEVICE_STATE;
    Size = Rc95HiberSmpTableSize(Context->ProcessorCount);
    if (!Size || !Context->ImageTable ||
        PopHiberApicOps.Version!=RC95_HIBER_APIC_VERSION ||
        !Context->Cpu[0].LocalApic.Base)
        return STATUS_INVALID_DEVICE_STATE;
    Status = PopHiberQueryParkedTopology(Context, Ids, Context->ProcessorCount);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Require enabled xAPIC, BSP bit on CPU zero, and matching physical base. */
    Base = Context->Cpu[0].ApicBase;
    if (Context->Cpu[0].LocalApic.Base!=Base)
        return STATUS_INVALID_DEVICE_STATE;
    if ((Base & 0xd00ULL) != 0x900ULL || (Base & ~0xffffff900ULL))
        return STATUS_NOT_SUPPORTED;
    Base &= ~0xfffULL;
    if (!Base)
        return STATUS_NOT_SUPPORTED;

    Status=PopHiberApicOps.CheckIo();
    if (!NT_SUCCESS(Status)) return Status;
    Table = Context->ImageTable;
    RtlZeroMemory(Table, Size);
    if (!Rc95HiberSmpEncodeTable(Table, Context->ProcessorCount, Ids[0],
                                  (ULONG)Base, (ULONG)(Base >> 32)))
        return STATUS_DEVICE_DATA_ERROR;
    Record = (RC95_HIBER_SMP_RECORD *)(Table + 1);
    for (Index = 1; Index < Context->ProcessorCount; ++Index, ++Record)
    {
        PPOP_HIBER_CPU Cpu = &Context->Cpu[Index];
        PUCHAR Fx = (PUCHAR)(((ULONG_PTR)Cpu->FxStorage + 15) & ~(ULONG_PTR)15);
        if (Cpu->ApicBase != (Base | 0x800ULL) || Cpu->LocalApic.Base!=Cpu->ApicBase ||
            !Cpu->HasFpu || !Cpu->HasFx ||
            (Cpu->State.SpecialRegisters.Cr4 & (1u << 18))) /* OSXSAVE */
            return STATUS_NOT_SUPPORTED;
#if defined(_M_IX86)
        if (Cpu->State.SpecialRegisters.Cr4 & (1u << 5)) /* PAE */
            return STATUS_NOT_SUPPORTED;
#endif
        if (!Rc95HiberSmpEncodeRecord(Record, Index, Ids[Index], &Cpu->State,
                                       sizeof(Cpu->State), Fx))
            return STATUS_DEVICE_DATA_ERROR;
    }
    *Buffer = Table;
    *Length = Size;
    return STATUS_SUCCESS;
}

#endif /* CONFIG_SMP && x86 */
