/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Architecture specific source file to hold multiprocessor functions
 * COPYRIGHT:   Copyright 2023 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

/* AMD64 processor startup structures. Keep the descriptor tables page-aligned
 * because the AP startup code may access them before the new PCR is active.
 */
typedef struct _APINFO
{
    DECLSPEC_ALIGN(PAGE_SIZE) KIDTENTRY64 Idt[256];
    DECLSPEC_ALIGN(PAGE_SIZE) KGDTENTRY64 Gdt[128];
    KIPCR Pcr;
    ETHREAD Thread;
    KTSS64 Tss;
} APINFO, *PAPINFO;

VOID
KiInitializeProcessorBootStructures(
    _In_ ULONG ProcessorNumber,
    _Out_ PKIPCR Pcr,
    _In_ PKGDTENTRY64 GdtBase,
    _In_ PKIDTENTRY64 IdtBase,
    _In_ PKTSS64 TssBase,
    _In_ PKTHREAD IdleThread,
    _In_ PVOID KernelStack,
    _In_ PVOID DpcStack,
    _In_ PVOID DoubleFaultStack,
    _In_ PVOID McheckStack,
    _In_ PVOID NmiStack);

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
KeStartAllProcessors(VOID)
{
    PVOID BootKernelStack;
    PVOID BootThread;
    PVOID BootProcess;
    PVOID BootPrcb;
    PVOID KernelStack = NULL;
    PVOID DpcStack = NULL;
    PVOID DoubleFaultStack = NULL;
    PVOID McheckStack = NULL;
    PVOID NmiStack = NULL;
    PVOID APInfoAllocation = NULL;
    PAPINFO APInfo = NULL;
    PKPROCESSOR_STATE ProcessorState;
    KDESCRIPTOR BspGdt = {{0}, 0, 0};
    KDESCRIPTOR BspIdt = {{0}, 0, 0};
    ULONG ProcessorNumber;
    ULONG MaximumProcessors;
    ULONG StartedProcessors;
    ULONG64 BootCr4;

    if (KeLoaderBlock == NULL)
    {
        DPRINT1("KeStartAllProcessors: loader block is not initialized\n");
        return;
    }

    BootCr4 = __readcr4();
#if defined(_AMD64_LA57_)
    if ((BootCr4 & (1ULL << 12)) == 0)
    {
        DPRINT1("KeStartAllProcessors: ntkrla57 requires active CR4.LA57\n");
        return;
    }
#endif

    /* Preserve the boot processor's loader data. The HAL startup interface
     * passes this shared loader block to KiSystemStartup on each AP.
     */
    BootKernelStack = (PVOID)KeLoaderBlock->KernelStack;
    BootThread = (PVOID)KeLoaderBlock->Thread;
    BootProcess = (PVOID)KeLoaderBlock->Process;
    BootPrcb = (PVOID)KeLoaderBlock->Prcb;

    MaximumProcessors = min(KeMaximumProcessors, MAXIMUM_PROCESSORS);

    /* Apply the same boot-time and run-time processor limits as i386. */
    if (KeNumprocSpecified)
        MaximumProcessors = min(MaximumProcessors, KeNumprocSpecified);

    if (KeBootprocSpecified)
        MaximumProcessors = min(MaximumProcessors, KeBootprocSpecified);

    /* The boot processor is already running. */
    StartedProcessors = (ULONG)KeNumberProcessors;
    if (StartedProcessors == 0)
        StartedProcessors = 1;

    if (StartedProcessors >= MaximumProcessors)
        return;

    /* Capture the BSP descriptor tables once; every AP gets private copies. */
    __sgdt(&BspGdt.Limit);
    __sidt(&BspIdt.Limit);

    if ((ULONG)BspGdt.Limit + 1 > sizeof(((PAPINFO)0)->Gdt) ||
        (ULONG)BspIdt.Limit + 1 > sizeof(((PAPINFO)0)->Idt))
    {
        DPRINT1("KeStartAllProcessors: BSP descriptor tables exceed AP storage\n");
        return;
    }

    for (ProcessorNumber = StartedProcessors;
         ProcessorNumber < MaximumProcessors;
         ++ProcessorNumber)
    {
        /* Allocate an aligned AP control block. Pool allocations are not
         * required to satisfy the descriptor-table alignment, so over-allocate
         * and align the usable address explicitly.
         */
        APInfoAllocation = ExAllocatePoolZero(NonPagedPool,
                                               sizeof(*APInfo) + PAGE_SIZE,
                                               TAG_KERNEL);
        if (APInfoAllocation == NULL)
            break;

        APInfo = (PAPINFO)ALIGN_UP_POINTER_BY(APInfoAllocation, PAGE_SIZE);
        ASSERT(ALIGN_DOWN_POINTER_BY(APInfo, PAGE_SIZE) == APInfo);

        KernelStack = MmCreateKernelStack(FALSE, 0);
        if (KernelStack == NULL)
            break;

        DpcStack = MmCreateKernelStack(FALSE, 0);
        if (DpcStack == NULL)
            break;

        DoubleFaultStack = MmCreateKernelStack(FALSE, 0);
        if (DoubleFaultStack == NULL)
            break;

        McheckStack = MmCreateKernelStack(FALSE, 0);
        if (McheckStack == NULL)
            break;

        NmiStack = MmCreateKernelStack(FALSE, 0);
        if (NmiStack == NULL)
            break;

        RtlCopyMemory(APInfo->Gdt, BspGdt.Base, BspGdt.Limit + 1);
        RtlCopyMemory(APInfo->Idt, BspIdt.Base, BspIdt.Limit + 1);

        /* Initialize the per-processor PCR, PRCB and TSS. This also installs
         * the AP's private TSS descriptor in its copied GDT.
         */
        KiInitializeProcessorBootStructures(ProcessorNumber,
                                             &APInfo->Pcr,
                                             APInfo->Gdt,
                                             APInfo->Idt,
                                             &APInfo->Tss,
                                             &APInfo->Thread.Tcb,
                                             KernelStack,
                                             DpcStack,
                                             DoubleFaultStack,
                                             McheckStack,
                                             NmiStack);

        ProcessorState = &APInfo->Pcr.Prcb.ProcessorState;
        RtlZeroMemory(ProcessorState, sizeof(*ProcessorState));

        /* Start the AP with the current paging environment (4-level or LA57)
         * and the private descriptor tables prepared above.
         */
        ProcessorState->SpecialRegisters.Cr0 = __readcr0();
        ProcessorState->SpecialRegisters.Cr2 = __readcr2();
        ProcessorState->SpecialRegisters.Cr3 = __readcr3();
        ProcessorState->SpecialRegisters.Cr4 = BootCr4;
        ProcessorState->SpecialRegisters.Cr8 = 0;
        ProcessorState->SpecialRegisters.MxCsr = INITIAL_MXCSR;
        ProcessorState->SpecialRegisters.Gdtr.Base = APInfo->Gdt;
        ProcessorState->SpecialRegisters.Gdtr.Limit = sizeof(APInfo->Gdt) - 1;
        ProcessorState->SpecialRegisters.Idtr.Base = APInfo->Idt;
        ProcessorState->SpecialRegisters.Idtr.Limit = sizeof(APInfo->Idt) - 1;
        ProcessorState->SpecialRegisters.Tr = KGDT64_SYS_TSS;
        ProcessorState->SpecialRegisters.Ldtr = 0;

        ProcessorState->ContextFrame.ContextFlags = CONTEXT_ALL;
        ProcessorState->ContextFrame.SegCs = KGDT64_R0_CODE;
        ProcessorState->ContextFrame.SegDs = KGDT64_R0_DATA;
        ProcessorState->ContextFrame.SegEs = KGDT64_R0_DATA;
        ProcessorState->ContextFrame.SegSs = KGDT64_R0_DATA;
        ProcessorState->ContextFrame.SegFs = 0;
        ProcessorState->ContextFrame.SegGs = 0;
        ProcessorState->ContextFrame.Rip = (ULONG64)KiSystemStartup;
        ProcessorState->ContextFrame.Rcx = (ULONG64)KeLoaderBlock;
        ProcessorState->ContextFrame.Rsp = (ULONG64)KernelStack - 0x28;
        /* Do not inherit transient BSP flags (TF, DF, AC or IF). */
        ProcessorState->ContextFrame.EFlags = 2;

        /* KiSystemStartup is non-returning. Reserve the x64 home space and
         * provide a harmless return slot for the initial entry stack.
         */
        *(PULONG64)ProcessorState->ContextFrame.Rsp = 0;

        /* Publish the AP's startup data through the shared loader block.
         * AP startup is serialized: the AP clears Prcb only after it has
         * consumed these fields and switched to its own boot stack.
         */
        KeLoaderBlock->KernelStack = (ULONG_PTR)KernelStack;
        KeLoaderBlock->Thread = (ULONG_PTR)&APInfo->Thread.Tcb;
        KeLoaderBlock->Process = (ULONG_PTR)BootProcess;
        KeMemoryBarrier();
        KeLoaderBlock->Prcb = (ULONG_PTR)&APInfo->Pcr.Prcb;
        KeMemoryBarrier();

        DPRINT("KeStartAllProcessors: starting AMD64%s processor %lu\n",
               (BootCr4 & (1ULL << 12)) ? " LA57" : "",
               ProcessorNumber);

        if (!HalStartNextProcessor(KeLoaderBlock, ProcessorState))
        {
            DPRINT1("KeStartAllProcessors: HAL could not start processor %lu\n",
                    ProcessorNumber);
            break;
        }

        /* HAL has observed the AP. It owns its stack and PCR even if the
         * kernel acknowledgement times out; fail-stop rather than free them. */
        {
            ULONG Wait;
            for (Wait = 0; Wait < 100000; ++Wait)
            {
                KeMemoryBarrier();
                if (!*(volatile ULONG_PTR *)&KeLoaderBlock->Prcb)
                    break;
                KeStallExecutionProcessor(100);
            }
            if (Wait == 100000)
                KeBugCheckEx(HAL_INITIALIZATION_FAILED, ProcessorNumber,
                             (ULONG_PTR)&APInfo->Pcr.Prcb,
                             (ULONG_PTR)KernelStack, 0);
            KeMemoryBarrier();
        }

        DPRINT("KeStartAllProcessors: processor %lu is online\n",
               ProcessorNumber);

        /* The AP now owns its PCR, stacks and descriptor tables. Do not free
         * them; restore the shared loader block before preparing another AP.
         */
        KeLoaderBlock->KernelStack = (ULONG_PTR)BootKernelStack;
        KeLoaderBlock->Thread = (ULONG_PTR)BootThread;
        KeLoaderBlock->Process = (ULONG_PTR)BootProcess;
        KeLoaderBlock->Prcb = (ULONG_PTR)BootPrcb;

        APInfoAllocation = NULL;
        APInfo = NULL;
        KernelStack = NULL;
        DpcStack = NULL;
        DoubleFaultStack = NULL;
        McheckStack = NULL;
        NmiStack = NULL;

        StartedProcessors++;
    }

    /* Release resources belonging to the AP that failed allocation or
     * could not be started. Successfully started AP resources were detached
     * from these local variables and remain resident.
     */
    if (APInfoAllocation)
        ExFreePoolWithTag(APInfoAllocation, TAG_KERNEL);

    if (KernelStack)
        MmDeleteKernelStack(KernelStack, FALSE);

    if (DpcStack)
        MmDeleteKernelStack(DpcStack, FALSE);

    if (DoubleFaultStack)
        MmDeleteKernelStack(DoubleFaultStack, FALSE);

    if (McheckStack)
        MmDeleteKernelStack(McheckStack, FALSE);

    if (NmiStack)
        MmDeleteKernelStack(NmiStack, FALSE);

    /* Never leave the loader block pointing at an AP that did not start. */
    KeLoaderBlock->KernelStack = (ULONG_PTR)BootKernelStack;
    KeLoaderBlock->Thread = (ULONG_PTR)BootThread;
    KeLoaderBlock->Process = (ULONG_PTR)BootProcess;
    KeLoaderBlock->Prcb = (ULONG_PTR)BootPrcb;

    DPRINT1("KeStartAllProcessors: %lu processor(s) online\n",
            StartedProcessors);
}
