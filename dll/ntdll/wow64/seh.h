/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bounded guest x86 registration-chain exception dispatch
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_SEH_H
#define RC95_WOW64_SEH_H
#define WOW_SEH_LIMIT 64
typedef struct _WOW_SEH_FRAME { ULONG Next, Handler; } WOW_SEH_FRAME;
typedef struct _WOW_SEH_DATA
{
    EXCEPTION_RECORD32 Record;
    WOW64_CONTEXT Context;
} WOW_SEH_DATA;

static VOID
WowSehCapture(WOW_RUN *Run, PEXCEPTION_RECORD Record, PCONTEXT Context)
{
    RC95_WOW64_EXCEPTION32 *Out = &Run->Result.Exception;
    ULONG i;
    Out->Code = Record->ExceptionCode;
    Out->Flags = Record->ExceptionFlags;
    Out->Address = (ULONG)(ULONG_PTR)Record->ExceptionAddress;
    Out->ParameterCount = min(Record->NumberParameters, 15u);
    for (i = 0; i < Out->ParameterCount; ++i)
        Out->Parameters[i] = (ULONG)Record->ExceptionInformation[i];
    Out->Eip = (ULONG)Context->Rip;
    Out->Esp = (ULONG)Context->Rsp;
    Out->EFlags = Context->EFlags;
    Out->Eax = (ULONG)Context->Rax; Out->Ebx = (ULONG)Context->Rbx;
    Out->Ecx = (ULONG)Context->Rcx; Out->Edx = (ULONG)Context->Rdx;
    Out->Esi = (ULONG)Context->Rsi; Out->Edi = (ULONG)Context->Rdi;
    Out->Ebp = (ULONG)Context->Rbp;
}

static VOID
WowSehAbort(WOW_RUN *Run, PCONTEXT Context)
{
    Run->SehActive = FALSE;
    Run->Result.Faulted = 1;
    Context->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    Context->SegCs = WOW_CS64;
    Context->SegSs = WOW_SS;
    Context->Rip = (ULONG_PTR)Run->Arena + WOW_GATE_RETURN64;
    Context->Rsp = *(PULONG64)(Run->Arena + WOW_GATE_STATE_OFFSET + WOW_GATE_HOST_SP);
    Context->Rax = 0;
    Context->EFlags &= ~(0x100u | 0x400u);
}

static BOOLEAN
WowSehNext(WOW_RUN *Run, PCONTEXT Context)
{
    ULONG Address = Run->SehNext;
    ULONG Limit = PtrToUlong(Run->Arena) + WOW_STACK_OFFSET;
    ULONG Top = PtrToUlong(Run->Arena) + WOW_ARENA_SIZE;
    WOW_SEH_DATA *Data = (WOW_SEH_DATA *)(Run->Arena + WOW_SEH_OFFSET);
    PULONG Stack = (PULONG)(Run->Arena + WOW_SEH_OFFSET + WOW_SEH_SIZE - 5 * sizeof(ULONG));
    WOW_SEH_FRAME Frame;
    if (Run->SehCount >= WOW_SEH_LIMIT || Address == MAXULONG ||
        (Address & 3) || Address < Limit || Address > Top - sizeof(Frame))
        return FALSE;
    _SEH2_TRY
    {
        Frame = *(WOW_SEH_FRAME *)UlongToPtr(Address);
        if (!Rc95Wow64GuestRange(Frame.Handler, 1) ||
            (Frame.Next != MAXULONG && (Frame.Next <= Address || Frame.Next > Top - sizeof(Frame))))
            _SEH2_YIELD(return FALSE);
        Stack[0] = Frame.Handler;
        Stack[1] = PtrToUlong(&Data->Record);
        Stack[2] = Address;
        Stack[3] = PtrToUlong(&Data->Context);
        Stack[4] = 0; /* no native unwinder/dispatcher pointer in this ABI */
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { _SEH2_YIELD(return FALSE); }
    _SEH2_END;
    Run->SehNext = Frame.Next;
    Run->SehCount++;
    Run->SehActive = TRUE;
    *Context = *Run->SehNative;
    Context->Rip = (ULONG_PTR)Run->Arena + WOW_GATE_SEH32;
    Context->Rsp = (ULONG_PTR)Stack;
    Context->EFlags &= ~(0x100u | 0x400u);
    return TRUE;
}

static BOOLEAN
WowSehBegin(WOW_RUN *Run, PEXCEPTION_RECORD Record, PCONTEXT Context)
{
    WOW_SEH_DATA *Data = (WOW_SEH_DATA *)(Run->Arena + WOW_SEH_OFFSET);
    PTEB32 Teb = UlongToPtr(Run->Environment.Teb);
    WOW64_CONTEXT *Guest = &Data->Context;
    ULONG i;

    /* Nested exceptions, unwind and exception chaining across an AMD64
     * frame are not supported. Fail back through the ordinary fault path. */
    if (Run->SehActive || Teb->NtTib.ExceptionList == MAXULONG ||
        (Record->ExceptionFlags & EXCEPTION_UNWIND)) return FALSE;
    WowSehCapture(Run, Record, Context);
    *Run->SehNative = *Context;
    RtlZeroMemory(Data, sizeof(*Data));
    Data->Record.ExceptionCode = Record->ExceptionCode;
    Data->Record.ExceptionFlags = Record->ExceptionFlags;
    Data->Record.ExceptionAddress = PtrToUlong(Record->ExceptionAddress);
    Data->Record.NumberParameters = min(Record->NumberParameters, 15u);
    for (i = 0; i < Data->Record.NumberParameters; ++i)
        Data->Record.ExceptionInformation[i] = (ULONG)Record->ExceptionInformation[i];
    Guest->ContextFlags = WOW64_CONTEXT_FULL;
    Guest->Edi = (ULONG)Context->Rdi; Guest->Esi = (ULONG)Context->Rsi;
    Guest->Ebx = (ULONG)Context->Rbx; Guest->Eax = (ULONG)Context->Rax;
    Guest->Edx = (ULONG)Context->Rdx; Guest->Ecx = (ULONG)Context->Rcx;
    Guest->Ebp = (ULONG)Context->Rbp; Guest->Esp = (ULONG)Context->Rsp;
    Guest->Eip = (ULONG)Context->Rip; Guest->EFlags = Context->EFlags;
    Guest->SegCs = Context->SegCs; Guest->SegSs = Context->SegSs;
    Guest->SegDs = Context->SegDs; Guest->SegEs = Context->SegEs;
    Guest->SegFs = Context->SegFs; Guest->SegGs = Context->SegGs;
    Run->SehNext = Teb->NtTib.ExceptionList;
    Run->SehCount = 0;
    return WowSehNext(Run, Context);
}

static NTSTATUS
WowSehDisposition(WOW_RUN *Run, ULONG Disposition)
{
    CONTEXT Native;
    WOW_SEH_DATA *Data = (WOW_SEH_DATA *)(Run->Arena + WOW_SEH_OFFSET);
    WOW64_CONTEXT *Guest = &Data->Context;
    ULONG Limit = PtrToUlong(Run->Arena) + WOW_STACK_OFFSET;
    ULONG Top = PtrToUlong(Run->Arena) + WOW_ARENA_SIZE;

    if (!Run->SehActive) return STATUS_INVALID_PARAMETER;
    Native = *Run->SehNative;
    if (Disposition == ExceptionContinueSearch && WowSehNext(Run, &Native))
        return NtContinue(&Native, FALSE);
    if (Disposition == ExceptionContinueExecution &&
        !(Run->Result.Exception.Flags & EXCEPTION_NONCONTINUABLE) &&
        (Guest->ContextFlags & WOW64_CONTEXT_FULL) == WOW64_CONTEXT_FULL &&
        Guest->SegCs == WOW_CS32 && Guest->SegSs == WOW_SS &&
        Rc95Wow64GuestRange(Guest->Eip, 1) &&
        Guest->Esp >= Limit && Guest->Esp < Top)
    {
        Native.Rip = Guest->Eip; Native.Rsp = Guest->Esp;
        Native.Rax = Guest->Eax; Native.Rbx = Guest->Ebx;
        Native.Rcx = Guest->Ecx; Native.Rdx = Guest->Edx;
        Native.Rsi = Guest->Esi; Native.Rdi = Guest->Edi; Native.Rbp = Guest->Ebp;
        /* The kernel sanitizes flags. Keep the original validated segments
         * and native floating-point state; do not expose a host context. */
        Native.EFlags = Guest->EFlags & 0x003f3fd7u;
        Run->SehActive = FALSE;
        RtlZeroMemory(&Run->Result.Exception, sizeof(Run->Result.Exception));
    }
    else WowSehAbort(Run, &Native);
    return NtContinue(&Native, FALSE);
}
#endif
