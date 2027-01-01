/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS kernel
 * FILE:            ntoskrnl/ke/amd64/thrdini.c
 * PURPOSE:         amd64 Thread Context Creation
 * PROGRAMMER:      Timo Kreuzer (timo.kreuzer@reactos.org)
 *                  Alex Ionescu (alex@relsoft.net)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

extern void KiInvalidSystemThreadStartupExit(void);
extern void KiUserThreadStartupExit(void);
extern void KiServiceExit3(void);
extern void KiReloadWow64Fs(void);

typedef struct _KUINIT_FRAME
{
    KSWITCH_FRAME CtxSwitchFrame;
    KSTART_FRAME StartFrame;
    KEXCEPTION_FRAME ExceptionFrame;
    KTRAP_FRAME TrapFrame;
    //FX_SAVE_AREA FxSaveArea;
} KUINIT_FRAME, *PKUINIT_FRAME;

typedef struct _KKINIT_FRAME
{
    KSWITCH_FRAME CtxSwitchFrame;
    KSTART_FRAME StartFrame;
    //FX_SAVE_AREA FxSaveArea;
} KKINIT_FRAME, *PKKINIT_FRAME;

/* FUNCTIONS *****************************************************************/

/*
 * The Vista SP2 KTHREAD has no StateSaveArea pointer. The per-thread
 * XSAVE allocation starts at the aligned top of StackBase; callbacks
 * can change InitialStack without moving that allocation.
 */
static
XSAVE_FORMAT*
KiGetThreadXStateArea(_In_ PKTHREAD Thread)
{
#if RC95_VISTA_SP2_THREAD_LAYOUT
    return (XSAVE_FORMAT*)ALIGN_DOWN_POINTER_BY(
        (PUCHAR)Thread->StackBase - KeXStateLength, 64);
#else
    return Thread->StateSaveArea;
#endif
}

VOID
NTAPI
KiInitializeContextThread(IN PKTHREAD Thread,
                           IN PKSYSTEM_ROUTINE SystemRoutine,
                           IN PKSTART_ROUTINE StartRoutine,
                           IN PVOID StartContext,
                           IN PCONTEXT Context)
{
    PKSTART_FRAME StartFrame;
    PKSWITCH_FRAME CtxSwitchFrame;
    PKTRAP_FRAME TrapFrame;
    PKEXCEPTION_FRAME ExceptionFrame;
    ULONG ContextFlags;
    PVOID InitialStack;

    /* Allocate space on the stack for the XSAVE area */
    InitialStack = (PUCHAR)Thread->InitialStack - KeXStateLength;
    InitialStack = ALIGN_DOWN_POINTER_BY(InitialStack, 64);
    Thread->InitialStack = InitialStack;

    /* Initialize the state save area */
#if !RC95_VISTA_SP2_THREAD_LAYOUT
    Thread->StateSaveArea = InitialStack;
#endif
    RtlZeroMemory(InitialStack, KeXStateLength);
    ((XSAVE_FORMAT*)InitialStack)->MxCsr = INITIAL_MXCSR;
    ((XSAVE_FORMAT*)InitialStack)->ControlWord = INITIAL_FPCSR;

    /* Check if we use XSAVE */
    if (KeFeatureBits & KF_XSTATE)
    {
        /* Enable the mask for legacy floating point state */
        PXSAVE_AREA XSaveArea = (PXSAVE_AREA)InitialStack;
        XSaveArea->Header.Mask |= XSTATE_MASK_LEGACY_FLOATING_POINT;

        /* Special initialization for XSAVES */
        if (KeFeatureBits & KF_XSAVES)
        {
            /* Set bit 63 in XCOMP_BV to mark the area as compacted.
               XRSTORS requires this and will #GP otherwise.
               Also mark legacy FP as compacted. */
            XSaveArea->Header.CompactionMask |= 0x8000000000000000ULL |
                                                XSTATE_MASK_LEGACY_FLOATING_POINT;
        }
    }

    /* Check if this is a With-Context Thread */
    if (Context)
    {
        PKUINIT_FRAME InitFrame;

        /* Set up the Initial Frame */
        InitFrame = ((PKUINIT_FRAME)Thread->InitialStack) - 1;
        StartFrame = &InitFrame->StartFrame;
        CtxSwitchFrame = &InitFrame->CtxSwitchFrame;

        /* Save back the new value of the kernel stack. */
        Thread->KernelStack = (PVOID)InitFrame;

        /* Tell the thread it will run in User Mode */
        Thread->PreviousMode = UserMode;

        /* Set the Thread's NPX State */
        Thread->NpxState = SharedUserData->XState.EnabledFeatures;
        Thread->Header.NpxIrql = PASSIVE_LEVEL;

        /* Make sure, we have control registers, disable debug registers */
        ASSERT((Context->ContextFlags & CONTEXT_CONTROL) == CONTEXT_CONTROL);
        ContextFlags = Context->ContextFlags & ~CONTEXT_DEBUG_REGISTERS;

        /* Zero-initialize the Trap Frame and exception frame */
        TrapFrame = &InitFrame->TrapFrame;
        RtlZeroMemory(TrapFrame, sizeof(KTRAP_FRAME));
        ExceptionFrame = &InitFrame->ExceptionFrame;
        RtlZeroMemory(ExceptionFrame, sizeof(KEXCEPTION_FRAME));

        /* Copy integer registers */
        TrapFrame->Rax = Context->Rax;
        TrapFrame->Rcx = Context->Rcx;
        TrapFrame->Rdx = Context->Rdx;
        TrapFrame->Rbp = 0; // Context->Rbp; // 0 on Vista, copied on Win 10
        TrapFrame->R8 = Context->R8;
        TrapFrame->R9 = Context->R9;
        TrapFrame->R10 = Context->R10;
        TrapFrame->R11 = Context->R11;
        ExceptionFrame->Rbx = Context->Rbx;
        ExceptionFrame->Rsi = Context->Rsi;
        ExceptionFrame->Rdi = Context->Rdi;
        ExceptionFrame->R12 = Context->R12;
        ExceptionFrame->R13 = Context->R13;
        ExceptionFrame->R14 = Context->R14;
        ExceptionFrame->R15 = Context->R15;

        /* Copy RIP, RSP, EFLAGS */
        TrapFrame->Rip = Context->Rip;
        TrapFrame->Rsp = Context->Rsp;
        TrapFrame->EFlags = Context->EFlags;

        /* Sanitize EFLAGS */
        TrapFrame->EFlags &= EFLAGS_USER_THREAD_SANITIZE;
        TrapFrame->EFlags |= EFLAGS_INTERRUPT_MASK;

        /* Set user mode segment selectors */
        TrapFrame->SegDs = KGDT64_R3_DATA | RPL_MASK;
        TrapFrame->SegEs = KGDT64_R3_DATA | RPL_MASK;
        TrapFrame->SegFs = KGDT64_R3_CMTEB | RPL_MASK;
        TrapFrame->SegGs = KGDT64_R3_DATA | RPL_MASK;
        TrapFrame->SegCs = KGDT64_R3_CODE | RPL_MASK;
        TrapFrame->SegSs = KGDT64_R3_DATA | RPL_MASK;

        /* Clear DR7 */
        TrapFrame->Dr7 = 0;

        /* Initialize floating point state */
        TrapFrame->MxCsr = INITIAL_MXCSR;

        /* Set the previous mode as user */
        TrapFrame->PreviousMode = UserMode;

        /* Terminate the Exception Handler List */
        TrapFrame->ExceptionFrame = 0;

        /* KiThreadStartup returns to KiUserThreadStartupExit */
        StartFrame->Return = (ULONG64)KiUserThreadStartupExit;

        /* KiUserThreadStartupExit returns to KiServiceExit3 */
        ExceptionFrame->Return = (ULONG64)KiServiceExit3;

        /* Allocate home space on the stack */
        TrapFrame->Rsp -= 5 * sizeof(PVOID);
    }
    else
    {
        PKKINIT_FRAME InitFrame;

        /* Set up the Initial Frame for the system thread */
        InitFrame = ((PKKINIT_FRAME)Thread->InitialStack) - 1;
        StartFrame = &InitFrame->StartFrame;
        CtxSwitchFrame = &InitFrame->CtxSwitchFrame;

        /* Save back the new value of the kernel stack. */
        Thread->KernelStack = (PVOID)InitFrame;

        /* Tell the thread it will run in Kernel Mode */
        Thread->PreviousMode = KernelMode;

        /* No NPX State */
        Thread->NpxState = 0;

        /* This must never return! */
        StartFrame->Return = (ULONG64)KiInvalidSystemThreadStartupExit;
    }

    /* Set up the Context Switch Frame */
    CtxSwitchFrame->Return = (ULONG64)KiThreadStartup;
    CtxSwitchFrame->ApcBypass = TRUE;

    StartFrame->P1Home = (ULONG64)StartRoutine;
    StartFrame->P2Home = (ULONG64)StartContext;
    StartFrame->P3Home = 0;
    StartFrame->P4Home = (ULONG64)SystemRoutine;
    StartFrame->Reserved = 0;
}

/* Only the eight-byte data descriptor is written; the following GDT
 * slot must not be touched. A zero base clears the previous thread binding. */
VOID
KiSetWow64Teb32(ULONG Base)
{
    PKIPCR Pcr = (PKIPCR)KeGetPcr();
    PKGDTENTRY64 Entry = KiGetGdtEntry(Pcr->GdtBase, KGDT64_R3_CMTEB);
    KGDTENTRY64 Descriptor;

    RtlZeroMemory(&Descriptor, sizeof(Descriptor));
    Descriptor.BaseLow = (USHORT)Base;
    Descriptor.Bits.BaseMiddle = (Base >> 16) & 0xff;
    Descriptor.Bits.BaseHigh = (Base >> 24) & 0xff;
    Descriptor.Bits.Type = 0x13; /* Accessed, writable ordinary data descriptor. */
    Descriptor.Bits.Dpl = 3;
    Descriptor.Bits.Present = 1;
    Descriptor.Bits.DefaultBig = 1;
    if (Base)
    {
        Descriptor.LimitLow = (USHORT)(sizeof(TEB32) - 1);
        Descriptor.Bits.LimitHigh = (ULONG)((sizeof(TEB32) - 1) >> 16);
    }
    else
    {
        Descriptor.LimitLow = 0xffff;
        Descriptor.Bits.LimitHigh = 0xf;
        Descriptor.Bits.Granularity = 1;
    }
    Entry->Alignment = Descriptor.Alignment;
    KiReloadWow64Fs();
}

BOOLEAN
KiSwapContextResume(
    _In_ BOOLEAN ApcBypass,
    _In_ PKTHREAD OldThread,
    _In_ PKTHREAD NewThread)
{
    PKIPCR Pcr = (PKIPCR)KeGetPcr();
    PKPROCESS OldProcess, NewProcess;
    ULONG64 CurrentCycleTime, ElapsedCycles;

    /* Setup ring 0 stack pointer */
    Pcr->TssBase->Rsp0 = (ULONG64)NewThread->InitialStack;
    Pcr->Prcb.RspBase = Pcr->TssBase->Rsp0;

    /* Save old thread's extended state */
    if (OldThread->NpxState != 0)
    {
        KiSaveXState(KiGetThreadXStateArea(OldThread), OldThread->NpxState);
    }

    /* Load new thread's extended state */
    if (NewThread->NpxState != 0)
    {
        KiRestoreXState(KiGetThreadXStateArea(NewThread), NewThread->NpxState);
    }

    /* Now we are the new thread. Check if it's in a new process */
    OldProcess = OldThread->ApcState.Process;
    NewProcess = NewThread->ApcState.Process;
    if (OldProcess != NewProcess)
    {
        /* Switch address space and flush TLB */
        __writecr3(RC95_PROCESS_DIRECTORY_BASE(NewProcess));

        /* Set new TSS fields */
        //Pcr->TssBase->IoMapBase = NewProcess->IopmOffset;
    }

    /* Update the old thread's cycle time */
    CurrentCycleTime = __rdtsc();
    ElapsedCycles = KiElapsedCycles(CurrentCycleTime, Pcr->Prcb.StartCycles);
    KiWriteThreadCycleTime(OldThread, KiReadThreadCycleTime(OldThread) + ElapsedCycles);
    KiChargeProcessCycleTime(OldProcess, ElapsedCycles);
    Pcr->Prcb.StartCycles = CurrentCycleTime;

    /* Set TEB pointer and GS base */
    Pcr->NtTib.Self = (PVOID)NewThread->Teb;
    if (NewThread->Teb)
    {
       /* This will switch the usermode gs */
       __writemsr(MSR_GS_SWAP, (ULONG64)NewThread->Teb);


    }

    /* Never retain the previous thread's FS base across migration or a
     * switch to a native/system thread. Prepared-but-inactive PE32 processes
     * do not get an implicit binding. */
    if (((PETHREAD)OldThread)->Rc95Wow64Teb32 ||
        ((PETHREAD)NewThread)->Rc95Wow64Teb32)
        KiSetWow64Teb32(((PETHREAD)NewThread)->Rc95Wow64Teb32);

    /* Increase context switch count */
    Pcr->ContextSwitches++;
    NewThread->ContextSwitches++;

    /* DPCs shouldn't be active */
    if (Pcr->Prcb.DpcRoutineActive)
    {
        /* Crash the machine */
        KeBugCheckEx(ATTEMPTED_SWITCH_FROM_DPC,
                     (ULONG_PTR)OldThread,
                     (ULONG_PTR)NewThread,
                     (ULONG_PTR)OldThread->InitialStack,
                     0);
    }

    /* Old thread os no longer busy */
#if (NTDDI_VERSION >= NTDDI_WIN7)
    OldThread->Running = FALSE;
#else
    OldThread->SwapBusy = FALSE;
#endif

    /* Kernel APCs may be pending */
    if (NewThread->ApcState.KernelApcPending)
    {
        /* Are APCs enabled? */
        if ((NewThread->SpecialApcDisable == 0) &&
            (ApcBypass == 0))
        {
            /* Return TRUE to indicate that we want APCs to be delivered */
            return TRUE;
        }

        /* Request an APC interrupt to be delivered later */
        HalRequestSoftwareInterrupt(APC_LEVEL);
    }

    /* Return stating that no kernel APCs are pending*/
    return FALSE;
}

/* EOF */


