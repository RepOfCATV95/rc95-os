/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate and transfer the i386 RC95 kernel handoff
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldri386transfer.h"
#include "rc95ldrrc95nativeprovider.h"
#include <stddef.h>
#include <stdint.h>

#if !defined(_M_IX86) && !defined(__i386__)
#error This source is only valid for native i386 builds.
#endif

typedef char RC95LDR_I386_FRAME_EAX_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Eax) == 0u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_EIP_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Eip) == 28u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_ESP_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, Esp) == 32u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_EFLAGS_OFFSET_CHECK[
    (offsetof(RC95LDR_I386_REGISTER_FRAME, EFlags) == 36u) ? 1 : -1];
typedef char RC95LDR_I386_FRAME_SIZE_CHECK[
    (sizeof(RC95LDR_I386_REGISTER_FRAME) == 52u) ? 1 : -1];

extern void Rc95LdrI386TransferValidated(
    const RC95LDR_I386_REGISTER_FRAME *Frame,
    uint32_t PageTableRoot,
    uint32_t PagingMode);

RC95LDR_STATUS
Rc95LdrValidateI386Transfer(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    const RC95LDR_RC95_CPU_STATE *CpuState;
    const RC95LDR_I386_REGISTER_FRAME *Frame;
    uint64_t StackEnd;
    RC95LDR_STATUS Status;

    if (!Handoff ||
        Handoff->OsFamily != Rc95LdrOsRc95 ||
        Handoff->Firmware != Rc95LdrFirmwareBios ||
        Handoff->Architecture != Rc95LdrNtArchI386 ||
        Handoff->MachineType != 0x014cu ||
        Handoff->CpuState > UINT32_MAX ||
        Handoff->RegisterFrameAddress > UINT32_MAX ||
        Handoff->PageTableRoot > UINT32_MAX ||
        (Handoff->PageTableRoot & 0xfffu) != 0u ||
        Handoff->RegisterFrameSize < sizeof(*Frame) ||
        (Handoff->RegisterFrameAddress & 3u) != 0u)
        return Rc95LdrInvalidParameter;

    Status = Rc95LdrValidateKernelHandoff(Handoff);
    if (Status != Rc95LdrSuccess)
        return Status;

    StackEnd = Handoff->StackBase + Handoff->StackSize;
    if (StackEnd > UINT32_MAX + UINT64_C(1))
        return Rc95LdrOutOfBounds;

    CpuState = (const RC95LDR_RC95_CPU_STATE *)(uintptr_t)
        Handoff->CpuState;
    if (CpuState->Signature != RC95LDR_RC95_CPU_SIGNATURE ||
        CpuState->Size < sizeof(*CpuState) ||
        CpuState->Version != RC95LDR_RC95_CPU_INFO_VERSION ||
        (CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE &&
         CpuState->PagingMode != RC95LDR_CPU_PAGING_I386_PAE))
        return Rc95LdrInvalidImage;

    Frame = (const RC95LDR_I386_REGISTER_FRAME *)(uintptr_t)
        Handoff->RegisterFrameAddress;
    if (Frame->Eax != (uint32_t)Handoff->LoaderBlockAddress ||
        Frame->Eip != (uint32_t)Handoff->KernelEntry ||
        Frame->Cs != 0x08u || Frame->Ss != 0x10u ||
        Frame->Ds != 0x10u || Frame->Es != 0x10u ||
        Frame->Fs != 0x30u || Frame->Gs != 0x10u ||
        Frame->Esp < Handoff->StackBase ||
        Frame->Esp > Handoff->StackBase + Handoff->StackSize ||
        (Frame->Esp & 3u) != 0u ||
        (Frame->EFlags & 0x00000002u) == 0u ||
        (Frame->EFlags & 0x00003200u) != 0u)
        return Rc95LdrInvalidParameter;

    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrI386TransferKernel(
    const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    RC95LDR_STATUS Status;
    const RC95LDR_RC95_CPU_STATE *CpuState;
    const RC95LDR_I386_REGISTER_FRAME *Frame;

    Status = Rc95LdrValidateI386Transfer(Handoff);
    if (Status != Rc95LdrSuccess)
        return Status;

    CpuState = (const RC95LDR_RC95_CPU_STATE *)(uintptr_t)
        Handoff->CpuState;
    Frame = (const RC95LDR_I386_REGISTER_FRAME *)(uintptr_t)
        Handoff->RegisterFrameAddress;
    Rc95LdrI386TransferValidated(Frame,
        (uint32_t)Handoff->PageTableRoot, CpuState->PagingMode);

    return Rc95LdrUnsupported;
}
