/*
 * PROJECT:     RC95-OS runtime library (RTL)
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Implementation of RtlWow64GetProcessMachines
 * COPYRIGHT:   Copyright 2026 Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

/* INCLUDES *****************************************************************/

#include <rtl.h>
#include <reactos/rc95wow64.h>

#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
RtlWow64GetProcessMachines(
    _In_ HANDLE ProcessHandle,
    _Out_ PUSHORT ProcessMachine,
    _Out_opt_ PUSHORT NativeMachine)
{
    NTSTATUS Status;
    ULONG_PTR GuestPeb;
    USHORT Native, Machine;

    if (!ProcessMachine) return STATUS_INVALID_PARAMETER;

    /* Use the kernel's recorded process state, not the bitness of the
     * calling NTDLL. In particular, a native bridge running in a guest
     * process is not itself evidence of a native process. */
    Native = SharedUserData->ImageNumberLow;
    Status = NtQueryInformationProcess(ProcessHandle ? ProcessHandle : NtCurrentProcess(),
                                       ProcessWow64Information,
                                       &GuestPeb,
                                       sizeof(GuestPeb),
                                       NULL);
    if (!NT_SUCCESS(Status)) return Status;

    Machine = Native;
    if (GuestPeb)
    {
        /* RC95's first guest/host pair is i386 on AMD64. An unknown
         * future provider must not be mislabeled as i386. */
        if (Native != IMAGE_FILE_MACHINE_AMD64) return STATUS_NOT_SUPPORTED;
        Machine = IMAGE_FILE_MACHINE_I386;
    }

    *ProcessMachine = Machine;
    if (NativeMachine) *NativeMachine = Native;
    return STATUS_SUCCESS;
}

#ifdef _M_AMD64

/* All WOW64 group constants contain the architecture bit. Testing for a
 * nonzero intersection enables every group, including unallocated XSTATE.
 * Require the complete group mask instead. */
#define WOW_HAS(Flags, Group) (((Flags) & (Group)) == (Group))

static NTSTATUS
RtlWow64ContextFlags(ULONG WowFlags, PULONG NativeFlags)
{
    const ULONG Supported = WOW64_CONTEXT_CONTROL | WOW64_CONTEXT_INTEGER |
                            WOW64_CONTEXT_SEGMENTS | WOW64_CONTEXT_DEBUG_REGISTERS;
    const ULONG Known = Supported | WOW64_CONTEXT_FLOATING_POINT |
                        WOW64_CONTEXT_EXTENDED_REGISTERS | WOW64_CONTEXT_XSTATE;
    ULONG Native = 0;

    if ((WowFlags & WOW64_CONTEXT_i386) != WOW64_CONTEXT_i386 ||
        (WowFlags & ~Known) || WowFlags == WOW64_CONTEXT_i386)
        return STATUS_INVALID_PARAMETER;
    /* The kernel's fixed CONTEXT path does not marshal the x87 register
     * array or a variable-length XSAVE area. Do not fabricate FP state or
     * pass CONTEXT_XSTATE with a stack-sized native CONTEXT. */
    if (WowFlags & ~Supported) return STATUS_NOT_SUPPORTED;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_CONTROL)) Native |= CONTEXT_CONTROL;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_INTEGER)) Native |= CONTEXT_INTEGER;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_SEGMENTS)) Native |= CONTEXT_SEGMENTS;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_DEBUG_REGISTERS)) Native |= CONTEXT_DEBUG_REGISTERS;
    *NativeFlags = Native;
    return STATUS_SUCCESS;
}

static NTSTATUS
RtlWow64ReadNativeContext(HANDLE ThreadHandle, ULONG Flags, PCONTEXT Native)
{
    NTSTATUS Status;
    RtlZeroMemory(Native, sizeof(*Native));
    /* Need CS even for integer-only or debug-only requests. */
    Native->ContextFlags = Flags | CONTEXT_CONTROL;
    Status = NtGetContextThread(ThreadHandle, Native);
    if (!NT_SUCCESS(Status)) return Status;
    if (Native->SegCs != 0x23 ||
        Native->Rip > RC95_WOW64_USER_LIMIT ||
        Native->Rsp > RC95_WOW64_USER_LIMIT)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RtlWow64GetThreadContext(
    _In_ HANDLE ThreadHandle,
    _Inout_ PWOW64_CONTEXT ThreadContext)
{
    CONTEXT Native;
    ULONG WowFlags, NativeFlags;
    NTSTATUS Status;

    if (!ThreadContext) return STATUS_INVALID_PARAMETER;
    WowFlags = ThreadContext->ContextFlags;
    Status = RtlWow64ContextFlags(WowFlags, &NativeFlags);
    if (!NT_SUCCESS(Status)) return Status;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_CONTROL)) NativeFlags |= CONTEXT_INTEGER;
    Status = RtlWow64ReadNativeContext(ThreadHandle ? ThreadHandle : NtCurrentThread(),
                                       NativeFlags, &Native);
    if (!NT_SUCCESS(Status)) return Status;

    if (WOW_HAS(WowFlags, WOW64_CONTEXT_DEBUG_REGISTERS))
    {
        ThreadContext->Dr0 = (ULONG)Native.Dr0;
        ThreadContext->Dr1 = (ULONG)Native.Dr1;
        ThreadContext->Dr2 = (ULONG)Native.Dr2;
        ThreadContext->Dr3 = (ULONG)Native.Dr3;
        ThreadContext->Dr6 = (ULONG)Native.Dr6;
        ThreadContext->Dr7 = (ULONG)Native.Dr7;
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_SEGMENTS))
    {
        ThreadContext->SegGs = Native.SegGs;
        ThreadContext->SegFs = Native.SegFs;
        ThreadContext->SegEs = Native.SegEs;
        ThreadContext->SegDs = Native.SegDs;
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_INTEGER))
    {
        ThreadContext->Edi = (ULONG)Native.Rdi;
        ThreadContext->Esi = (ULONG)Native.Rsi;
        ThreadContext->Ebx = (ULONG)Native.Rbx;
        ThreadContext->Edx = (ULONG)Native.Rdx;
        ThreadContext->Ecx = (ULONG)Native.Rcx;
        ThreadContext->Eax = (ULONG)Native.Rax;
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_CONTROL))
    {
        ThreadContext->Ebp = (ULONG)Native.Rbp;
        ThreadContext->Eip = (ULONG)Native.Rip;
        ThreadContext->SegCs = Native.SegCs;
        ThreadContext->EFlags = Native.EFlags;
        ThreadContext->Esp = (ULONG)Native.Rsp;
        ThreadContext->SegSs = Native.SegSs;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RtlWow64SetThreadContext(
    _In_ HANDLE ThreadHandle,
    _In_ PWOW64_CONTEXT ThreadContext)
{
    CONTEXT Native;
    ULONG WowFlags, NativeFlags, CaptureFlags;
    NTSTATUS Status;

    if (!ThreadContext) return STATUS_INVALID_PARAMETER;
    WowFlags = ThreadContext->ContextFlags;
    Status = RtlWow64ContextFlags(WowFlags, &NativeFlags);
    if (!NT_SUCCESS(Status)) return Status;
    if (!ThreadHandle || ThreadHandle == NtCurrentThread()) return STATUS_INVALID_PARAMETER;

    /* The caller must suspend the target. Snapshot the actual compatibility
     * context, preserving native-only registers when changing x86 fields. */
    CaptureFlags = NativeFlags;
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_CONTROL)) CaptureFlags |= CONTEXT_INTEGER;
    Status = RtlWow64ReadNativeContext(ThreadHandle, CaptureFlags, &Native);
    if (!NT_SUCCESS(Status)) return Status;

    if (WOW_HAS(WowFlags, WOW64_CONTEXT_CONTROL))
    {
        if (ThreadContext->SegCs != 0x23 || ThreadContext->SegSs != 0x2b ||
            !Rc95Wow64GuestRange(ThreadContext->Eip, 1) ||
            !Rc95Wow64GuestRange(ThreadContext->Esp, 1))
            return STATUS_INVALID_PARAMETER;
        Native.Rip = ThreadContext->Eip;
        Native.Rsp = ThreadContext->Esp;
        Native.Rbp = ThreadContext->Ebp;
        Native.EFlags = ThreadContext->EFlags;
        /* AMD64 stores RBP in the integer group; x86 stores EBP in control. */
        NativeFlags |= CONTEXT_INTEGER;
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_INTEGER))
    {
        Native.Rax = ThreadContext->Eax;
        Native.Rcx = ThreadContext->Ecx;
        Native.Rdx = ThreadContext->Edx;
        Native.Rbx = ThreadContext->Ebx;
        Native.Rsi = ThreadContext->Esi;
        Native.Rdi = ThreadContext->Edi;
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_SEGMENTS))
    {
        /* Segment changes require the guest segment provider; in particular
         * never destroy the native GS/TEB binding by replaying x86 selectors. */
        if (ThreadContext->SegDs != Native.SegDs || ThreadContext->SegEs != Native.SegEs ||
            ThreadContext->SegFs != Native.SegFs || ThreadContext->SegGs != Native.SegGs)
            return STATUS_NOT_SUPPORTED;
        NativeFlags &= ~(CONTEXT_SEGMENTS & ~CONTEXT_AMD64);
    }
    if (WOW_HAS(WowFlags, WOW64_CONTEXT_DEBUG_REGISTERS))
    {
        if (ThreadContext->Dr0 > RC95_WOW64_USER_LIMIT || ThreadContext->Dr1 > RC95_WOW64_USER_LIMIT ||
            ThreadContext->Dr2 > RC95_WOW64_USER_LIMIT || ThreadContext->Dr3 > RC95_WOW64_USER_LIMIT)
            return STATUS_INVALID_PARAMETER;
        Native.Dr0 = ThreadContext->Dr0;
        Native.Dr1 = ThreadContext->Dr1;
        Native.Dr2 = ThreadContext->Dr2;
        Native.Dr3 = ThreadContext->Dr3;
        Native.Dr6 = ThreadContext->Dr6;
        Native.Dr7 = ThreadContext->Dr7;
    }

    if (NativeFlags == CONTEXT_AMD64) return STATUS_SUCCESS;
    Native.ContextFlags = NativeFlags;
    return NtSetContextThread(ThreadHandle, &Native);
}
#undef WOW_HAS

NTSTATUS
NTAPI
RtlWow64SuspendThread(
    _In_ HANDLE ThreadHandle,
    _Out_opt_ PULONG PreviousSuspendCount)
{
    if (!ThreadHandle)
        return STATUS_INVALID_PARAMETER;
    return NtSuspendThread(ThreadHandle, PreviousSuspendCount);
}

#endif
