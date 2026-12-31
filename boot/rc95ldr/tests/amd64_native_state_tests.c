/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Test AMD64 native transfer architecture isolation.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldramd64transfer.h"
#include "rc95ldrrc95nativeprovider.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Isolate the architecture-specific gate after generic validation. No
 * privileged instruction or kernel entry may be reached in these tests. */
RC95LDR_STATUS
Rc95LdrValidateKernelHandoff(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    assert(Handoff != NULL);
    return Rc95LdrSuccess;
}

void Rc95LdrAmd64TransferValidated(const RC95LDR_AMD64_REGISTER_FRAME *Frame,
    uint64_t Root, uint32_t EnableNx, uint32_t TextTrace)
{
    (void)Frame; (void)Root; (void)EnableNx; (void)TextTrace;
    abort();
}

/* The rejection tests never reach the native executable mapping check. */
const unsigned char Rc95LdrAmd64TransferEnd = 0;

void Rc95LdrAmd64HaltForever(void)
{
    abort();
}

int main(void)
{
    RC95LDR_KERNEL_HANDOFF_CONTEXT Handoff = {0};
    RC95LDR_RC95_CPU_STATE Cpu = {0};
    RC95LDR_RC95_ARCH_STATE Arch = {0};
    unsigned char Buffer[sizeof(RC95LDR_AMD64_REGISTER_FRAME) + 15u];
    RC95LDR_AMD64_REGISTER_FRAME *Frame =
        (void *)(((uintptr_t)Buffer + 15u) & ~(uintptr_t)15u);

    memset(Frame, 0, sizeof(*Frame));
    Handoff.OsFamily = Rc95LdrOsRc95;
    Handoff.Firmware = Rc95LdrFirmwareBios;
    Handoff.Architecture = Rc95LdrNtArchAmd64;
    Handoff.KernelBase = 0x200000u;
    Handoff.KernelSize = 0x10000u;
    Handoff.KernelEntry = 0x201000u;
    Handoff.HalBase = 0x300000u;
    Handoff.LoaderBlockAddress = 0x400000u;
    Handoff.LoaderBlockSize = 0x1000u;
    Handoff.StackBase = 0x500000u;
    Handoff.StackSize = 0x4000u;
    Handoff.PageTableRoot = 0x600000u;
    Handoff.CpuState = (uintptr_t)&Cpu;
    Handoff.ArchitectureState = (uintptr_t)&Arch;
    Handoff.RegisterFrameAddress = (uintptr_t)Frame;
    Handoff.RegisterFrameSize = sizeof(*Frame);
    Handoff.CompletedRequirements = RC95LDR_HANDOFF_REGISTER_FRAME;
    Handoff.ProcessorControl.Rc95Amd64.PerCpuDataAddress = 0x700000u;
    Handoff.ProcessorControl.Rc95Amd64.PerCpuDataSize = 0x1000u;
    Handoff.ProcessorControl.Rc95Amd64.SchedulerStateAddress = 0x701000u;
    Handoff.ProcessorControl.Rc95Amd64.SchedulerStateSize = 0x1000u;

    Cpu.Signature = RC95LDR_RC95_CPU_SIGNATURE;
    Cpu.Size = sizeof(Cpu);
    Cpu.Version = RC95LDR_RC95_CPU_INFO_VERSION;
    Cpu.PagingMode = RC95LDR_CPU_PAGING_AMD64;
    Cpu.VirtualAddressBits = 48;
    Cpu.PhysicalAddressBits = 48;
    Cpu.InitialInstructionPointer = Handoff.KernelEntry;
    Cpu.InitialStackPointer = Handoff.StackBase + Handoff.StackSize;
    Arch.Signature = RC95LDR_RC95_ARCH_SIGNATURE;
    Arch.Size = sizeof(Arch);
    Arch.Version = 2;
    Arch.Architecture = Rc95LdrNtArchAmd64;
    Arch.PagingMode = Cpu.PagingMode;
    Arch.VirtualAddressBits = Cpu.VirtualAddressBits;
    Arch.PhysicalAddressBits = Cpu.PhysicalAddressBits;
    Arch.KernelEntry = Handoff.KernelEntry;
    Arch.PageTableRoot = Handoff.PageTableRoot;
    Arch.LoaderBlock = Handoff.LoaderBlockAddress;
    Arch.StackBase = Handoff.StackBase;
    Arch.StackSize = Handoff.StackSize;
    Arch.StackPointer = Cpu.InitialStackPointer;
    Frame->Rip = Handoff.KernelEntry;
    Frame->Rcx = Handoff.LoaderBlockAddress;
    Frame->Rsp = Arch.StackPointer;
    Frame->Cs = 0x10;
    Frame->Ss = 0x18;
    Frame->RFlags = 2;

    /* Mixed IA-32 state must be rejected before touching page tables. */
    Cpu.PagingMode = RC95LDR_CPU_PAGING_I386_PAE;
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    Cpu.PagingMode = RC95LDR_CPU_PAGING_I386_NONPAE;
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    Cpu.PagingMode = RC95LDR_CPU_PAGING_AMD64;
    Arch.I386PageTableBytes = 4096;
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    Arch.I386PageTableBytes = 0;
    Arch.PageTableRoot += 4096;
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    Arch.PageTableRoot = Handoff.PageTableRoot;
    Frame->Rsp -= 16;
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidParameter);
    Frame->Rsp = Arch.StackPointer;

    /* Both firmware paths require high-half RC95 modules; do not permit
       an otherwise coherent identity-only handoff to reach the stub. */
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    assert(Rc95LdrAmd64PreflightTransfer(&Handoff) == Rc95LdrInvalidImage);
    Handoff.Firmware = Rc95LdrFirmwareUefi;
    assert(Rc95LdrAmd64PreflightTransfer(&Handoff) == Rc95LdrInvalidImage);
    assert(Rc95LdrAmd64TransferKernel(&Handoff) == Rc95LdrInvalidImage);
    return 0;
}
