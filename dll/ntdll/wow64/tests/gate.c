/*
 * PROJECT:    RC95-OS host tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Execute generated compatibility-mode gates on x86-64 Linux
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include "../imports.h"

#if defined(__x86_64__)
static uint8_t *Arena;
static volatile sig_atomic_t Faulted;
static unsigned ApcPops;
static uint32_t __attribute__((ms_abi)) Service(uint32_t op, const uint32_t *args, uint32_t n)
{
    if (op == Rc95Wow64FlsFree)
    {
        WOW_FLS_FREE_RESULT *frame;
        assert(n == 2);
        if (args[0] != 123) return 0;
        frame = (WOW_FLS_FREE_RESULT *)(uintptr_t)args[1];
        memset(frame, 0, sizeof(*frame));
        frame->Routine = (uint32_t)(uintptr_t)(Arena + 1100);
        assert(WowFlsAppend(frame, 17) && WowFlsAppend(frame, 23));
        return 1;
    }
    if (op == Rc95Wow64PopApc)
    {
        uint32_t *frame;
        assert(n == 1);
        if (ApcPops == 2) return 0;
        frame = (uint32_t *)(uintptr_t)args[0];
        frame[0] = (uint32_t)(uintptr_t)(Arena + (ApcPops ? 1150 : 1100));
        frame[1] = ApcPops ? 3 : 17;
        frame[2] = 5; frame[3] = 7;
        frame[4] = ApcPops ? 3 : 1;
        ++ApcPops;
        return 1;
    }
    if (op == Rc95Wow64WinDuplicateHandle)
    {
        assert(n == 7);
        assert(args[0] == 1 && args[1] == 2 && args[2] == 3 &&
               args[3] == 4 && args[4] == 5 && args[5] == 6 && args[6] == 7);
        return 0xabcdef12;
    }
    if (op == Rc95Wow64SetEvent)
    {
        assert(n == 2 && args[0] == 0x400 && args[1] == 0);
        return 0x76543210;
    }
    if (op == Rc95Wow64GetCurrentProcess)
    {
        assert(n == 0);
        return UINT32_MAX;
    }
    assert((op == 42 || op == Rc95Wow64Close) && n == 1 && *args == 123);
    return 0x12345678;
}
static void OnFault(int sig, siginfo_t *info, void *opaque)
{
    ucontext_t *uc = opaque;
    (void)info;
    assert(sig == SIGILL);
    assert((uc->uc_mcontext.gregs[REG_CSGSFS] & 0xffff) == 0x23);
    Faulted = 1;
    uc->uc_mcontext.gregs[REG_RIP] = (uintptr_t)Arena + WOW_GATE_RETURN64;
    uc->uc_mcontext.gregs[REG_RSP] = *(uint64_t *)(Arena + 4096);
    uc->uc_mcontext.gregs[REG_CSGSFS] =
        (uc->uc_mcontext.gregs[REG_CSGSFS] & ~0xffffLL) | 0x33;
    uc->uc_mcontext.gregs[REG_RAX] = 0;
}
int main(void)
{
    const uint8_t guest[] = {
        0x8b,0x44,0x24,0x04, /* mov eax,[esp+4] */
        0xc3
    };
    const uint8_t service[] = {
        0x8b,0x44,0x24,0x08, /* eax = service */
        0x8d,0x54,0x24,0x04, /* edx = parameter address */
        0x6a,0x01,0x52,0x6a,0x2a, /* push 1, edx, 42 */
        0xff,0xd0, /* call eax */
        0x83,0xc4,0x0c,0xc3
    };
    const uint8_t teb_arg[] = {0x8b,0x44,0x24,0x0c,0xc3};
    const uint8_t fault[] = {0x0f,0x0b,0xc3};
    /* push parameter; mov eax, stub; call eax; return. The generated
     * stdcall veneer, unlike the direct cdecl gate, pops its own argument. */
    uint8_t imported[] = {0xff,0x74,0x24,0x04,0xb8,0,0,0,0,0xff,0xd0,0xc3};
    uint8_t imported0[] = {0xb8,0,0,0,0,0xff,0xd0,0xc3};
    const uint8_t *programs[] = {guest,service,teb_arg,fault,imported,imported0};
    const size_t sizes[] = {sizeof(guest),sizeof(service),sizeof(teb_arg),sizeof(fault),sizeof(imported),sizeof(imported0)};
    const uint32_t expect[] = {123,0x12345678,0xabcdef,0,0x12345678,UINT32_MAX};
    struct sigaction sa = {0};
    uint32_t *stack, base;
    unsigned i;
    Arena = mmap(NULL, 256 * 1024, PROT_READ|PROT_WRITE,
                 MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT, -1, 0);
    assert(Arena != MAP_FAILED);
    base = (uint32_t)(uintptr_t)Arena;
    stack = (uint32_t *)(Arena + 256 * 1024 - 20);
    sa.sa_sigaction = OnFault;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    assert(sigaction(SIGILL, &sa, NULL) == 0);
    { uint32_t address = base + 2048; memcpy(imported+5,&address,4); memcpy(imported0+1,&address,4); }
    for (i = 0; i < 6; ++i)
    {
        assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
        memcpy(Arena+1024,programs[i],sizes[i]);
        stack[0] = base + WOW_GATE_RETURN32;
        stack[1] = 123;
        stack[2] = base + WOW_GATE_SERVICE32;
        stack[3] = 0xabcdef;
        WowGateBuild(Arena,base,base+4096,(uint32_t)(uintptr_t)stack,
                     base+1024,(uintptr_t)Service,0);
        WowImportStub(Arena+2048,base+WOW_GATE_SERVICE32,i == 5 ? Rc95Wow64GetCurrentProcess : Rc95Wow64Close);
        assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
        assert(((uint32_t (*)(void))Arena)() == expect[i]);
    }
    /* Execute opcode 128 through the real compatibility gate; PUSH imm8
     * would sign-extend to 0xffffff80 and miss the dispatch table. */
    {
        uint8_t high[] = {0x6a,7,0x6a,6,0x6a,5,0x6a,4,0x6a,3,0x6a,2,0x6a,1,
                          0xb8,0,0,0,0,0xff,0xd0,0xc3};
        uint32_t address = base + 2048;
        memcpy(high+15,&address,4);
        assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
        memcpy(Arena+1024,high,sizeof(high));
        WowGateBuild(Arena,base,base+4096,(uint32_t)(uintptr_t)stack,
                     base+1024,(uintptr_t)Service,0);
        WowImportStub(Arena+2048,base+WOW_GATE_SERVICE32,Rc95Wow64WinDuplicateHandle);
        stack[0] = base + WOW_GATE_RETURN32;
        assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
        assert(((uint32_t (*)(void))Arena)() == 0xabcdef12);
    }
    /* Keep the gate RX across successive x86 invocations, including a
     * stdcall TLS callback with three arguments and a normal guest entry. */
    assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
    memcpy(Arena+1024,guest,sizeof(guest));
    { const uint8_t callback[] = {0x8b,0x44,0x24,0x08,0xc2,0x0c,0};
      memcpy(Arena+1100,callback,sizeof(callback)); }
    WowGateBuild(Arena,base,base+4096,(uint32_t)(uintptr_t)stack,
                 base+WOW_GATE_ENTRY32,(uintptr_t)Service,0);
    WowGateEntry32(Arena+WOW_GATE_ENTRY32,base+4096+WOW_GATE_ENTRY_TARGET);
    assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
    *(uint32_t *)(Arena+4096+WOW_GATE_ENTRY_TARGET) = base+1100;
    stack[0] = base+WOW_GATE_RETURN32; stack[1] = base; stack[2] = 1; stack[3] = 0;
    assert(((uint32_t (*)(void))Arena)() == 1);
    *(uint32_t *)(Arena+4096+WOW_GATE_ENTRY_TARGET) = base+1024;
    stack[0] = base+WOW_GATE_RETURN32; stack[1] = 789;
    assert(((uint32_t (*)(void))Arena)() == 789);
    *(uint32_t *)(Arena+4096+WOW_GATE_ENTRY_TARGET) = base+1100;
    stack[0] = base+WOW_GATE_RETURN32; stack[1] = base; stack[2] = 0; stack[3] = 0;
    assert(((uint32_t (*)(void))Arena)() == 0);
    /* Execute the real stdcall FlsFree helper. The two callback values
     * must be called in guest mode and the original stack restored. */
    assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
    {
        uint8_t callback[] = {0x8b,0x44,0x24,4,0x01,0x05,0,0,0,0,0xc2,4,0};
        uint32_t counter = base + 8192;
        memcpy(callback+6,&counter,4);
        memcpy(Arena+1100,callback,sizeof(callback));
        /* The helper is itself a stdcall function; imported[] pushes
         * the original argument and calls it. */
        memcpy(imported+5,&(uint32_t){base+WOW_GATE_FLS32},4);
        memcpy(Arena+1024,imported,sizeof(imported));
    }
    WowFlsFreeHelper(Arena+WOW_GATE_FLS32,base+WOW_GATE_SERVICE32,0);
    assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
    *(uint32_t *)(Arena+4096+WOW_GATE_ENTRY_TARGET) = base+1024;
    stack[0] = base+WOW_GATE_RETURN32; stack[1] = 123;
    assert(((uint32_t (*)(void))Arena)() == 1);
    assert(*(uint32_t *)(Arena+8192) == 40);
    stack[0] = base+WOW_GATE_RETURN32; stack[1] = 124;
    assert(((uint32_t (*)(void))Arena)() == 0);
    assert(*(uint32_t *)(Arena+8192) == 40);
    /* Appended native operation through a compact stdcall veneer.
     * Unlike the pre-existing Win32 operations, it returns an NTSTATUS. */
    assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
    {
        uint8_t program[] = {0x6a,0,0x68,0,4,0,0,0xb8,0,0,0,0,0xff,0xd0,0xc3};
        uint32_t stub = base + 2048;
        memcpy(program + 8, &stub, sizeof(stub));
        memcpy(Arena+1024,program,sizeof(program));
    }
    WowImportStub(Arena+2048,base+WOW_GATE_SERVICE32,Rc95Wow64SetEvent);
    assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
    stack[0] = base+WOW_GATE_RETURN32;
    assert(((uint32_t (*)(void))Arena)() == 0x76543210);
    /* Real mixed-arity APC execution preserves the interrupted wait
     * status and stack, with both callbacks mutating the guest counter. */
    assert(mprotect(Arena,4096,PROT_READ|PROT_WRITE) == 0);
    {
        uint8_t program[] = {0xb8,0xc0,0,0,0,0xe8,0,0,0,0,0xc3};
        uint8_t one[] = {0x8b,0x44,0x24,4,0x01,0x05,0,0,0,0,0xc2,4,0};
        uint8_t three[] = {0x8b,0x44,0x24,4,0x03,0x44,0x24,8,0x03,0x44,0x24,12,
                           0x01,0x05,0,0,0,0,0xc2,12,0};
        uint32_t counter = base + 8192;
        uint32_t relative = WOW_GATE_APC32 - (1024 + 10);
        memcpy(program+6,&relative,4);
        memcpy(one+6,&counter,4);
        memcpy(three+14,&counter,4);
        memcpy(Arena+1024,program,sizeof(program));
        memcpy(Arena+1100,one,sizeof(one));
        memcpy(Arena+1150,three,sizeof(three));
        *(uint32_t *)(Arena+8192) = 0;
    }
    WowApcHelperEx(Arena+WOW_GATE_APC32,base+WOW_GATE_SERVICE32,0);
    assert(mprotect(Arena,4096,PROT_READ|PROT_EXEC) == 0);
    stack[0] = base+WOW_GATE_RETURN32;
    assert(((uint32_t (*)(void))Arena)() == 0xc0);
    assert(ApcPops == 2 && *(uint32_t *)(Arena+8192) == 32);
    stack[0] = base+WOW_GATE_RETURN32;
    assert(((uint32_t (*)(void))Arena)() == 0xc0);
    assert(*(uint32_t *)(Arena+8192) == 32);
    assert(Faulted);
    assert(munmap(Arena,256*1024) == 0);
    puts("AMD64 compatibility gate, service round trip, and guest fault return passed");
    return 0;
}
#else
int main(void) { puts("AMD64 gate test skipped on non-x86-64"); return 0; }
#endif
