/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Architecture specific source file to hold multiprocessor functions
 * COPYRIGHT:   Copyright 2023 Justin Miller <justin.miller@reactos.org>
 *              Copyright 2023 Victor Perevertkin <victor.perevertkin@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

typedef struct _APINFO
{
    DECLSPEC_ALIGN(PAGE_SIZE) KIDTENTRY Idt[256];
    DECLSPEC_ALIGN(PAGE_SIZE) KGDTENTRY Gdt[128];
    DECLSPEC_ALIGN(16) UINT8 NMIStackData[DOUBLE_FAULT_STACK_SIZE];
    DECLSPEC_ALIGN(16) UINT8 DoubleFaultStackData[DOUBLE_FAULT_STACK_SIZE];

    KIPCR Pcr;
    ETHREAD Thread;
    KTSS Tss;
    KTSS TssDoubleFault;
    KTSS TssNMI;
} APINFO, *PAPINFO;

typedef struct _AP_SETUP_STACK
{
    PVOID ReturnAddr;
    PVOID KxLoaderBlock;
} AP_SETUP_STACK, *PAP_SETUP_STACK; // Note: expected layout only for 32-bit x86

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
VOID
NTAPI
KeStartAllProcessors(VOID)
{
    PVOID KernelStack = NULL, DPCStack = NULL;
    PAPINFO APInfo = NULL;
    ULONG ProcessorCount;
    ULONG MaximumProcessors;
    ULONG_PTR SavedKernelStack = KeLoaderBlock->KernelStack;
    ULONG_PTR SavedThread = KeLoaderBlock->Thread;
    ULONG_PTR SavedPrcb = KeLoaderBlock->Prcb;


    /* NOTE: NT6+ HAL exports HalEnumerateProcessors() and
     * HalQueryMaximumProcessorCount() that help determining
     * the number of detected processors on the system. */
    MaximumProcessors = min(KeMaximumProcessors, MAXIMUM_PROCESSORS);

    /* Limit the number of processors we can start at run-time */
    if (KeNumprocSpecified)
        MaximumProcessors = min(MaximumProcessors, KeNumprocSpecified);

    /* Limit also the number of processors we can start during boot-time */
    if (KeBootprocSpecified)
        MaximumProcessors = min(MaximumProcessors, KeBootprocSpecified);

    // TODO: Support processor nodes

    /* Start ProcessorCount at 1 because we already have the boot CPU */
    for (ProcessorCount = 1; ProcessorCount < MaximumProcessors; ++ProcessorCount)
    {
        KernelStack = NULL;
        DPCStack = NULL;

        // Allocate structures for a new CPU.
        APInfo = ExAllocatePoolZero(NonPagedPool, sizeof(*APInfo), TAG_KERNEL);
        if (!APInfo)
            break;
        ASSERT(ALIGN_DOWN_POINTER_BY(APInfo, PAGE_SIZE) == APInfo);

        KernelStack = MmCreateKernelStack(FALSE, 0);
        if (!KernelStack)
            break;

        DPCStack = MmCreateKernelStack(FALSE, 0);
        if (!DPCStack)
            break;

        // Initalize a new PCR for the specific AP
        KiInitializePcr(ProcessorCount,
                        &APInfo->Pcr,
                        &APInfo->Idt[0],
                        &APInfo->Gdt[0],
                        &APInfo->Tss,
                        (PKTHREAD)&APInfo->Thread,
                        DPCStack);

        // Prepare descriptor tables
        KDESCRIPTOR bspGdt, bspIdt;
        __sgdt(&bspGdt.Limit);
        __sidt(&bspIdt.Limit);
        if ((ULONG)bspGdt.Limit + 1 > sizeof(APInfo->Gdt) ||
            (ULONG)bspGdt.Limit + 1 < KGDT_NMI_TSS + sizeof(KGDTENTRY) ||
            (ULONG)bspIdt.Limit + 1 != sizeof(APInfo->Idt))
            break;

        RtlCopyMemory(&APInfo->Gdt, (PVOID)bspGdt.Base, bspGdt.Limit + 1);
        RtlCopyMemory(&APInfo->Idt, (PVOID)bspIdt.Base, bspIdt.Limit + 1);

        /* The AP needs its own initialized TSS and exception task state.
           Copy the valid BSP templates before rebasing the descriptors. */
        {
            const USHORT Selectors[] = {KGDT_TSS, KGDT_DF_TSS, KGDT_NMI_TSS};
            PKTSS Targets[] = {&APInfo->Tss, &APInfo->TssDoubleFault, &APInfo->TssNMI};
            ULONG i;
            for (i = 0; i < RTL_NUMBER_OF(Selectors); ++i)
            {
                PKGDTENTRY Entry = KiGetGdtEntry(&APInfo->Gdt, Selectors[i]);
                ULONG_PTR Base = Entry->BaseLow |
                    ((ULONG)Entry->HighWord.Bytes.BaseMid << 16) |
                    ((ULONG)Entry->HighWord.Bytes.BaseHi << 24);
                /* Only the normal TSS has a full I/O permission bitmap.
                   KiDoubleFaultTSS and KiNMITSS stop at KTSS_IO_MAPS. */
                SIZE_T Bytes = i ? KTSS_IO_MAPS : sizeof(KTSS);
                RtlCopyMemory(Targets[i], (PVOID)Base, Bytes);
                if (i)
                {
                    /* Offset just beyond the descriptor limit means no
                       I/O permission bitmap is available to this task. */
                    Entry->LimitLow = KTSS_IO_MAPS - 1;
                    Entry->HighWord.Bits.LimitHi = 0;
                    Targets[i]->IoMapBase = KTSS_IO_MAPS;
                }
                Targets[i]->CR3 = __readcr3();
                Targets[i]->Backlink = 0;
                Entry->HighWord.Bits.Type = I386_TSS;
            }
            APInfo->Tss.Esp0 = (ULONG_PTR)KernelStack;
        }

        KiSetGdtDescriptorBase(KiGetGdtEntry(&APInfo->Gdt, KGDT_R0_PCR), (ULONG_PTR)&APInfo->Pcr);
        KiSetGdtDescriptorBase(KiGetGdtEntry(&APInfo->Gdt, KGDT_DF_TSS), (ULONG_PTR)&APInfo->TssDoubleFault);
        KiSetGdtDescriptorBase(KiGetGdtEntry(&APInfo->Gdt, KGDT_NMI_TSS), (ULONG_PTR)&APInfo->TssNMI);

        KiSetGdtDescriptorBase(KiGetGdtEntry(&APInfo->Gdt, KGDT_TSS), (ULONG_PTR)&APInfo->Tss);
        // Clear TSS Busy flag (aka set the type to "TSS (Available)")
        KiGetGdtEntry(&APInfo->Gdt, KGDT_TSS)->HighWord.Bits.Type = I386_TSS;

        APInfo->TssDoubleFault.Esp0 = APInfo->TssDoubleFault.Esp =
            (ULONG_PTR)APInfo->DoubleFaultStackData + sizeof(APInfo->DoubleFaultStackData);
        APInfo->TssNMI.Esp0 = APInfo->TssNMI.Esp =
            (ULONG_PTR)APInfo->NMIStackData + sizeof(APInfo->NMIStackData);
        /* Task switches must load this CPU's PCR selector. */
        APInfo->TssDoubleFault.Fs = KGDT_R0_PCR;
        APInfo->TssNMI.Fs = KGDT_R0_PCR;


        // Fill the processor state
        PKPROCESSOR_STATE ProcessorState = &APInfo->Pcr.Prcb->ProcessorState;
        RtlZeroMemory(ProcessorState, sizeof(*ProcessorState));

        ProcessorState->SpecialRegisters.Cr0 = __readcr0();
        ProcessorState->SpecialRegisters.Cr3 = __readcr3();
        ProcessorState->SpecialRegisters.Cr4 = __readcr4();

        ProcessorState->ContextFrame.SegCs = KGDT_R0_CODE;
        ProcessorState->ContextFrame.SegDs = KGDT_R3_DATA;
        ProcessorState->ContextFrame.SegEs = KGDT_R3_DATA;
        ProcessorState->ContextFrame.SegSs = KGDT_R0_DATA;
        ProcessorState->ContextFrame.SegFs = KGDT_R0_PCR;

        ProcessorState->SpecialRegisters.Gdtr.Base = (ULONG_PTR)APInfo->Gdt;
        ProcessorState->SpecialRegisters.Gdtr.Limit = sizeof(APInfo->Gdt) - 1;
        ProcessorState->SpecialRegisters.Idtr.Base = (ULONG_PTR)APInfo->Idt;
        ProcessorState->SpecialRegisters.Idtr.Limit = sizeof(APInfo->Idt) - 1;

        ProcessorState->SpecialRegisters.Tr = KGDT_TSS;

        /* HAL returns into a C entry point without a CALL. Reserve padding
         * so the synthetic return slot has the same alignment as a CALL. */
        ProcessorState->ContextFrame.Esp = ((ULONG_PTR)KernelStack & ~(ULONG_PTR)15) - 4;
        ProcessorState->ContextFrame.Eip = (ULONG_PTR)KiSystemStartup;
        /* AP entry is not a continuation of the BSP's thread. Start with
         * reserved bit 1 set, IF/DF/TF/NT and virtual-8086 state cleared. */
        ProcessorState->ContextFrame.EFlags = 2;

        ProcessorState->ContextFrame.Esp = (ULONG)((ULONG_PTR)ProcessorState->ContextFrame.Esp - sizeof(AP_SETUP_STACK));
        PAP_SETUP_STACK ApStack = (PAP_SETUP_STACK)ProcessorState->ContextFrame.Esp;
        ApStack->KxLoaderBlock = KeLoaderBlock;
        ApStack->ReturnAddr = NULL;

        // Update the LOADER_PARAMETER_BLOCK structure for the new processor
        KeLoaderBlock->KernelStack = (ULONG_PTR)KernelStack;
        KeLoaderBlock->Prcb = (ULONG_PTR)APInfo->Pcr.Prcb;
        KeLoaderBlock->Thread = (ULONG_PTR)&APInfo->Thread;
        /* Publish the complete PCR, stack and loader handoff before HAL releases the AP. */
        KeMemoryBarrier();


        // Start the CPU
        DPRINT("Attempting to Start a CPU with number: %lu\n", ProcessorCount);
        if (!HalStartNextProcessor(KeLoaderBlock, ProcessorState))
        {
            break;
        }

        // And wait for it to start
        {
            ULONG Wait;
            /* HAL has observed this processor. Once it is executing kernel
               code it is unsafe to free its PCR or stack on timeout. */
            for (Wait = 0; Wait < 100000; ++Wait)
            {
                KeMemoryBarrier();
                if (!InterlockedCompareExchange((PLONG)&KeLoaderBlock->Prcb, 0, 0))
                    break;
                KeStallExecutionProcessor(100);
            }
            if (Wait == 100000)
                KeBugCheckEx(HAL_INITIALIZATION_FAILED, ProcessorCount,
                             (ULONG_PTR)APInfo->Pcr.Prcb,
                             (ULONG_PTR)KernelStack, 0);
            /* Pair with the AP's publication barrier before next startup. */
            KeMemoryBarrier();
        }

        /* The AP now owns these objects. Never free the last successful
           processor's stack or PCR when the loop reaches its limit. */
        APInfo = NULL;
        KernelStack = NULL;
        DPCStack = NULL;

    }

    if (APInfo)
        KiProcessorBlock[ProcessorCount] = NULL;
    /* Restore the boot CPU's handoff; the APs own their private structures. */
    KeLoaderBlock->KernelStack = SavedKernelStack;
    KeLoaderBlock->Thread = SavedThread;
    KeLoaderBlock->Prcb = SavedPrcb;

    // The last CPU didn't start - clean the data
    ProcessorCount--;

    if (APInfo)
        ExFreePoolWithTag(APInfo, TAG_KERNEL);
    if (KernelStack)
        MmDeleteKernelStack(KernelStack, FALSE);
    if (DPCStack)
        MmDeleteKernelStack(DPCStack, FALSE);

    DPRINT1("KeStartAllProcessors: Successful AP startup count is %lu\n", ProcessorCount);
}
