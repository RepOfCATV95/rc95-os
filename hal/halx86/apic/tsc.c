/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/apic/tsc.c
 * PURPOSE:         HAL Routines for TSC handling
 * PROGRAMMERS:     Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#include "tsc.h"
#include "apicp.h"
#define NDEBUG
#include <debug.h>

LARGE_INTEGER HalpCpuClockFrequency = {{INITIAL_STALL_COUNT * 1000000}};

UCHAR TscCalibrationPhase;
ULONG64 TscCalibrationArray[NUM_SAMPLES];

#define RTC_MODE 6 /* Mode 6 is 1024 Hz */
#define SAMPLE_FREQUENCY ((32768 << 1) >> RTC_MODE)

/* PRIVATE FUNCTIONS *********************************************************/

static
ULONG64
DoLinearRegression(
    ULONG XMax,
    ULONG64 *ArrayY)
{
    ULONG X, SumXX;
    ULONG64 SumXY;

    /* Calculate the sum of the squares of X */
    SumXX = (XMax * (XMax + 1) * (2*XMax + 1)) / 6;

    /* Calculate the sum of the differences to the first value
       weighted by x */
    for (SumXY = 0, X = 1; X <= XMax; X++)
    {
         SumXY += X * (ArrayY[X] - ArrayY[0]);
    }

    /* Account for sample frequency */
    SumXY *= SAMPLE_FREQUENCY;

    /* Return the quotient of the sums */
    return (SumXY + (SumXX/2)) / SumXX;
}

#ifdef _M_AMD64
/* The BSP has an IDT at this point, but normal clock delivery and the
 * executive are not initialized. Poll RTC periodic status instead of
 * waiting indefinitely for an interrupt from the IOAPIC. */
#define RTC_PERIODIC_FLAG 0x40
#define RTC_POLL_BUDGET   250000u

static BOOLEAN
HalpSampleTscWithRtc(ULONG64 *Frequency)
{
    ULONG_PTR Flags;
    UCHAR RegisterA, RegisterB;
    ULONG Polls = RTC_POLL_BUDGET, Sample = 0;
    ULONG64 Samples[NUM_SAMPLES];
    BOOLEAN Success = FALSE;

    Flags = __readeflags();
    _disable();
    HalpAcquireCmosSpinLock();
    RegisterA = HalpReadCmos(RTC_REGISTER_A);
    RegisterB = HalpReadCmos(RTC_REGISTER_B);

    /* The IOAPIC RTC input is still masked by HalpInitializePICs and IF
     * is clear. Enable PIE so virtual RTCs that suppress periodic events
     * without it also provide samples. Poll/acknowledge register C. */
    HalpWriteCmos(RTC_REGISTER_A, (RegisterA & 0x70) | RTC_MODE);
    HalpWriteCmos(RTC_REGISTER_B, RegisterB | RTC_REG_B_PI);
    (void)HalpReadCmos(RTC_REGISTER_C);

    /* The first event synchronizes with the oscillator. Every subsequent
     * sample must come from a separately acknowledged tick. The I/O
     * budget also bounds the wait if the oscillator or VM RTC is broken. */
    while (Sample < NUM_SAMPLES && Polls != 0)
    {
        --Polls;
        if (HalpReadCmos(RTC_REGISTER_C) & RTC_PERIODIC_FLAG)
            Samples[Sample++] = __rdtsc();
    }

    HalpWriteCmos(RTC_REGISTER_A, RegisterA & 0x7f);
    (void)HalpReadCmos(RTC_REGISTER_C);
    HalpWriteCmos(RTC_REGISTER_B, RegisterB);
    HalpReleaseCmosSpinLock();
    __writeeflags(Flags);

    if (Sample == NUM_SAMPLES)
    {
        ULONG i;
        for (i = 1; i < NUM_SAMPLES; i++)
        {
            /* Reject a discontinuity or a badly delayed/missed sample.
             * Even a 20 GHz TSC is well below this bound per RTC tick. */
            if (Samples[i] <= Samples[i - 1] ||
                Samples[i] - Samples[i - 1] > 100000000ULL)
                return FALSE;
        }
        *Frequency = DoLinearRegression(NUM_SAMPLES - 1, Samples);
        Success = *Frequency >= 1000000ULL && *Frequency <= 100000000000ULL;
    }
    return Success;
}

static ULONG64
HalpTscFrequencyFromCpuid(BOOLEAN AllowNominal)
{
    int Cpu[4];
    ULONG MaxLeaf;
    ULONG64 Frequency;

    __cpuid(Cpu, 0);
    MaxLeaf = (ULONG)Cpu[0];
    if (MaxLeaf >= 0x15)
    {
        __cpuid(Cpu, 0x15);
        if (Cpu[0] && Cpu[1] && Cpu[2])
        {
            Frequency = ((ULONG64)(ULONG)Cpu[2] * (ULONG)Cpu[1]) / (ULONG)Cpu[0];
            if (Frequency >= 1000000ULL && Frequency <= 100000000000ULL)
                return Frequency;
        }
    }
    if (AllowNominal && MaxLeaf >= 0x16)
    {
        __cpuid(Cpu, 0x16);
        Frequency = (ULONG64)(Cpu[0] & 0xffff) * 1000000ULL;
        if (Frequency >= 1000000ULL && Frequency <= 100000000000ULL)
            return Frequency;
    }
    return 0;
}
#endif

VOID
NTAPI
HalpInitializeTsc(VOID)
{
#ifdef _M_AMD64
    ULONG64 Frequency;
    if (!(KeGetCurrentPrcb()->FeatureBits & KF_RDTSC))
        KeBugCheck(HAL_INITIALIZATION_FAILED);

    /* An enumerated crystal ratio is preferable to emulated RTC timing;
     * otherwise poll with a bounded timeout. Never reset the running TSC. */
    Frequency = HalpTscFrequencyFromCpuid(FALSE);
    if (!Frequency && !HalpSampleTscWithRtc(&Frequency))
    {
        Frequency = HalpTscFrequencyFromCpuid(TRUE);
        if (!Frequency)
            Frequency = HalpCpuClockFrequency.QuadPart;
        DPRINT1("HAL: RTC TSC calibration unavailable; using fallback frequency %I64u\n",
                Frequency);
    }
    HalpCpuClockFrequency.QuadPart = Frequency;
#else
    ULONG_PTR Flags;
    PVOID PreviousHandler;
    UCHAR RegisterA, RegisterB;

    /* Check if the CPU supports RDTSC */
    if (!(KeGetCurrentPrcb()->FeatureBits & KF_RDTSC))
    {
        KeBugCheck(HAL_INITIALIZATION_FAILED);
    }

     /* Save flags and disable interrupts */
    Flags = __readeflags();
    _disable();

    /* Enable the periodic interrupt in the CMOS */
    RegisterB = HalpReadCmos(RTC_REGISTER_B);
    HalpWriteCmos(RTC_REGISTER_B, RegisterB | RTC_REG_B_PI);

    /* Modify register A to RTC_MODE to get SAMPLE_FREQUENCY */
    RegisterA = HalpReadCmos(RTC_REGISTER_A);
    RegisterA = (RegisterA & 0xF0) | RTC_MODE;
    HalpWriteCmos(RTC_REGISTER_A, RegisterA);

    /* Save old IDT entry */
    PreviousHandler = KeQueryInterruptHandler(APIC_CLOCK_VECTOR);

    /* Set the calibration ISR */
    KeRegisterInterruptHandler(APIC_CLOCK_VECTOR, TscCalibrationISR);

    /* Reset TSC value to 0 */
    __writemsr(MSR_RDTSC, 0);

    /* Enable the timer interrupt */
    HalEnableSystemInterrupt(APIC_CLOCK_VECTOR, CLOCK_LEVEL, Latched);

    /* Read register C, so that the next interrupt can happen */
    HalpReadCmos(RTC_REGISTER_C);

    /* Wait for completion */
    _enable();
    while (TscCalibrationPhase < NUM_SAMPLES) _ReadWriteBarrier();
    _disable();

    /* Disable the periodic interrupt in the CMOS */
    HalpWriteCmos(RTC_REGISTER_B, RegisterB & ~RTC_REG_B_PI);

    /* Disable the timer interrupt */
    HalDisableSystemInterrupt(APIC_CLOCK_VECTOR, CLOCK_LEVEL);

    /* Restore the previous handler */
    KeRegisterInterruptHandler(APIC_CLOCK_VECTOR, PreviousHandler);

    /* Calculate an average, using simplified linear regression */
    HalpCpuClockFrequency.QuadPart = DoLinearRegression(NUM_SAMPLES - 1,
                                                        TscCalibrationArray);

    /* Restore flags */
    __writeeflags(Flags);
#endif
}

CODE_SEG("INIT")
VOID
NTAPI
HalpCalibrateStallExecution(VOID)
{
    // Timer interrupt is now active

    HalpInitializeTsc();

    KeGetPcr()->StallScaleFactor = (ULONG)(HalpCpuClockFrequency.QuadPart / 1000000);
}

/* PUBLIC FUNCTIONS ***********************************************************/

LARGE_INTEGER
NTAPI
KeQueryPerformanceCounter(
    OUT PLARGE_INTEGER PerformanceFrequency OPTIONAL)
{
    LARGE_INTEGER Result;

    /* Make sure it's calibrated */
    ASSERT(HalpCpuClockFrequency.QuadPart != 0);

    /* Does the caller want the frequency? */
    if (PerformanceFrequency)
    {
        /* Return tsc frequency */
        *PerformanceFrequency = HalpCpuClockFrequency;
    }

    /* Return the current value */
    Result.QuadPart = __rdtsc();
    return Result;
}

VOID
NTAPI
KeStallExecutionProcessor(ULONG MicroSeconds)
{
    ULONG64 StartTime, EndTime;

    /* Get the initial time */
    StartTime = __rdtsc();

    /* Calculate the ending time */
    EndTime = (ULONG64)KeGetPcr()->StallScaleFactor * MicroSeconds;

    /* Compare elapsed ticks, not an absolute endpoint that can overflow. */
    while (__rdtsc() - StartTime < EndTime);
}

VOID
NTAPI
HalCalibratePerformanceCounter(
    IN volatile PLONG Count,
    IN ULONGLONG NewCount)
{
    UNIMPLEMENTED;
    ASSERT(FALSE);
}


