/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GNU GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/apic/apic.c
 * PURPOSE:         HAL APIC Management and Control Code
 * PROGRAMMERS:     Timo Kreuzer (timo.kreuzer@reactos.org)
 * REFERENCES:      https://web.archive.org/web/20190407074221/http://www.joseflores.com/docs/ExploringIrql.html
 *                  https://www.codeproject.com/KB/system/soviet_kernel_hack.aspx
 *                  http://bbs.unixmap.net/thread-2022-1-1.html (DEAD_LINK)
 *                  https://codemachine.com/articles/interrupt_dispatching.html
 *                  https://www.osronline.com/article.cfm%5Earticle=211.htm
 */

/* INCLUDES *******************************************************************/

#include <hal.h>
#include "apicp.h"
#include <reactos/hiberapic.h>
#include <smp.h>
#define NDEBUG
#include <debug.h>

#ifndef _M_AMD64
#define APIC_LAZY_IRQL
#endif

/* GLOBALS ********************************************************************/

ULONG ApicVersion;

/* Always updated together. */
UCHAR HalpVectorToIndex[256];
UCHAR HalpGsivToVector[256];

extern HALP_APIC_INFO_TABLE HalpApicInfoTable;

typedef struct _HALP_IOAPIC_UNIT
{
    ULONG_PTR Base;
    ULONG PhysicalBase;
    ULONG InputBase;
    ULONG InputCount;
    ULONG ApicId;
} HALP_IOAPIC_UNIT, *PHALP_IOAPIC_UNIT;

/* I/O APICs in use, the first one is mapped at IOAPIC_BASE */
HALP_IOAPIC_UNIT HalpIoApics[HALP_MAX_IOAPICS];
ULONG HalpIoApicCount;

/* One past the highest input served by an I/O APIC */
ULONG HalpMaxGsi;
static volatile LONG HalpIoApicLock;

/* IOREGSEL/IOWIN and the allocation/shadow tables form one transaction.
 * Disable local interrupts before taking the lock; no firmware callback
 * or other external routine is called with this lock held. */
static ULONG_PTR
HalpLockIoApic(VOID)
{
    ULONG_PTR Flags = __readeflags();
    _disable();
    while (InterlockedCompareExchange(&HalpIoApicLock, 1, 0) != 0)
        YieldProcessor();
    return Flags;
}

static VOID
HalpUnlockIoApic(ULONG_PTR Flags)
{
    InterlockedExchange(&HalpIoApicLock, 0);
    if (Flags & EFLAGS_INTERRUPT_MASK)
        _enable();
}

/* Input of the RTC periodic interrupt (ISA IRQ 8, or what the firmware routes it to) */
ULONG HalpClockInput = APIC_CLOCK_INDEX;

/*
 * Last value written to each redirection entry
 * This is done for a few reasons but the biggest benefit
 * is preperation for ACPI Sleep. Which we need to cache the last
 * known state to restore. IOAPIC data lost during ACPI Sleep!
 */
IOAPIC_REDIRECTION_REGISTER HalpIoApicShadow[HALP_MAX_INPUTS];

#ifndef _M_AMD64
const UCHAR
HalpIRQLtoTPR[32] =
{
    0x00, /*  0 PASSIVE_LEVEL */
    0x3d, /*  1 APC_LEVEL */
    0x41, /*  2 DISPATCH_LEVEL */
    0x41, /*  3 \  */
    0x51, /*  4  \ */
    0x61, /*  5  | */
    0x71, /*  6  | */
    0x81, /*  7  | */
    0x91, /*  8  | */
    0xa1, /*  9  | */
    0xb1, /* 10  | */
    0xb1, /* 11  | */
    0xb1, /* 12  | */
    0xb1, /* 13  | */
    0xb1, /* 14  | */
    0xb1, /* 15 DEVICE IRQL */
    0xb1, /* 16  | */
    0xb1, /* 17  | */
    0xb1, /* 18  | */
    0xb1, /* 19  | */
    0xb1, /* 20  | */
    0xb1, /* 21  | */
    0xb1, /* 22  | */
    0xb1, /* 23  | */
    0xb1, /* 24  | */
    0xb1, /* 25  / */
    0xb1, /* 26 /  */
    0xc1, /* 27 PROFILE_LEVEL */
    0xd1, /* 28 CLOCK2_LEVEL */
    0xe1, /* 29 IPI_LEVEL */
    0xef, /* 30 POWER_LEVEL */
    0xff, /* 31 HIGH_LEVEL */
};

const KIRQL
HalVectorToIRQL[16] =
{
       0, /* 00 PASSIVE_LEVEL */
    0xff, /* 10 */
    0xff, /* 20 */
       1, /* 3D APC_LEVEL */
       2, /* 41 DISPATCH_LEVEL */
       4, /* 50 \ */
       5, /* 60  \ */
       6, /* 70  | */
       7, /* 80 DEVICE IRQL */
       8, /* 90  | */
       9, /* A0  / */
      10, /* B0 /  */
      27, /* C1 PROFILE_LEVEL */
      28, /* D1 CLOCK2_LEVEL */
      29, /* E1 IPI_LEVEL / EF POWER_LEVEL */
      31, /* FF HIGH_LEVEL */
};
#endif

/* PRIVATE FUNCTIONS **********************************************************/

FORCEINLINE
ULONG
IOApicRead(
    _In_ ULONG_PTR Base,
    _In_ UCHAR Register)
{
    /* Select the register, then do the read */
    WRITE_REGISTER_ULONG((PULONG)(Base + IOAPIC_IOREGSEL), Register);
    return READ_REGISTER_ULONG((PULONG)(Base + IOAPIC_IOWIN));
}

FORCEINLINE
VOID
IOApicWrite(
    _In_ ULONG_PTR Base,
    _In_ UCHAR Register,
    _In_ ULONG Value)
{
    /* Select the register, then do the write */
    WRITE_REGISTER_ULONG((PULONG)(Base + IOAPIC_IOREGSEL), Register);
    WRITE_REGISTER_ULONG((PULONG)(Base + IOAPIC_IOWIN), Value);
}

/**
 * @brief
 * Finds the I/O APIC that serves an input.
 *
 * @param[in] Input
 * The global system interrupt to look up.
 *
 * @param[out] Unit
 * Receives the I/O APIC serving the input.
 *
 * @return
 * TRUE if an I/O APIC serves the input, FALSE otherwise.
 */
FORCEINLINE
BOOLEAN
HalpFindIoApicInput(
    _In_ ULONG Input,
    _Out_ PHALP_IOAPIC_UNIT *Unit)
{
    ULONG Index;

    for (Index = 0; Index < HalpIoApicCount; Index++)
    {
        if ((Input >= HalpIoApics[Index].InputBase) &&
            (Input - HalpIoApics[Index].InputBase < HalpIoApics[Index].InputCount))
        {
            *Unit = &HalpIoApics[Index];
            return TRUE;
        }
    }

    return FALSE;
}

static BOOLEAN
HalpIoApicInputAvailable(ULONG Input)
{
    PHALP_IOAPIC_UNIT Unit;
    return HalpFindIoApicInput(Input, &Unit) &&
           HalpIoApicShadow[Input].MessageType != APIC_MT_SMI;
}

/**
 * @brief
 * Programs a redirection entry and records it in the shadow table.
 *
 * @remarks
 * Callers hold HalpIoApicLock or run before other processors are started,
 * since IOREGSEL and IOWIN are shared.
 */
FORCEINLINE
VOID
ApicWriteIORedirectionEntry(
    _In_ ULONG Input,
    _In_ IOAPIC_REDIRECTION_REGISTER ReDirReg)
{
    PHALP_IOAPIC_UNIT Unit;
    UCHAR Register;
    ULONG OldLow;

    if (!HalpFindIoApicInput(Input, &Unit))
    {
        ASSERT(FALSE);
        return;
    }

    /* Mask an already enabled input before changing its destination.
     * Publish the new low half last so it cannot reach a stale CPU. */
    Register = (UCHAR)(IOAPIC_REDTBL + 2 * (Input - Unit->InputBase));
    OldLow = IOApicRead(Unit->Base, Register);
    if (!(OldLow & (1u << 16)))
        IOApicWrite(Unit->Base, Register, OldLow | (1u << 16));
    IOApicWrite(Unit->Base, Register + 1, ReDirReg.Long1);
    IOApicWrite(Unit->Base, Register, ReDirReg.Long0);
    HalpIoApicShadow[Input] = ReDirReg;
}

/* S4 cannot recreate in-service/queued LAPIC vectors or remote IRR.
 * Detect an unsafe capture rather than silently lose an interrupt. The
 * APIC MMIO mapping is supplied by the restored kernel page tables. */
#define HIBER_LVT_MASK (1u << 16)
#define HIBER_LVT_SMI  (2u << 8)
#define HIBER_LVT_DELIVERY_MASK (7u << 8)
#define HIBER_LVT_READONLY ((1u << 12) | (1u << 14))
#define HIBER_TIMER_DEADLINE (2u << 17)

static BOOLEAN
HalpHiberLocalQuiescent(VOID)
{
    ULONG Index;
    for (Index = 0; Index < 8; ++Index)
        if (ApicRead((APIC_REGISTER)(APIC_ISR + Index * 16)) ||
            ApicRead((APIC_REGISTER)(APIC_IRR + Index * 16)))
            return FALSE;
    return TRUE;
}

static NTSTATUS NTAPI
HalpHiberCaptureLocal(PRC95_HIBER_LOCAL_APIC State)
{
    APIC_VERSION_REGISTER Version;
    if (!State || (__readeflags() & EFLAGS_INTERRUPT_MASK))
        return STATUS_INVALID_DEVICE_STATE;
    RtlZeroMemory(State,sizeof(*State));
    State->Base = __readmsr(MSR_APIC_BASE);
    if ((State->Base & 0xc00ULL) != 0x800ULL || !HalpHiberLocalQuiescent())
        return STATUS_NOT_SUPPORTED;
    State->Id = ApicRead(APIC_ID);
    State->Version = Version.Long = ApicRead(APIC_VER);
    /* Extended AMD LVTs need a separate saved-state contract. */
    if (Version.ExtRegSpacePresent || Version.MaxLVT < 3)
        return STATUS_NOT_SUPPORTED;
    State->Tpr = ApicRead(APIC_TPR);
    State->Ldr = ApicRead(APIC_LDR);
    State->Dfr = ApicRead(APIC_DFR);
    State->Sivr = ApicRead(APIC_SIVR);
    State->Timer = ApicRead(APIC_TMRLVTR);
    State->InitialCount = ApicRead(APIC_TICR);
    State->CurrentCount = ApicRead(APIC_TCCR);
    State->Divide = ApicRead(APIC_TDCR);
    State->Lint0 = ApicRead(APIC_LINT0);
    State->Lint1 = ApicRead(APIC_LINT1);
    State->Error = ApicRead(APIC_ERRLVTR);
    if (Version.MaxLVT >= 4) State->Performance = ApicRead(APIC_PCLVTR);
    if (Version.MaxLVT >= 5) State->Thermal = ApicRead(APIC_THRMLVTR);
    if (!(State->Sivr & 0x100u) || (State->Timer & HIBER_TIMER_DEADLINE))
        return STATUS_NOT_SUPPORTED;
    return HalpHiberLocalQuiescent()?STATUS_SUCCESS:STATUS_DEVICE_BUSY;
}

static BOOLEAN
HalpHiberSmiCompatible(APIC_REGISTER Register,ULONG Saved)
{
    ULONG Live=ApicRead(Register);
    return ((Live&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI)==
           ((Saved&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI);
}

static VOID
HalpHiberProgramLvt(APIC_REGISTER Register,ULONG Saved,BOOLEAN Mask)
{
    /* Firmware-owned SMI inputs must not be touched. Hardware status bits
       are observations, not software state that can be replayed. */
    if ((Saved&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI) return;
    ApicWrite(Register,(Saved&~HIBER_LVT_READONLY)|(Mask?HIBER_LVT_MASK:0u));
}

/* First pass restores routing with every OS LVT masked and timer stopped.
 * Second pass is local to the restarted CPU after the BSP releases it. */
static NTSTATUS NTAPI
HalpHiberRestoreLocal(const RC95_HIBER_LOCAL_APIC *State,BOOLEAN Enable)
{
    ULONGLONG Base;
    APIC_VERSION_REGISTER Version;
    if (!State || (__readeflags() & EFLAGS_INTERRUPT_MASK))
        return STATUS_INVALID_DEVICE_STATE;
    Base=__readmsr(MSR_APIC_BASE);
    if ((Base&~0x800ULL)!=(State->Base&~0x800ULL) ||
        (State->Base&0xc00ULL)!=0x800ULL)
        return STATUS_NOT_SUPPORTED;
    if (!(Base&0x800ULL)) __writemsr(MSR_APIC_BASE,State->Base);
    Version.Long=ApicRead(APIC_VER);
    if (Version.Long!=State->Version || ApicRead(APIC_ID)!=State->Id ||
        Version.ExtRegSpacePresent || Version.MaxLVT<3 ||
        !(State->Sivr&0x100u) || (State->Timer&HIBER_TIMER_DEADLINE) ||
        !HalpHiberSmiCompatible(APIC_LINT0,State->Lint0) ||
        !HalpHiberSmiCompatible(APIC_LINT1,State->Lint1) ||
        (Version.MaxLVT>=4&&!HalpHiberSmiCompatible(APIC_PCLVTR,State->Performance)) ||
        (Version.MaxLVT>=5&&!HalpHiberSmiCompatible(APIC_THRMLVTR,State->Thermal)))
        return STATUS_NOT_SUPPORTED;
    if (!Enable) {
        ApicWrite(APIC_TICR,0);
        HalpHiberProgramLvt(APIC_TMRLVTR,State->Timer,TRUE);
        HalpHiberProgramLvt(APIC_LINT0,State->Lint0,TRUE);
        HalpHiberProgramLvt(APIC_LINT1,State->Lint1,TRUE);
        HalpHiberProgramLvt(APIC_ERRLVTR,State->Error,TRUE);
        if (Version.MaxLVT>=4) HalpHiberProgramLvt(APIC_PCLVTR,State->Performance,TRUE);
        if (Version.MaxLVT>=5) HalpHiberProgramLvt(APIC_THRMLVTR,State->Thermal,TRUE);
        ApicWrite(APIC_DFR,State->Dfr);
        ApicWrite(APIC_LDR,State->Ldr);
        ApicWrite(APIC_TDCR,State->Divide);
        ApicWrite(APIC_SIVR,State->Sivr);
        ApicWrite(APIC_TPR,State->Tpr);
        ApicWrite(APIC_ESR,0);
    } else {
        HalpHiberProgramLvt(APIC_LINT0,State->Lint0,FALSE);
        HalpHiberProgramLvt(APIC_LINT1,State->Lint1,FALSE);
        HalpHiberProgramLvt(APIC_ERRLVTR,State->Error,FALSE);
        if (Version.MaxLVT>=4) HalpHiberProgramLvt(APIC_PCLVTR,State->Performance,FALSE);
        if (Version.MaxLVT>=5) HalpHiberProgramLvt(APIC_THRMLVTR,State->Thermal,FALSE);
        HalpHiberProgramLvt(APIC_TMRLVTR,State->Timer,FALSE);
        ApicWrite(APIC_TICR,(State->Timer&(1u<<17))?
                  State->InitialCount:State->CurrentCount);
    }
    return STATUS_SUCCESS;
}

/* Use a nonblocking transaction: a parked AP must not own this lock.
 * Validate every controller and route before the first write. The saved
 * shadow lives in restored RAM; do not replace it with the masked pass. */
static NTSTATUS
HalpHiberIoTransaction(BOOLEAN Write,BOOLEAN Enable)
{
    ULONG I,J,Register,Live,Low;
    NTSTATUS Status=STATUS_SUCCESS;
    if ((__readeflags()&EFLAGS_INTERRUPT_MASK) || !HalpIoApicCount ||
        HalpIoApicCount>HALP_MAX_IOAPICS ||
        InterlockedCompareExchange(&HalpIoApicLock,1,0)!=0)
        return STATUS_INVALID_DEVICE_STATE;
    for (I=0;I<HalpIoApicCount;++I) {
        PHALP_IOAPIC_UNIT U=&HalpIoApics[I];
        ULONG Version=IOApicRead(U->Base,IOAPIC_VER);
        if (Version==MAXULONG || ((IOApicRead(U->Base,IOAPIC_ID)>>24)&0xfu)!=(U->ApicId&0xfu) ||
            !U->InputCount || U->InputCount>HALP_IOAPIC_MAX_ENTRIES ||
            U->InputCount!=min(((Version>>16)&0xff)+1,HALP_IOAPIC_MAX_ENTRIES) ||
            U->InputBase>=HALP_MAX_INPUTS || U->InputCount>HALP_MAX_INPUTS-U->InputBase) {
            Status=STATUS_NOT_SUPPORTED;goto Exit;
        }
        for(J=0;J<U->InputCount;++J) {
            Register=IOAPIC_REDTBL+2*J;
            Live=IOApicRead(U->Base,(UCHAR)Register);
            Low=HalpIoApicShadow[U->InputBase+J].Long0;
            if (((Live&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI)!=
                ((Low&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI) ||
                ((Live&HIBER_LVT_DELIVERY_MASK)!=HIBER_LVT_SMI &&
                 ((Live&HIBER_LVT_READONLY)!=0 ||
                 (Write&&Enable&&!(Live&HIBER_LVT_MASK)) ||
                 (!Write&&((Live&~HIBER_LVT_READONLY)!=(Low&~HIBER_LVT_READONLY) ||
                  IOApicRead(U->Base,(UCHAR)(Register+1))!=HalpIoApicShadow[U->InputBase+J].Long1))))) {
                Status=STATUS_DEVICE_BUSY;goto Exit;
            }
        }
    }
    if (Write) {
        /* Mask all OS routes before making any destination changes. */
        for(I=0;I<HalpIoApicCount;++I) {
            PHALP_IOAPIC_UNIT U=&HalpIoApics[I];
            for(J=0;J<U->InputCount;++J) {
                Register=IOAPIC_REDTBL+2*J;
                Low=IOApicRead(U->Base,(UCHAR)Register);
                if((Low&HIBER_LVT_DELIVERY_MASK)!=HIBER_LVT_SMI)
                    IOApicWrite(U->Base,(UCHAR)Register,(Low&~HIBER_LVT_READONLY)|HIBER_LVT_MASK);
            }
        }
        for(I=0;I<HalpIoApicCount;++I) {
            PHALP_IOAPIC_UNIT U=&HalpIoApics[I];
            for(J=0;J<U->InputCount;++J) {
                IOAPIC_REDIRECTION_REGISTER Saved=HalpIoApicShadow[U->InputBase+J];
                if((Saved.Long0&HIBER_LVT_DELIVERY_MASK)==HIBER_LVT_SMI)continue;
                Register=IOAPIC_REDTBL+2*J;
                IOApicWrite(U->Base,(UCHAR)(Register+1),Saved.Long1);
                IOApicWrite(U->Base,(UCHAR)Register,(Saved.Long0&~HIBER_LVT_READONLY)|
                    (Enable?0u:HIBER_LVT_MASK));
            }
        }
    }
Exit:
    InterlockedExchange(&HalpIoApicLock,0);
    return Status;
}
static NTSTATUS NTAPI HalpHiberCheckIo(VOID)
{
    return HalpHiberIoTransaction(FALSE,FALSE);
}
static NTSTATUS NTAPI HalpHiberRestoreIo(BOOLEAN Enable)
{
    return HalpHiberIoTransaction(TRUE,Enable);
}
VOID HalpRegisterHiberApic(VOID)
{
    static const RC95_HIBER_APIC_OPS Ops={
        RC95_HIBER_APIC_VERSION,HalpHiberCaptureLocal,HalpHiberRestoreLocal,
        HalpHiberCheckIo,HalpHiberRestoreIo,HalpRestartHiberProcessor};
    (VOID)Rc95PoRegisterHiberApic(&Ops);
}

/**
 * @brief
 * Returns a redirection entry from the shadow table, without accessing
 * the I/O APIC.
 */
FORCEINLINE
IOAPIC_REDIRECTION_REGISTER
ApicReadIORedirectionEntry(
    _In_ ULONG Input)
{
    ASSERT(Input < HalpMaxGsi);
    return HalpIoApicShadow[Input];
}

FORCEINLINE
VOID
ApicRequestSelfInterrupt(IN UCHAR Vector, UCHAR TriggerMode)
{
    ULONG_PTR Flags;
    ULONG Wait;
    APIC_INTERRUPT_COMMAND_REGISTER Icr;
    APIC_INTERRUPT_COMMAND_REGISTER IcrStatus;

    /*
     * The IRR registers are spaced 16 bytes apart and hold 32 status bits each.
     * Pre-compute the register and bit that match our vector.
     */
    ULONG VectorHigh = Vector / 32;
    ULONG VectorLow = Vector % 32;
    ULONG Irr = APIC_IRR + 0x10 * VectorHigh;
    ULONG IrrBit = 1UL << VectorLow;

    /* Setup the command register */
    Icr.LongLong = 0;
    Icr.Vector = Vector;
    Icr.MessageType = APIC_MT_Fixed;
    Icr.TriggerMode = TriggerMode;
    Icr.DestinationShortHand = APIC_DSH_Self;

    /* Disable interrupts so that we can change IRR without being interrupted */
    Flags = __readeflags();
    _disable();

    /* Wait for the APIC to be idle */
    for (Wait = 0; Wait < 1000000; ++Wait)
    {
        IcrStatus.Long0 = ApicRead(APIC_ICR0);
        if (!IcrStatus.DeliveryStatus)
            break;
        YieldProcessor();
    }
    if (Wait == 1000000)
        KeBugCheckEx(HAL_INITIALIZATION_FAILED, Vector, 3, IcrStatus.Long0, 0);

    /* Write high dword first, then low dword to send the interrupt */
    ApicWrite(APIC_ICR1, Icr.Long1);
    ApicWrite(APIC_ICR0, Icr.Long0);

    /* Wait until we see the interrupt request.
     * It will stay in requested state until we re-enable interrupts.
     */
    for (Wait = 0; Wait < 1000000; ++Wait)
    {
        if (ApicRead(Irr) & IrrBit)
            break;
        YieldProcessor();
    }
    if (Wait == 1000000)
        KeBugCheckEx(HAL_INITIALIZATION_FAILED, Vector, 4, Irr, 0);

    /* Finally, restore the original interrupt state */
    if (Flags & EFLAGS_INTERRUPT_MASK)
    {
        _enable();
    }
}

FORCEINLINE
VOID
ApicSendEOI(void)
{
    ApicWrite(APIC_EOI, 0);
}

FORCEINLINE
KIRQL
ApicGetProcessorIrql(VOID)
{
    /* Read the TPR and convert it to an IRQL */
    return TprToIrql(ApicRead(APIC_PPR));
}

FORCEINLINE
KIRQL
ApicGetCurrentIrql(VOID)
{
#ifdef _M_AMD64
    return (KIRQL)__readcr8();
#elif defined(APIC_LAZY_IRQL)
    /* Return the field in the PCR */
    return (KIRQL)__readfsbyte(FIELD_OFFSET(KPCR, Irql));
#else
    /* Read the TPR and convert it to an IRQL */
    return TprToIrql(ApicRead(APIC_TPR));
#endif
}

FORCEINLINE
VOID
ApicSetIrql(KIRQL Irql)
{
#ifdef _M_AMD64
    __writecr8(Irql);
#elif defined(APIC_LAZY_IRQL)
    __writefsbyte(FIELD_OFFSET(KPCR, Irql), Irql);
#else
    /* Convert IRQL and write the TPR */
    ApicWrite(APIC_TPR, IrqlToTpr(Irql));
#endif
}
#define ApicRaiseIrql ApicSetIrql

#ifdef APIC_LAZY_IRQL
FORCEINLINE
VOID
ApicLowerIrql(KIRQL Irql)
{
    __writefsbyte(FIELD_OFFSET(KPCR, Irql), Irql);

    /* Is the new Irql lower than set in the TPR? */
    if (Irql < KeGetPcr()->IRR)
    {
        /* Save the new hard IRQL in the IRR field */
        KeGetPcr()->IRR = Irql;

        /* Need to lower it back */
        ApicWrite(APIC_TPR, IrqlToTpr(Irql));
    }
}
#else
#define ApicLowerIrql ApicSetIrql
#endif

UCHAR
FASTCALL
HalpIrqToVector(
    _In_ UCHAR Irq)
{
    /* Firmware can leave a vector in an entry, so use the allocation table */
    return HalpGsivToVector[Irq];
}

KIRQL
FASTCALL
HalpVectorToIrql(UCHAR Vector)
{
    return TprToIrql(Vector);
}

UCHAR
FASTCALL
HalpVectorToIrq(UCHAR Vector)
{
    return HalpVectorToIndex[Vector];
}

VOID
NTAPI
HalpSendEOI(VOID)
{
    ApicSendEOI();
}

/* Prefer a processor-specific NMI route to a wildcard for the same LINT. */
static BOOLEAN
HalpGetLocalNmiFlags(ULONG Cpu, ULONG Lint, PUSHORT Flags)
{
    ULONG Index;
    BOOLEAN Found = FALSE;
    for (Index = 0; Index < HalpApicInfoTable.LocalNmiRouteCount; ++Index)
    {
        const HALP_LOCAL_NMI_ROUTE *Route = &HalpApicInfoTable.LocalNmiRoutes[Index];
        ULONG Id = Route->MatchApicId ? HalpProcessorIdentity[Cpu].LapicId :
                                       HalpProcessorIdentity[Cpu].ProcessorId;
        if (Route->Lint != Lint) continue;
        if (!Route->AllProcessors && Route->ProcessorId == Id)
        {
            *Flags = Route->Flags;
            return TRUE;
        }
        if (Route->AllProcessors && !Found)
        {
            *Flags = Route->Flags;
            Found = TRUE;
        }
    }
    if (!HalpApicInfoTable.LocalNmiRouteCount && Lint == 1)
    {
        *Flags = 0;
        Found = TRUE;
    }
    return Found;
}

VOID
NTAPI
ApicInitializeLocalApic(
    _In_ ULONG Cpu)
{
    APIC_BASE_ADDRESS_REGISTER BaseRegister;
    APIC_SPURIOUS_INERRUPT_REGISTER SpIntRegister;
    APIC_VERSION_REGISTER VersionRegister;
    APIC_EXTENDED_FEATURE_REGISTER FeatureRegister;
    LVT_REGISTER LvtEntry;
    ULONG Index;

    /* Enable the APIC if it wasn't yet */
    BaseRegister.LongLong = __readmsr(MSR_APIC_BASE);
    if (!BaseRegister.Enable)
    {
        /* The BSP flag is read-only and must keep the value the hardware reports */
        BaseRegister.Enable = 1;
        __writemsr(MSR_APIC_BASE, BaseRegister.LongLong);
    }

    /* Set spurious vector and SoftwareEnable to 1 */
    SpIntRegister.Long = ApicRead(APIC_SIVR);
    SpIntRegister.Vector = APIC_SPURIOUS_VECTOR;
    SpIntRegister.SoftwareEnable = 1;
    SpIntRegister.FocusCPUCoreChecking = 0;
    ApicWrite(APIC_SIVR, SpIntRegister.Long);

    /* Read the version and save it globally */
    if (Cpu == 0) ApicVersion = ApicRead(APIC_VER);

    /* Set the mode to flat (max 8 CPUs supported!) */
    ApicWrite(APIC_DFR, APIC_DF_Flat);

    /* Set logical apic ID */
    ApicWrite(APIC_LDR, ApicLogicalId(Cpu) << 24);

    /* Set the spurious ISR */
    KeRegisterInterruptHandler(APIC_SPURIOUS_VECTOR, ApicSpuriousService);

    /* Create a template LVT */
    LvtEntry.Long = 0;
    LvtEntry.Vector = APIC_FREE_VECTOR;
    LvtEntry.MessageType = APIC_MT_Fixed;
    LvtEntry.DeliveryStatus = 0;
    LvtEntry.RemoteIRR = 0;
    LvtEntry.TriggerMode = APIC_TGM_Edge;
    LvtEntry.Mask = 1;
    LvtEntry.TimerMode = 0;

    /* Initialize and mask LVTs. Accessing one this APIC lacks is an illegal register error */
    VersionRegister.Long = ApicRead(APIC_VER);
    ApicWrite(APIC_TMRLVTR, LvtEntry.Long);

    /* The performance counter LVT came with 5 LVT entries, the thermal LVT with 6 */
    if (VersionRegister.MaxLVT >= 4)
    {
        ApicWrite(APIC_PCLVTR, LvtEntry.Long);
    }
    if (VersionRegister.MaxLVT >= 5)
    {
        ApicWrite(APIC_THRMLVTR, LvtEntry.Long);
    }

    /* AMD extended LVTs reset unmasked */
    if (VersionRegister.ExtRegSpacePresent)
    {
        FeatureRegister.Long = ApicRead(APIC_EAFR);
        for (Index = 0; Index < min(FeatureRegister.ExtLvtCount, 4); Index++)
        {
            ApicWrite((APIC_REGISTER)(APIC_EXT0LVTR + Index * 0x10), LvtEntry.Long);
        }
    }

    /* Firmware may route NMI through either local pin. Preserve an SMI
     * LVT owned by firmware and mask unused pins (including ExtINT). */
    for (Index = 0; Index < 2; ++Index)
    {
        APIC_REGISTER Register = Index ? APIC_LINT1 : APIC_LINT0;
        USHORT Flags;
        LVT_REGISTER Old;
        Old.Long = ApicRead(Register);
        if (Old.MessageType == APIC_MT_SMI)
            continue;
        LvtEntry.Long = 0;
        LvtEntry.Vector = APIC_SPURIOUS_VECTOR;
        LvtEntry.Mask = 1;
        if (HalpGetLocalNmiFlags(Cpu, Index, &Flags))
        {
            LvtEntry.Vector = APIC_NMI_VECTOR;
            LvtEntry.MessageType = APIC_MT_NMI;
            LvtEntry.TriggerMode = ((Flags >> 2) & 3) == 3 ? APIC_TGM_Level : APIC_TGM_Edge;
            if ((Flags & 3) == 3)
                LvtEntry.Long |= 1u << 13; /* LINT input polarity */
            LvtEntry.Mask = 0;
        }
        ApicWrite(Register, LvtEntry.Long);
    }
    LvtEntry.Long = 0;

    /* Clear any error from the writes above */
    ApicWrite(APIC_ESR, 0);

    /* Enable error LVTR */
    KeRegisterInterruptHandler(APIC_ERROR_VECTOR, ApicErrorService);
    LvtEntry.Vector = APIC_ERROR_VECTOR;
    LvtEntry.MessageType = APIC_MT_Fixed;
    ApicWrite(APIC_ERRLVTR, LvtEntry.Long);

    /* Set the IRQL from the PCR */
    ApicSetIrql(KeGetPcr()->Irql);
#ifdef APIC_LAZY_IRQL
    /* Save the new hard IRQL in the IRR field */
    KeGetPcr()->IRR = KeGetPcr()->Irql;
#endif
}

UCHAR
NTAPI
HalpAllocateSystemInterrupt(
    _In_ UCHAR Irq,
    _In_ UCHAR Vector)
{
    IOAPIC_REDIRECTION_REGISTER ReDirReg;

    ASSERT(HalpIoApicInputAvailable(Irq));
    ASSERT(HalpVectorToIndex[Vector] == APIC_FREE_VECTOR);

    /* Use a physical destination consistently, including before unmasking.
     * A hardware APIC ID is not a flat-logical destination mask. */
    ReDirReg.LongLong = 0;
    ReDirReg.Vector = Vector;
    ReDirReg.MessageType = APIC_MT_Fixed;
    ReDirReg.DestinationMode = APIC_DM_Physical;
    ReDirReg.DeliveryStatus = 0;
    ReDirReg.Polarity = 0;
    ReDirReg.RemoteIRR = 0;
    ReDirReg.TriggerMode = APIC_TGM_Edge;
    ReDirReg.Mask = 1;
    ReDirReg.Reserved = 0;
    ReDirReg.Destination = ApicRead(APIC_ID) >> 24;

    /* Initialize entry */
    ApicWriteIORedirectionEntry(Irq, ReDirReg);

    /* Record the allocation in both tables */
    HalpVectorToIndex[Vector] = Irq;
    HalpGsivToVector[Irq] = Vector;

    return Vector;
}

ULONG
NTAPI
HalpGetRootInterruptVector(
    _In_ ULONG BusInterruptLevel,
    _In_ ULONG BusInterruptVector,
    _Out_ PKIRQL OutIrql,
    _Out_ PKAFFINITY OutAffinity)
{
    UCHAR Vector;
    KIRQL Irql;
    ULONG_PTR Flags = HalpLockIoApic();

    /* Firmware-owned SMI entries must not become driver IRQs. */
    if (!HalpIoApicInputAvailable(BusInterruptLevel))
    {
        DPRINT("No I/O APIC serves input %lu\n", BusInterruptLevel);
        *OutAffinity = 0;
        *OutIrql = 0;
        HalpUnlockIoApic(Flags);
        return 0;
    }

    /* Get the vector currently registered */
    Vector = HalpIrqToVector(BusInterruptLevel);

    /* Check if it's used */
    if (Vector != APIC_FREE_VECTOR)
    {
        /* Calculate IRQL */
        NT_ASSERT(HalpVectorToIndex[Vector] == BusInterruptLevel);
        *OutIrql = HalpVectorToIrql(Vector);
    }
    else
    {
        ULONG Offset;

        /* Outer loop to find alternative slots, when all IRQLs are in use */
        for (Offset = 0; Offset < 15; Offset++)
        {
            /* Loop allowed IRQL range */
            for (Irql = CLOCK_LEVEL - 1; Irql >= CMCI_LEVEL; Irql--)
            {
                /* Calculate the vactor */
                Vector = IrqlToTpr(Irql) + Offset;

                /* Check if the vector is free */
                if (HalpVectorToIrq(Vector) == APIC_FREE_VECTOR)
                {
                    /* Found one, allocate the interrupt */
                    Vector = HalpAllocateSystemInterrupt(BusInterruptLevel, Vector);
                    *OutIrql = Irql;
                    goto Exit;
                }
            }
        }

        DPRINT1("Failed to get an interrupt vector for IRQ %lu\n", BusInterruptLevel);
        *OutAffinity = 0;
        *OutIrql = 0;
        HalpUnlockIoApic(Flags);
        return 0;
    }

Exit:

    *OutAffinity = HalpDefaultInterruptAffinity;
    ASSERT(HalpDefaultInterruptAffinity);
    HalpUnlockIoApic(Flags);

    return Vector;
}

/**
 * @brief
 * Maps an I/O APIC and adds it to the units in use.
 *
 * @param[in] PhysicalBase
 * Physical address of the I/O APIC registers.
 *
 * @param[in] InputBase
 * Global system interrupt of the first redirection entry.
 */
static
VOID
NTAPI
HalpMapIoApic(
    _In_ ULONG PhysicalBase,
    _In_ ULONG InputBase,
    _In_ ULONG ApicId)
{
    PHALP_IOAPIC_UNIT Unit;
    ULONG Version, Index;

    if ((HalpIoApicCount == HALP_MAX_IOAPICS) || (InputBase >= HALP_MAX_INPUTS) ||
        !PhysicalBase || (PhysicalBase & (PAGE_SIZE - 1)))
    {
        DPRINT1("I/O APIC at 0x%lx with input base %lu ignored\n", PhysicalBase, InputBase);
        return;
    }

    for (Index = 0; Index < HalpIoApicCount; ++Index)
        if (HalpIoApics[Index].PhysicalBase == PhysicalBase)
            return;

    /* Each I/O APIC takes the next page from IOAPIC_BASE */
    Unit = &HalpIoApics[HalpIoApicCount];
    Unit->Base = (ULONG_PTR)IOAPIC_BASE + HalpIoApicCount * PAGE_SIZE;
    HalpMapApicPage(Unit->Base, PhysicalBase);

    /* Nothing decodes the address when all bits read back set */
    Version = IOApicRead(Unit->Base, IOAPIC_VER);
    if (Version == 0xFFFFFFFF)
    {
        DPRINT1("No I/O APIC responds at 0x%lx\n", PhysicalBase);
        return;
    }

    /* Bits 23:16 hold the index of the last redirection entry, the register index caps the count */
    Unit->InputBase = InputBase;
    Unit->ApicId = ApicId;
    Unit->InputCount = min(((Version >> 16) & 0xFF) + 1, HALP_IOAPIC_MAX_ENTRIES);
    Unit->InputCount = min(Unit->InputCount, HALP_MAX_INPUTS - InputBase);
    for (Index = 0; Index < HalpIoApicCount; ++Index)
    {
        if (InputBase < HalpIoApics[Index].InputBase + HalpIoApics[Index].InputCount &&
            HalpIoApics[Index].InputBase < InputBase + Unit->InputCount)
        {
            DPRINT1("HAL: overlapping I/O APIC GSI range at %lu\n", InputBase);
            return;
        }
    }
    Unit->PhysicalBase = PhysicalBase;
    HalpMaxGsi = max(HalpMaxGsi, InputBase + Unit->InputCount);
    HalpIoApicCount++;
}

VOID
NTAPI
ApicInitializeIOApic(VOID)
{
    PHALP_IOAPIC_UNIT Unit;
    IOAPIC_REDIRECTION_REGISTER ReDirReg, Current;
    ULONG Index, Vector, Input;
    UCHAR Register;

    /* The MP floating pointer advertises an IMCR on legacy PC/AT systems.
     * Route external interrupts away from the 8259 pair and into the APICs. */
    if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY &&
        HalpApicInfoTable.MpsImcrPresent)
    {
        /* The IMCR may be write-only, so do not read-modify-write it */
        WRITE_PORT_UCHAR(IMCR_ADDRESS_PORT, IMCR_SELECT);
        WRITE_PORT_UCHAR(IMCR_DATA_PORT, IMCR_PIC_VIA_APIC);
    }

    /* Rebuild the runtime controller/GSI map from firmware topology. */
    HalpIoApicCount = 0;
    HalpMaxGsi = 0;
    RtlZeroMemory(HalpIoApicShadow, sizeof(HalpIoApicShadow));

    /* Use the I/O APICs from the MADT, or the default one without it */
    for (Index = 0; Index < HALP_APIC_INFO_TABLE_IOAPIC_NUMBER; Index++)
    {
        if (HalpApicInfoTable.IoApicPA[Index] != 0)
        {
            ULONG InputBase = HalpApicInfoTable.IoApicIrqBase[Index];
            ULONG ApicId = (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY) ?
                           HalpApicInfoTable.IoApicId[Index] : Index;
            if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY)
                InputBase = HalpMaxGsi;
            HalpApicInfoTable.IoApicIrqBase[Index] = InputBase;
            HalpMapIoApic(HalpApicInfoTable.IoApicPA[Index], InputBase, ApicId);
        }
    }
    if (HalpIoApicCount == 0)
    {
        HalpMapIoApic(IOAPIC_PHYS_BASE, 0, 0);
    }

    /* Resolve MPS destination APIC IDs and INTIN pins to the GSI namespace
     * used by the common interrupt allocator. MPS has no GSI base field;
     * assign each probed controller a disjoint range in table order. */
    if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY)
    {
        ULONG RouteIndex;
        for (RouteIndex = 0;
             RouteIndex < HalpApicInfoTable.MpsInterruptRouteCount;
             ++RouteIndex)
        {
            PHALP_MPS_INTERRUPT_ROUTE Route =
                &HalpApicInfoTable.MpsInterruptRoutes[RouteIndex];
            Route->GlobalSystemInterrupt = MAXULONG;
            for (Unit = HalpIoApics;
                 Unit < HalpIoApics + HalpIoApicCount;
                 ++Unit)
            {
                if (Unit->ApicId != Route->DestinationApic)
                    continue;
                if (Route->DestinationInt >= Unit->InputCount)
                {
                    DPRINT1("HALMP: MPS route targets invalid IOAPIC pin %lu on APIC %lu\n",
                            Route->DestinationInt, Route->DestinationApic);
                    break;
                }
                Route->GlobalSystemInterrupt =
                    Unit->InputBase + Route->DestinationInt;
                if ((Route->SourceBusType == 1 || Route->SourceBusType == 2) &&
                    Route->InterruptType == 0 &&
                    Route->SourceBusIrq < HALP_ISA_IRQ_COUNT)
                {
                    ULONG Flags = Route->Flags;
                    ULONG Polarity = Flags & 3;
                    ULONG Trigger = (Flags >> 2) & 3;
                    ULONG Irq = Route->SourceBusIrq;
                    HalpApicInfoTable.IsaIrqGsi[Irq] =
                        Route->GlobalSystemInterrupt;
                    /* Conforming ISA/EISA polarity is active high.
                     * EISA's conforming trigger is selected by its ELCR. */
                    HalpApicInfoTable.IsaIrqPolarity[Irq] =
                        (Polarity == 3) ? InterruptActiveLow : InterruptActiveHigh;
                    if (!Trigger && Route->SourceBusType == 2)
                        Trigger = (READ_PORT_UCHAR((PUCHAR)(ULONG_PTR)(0x4d0 + Irq / 8)) &
                                   (1u << (Irq % 8))) ? 3 : 1;
                    HalpApicInfoTable.IsaIrqTrigger[Irq] =
                        (Trigger == 3) ? LevelSensitive : Latched;
                }
                break;
            }
            if (Route->GlobalSystemInterrupt == MAXULONG)
                DPRINT1("HALMP: MPS route destination IOAPIC ID %u was not found\n",
                        Route->DestinationApic);
        }
    }

    /* Both MPS and ACPI can route ISA IRQ 8 away from the default pin. */
    HalpClockInput = APIC_CLOCK_INDEX;
    if (HalpApicInfoTable.IsaIrqPolarity[APIC_CLOCK_INDEX] != InterruptPolarityUnknown)
        HalpClockInput = HalpApicInfoTable.IsaIrqGsi[APIC_CLOCK_INDEX];
    if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY)
    {
        ULONG RouteIndex;
        for (RouteIndex = 0; RouteIndex < HalpApicInfoTable.MpsInterruptRouteCount; ++RouteIndex)
        {
            PHALP_MPS_INTERRUPT_ROUTE Route = &HalpApicInfoTable.MpsInterruptRoutes[RouteIndex];
            if ((Route->SourceBusType == 1 || Route->SourceBusType == 2) &&
                Route->InterruptType == 0 && Route->SourceBusIrq == APIC_CLOCK_INDEX)
            {
                HalpClockInput = Route->GlobalSystemInterrupt;
                break;
            }
        }
    }

    /* Setup a redirection entry */
    ReDirReg.LongLong = 0;
    ReDirReg.Vector = APIC_FREE_VECTOR;
    ReDirReg.MessageType = APIC_MT_Fixed;
    ReDirReg.DestinationMode = APIC_DM_Physical;
    ReDirReg.TriggerMode = APIC_TGM_Edge;
    ReDirReg.Mask = 1;
    ReDirReg.Destination = ApicRead(APIC_ID) >> 24;

    /* Initialize all entries of all I/O APICs */
    for (Unit = HalpIoApics; Unit < HalpIoApics + HalpIoApicCount; Unit++)
    {
        for (Input = Unit->InputBase; Input < Unit->InputBase + Unit->InputCount; Input++)
        {
            /* Entries the firmware routes to SMI stay as they are */
            Register = (UCHAR)(IOAPIC_REDTBL + 2 * (Input - Unit->InputBase));
            Current.Long0 = IOApicRead(Unit->Base, Register);
            if (Current.MessageType == APIC_MT_SMI)
            {
                Current.Long1 = IOApicRead(Unit->Base, Register + 1);
                HalpIoApicShadow[Input] = Current;
                continue;
            }

            ApicWriteIORedirectionEntry(Input, ReDirReg);
        }
    }

    /* Init the vector and input tables */
    for (Vector = 0; Vector <= 255; Vector++)
    {
        HalpVectorToIndex[Vector] = APIC_FREE_VECTOR;
        HalpGsivToVector[Vector] = APIC_FREE_VECTOR;
    }

    /* Never reserve an out-of-range or firmware-owned RTC input. A system
     * without a usable timer cannot continue booting this HAL. */
    if (!HalpIoApicInputAvailable(HalpClockInput))
        KeBugCheckEx(HAL_INITIALIZATION_FAILED, HalpClockInput, HalpMaxGsi, 0, 0);

    /* Initialize the timer interrupt (but keep it masked) */
    ReDirReg.Vector = APIC_CLOCK_VECTOR;
    ReDirReg.MessageType = APIC_MT_Fixed;
    ReDirReg.DestinationMode = APIC_DM_Physical;
    ReDirReg.TriggerMode =
        HalpApicInfoTable.IsaIrqTrigger[APIC_CLOCK_INDEX] == LevelSensitive
        && HalpApicInfoTable.IsaIrqPolarity[APIC_CLOCK_INDEX] != InterruptPolarityUnknown
        ? APIC_TGM_Level : APIC_TGM_Edge;
    ReDirReg.Polarity = HalpApicInfoTable.IsaIrqPolarity[APIC_CLOCK_INDEX] == InterruptActiveLow;
    ReDirReg.Mask = 1;
    ReDirReg.Destination = ApicRead(APIC_ID) >> 24;
    ApicWriteIORedirectionEntry(HalpClockInput, ReDirReg);
}

VOID
NTAPI
HalpInitializePICs(
    _In_ BOOLEAN EnableInterrupts)
{
    ULONG_PTR EFlags;

    /* Save EFlags and disable interrupts */
    EFlags = __readeflags();
    _disable();

    /* Initialize and mask the PIC */
    HalpInitializeLegacyPICs();

    /* Initialize the I/O APIC */
    ApicInitializeIOApic();

    /* Manually reserve some vectors */
    HalpVectorToIndex[APC_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[DISPATCH_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[APIC_CLOCK_VECTOR] = (UCHAR)HalpClockInput;
    HalpGsivToVector[HalpClockInput] = APIC_CLOCK_VECTOR;
    HalpVectorToIndex[CLOCK_IPI_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[APIC_SPURIOUS_VECTOR] = APIC_RESERVED_VECTOR;

    /* Local APIC sources, all above the device vector range */
    HalpVectorToIndex[APIC_PROFILE_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[APIC_ERROR_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[APIC_IPI_VECTOR] = APIC_RESERVED_VECTOR;
    HalpVectorToIndex[APIC_NMI_VECTOR] = APIC_RESERVED_VECTOR;

    /* Set interrupt handlers in the IDT */
    KeRegisterInterruptHandler(APIC_CLOCK_VECTOR, HalpClockInterrupt);
    KeRegisterInterruptHandler(CLOCK_IPI_VECTOR, HalpClockIpi);
#ifndef _M_AMD64
    KeRegisterInterruptHandler(APC_VECTOR, HalpApcInterrupt);
    KeRegisterInterruptHandler(DISPATCH_VECTOR, HalpDispatchInterrupt);
#endif

    /* Register the vectors for APC and dispatch interrupts */
    HalpRegisterVector(IDT_INTERNAL, 0, APC_VECTOR, APC_LEVEL);
    HalpRegisterVector(IDT_INTERNAL, 0, DISPATCH_VECTOR, DISPATCH_LEVEL);

    /* Restore interrupt state */
    if (EnableInterrupts) EFlags |= EFLAGS_INTERRUPT_MASK;
    __writeeflags(EFlags);
}


/* SOFTWARE INTERRUPT TRAPS ***************************************************/

#ifndef _M_AMD64
/*
 * A software interrupt is a self-IPI that waits in the IRR of the local APIC
 * until the IRQL drops. An IRR bit cannot be cleared by software, so the HAL
 * keeps a per-processor mask of the requests that are still wanted. The
 * handlers drop a delivery whose request was cleared in the meantime.
 */
FORCEINLINE
PLONG
HalpSoftwareInterruptMask(VOID)
{
    return (PLONG)&KeGetPcr()->HalReserved[HAL_APIC_SOFT_PENDING];
}

/* Returns TRUE when the request was still pending, and retires it */
FORCEINLINE
BOOLEAN
HalpConsumeSoftwareInterrupt(IN KIRQL Irql)
{
    LONG Bit = 1L << Irql;

    return (InterlockedAnd(HalpSoftwareInterruptMask(), ~Bit) & Bit) != 0;
}
#endif

#ifndef _M_AMD64
VOID
DECLSPEC_NORETURN
FASTCALL
HalpApcInterruptHandler(IN PKTRAP_FRAME TrapFrame)
{
    KPROCESSOR_MODE ProcessorMode;
    KIRQL OldIrql;
    ASSERT(ApicGetProcessorIrql() == APC_LEVEL);

   /* Enter trap */
    KiEnterInterruptTrap(TrapFrame);

#ifdef APIC_LAZY_IRQL
    if (!HalBeginSystemInterrupt(APC_LEVEL, APC_VECTOR, &OldIrql))
    {
        /* "Spurious" interrupt, exit the interrupt */
        KiEoiHelper(TrapFrame);
    }
#else
    /* Save the old IRQL */
    OldIrql = ApicGetCurrentIrql();
    ASSERT(OldIrql < APC_LEVEL);
#endif

    /* Raise to APC_LEVEL */
    ApicRaiseIrql(APC_LEVEL);

    /* Ignore an interrupt whose request was cleared by HalClearSoftwareInterrupt */
    if (!HalpConsumeSoftwareInterrupt(APC_LEVEL))
    {
        ApicSendEOI();
        _disable();
        ApicLowerIrql(OldIrql);
        KiEoiHelper(TrapFrame);
    }

    /* End the interrupt */
    ApicSendEOI();

    /* Kernel or user APC? */
    if (KiUserTrap(TrapFrame)) ProcessorMode = UserMode;
    else if (TrapFrame->EFlags & EFLAGS_V86_MASK) ProcessorMode = UserMode;
    else ProcessorMode = KernelMode;

    /* Enable interrupts and call the kernel's APC interrupt handler */
    _enable();
    KiDeliverApc(ProcessorMode, NULL, TrapFrame);

    /* Disable interrupts */
    _disable();

    /* Restore the old IRQL */
    ApicLowerIrql(OldIrql);

    /* Exit the interrupt */
    KiEoiHelper(TrapFrame);
}

VOID
DECLSPEC_NORETURN
FASTCALL
HalpDispatchInterruptHandler(IN PKTRAP_FRAME TrapFrame)
{
    KIRQL OldIrql;
    ASSERT(ApicGetProcessorIrql() == DISPATCH_LEVEL);

   /* Enter trap */
    KiEnterInterruptTrap(TrapFrame);

#ifdef APIC_LAZY_IRQL
    if (!HalBeginSystemInterrupt(DISPATCH_LEVEL, DISPATCH_VECTOR, &OldIrql))
    {
        /* "Spurious" interrupt, exit the interrupt */
        KiEoiHelper(TrapFrame);
    }
#else
    /* Get the current IRQL */
    OldIrql = ApicGetCurrentIrql();
    ASSERT(OldIrql < DISPATCH_LEVEL);
#endif

    /* Raise to DISPATCH_LEVEL */
    ApicRaiseIrql(DISPATCH_LEVEL);

    /* Ignore an interrupt whose request was cleared by HalClearSoftwareInterrupt */
    if (!HalpConsumeSoftwareInterrupt(DISPATCH_LEVEL))
    {
        ApicSendEOI();
        _disable();
        ApicLowerIrql(OldIrql);
        KiEoiHelper(TrapFrame);
    }

    /* End the interrupt */
    ApicSendEOI();

    /* Enable interrupts and call the kernel's DPC interrupt handler */
    _enable();
    KiDispatchInterrupt();
    _disable();

    /* Restore the old IRQL */
    ApicLowerIrql(OldIrql);

    /* Exit the interrupt */
    KiEoiHelper(TrapFrame);
}
#endif


/* SOFTWARE INTERRUPTS ********************************************************/



VOID
FASTCALL
HalRequestSoftwareInterrupt(IN KIRQL Irql)
{
#ifndef _M_AMD64
    /* Record the request before the interrupt can be delivered */
    InterlockedOr(HalpSoftwareInterruptMask(), 1L << Irql);
#endif

    /* Convert irql to vector and request an interrupt */
    ApicRequestSelfInterrupt(IrqlToSoftVector(Irql), APIC_TGM_Edge);
}

VOID
FASTCALL
HalClearSoftwareInterrupt(
    IN KIRQL Irql)
{
#ifndef _M_AMD64
    /* The interrupt may still be delivered, but it will be ignored */
    InterlockedAnd(HalpSoftwareInterruptMask(), ~(1L << Irql));
#endif
}


/* SYSTEM INTERRUPTS **********************************************************/

/**
 * @brief
 * Asks the ACPI driver for the input of a vector it allocated.
 *
 * @param[in] Vector
 * The interrupt vector to look up.
 *
 * @param[out] Input
 * Receives the global system interrupt of the vector.
 *
 * @param[out] Polarity
 * Receives the polarity reported for the input.
 *
 * @return
 * STATUS_SUCCESS when an I/O APIC serves the input, STATUS_INVALID_PARAMETER
 * for a message-signaled vector, or another error status otherwise.
 */
static
NTSTATUS
NTAPI
HalpQueryVectorInput(
    _In_ ULONG Vector,
    _Out_ PULONG Input,
    _Out_ PKINTERRUPT_POLARITY Polarity)
{
    PHALP_IOAPIC_UNIT Unit;
    NTSTATUS Status;

    *Input = 0;
    *Polarity = InterruptPolarityUnknown;

    if (HalGetVectorInputOverride == NULL)
        return STATUS_NOT_FOUND;

#if (NTDDI_VERSION >= NTDDI_WIN7)
    {
        GROUP_AFFINITY GroupAffinity = {0};
        INTERRUPT_REMAPPING_INFO IntRemapInfo = {0};

        GroupAffinity.Mask = HalpDefaultInterruptAffinity;
        Status = HalGetVectorInputOverride(Vector, &GroupAffinity, Input, Polarity, &IntRemapInfo);
    }
#else
    Status = HalGetVectorInputOverride(Vector, HalpDefaultInterruptAffinity, Input, Polarity);
#endif
    if (NT_SUCCESS(Status) && !HalpFindIoApicInput(*Input, &Unit))
    {
        DPRINT1("No I/O APIC serves input %lu of vector 0x%lx\n", *Input, Vector);
        return STATUS_NOT_FOUND;
    }

    return Status;
}

/**
 * @brief
 * Picks the polarity to program for an input.
 *
 * @param[in] Input
 * The global system interrupt being enabled.
 *
 * @param[in] Mode
 * The trigger mode of the input.
 *
 * @param[in] Reported
 * The polarity reported by the ACPI driver, or InterruptPolarityUnknown.
 *
 * @return
 * The reported polarity, else the one of an MADT interrupt source override
 * targeting the input, else the default of the trigger mode.
 */
static
KINTERRUPT_POLARITY
NTAPI
HalpGetInputPolarity(
    _In_ ULONG Input,
    _In_ KINTERRUPT_MODE Mode,
    _In_ KINTERRUPT_POLARITY Reported)
{
    ULONG Irq;

    if (Reported != InterruptPolarityUnknown)
        return Reported;

    for (Irq = 0; Irq < HALP_ISA_IRQ_COUNT; Irq++)
    {
        if ((HalpApicInfoTable.IsaIrqPolarity[Irq] != InterruptPolarityUnknown) &&
            (HalpApicInfoTable.IsaIrqGsi[Irq] == Input))
        {
            return HalpApicInfoTable.IsaIrqPolarity[Irq];
        }
    }

    if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY)
    {
        for (Irq = 0; Irq < HalpApicInfoTable.MpsInterruptRouteCount; ++Irq)
        {
            const HALP_MPS_INTERRUPT_ROUTE *Route = &HalpApicInfoTable.MpsInterruptRoutes[Irq];
            if (Route->SourceBusType == 3 && Route->InterruptType == 0 &&
                Route->GlobalSystemInterrupt == Input)
                return (Route->Flags & 3) == 1 ? InterruptActiveHigh : InterruptActiveLow;
        }
    }

    /* PCI lines are level and active low, ISA lines are edge and active high */
    return (Mode == LevelSensitive) ? InterruptActiveLow : InterruptActiveHigh;
}

static KINTERRUPT_MODE
HalpGetInputMode(ULONG Input, KINTERRUPT_MODE DefaultMode)
{
    ULONG Irq;
    for (Irq = 0; Irq < HALP_ISA_IRQ_COUNT; ++Irq)
        if (HalpApicInfoTable.IsaIrqPolarity[Irq] != InterruptPolarityUnknown &&
            HalpApicInfoTable.IsaIrqGsi[Irq] == Input)
            return HalpApicInfoTable.IsaIrqTrigger[Irq];
    if (HalpApicInfoTable.ApicMode == HALP_APIC_MODE_LEGACY)
    {
        for (Irq = 0; Irq < HalpApicInfoTable.MpsInterruptRouteCount; ++Irq)
        {
            const HALP_MPS_INTERRUPT_ROUTE *Route = &HalpApicInfoTable.MpsInterruptRoutes[Irq];
            if (Route->SourceBusType == 3 && Route->InterruptType == 0 &&
                Route->GlobalSystemInterrupt == Input)
                return ((Route->Flags >> 2) & 3) == 1 ? Latched : LevelSensitive;
        }
    }
    return DefaultMode;
}

BOOLEAN
NTAPI
HalEnableSystemInterrupt(
    _In_ ULONG Vector,
    _In_ KIRQL Irql,
    _In_ KINTERRUPT_MODE InterruptMode)
{
    IOAPIC_REDIRECTION_REGISTER ReDirReg;
    KINTERRUPT_POLARITY Polarity = InterruptPolarityUnknown;
    NTSTATUS Status;
    ULONG Input;
    UCHAR Index;
    ULONG_PTR Flags;
    BOOLEAN Result = FALSE;

    if (Vector >= RTL_NUMBER_OF(HalpVectorToIndex) || Irql > HIGH_LEVEL ||
        (IrqlToTpr(Irql) & 0xF0) != (Vector & 0xF0))
        return FALSE;

    Flags = HalpLockIoApic();
    Index = HalpVectorToIndex[Vector];

    /* The ACPI driver may allocate vectors itself. Do not call its
     * override routine with the hardware lock held. Recheck on return. */
    if (Index == APIC_FREE_VECTOR)
    {
        HalpUnlockIoApic(Flags);
        Status = HalpQueryVectorInput(Vector, &Input, &Polarity);
        Flags = HalpLockIoApic();
        Index = HalpVectorToIndex[Vector];
        if (Index == APIC_FREE_VECTOR)
        {
            if (Status == STATUS_INVALID_PARAMETER)
            {
                HalpVectorToIndex[Vector] = APIC_MSI_VECTOR;
                Result = TRUE;
                goto Exit;
            }
            if (!NT_SUCCESS(Status) || !HalpIoApicInputAvailable(Input) ||
                HalpGsivToVector[Input] != APIC_FREE_VECTOR)
                goto Exit;

            HalpAllocateSystemInterrupt((UCHAR)Input, (UCHAR)Vector);
            Index = (UCHAR)Input;
        }
        else if (!NT_SUCCESS(Status) || Input != Index)
        {
            Polarity = InterruptPolarityUnknown;
        }
    }

    if (Index == APIC_MSI_VECTOR)
    {
        Result = TRUE;
        goto Exit;
    }

    if (!HalpIoApicInputAvailable(Index))
        goto Exit;

    ReDirReg = ApicReadIORedirectionEntry(Index);
    if (!ReDirReg.Mask)
    {
        Result = (ReDirReg.Vector == Vector);
        goto Exit;
    }

    InterruptMode = HalpGetInputMode(Index, InterruptMode);
    ReDirReg.Vector = Vector;
    ReDirReg.MessageType = APIC_MT_Fixed;
    ReDirReg.DestinationMode = APIC_DM_Physical;
    ReDirReg.Destination = ApicRead(APIC_ID) >> 24;
    ReDirReg.TriggerMode = InterruptMode == LevelSensitive ? APIC_TGM_Level : APIC_TGM_Edge;
    ReDirReg.Polarity =
        (HalpGetInputPolarity(Index, InterruptMode, Polarity) == InterruptActiveLow);
    ReDirReg.Mask = FALSE;
    ApicWriteIORedirectionEntry(Index, ReDirReg);
    Result = TRUE;

Exit:
    HalpUnlockIoApic(Flags);
    return Result;
}

VOID
NTAPI
HalDisableSystemInterrupt(
    _In_ ULONG Vector,
    _In_ KIRQL Irql)
{
    IOAPIC_REDIRECTION_REGISTER ReDirReg;
    UCHAR Index;
    ULONG_PTR Flags;

    if (Vector >= RTL_NUMBER_OF(HalpVectorToIndex) || Irql > HIGH_LEVEL)
        return;

    Flags = HalpLockIoApic();
    Index = HalpVectorToIndex[Vector];
    if (HalpIoApicInputAvailable(Index))
    {
        ReDirReg = ApicReadIORedirectionEntry(Index);
        ReDirReg.Mask = 1;
        ApicWriteIORedirectionEntry(Index, ReDirReg);
    }
    HalpUnlockIoApic(Flags);
}

BOOLEAN
NTAPI
HalBeginSystemInterrupt(
    _In_ KIRQL Irql,
    _In_ ULONG Vector,
    _Out_ PKIRQL OldIrql)
{
    KIRQL CurrentIrql;

    /* Get the current IRQL */
    CurrentIrql = ApicGetCurrentIrql();

#ifdef APIC_LAZY_IRQL
    /* Check if this interrupt is allowed */
    if (CurrentIrql >= Irql)
    {
        IOAPIC_REDIRECTION_REGISTER RedirReg;
        UCHAR Index;

        /* It is not, set the real Irql in the TPR! */
        ApicWrite(APIC_TPR, IrqlToTpr(CurrentIrql));

        /* Save the new hard IRQL in the IRR field */
        KeGetPcr()->IRR = CurrentIrql;

        /* End this interrupt */
        ApicSendEOI();

        /* Get the irq for this vector */
        Index = HalpVectorToIndex[Vector];

        /* Check if it's valid */
        if (Index < HalpMaxGsi)
        {
            /* Read the I/O redirection entry */
            RedirReg = ApicReadIORedirectionEntry(Index);

            /* Re-request the interrupt to be handled later */
            ApicRequestSelfInterrupt(Vector, (UCHAR)RedirReg.TriggerMode);
       }
       else
       {
            /* This should be a reserved or message-signaled vector! */
            ASSERT((Index == APIC_RESERVED_VECTOR) || (Index == APIC_MSI_VECTOR));

            /* Re-request the interrupt to be handled later */
            ApicRequestSelfInterrupt(Vector, APIC_TGM_Edge);
       }

        /* Pretend it was a spurious interrupt */
        return FALSE;
    }
#endif
    /* Save the current IRQL */
    *OldIrql = CurrentIrql;

    /* Set the new IRQL */
    ApicRaiseIrql(Irql);

    /* Turn on interrupts */
    _enable();

    /* Success */
    return TRUE;
}

VOID
NTAPI
HalEndSystemInterrupt(
    IN KIRQL OldIrql,
    IN PKTRAP_FRAME TrapFrame)
{
    /* Send an EOI */
    ApicSendEOI();

    /* Restore the old IRQL */
    ApicLowerIrql(OldIrql);
}


/* IRQL MANAGEMENT ************************************************************/

#ifndef _M_AMD64
KIRQL
NTAPI
KeGetCurrentIrql(VOID)
{
    /* Read the current TPR and convert it to an IRQL */
    return ApicGetCurrentIrql();
}

VOID
FASTCALL
KfLowerIrql(
    IN KIRQL OldIrql)
{
#if DBG
    /* Validate correct lower */
    if (OldIrql > ApicGetCurrentIrql())
    {
        /* Crash system */
        KeBugCheck(IRQL_NOT_LESS_OR_EQUAL);
    }
#endif
    /* Set the new IRQL */
    ApicLowerIrql(OldIrql);
}

KIRQL
FASTCALL
KfRaiseIrql(
    IN KIRQL NewIrql)
{
    KIRQL OldIrql;

    /* Read the current IRQL */
    OldIrql = ApicGetCurrentIrql();
#if DBG
    /* Validate correct raise */
    if (OldIrql > NewIrql)
    {
        /* Crash system */
        KeBugCheck(IRQL_NOT_GREATER_OR_EQUAL);
    }
#endif
    /* Convert the new IRQL to a TPR value and write the register */
    ApicRaiseIrql(NewIrql);

    /* Return old IRQL */
    return OldIrql;
}

KIRQL
NTAPI
KeRaiseIrqlToDpcLevel(VOID)
{
    return KfRaiseIrql(DISPATCH_LEVEL);
}

KIRQL
NTAPI
KeRaiseIrqlToSynchLevel(VOID)
{
    return KfRaiseIrql(SYNCH_LEVEL);
}

#endif /* !_M_AMD64 */


