#include "include/rc95ldrbiosamd64bridge.h"
#include <stddef.h>
#include <string.h>

/*
 * These C99 compile-time checks are the assembler ABI guardrail. If a field
 * is inserted, reordered, or naturally realigned, both native assembly
 * implementations must be updated deliberately rather than silently reading
 * a different part of the packet/state image.
 */
#define AMD64_ABI_ASSERT(Name, Expression) \
    typedef char Name[(Expression) ? 1 : -1]
AMD64_ABI_ASSERT(Amd64AdapterBasicFrameSize,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE == 8u + 15u * 8u);
AMD64_ABI_ASSERT(Amd64AdapterFrameSize,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE ==
        RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE +
            RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE);
AMD64_ABI_ASSERT(Amd64AdapterPacketOffsets,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI ==
        RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI +
            RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE &&
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX ==
        RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX +
            RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE);
/* Pin every assembler-visible adapter save slot, not just frame size. */
AMD64_ABI_ASSERT(Amd64AdapterXmm6Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 == 0u);
AMD64_ABI_ASSERT(Amd64AdapterXmm15Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15 == 144u);
AMD64_ABI_ASSERT(Amd64AdapterMxcsrOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR == 160u);
AMD64_ABI_ASSERT(Amd64AdapterX87ControlOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW == 164u);
AMD64_ABI_ASSERT(Amd64AdapterR15Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15 == 176u);
AMD64_ABI_ASSERT(Amd64AdapterR14Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R14 == 184u);
AMD64_ABI_ASSERT(Amd64AdapterR13Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R13 == 192u);
AMD64_ABI_ASSERT(Amd64AdapterR12Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R12 == 200u);
AMD64_ABI_ASSERT(Amd64AdapterR11Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R11 == 208u);
AMD64_ABI_ASSERT(Amd64AdapterR10Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R10 == 216u);
AMD64_ABI_ASSERT(Amd64AdapterR9Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R9 == 224u);
AMD64_ABI_ASSERT(Amd64AdapterR8Offset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R8 == 232u);
AMD64_ABI_ASSERT(Amd64AdapterRdiOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI == 240u);
AMD64_ABI_ASSERT(Amd64AdapterRsiOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI == 248u);
AMD64_ABI_ASSERT(Amd64AdapterRbpOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBP == 256u);
AMD64_ABI_ASSERT(Amd64AdapterRbxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBX == 264u);
AMD64_ABI_ASSERT(Amd64AdapterRdxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX == 272u);
AMD64_ABI_ASSERT(Amd64AdapterRcxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX == 280u);
AMD64_ABI_ASSERT(Amd64AdapterRaxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX == 288u);
AMD64_ABI_ASSERT(Amd64AdapterRflagsOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS == 296u);
AMD64_ABI_ASSERT(Amd64AdapterBasicRdiOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI == 64u);
AMD64_ABI_ASSERT(Amd64AdapterBasicRsiOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI == 72u);
AMD64_ABI_ASSERT(Amd64AdapterBasicRdxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX == 96u);
AMD64_ABI_ASSERT(Amd64AdapterBasicRcxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX == 104u);
AMD64_ABI_ASSERT(Amd64AdapterBasicRaxOffset,
    RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET == 112u);
AMD64_ABI_ASSERT(Amd64AdapterSysvCallAlignment,
    RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE == 8u);
AMD64_ABI_ASSERT(Amd64AdapterWin64CallAlignment,
    RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE == 40u);
AMD64_ABI_ASSERT(Amd64TransitionEntryRegisterAbi,
    RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_IMAGE_GPR == 2u &&
    RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_PACKET_GPR == 3u &&
    RC95LDR_BIOS_AMD64_TRANSITION_CALLSITE_STACK_ALIGNMENT == 16u);

AMD64_ABI_ASSERT(Amd64AdapterFrameAlignment,
    (RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE & 15u) == 0u);
AMD64_ABI_ASSERT(Amd64AdapterXmmAreaAlignment,
    (RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE & 15u) == 0u);
AMD64_ABI_ASSERT(Amd64AdapterFpuFieldsFit,
    RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW + 2u <=
        RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE);
AMD64_ABI_ASSERT(Amd64AdapterFlagsAtFrameEnd,
    RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS + 8u ==
        RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE);
AMD64_ABI_ASSERT(Amd64WorkspaceImagePagesContiguous,
    RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET +
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH ==
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET);
AMD64_ABI_ASSERT(Amd64IslandStackPagesContiguous,
    RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_ISLAND_LENGTH ==
        RC95LDR_BIOS_AMD64_STACK_OFFSET);
AMD64_ABI_ASSERT(Amd64StackDescriptorPagesContiguous,
    RC95LDR_BIOS_AMD64_STACK_OFFSET +
        RC95LDR_BIOS_AMD64_STACK_LENGTH ==
        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET);
AMD64_ABI_ASSERT(Amd64DescriptorPacketPagesContiguous,
    RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET +
        RC95LDR_BIOS_AMD64_DESCRIPTOR_LENGTH ==
        RC95LDR_BIOS_AMD64_PACKET_OFFSET);
AMD64_ABI_ASSERT(Amd64PacketStatePagesContiguous,
    RC95LDR_BIOS_AMD64_PACKET_OFFSET +
        RC95LDR_BIOS_AMD64_PACKET_LENGTH ==
        RC95LDR_BIOS_AMD64_STATE_OFFSET);
AMD64_ABI_ASSERT(Amd64StateEndsAtReservedMetadata,
    RC95LDR_BIOS_AMD64_STATE_OFFSET +
        RC95LDR_BIOS_AMD64_STATE_LENGTH == 0x6000u);
AMD64_ABI_ASSERT(Amd64ReservedMetadataSize,
    RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH - 0x6000u == 0x2000u);
AMD64_ABI_ASSERT(Amd64StateFitsWorkspace,
    RC95LDR_BIOS_AMD64_STATE_OFFSET +
        RC95LDR_BIOS_AMD64_STATE_LENGTH <=
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
AMD64_ABI_ASSERT(Amd64TransitionImagePageSize,
    RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_MAX_SIZE);
AMD64_ABI_ASSERT(Amd64TransitionImageHeaderSize,
    sizeof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
AMD64_ABI_ASSERT(Amd64TransitionImageSignatureOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, Signature) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_SIGNATURE);
AMD64_ABI_ASSERT(Amd64TransitionImageHeaderSizeOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, HeaderSize) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_HEADER_SIZE);
AMD64_ABI_ASSERT(Amd64TransitionImageVersionOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, Version) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_VERSION);
AMD64_ABI_ASSERT(Amd64TransitionImageSizeOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, ImageSize) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_IMAGE_SIZE);
AMD64_ABI_ASSERT(Amd64TransitionImageEntryOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, EntryOffset) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_ENTRY);
AMD64_ABI_ASSERT(Amd64TransitionImageReturnOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, ReturnOffset) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RETURN);
AMD64_ABI_ASSERT(Amd64TransitionImageRelocationOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, RelocationOffset) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RELOC_OFF);
AMD64_ABI_ASSERT(Amd64TransitionImageRelocationCountOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER, RelocationCount) ==
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RELOC_COUNT);
AMD64_ABI_ASSERT(Amd64TransitionRelocationSize,
    sizeof(RC95LDR_BIOS_AMD64_TRANSITION_RELOCATION) ==
        RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE);
AMD64_ABI_ASSERT(Amd64RegistersEaxOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Eax) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EAX);
AMD64_ABI_ASSERT(Amd64RegistersEbxOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Ebx) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EBX);
AMD64_ABI_ASSERT(Amd64RegistersEcxOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Ecx) ==
        RC95LDR_BIOS_AMD64_REG_OFF_ECX);
AMD64_ABI_ASSERT(Amd64RegistersEdxOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Edx) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EDX);
AMD64_ABI_ASSERT(Amd64RegistersEsiOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Esi) ==
        RC95LDR_BIOS_AMD64_REG_OFF_ESI);
AMD64_ABI_ASSERT(Amd64RegistersEdiOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Edi) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EDI);
AMD64_ABI_ASSERT(Amd64RegistersEbpOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Ebp) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EBP);
AMD64_ABI_ASSERT(Amd64RegistersEflagsOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Eflags) ==
        RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS);
AMD64_ABI_ASSERT(Amd64RegistersDsOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Ds) ==
        RC95LDR_BIOS_AMD64_REG_OFF_DS);
AMD64_ABI_ASSERT(Amd64RegistersEsOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Es) ==
        RC95LDR_BIOS_AMD64_REG_OFF_ES);
AMD64_ABI_ASSERT(Amd64RegistersFsOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Fs) ==
        RC95LDR_BIOS_AMD64_REG_OFF_FS);
AMD64_ABI_ASSERT(Amd64RegistersGsOffset,
    offsetof(RC95LDR_BIOS_REGISTERS, Gs) ==
        RC95LDR_BIOS_AMD64_REG_OFF_GS);
AMD64_ABI_ASSERT(Amd64RegistersImageSize,
    sizeof(RC95LDR_BIOS_REGISTERS) == RC95LDR_BIOS_AMD64_REG_SIZE);

AMD64_ABI_ASSERT(Amd64PacketSignatureOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Signature) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE);
AMD64_ABI_ASSERT(Amd64PacketSizeOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, StructureSize) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE);
AMD64_ABI_ASSERT(Amd64PacketVersionOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Version) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION);
AMD64_ABI_ASSERT(Amd64PacketFlagsOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Flags) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS);
AMD64_ABI_ASSERT(Amd64PacketWorkspaceOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, WorkspacePhysicalBase) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE);
AMD64_ABI_ASSERT(Amd64PacketIslandOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandPhysicalBase) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND);
AMD64_ABI_ASSERT(Amd64PacketStackOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, RealModeStackTop) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP);
AMD64_ABI_ASSERT(Amd64PacketDescriptorOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, DescriptorPhysicalBase) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR);
AMD64_ABI_ASSERT(Amd64PacketStateOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, CpuStatePhysical) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE);
AMD64_ABI_ASSERT(Amd64PacketRegistersOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, RegistersPhysical) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS);
AMD64_ABI_ASSERT(Amd64PacketEntryOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandEntryOffset) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET);
AMD64_ABI_ASSERT(Amd64PacketReturnOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandReturnOffset) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET);
AMD64_ABI_ASSERT(Amd64PacketInterruptOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Interrupt) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT);
AMD64_ABI_ASSERT(Amd64PacketReservedOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Reserved) ==
        RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED);
AMD64_ABI_ASSERT(Amd64PacketRegisterImageOffset,
    offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Registers) ==
        RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET);
AMD64_ABI_ASSERT(Amd64PacketImageSize,
    sizeof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET) ==
        RC95LDR_BIOS_AMD64_PACKET_SIZE);

AMD64_ABI_ASSERT(Amd64StateGprOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gpr) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_GPR);
AMD64_ABI_ASSERT(Amd64StateRipOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rip) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_RIP);
AMD64_ABI_ASSERT(Amd64StateRflagsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rflags) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS);
AMD64_ABI_ASSERT(Amd64StateCr0Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr0) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CR0);
AMD64_ABI_ASSERT(Amd64StateCr2Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr2) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CR2);
AMD64_ABI_ASSERT(Amd64StateCr3Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr3) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CR3);
AMD64_ABI_ASSERT(Amd64StateCr4Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr4) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CR4);
AMD64_ABI_ASSERT(Amd64StateEferOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Efer) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_EFER);
AMD64_ABI_ASSERT(Amd64StateFsBaseOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, FsBase) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE);
AMD64_ABI_ASSERT(Amd64StateGsBaseOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, GsBase) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE);
AMD64_ABI_ASSERT(Amd64StateKernelGsBaseOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, KernelGsBase) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_KERNEL_GS_BASE);
AMD64_ABI_ASSERT(Amd64StateCsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cs) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CS);
AMD64_ABI_ASSERT(Amd64StateSsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ss) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_SS);
AMD64_ABI_ASSERT(Amd64StateDsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ds) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_DS);
AMD64_ABI_ASSERT(Amd64StateEsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Es) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_ES);
AMD64_ABI_ASSERT(Amd64StateFsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Fs) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_FS);
AMD64_ABI_ASSERT(Amd64StateGsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gs) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_GS);
AMD64_ABI_ASSERT(Amd64StateTrOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Tr) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_TR);
AMD64_ABI_ASSERT(Amd64StateLdtrOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ldtr) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_LDTR);
AMD64_ABI_ASSERT(Amd64StateGdtrOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gdtr) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_GDTR);
AMD64_ABI_ASSERT(Amd64StateIdtrOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Idtr) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_IDTR);
AMD64_ABI_ASSERT(Amd64StateCmosIndexOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, CmosIndex) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX);
AMD64_ABI_ASSERT(Amd64StateReserved0Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved0) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED0);
AMD64_ABI_ASSERT(Amd64StateReserved1Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved1) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED1);
AMD64_ABI_ASSERT(Amd64StateFlagsOffset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Flags) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS);
AMD64_ABI_ASSERT(Amd64StateReserved2Offset,
    offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved2) ==
        RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2);
AMD64_ABI_ASSERT(Amd64StateImageSize,
    sizeof(RC95LDR_BIOS_AMD64_CPU_STATE) ==
        RC95LDR_BIOS_AMD64_STATE_SIZE);

AMD64_ABI_ASSERT(Amd64DescriptorGdtOffset,
    offsetof(RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE, Gdt) ==
        RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET);
AMD64_ABI_ASSERT(Amd64DescriptorIdtOffset,
    offsetof(RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE, Idt) ==
        RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET);
AMD64_ABI_ASSERT(Amd64DescriptorGdtrOffset,
    offsetof(RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE, Gdtr) ==
        RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET);
AMD64_ABI_ASSERT(Amd64DescriptorIdtrOffset,
    offsetof(RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE, Idtr) ==
        RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET);
AMD64_ABI_ASSERT(Amd64DescriptorImageSize,
    sizeof(RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE) ==
        RC95LDR_BIOS_AMD64_DESC_IMAGE_SIZE);
#undef AMD64_ABI_ASSERT

static void
Amd64WriteLe16(uint8_t *Destination, uint16_t Value)
{
    Destination[0] = (uint8_t)Value;
    Destination[1] = (uint8_t)(Value >> 8);
}

static void
Amd64WriteLe32(uint8_t *Destination, uint32_t Value)
{
    Destination[0] = (uint8_t)Value;
    Destination[1] = (uint8_t)(Value >> 8);
    Destination[2] = (uint8_t)(Value >> 16);
    Destination[3] = (uint8_t)(Value >> 24);
}

static void
Amd64WriteLe64(uint8_t *Destination, uint64_t Value)
{
    Amd64WriteLe32(Destination, (uint32_t)Value);
    Amd64WriteLe32(Destination + 4, (uint32_t)(Value >> 32));
}


static uint16_t
Amd64ReadLe16(const uint8_t *Source)
{
    return (uint16_t)Source[0] | ((uint16_t)Source[1] << 8);
}

static uint32_t
Amd64ReadLe32(const uint8_t *Source)
{
    return (uint32_t)Source[0] |
        ((uint32_t)Source[1] << 8) |
        ((uint32_t)Source[2] << 16) |
        ((uint32_t)Source[3] << 24);
}

static uint64_t
Amd64ReadLe64(const uint8_t *Source)
{
    return (uint64_t)Amd64ReadLe32(Source) |
        ((uint64_t)Amd64ReadLe32(Source + 4u) << 32);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ValidateTransitionImage(
    const void *Image, size_t ImageCapacity, uint64_t PhysicalBase,
    size_t *ImageSize)
{
    const uint8_t *Bytes = (const uint8_t *)Image;
    uint32_t Size, Entry, ReturnOffset, RelocOffset, RelocCount, Index;
    uint64_t RelocBytes, PhysicalEnd;

    if (!Image || !ImageSize ||
        ImageCapacity < RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE ||
        (PhysicalBase & 0xFFFu) || PhysicalBase < 0x20000u ||
        PhysicalBase > 0xA0000u - RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_MAX_SIZE)
        return Rc95LdrInvalidParameter;

    if (Amd64ReadLe32(Bytes) != RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE ||
        Amd64ReadLe32(Bytes + 4u) != RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE ||
        Amd64ReadLe32(Bytes + 8u) != RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION)
        return Rc95LdrInvalidImage;

    Size = Amd64ReadLe32(Bytes + 12u);
    Entry = Amd64ReadLe32(Bytes + 16u);
    ReturnOffset = Amd64ReadLe32(Bytes + 20u);
    RelocOffset = Amd64ReadLe32(Bytes + 24u);
    RelocCount = Amd64ReadLe32(Bytes + 28u);

    if (Size < RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE ||
        Size > ImageCapacity || Size > RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_MAX_SIZE ||
        Entry != RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET ||
        ReturnOffset != RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET ||
        ReturnOffset > Size - 4u ||
        RelocOffset < RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE ||
        /* The four-byte return slot is reserved and precedes relocations. */
        RelocOffset < ReturnOffset + 4u ||
        (RelocOffset & 3u))
        return Rc95LdrInvalidImage;

    RelocBytes = (uint64_t)RelocCount *
        RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE;
    if (RelocBytes > Size || RelocOffset > Size - RelocBytes)
        return Rc95LdrInvalidImage;
    if (PhysicalBase > UINT64_MAX - Size)
        return Rc95LdrOutOfBounds;
    PhysicalEnd = PhysicalBase + Size;
    if (PhysicalEnd > 0xA0000u)
        return Rc95LdrOutOfBounds;

    for (Index = 0; Index < RelocCount; ++Index) {
        const uint8_t *Record = Bytes + RelocOffset +
            (size_t)Index * RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE;
        uint32_t Offset = Amd64ReadLe32(Record);
        uint32_t Type = Amd64ReadLe32(Record + 4u);
        uint64_t Addend;

        if (Type != RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE ||
            (Offset & 7u) || Offset < RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE ||
            Offset > Size - 8u ||
            /* A relocation must never overwrite the fixed return slot. */
            ((uint64_t)Offset < (uint64_t)ReturnOffset + 4u &&
             ReturnOffset < Offset + 8u) ||
            ((uint64_t)Offset < (uint64_t)RelocOffset + RelocBytes &&
             RelocOffset < Offset + 8u))
            return Rc95LdrInvalidImage;
        if (Index != 0) {
            const uint8_t *Previous = Bytes + RelocOffset +
                ((size_t)Index - 1u) * RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE;
            if (Offset <= Amd64ReadLe32(Previous))
                return Rc95LdrInvalidImage;
        }
        Addend = Amd64ReadLe64(Bytes + Offset);
        if (Addend >= Size || PhysicalBase > UINT64_MAX - Addend ||
            PhysicalBase + Addend >= PhysicalEnd)
            return Rc95LdrInvalidImage;
    }

    *ImageSize = Size;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64RelocateTransitionImage(
    const void *SourceImage, size_t SourceCapacity,
    void *DestinationImage, size_t DestinationCapacity,
    uint64_t PhysicalBase, size_t *RelocatedImageSize)
{
    const uint8_t *Source = (const uint8_t *)SourceImage;
    uint8_t *Destination = (uint8_t *)DestinationImage;
    size_t ImageSize;
    uint32_t RelocOffset, RelocCount, Index;
    uintptr_t SourceAddress, DestinationAddress;
    RC95LDR_STATUS Status;

    if (!SourceImage || !DestinationImage || !RelocatedImageSize)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrBiosAmd64ValidateTransitionImage(
        SourceImage, SourceCapacity, PhysicalBase, &ImageSize);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (DestinationCapacity < ImageSize)
        return Rc95LdrBufferTooSmall;
    SourceAddress = (uintptr_t)SourceImage;
    DestinationAddress = (uintptr_t)DestinationImage;
    if (SourceAddress > UINTPTR_MAX - ImageSize ||
        DestinationAddress > UINTPTR_MAX - ImageSize ||
        (SourceAddress < DestinationAddress + ImageSize &&
         DestinationAddress < SourceAddress + ImageSize))
        return Rc95LdrInvalidParameter;

    RelocOffset = Amd64ReadLe32(Source + 24u);
    RelocCount = Amd64ReadLe32(Source + 28u);
    /* Validation is complete before the destination is modified. */
    memcpy(Destination, Source, ImageSize);
    for (Index = 0; Index < RelocCount; ++Index) {
        const uint8_t *Record = Source + RelocOffset +
            (size_t)Index * RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE;
        uint32_t Offset = Amd64ReadLe32(Record);
        uint64_t Value = PhysicalBase + Amd64ReadLe64(Destination + Offset);
        Amd64WriteLe64(Destination + Offset, Value);
    }
    *RelocatedImageSize = ImageSize;
    return Rc95LdrSuccess;
}


static uint64_t
Amd64MakeSegmentDescriptor(uint8_t Access, uint8_t Flags)
{
    return 0x0000FFFFULL |
        ((uint64_t)Access << 40) |
        (0xFULL << 48) |
        ((uint64_t)Flags << 52);
}

/*
 * 16-bit descriptor whose base is the low workspace and whose limit is 64 KiB
 * byte-granular (G=0, D=0). The RT64 image's 16-bit protected stage uses
 * workspace-relative offsets, and the SDM requires real-mode-compatible
 * hidden segment limits before CR0.PE is cleared. The base is always below
 * 0xA0000, so base[31:24] is zero.
 */
static uint64_t
Amd64MakeRealModeSegment(uint8_t Access, uint64_t Base)
{
    return 0x0000FFFFULL |
        ((Base & 0xFFFFFFULL) << 16) |
        ((uint64_t)Access << 40);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64BuildDescriptorImage(
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE *Image,
    uint64_t DescriptorPhysicalBase,
    uint64_t ExceptionHandlerPhysical)
{
    uint8_t *Bytes;
    uint32_t Vector;
    uint64_t WorkspacePhysicalBase;
    uint64_t IdtPhysical;

    /*
     * The descriptor page and emergency handler must both belong to a
     * complete workspace in the same low-memory window accepted by the
     * allocator, packet builder, and page-table validator.
     */
    if (!Image || (DescriptorPhysicalBase & 0xFFFu) ||
        DescriptorPhysicalBase < RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET)
        return Rc95LdrInvalidParameter;

    WorkspacePhysicalBase = DescriptorPhysicalBase -
        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET;
    if (WorkspacePhysicalBase < 0x20000u ||
        WorkspacePhysicalBase > 0xA0000u -
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        DescriptorPhysicalBase > 0xFFFFFFFFULL -
            RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET ||
        ExceptionHandlerPhysical > 0xFFFFFFFFULL ||
        ExceptionHandlerPhysical != WorkspacePhysicalBase +
            RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
            RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET)
        return Rc95LdrInvalidParameter;

    IdtPhysical = DescriptorPhysicalBase +
        RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET;
    if (IdtPhysical > 0xFFFFFFFFULL -
            (RC95LDR_BIOS_AMD64_DESC_IDT_SIZE - 1u))
        return Rc95LdrInvalidParameter;

    memset(Image, 0, sizeof(*Image));
    Bytes = (uint8_t *)Image;

    /* Null, flat 32-bit code/data, 64-bit code/data, then the workspace-
     * based 16-bit code (0x28) and data (0x30) used by the real-mode leg. */
    Amd64WriteLe64(Bytes + 8u,
        Amd64MakeSegmentDescriptor(0x9Au, 0xCu));
    Amd64WriteLe64(Bytes + 16u,
        Amd64MakeSegmentDescriptor(0x92u, 0xCu));
    Amd64WriteLe64(Bytes + 24u,
        Amd64MakeSegmentDescriptor(0x9Au, 0xAu));
    Amd64WriteLe64(Bytes + 32u,
        Amd64MakeSegmentDescriptor(0x92u, 0xCu));
    Amd64WriteLe64(Bytes + RC95LDR_BIOS_AMD64_SEL_CODE16,
        Amd64MakeRealModeSegment(0x9Au, WorkspacePhysicalBase));
    Amd64WriteLe64(Bytes + RC95LDR_BIOS_AMD64_SEL_DATA16,
        Amd64MakeRealModeSegment(0x92u, WorkspacePhysicalBase));

    /* The low six bytes are consumed by LGDT/LIDT in compatibility mode. */
    Amd64WriteLe16(Bytes + RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET,
        RC95LDR_BIOS_AMD64_DESC_GDT_SIZE - 1u);
    Amd64WriteLe64(Bytes + RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET + 2u,
        DescriptorPhysicalBase);
    Amd64WriteLe16(Bytes + RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET,
        RC95LDR_BIOS_AMD64_DESC_IDT_SIZE - 1u);
    Amd64WriteLe64(Bytes + RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET + 2u,
        IdtPhysical);

    /*
     * Every vector reaches the same non-returning emergency handler. The
     * transition window has no recoverable fault path; this prevents a fault
     * from dispatching through the caller's unavailable descriptor tables.
     */
    for (Vector = 0; Vector < RC95LDR_BIOS_AMD64_DESC_IDT_ENTRIES; ++Vector) {
        uint8_t *Gate = Bytes + RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET +
            Vector * RC95LDR_BIOS_AMD64_DESC_IDT_ENTRY_SIZE;
        Amd64WriteLe16(Gate, (uint16_t)ExceptionHandlerPhysical);
        Amd64WriteLe16(Gate + 2u, RC95LDR_BIOS_AMD64_SEL_CODE32);
        Gate[4] = 0;
        Gate[5] = RC95LDR_BIOS_AMD64_IDT_GATE_INTERRUPT32;
        Amd64WriteLe16(Gate + 6u,
            (uint16_t)(ExceptionHandlerPhysical >> 16));
    }

    return Rc95LdrSuccess;
}

static int
AddU64(uint64_t A, uint64_t B, uint64_t *Result)
{
    if (B > UINT64_MAX - A)
        return 0;
    *Result = A + B;
    return 1;
}

static int
RangesOverlap(uint64_t ABase, uint64_t ALength,
              uint64_t BBase, uint64_t BLength)
{
    uint64_t AEnd, BEnd;
    if (!ALength || !BLength ||
        !AddU64(ABase, ALength, &AEnd) ||
        !AddU64(BBase, BLength, &BEnd))
        return 1;
    return ABase < BEnd && BBase < AEnd;
}

static int
FirmwareMapContainsWorkspace(
    const RC95LDR_FIRMWARE_MEMORY_RANGE *Ranges,
    size_t Count, uint64_t Base, uint64_t Length)
{
    uint64_t End;
    size_t Index;

    if (!AddU64(Base, Length, &End))
        return 0;

    for (Index = 0; Index < Count; ++Index) {
        uint64_t RangeEnd;
        const RC95LDR_FIRMWARE_MEMORY_RANGE *Range = &Ranges[Index];

        if (Range->Kind != Rc95LdrFirmwareMemoryAvailable ||
            !Range->Length ||
            !AddU64(Range->Base, Range->Length, &RangeEnd))
            continue;

        if (Base >= Range->Base && End <= RangeEnd)
            return 1;
    }
    return 0;
}

static uint64_t
AlignDownPage(uint64_t Value)
{
    return Value & ~(uint64_t)(RC95LDR_MEMORYMAP_PAGE_SIZE - 1u);
}

#define AMD64_PT_PRESENT 0x001ULL
#define AMD64_PT_WRITE   0x002ULL
#define AMD64_PT_USER    0x004ULL
#define AMD64_PT_LARGE   0x080ULL
#define AMD64_PT_NX      (1ULL << 63)
#define AMD64_PT_ADDRESS_BITS 0x000ffffffffff000ULL
#define AMD64_EFER_LMA   (1ULL << 10)
#define AMD64_EFER_NXE   (1ULL << 11)
#define AMD64_CR0_PE     (1ULL << 0)
#define AMD64_CR0_PG     (1ULL << 31)
#define AMD64_CR4_PAE    (1ULL << 5)
#define AMD64_CR4_LA57   (1ULL << 12)
#define AMD64_CR4_PCIDE  (1ULL << 17)

static int
Amd64CanonicalAddress(uint64_t Address, uint32_t Bits)
{
    uint64_t Upper;
    uint64_t Sign;

    if (Bits != 48u && Bits != 57u)
        return 0;

    /*
     * Canonicality requires every bit above the implemented virtual-address
     * width to equal the most-significant implemented address bit. Merely
     * accepting an all-zero or all-one upper field admits the non-canonical
     * hole on both four-level and five-level paging.
     */
    Upper = Address >> Bits;
    Sign = (Address >> (Bits - 1u)) & 1u;
    if (Sign)
        return Upper == ((1ULL << (64u - Bits)) - 1ULL);
    return Upper == 0;
}

static RC95LDR_STATUS
Amd64ReadPageTableEntry(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t TablePhysical,
    uint16_t Index,
    uint64_t *Entry)
{
    const uint64_t *Entries = NULL;
    RC95LDR_STATUS Status;

    if ((TablePhysical & 0xFFFu) || Index >= 512u || !Entry)
        return Rc95LdrCorruptData;
    Status = Paging->MapPage(Paging->Context, TablePhysical, &Entries);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (!Entries)
        return Rc95LdrInvalidParameter;
    *Entry = Entries[Index];
    Paging->UnmapPage(Paging->Context, Entries);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Amd64TranslatePage(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t PhysicalMask,
    uint64_t VirtualAddress,
    uint64_t ExpectedPhysical,
    int RequireWritable,
    int RequireExecutable,
    int RequireNonExecutable,
    uint64_t *RemainingCoverage)
{
    uint64_t TablePhysical, Entry, PhysicalBase;
    uint64_t PageSize, PageMask;
    uint32_t Levels, Level, Shift;
    int Writable = 1, Executable = 1, UserAccessible = 1;
    RC95LDR_STATUS Status;

    Levels = (Paging->Cr4 & AMD64_CR4_LA57) ? 5u : 4u;
    TablePhysical = Paging->Cr3 & PhysicalMask & ~0xFFFULL;

    for (Level = Levels; Level > 0; --Level) {
        Shift = 12u + 9u * (Level - 1u);
        Status = Amd64ReadPageTableEntry(Paging, TablePhysical,
            (uint16_t)((VirtualAddress >> Shift) & 0x1FFu), &Entry);
        if (Status != Rc95LdrSuccess)
            return Status;
        if (!(Entry & AMD64_PT_PRESENT))
            return Rc95LdrInvalidImage;
        if (Entry & (AMD64_PT_ADDRESS_BITS & ~PhysicalMask))
            return Rc95LdrCorruptData;
        if ((Entry & AMD64_PT_NX) && !(Paging->Efer & AMD64_EFER_NXE))
            return Rc95LdrCorruptData;

        Writable = Writable && ((Entry & AMD64_PT_WRITE) != 0);
        UserAccessible = UserAccessible && ((Entry & AMD64_PT_USER) != 0);
        Executable = Executable && ((Entry & AMD64_PT_NX) == 0);

        if ((Entry & AMD64_PT_LARGE) && Level > 1u) {
            if (Level == 3u)
                PageSize = 1ULL << 30;
            else if (Level == 2u)
                PageSize = 1ULL << 21;
            else
                return Rc95LdrCorruptData;
            PageMask = ~(PageSize - 1ULL);
            if (Entry & (AMD64_PT_ADDRESS_BITS &
                    (PageSize - 1ULL) & ~0x1000ULL))
                return Rc95LdrCorruptData;
            PhysicalBase = Entry & PhysicalMask & PageMask;
            /*
             * A large-page entry supplies the physical base, while the
             * virtual address supplies the offset within that page. Checking
             * only the aligned bases can accept a virtual alias that lands on
             * a different 4-KiB page inside the same 2-MiB/1-GiB mapping.
             */
            if ((VirtualAddress & (PageSize - 1ULL)) !=
                    (ExpectedPhysical & (PageSize - 1ULL)) ||
                (ExpectedPhysical & PageMask) != PhysicalBase)
                return Rc95LdrInvalidImage;
            if (UserAccessible || (RequireWritable && !Writable) ||
                (RequireExecutable && Writable))
                return Rc95LdrInvalidImage;
            if (RequireExecutable && !Executable)
                return Rc95LdrInvalidImage;
            if (RequireNonExecutable && Executable)
                return Rc95LdrInvalidImage;
            if (RemainingCoverage)
                *RemainingCoverage = PageSize - (VirtualAddress & (PageSize - 1ULL));
            return Rc95LdrSuccess;
        }

        if (Level == 1u) {
            PhysicalBase = Entry & PhysicalMask & ~0xFFFULL;
            if (PhysicalBase != (ExpectedPhysical & ~0xFFFULL))
                return Rc95LdrInvalidImage;
            if (UserAccessible || (RequireWritable && !Writable) ||
                (RequireExecutable && Writable))
                return Rc95LdrInvalidImage;
            if (RequireExecutable && !Executable)
                return Rc95LdrInvalidImage;
            if (RequireNonExecutable && Executable)
                return Rc95LdrInvalidImage;
            if (RemainingCoverage)
                *RemainingCoverage = 0x1000ULL - (VirtualAddress & 0xfffULL);
            return Rc95LdrSuccess;
        }

        TablePhysical = Entry & PhysicalMask & ~0xFFFULL;
    }
    return Rc95LdrCorruptData;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t Base, uint64_t Length,
    RC95LDR_BIOS_AMD64_TRANSLATION_CACHE *Cache, uint64_t Generation)
{
    uint64_t Mask, Address, End;
    RC95LDR_STATUS Status;
    if (!Paging || !Paging->MapPage || !Paging->UnmapPage ||
        !Length || (Base & 0xfffu) || (Length & 0xfffu) ||
        Base < 0x100000u || Base >= 0x100000000ULL ||
        Length > 0x100000000ULL - Base ||
        !(Paging->Cr0 & AMD64_CR0_PE) || !(Paging->Cr0 & AMD64_CR0_PG) ||
        !(Paging->Cr4 & AMD64_CR4_PAE) || !(Paging->Efer & AMD64_EFER_LMA) ||
        Paging->PhysicalAddressBits < 36u || Paging->PhysicalAddressBits > 52u ||
        Paging->VirtualAddressBits != ((Paging->Cr4 & AMD64_CR4_LA57) ? 57u : 48u))
        return Rc95LdrInvalidParameter;
    Mask = ((1ULL << Paging->PhysicalAddressBits) - 1ULL) & ~0xfffULL;
    if ((Paging->Cr3 & ~(Mask | 0xfffULL)) ||
        (!(Paging->Cr4 & AMD64_CR4_PCIDE) && (Paging->Cr3 & 0xfe7ULL)))
        return Rc95LdrInvalidParameter;
    if (!Generation && Cache) {
        memset(Cache, 0, sizeof(*Cache));
        Cache = NULL;
    }
    if (Cache && (Cache->Generation != Generation ||
        Cache->Paging.Cr0 != Paging->Cr0 || Cache->Paging.Cr3 != Paging->Cr3 ||
        Cache->Paging.Cr4 != Paging->Cr4 || Cache->Paging.Efer != Paging->Efer ||
        Cache->Paging.PhysicalAddressBits != Paging->PhysicalAddressBits ||
        Cache->Paging.VirtualAddressBits != Paging->VirtualAddressBits ||
        Cache->Paging.Context != Paging->Context ||
        Cache->Paging.MapPage != Paging->MapPage ||
        Cache->Paging.UnmapPage != Paging->UnmapPage)) {
        memset(Cache, 0, sizeof(*Cache));
        Cache->Paging = *Paging;
        Cache->Generation = Generation;
    }
    End = Base + Length;
    for (Address = Base; Address < End;) {
        uint64_t Coverage = 0;
        unsigned int I;
        if (Cache) {
            for (I = 0; I < RC95LDR_BIOS_AMD64_TRANSLATION_CACHE_SIZE; ++I)
                if (Address >= Cache->Base[I] && Address < Cache->End[I]) {
                    Coverage = Cache->End[I] - Address;
                    break;
                }
            if (Coverage) {
                Address += Coverage < End - Address ? Coverage : End - Address;
                continue;
            }
        }
        Status = Amd64TranslatePage(Paging, Mask, Address, Address,
            1, 0, 0, &Coverage);
        if (Status != Rc95LdrSuccess)
            return Status;
        /* A validated leaf has uniform translation and effective permissions.
         * Advance only to its boundary, not beyond the requested extent. */
        if (!Coverage || (Coverage & 0xfffULL))
            return Rc95LdrCorruptData;
        if (Cache) {
            I = Cache->Next++ % RC95LDR_BIOS_AMD64_TRANSLATION_CACHE_SIZE;
            Cache->Base[I] = Address;
            Cache->End[I] = Address + Coverage;
        }
        Address += Coverage < End - Address ? Coverage : End - Address;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ValidateIdentityExtent(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t Base, uint64_t Length)
{
    return Rc95LdrBiosAmd64ValidateCachedIdentityExtent(Paging, Base, Length, NULL, 0);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ValidatePageTables(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace)
{
    uint64_t PhysicalMask, VirtualBase, End;
    uint32_t Levels, VirtualBits;
    uint32_t PageIndex;

    if (!Paging || !Workspace || !Paging->MapPage || !Paging->UnmapPage ||
        Workspace->StructureSize < sizeof(*Workspace) ||
        Workspace->Version != RC95LDR_BIOS_AMD64_WORKSPACE_VERSION ||
        Workspace->Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        !Workspace->VirtualBase ||
        (Workspace->PhysicalBase & 0xFFFu) ||
        (Workspace->Length & 0xFFFu) ||
        Workspace->PhysicalBase < 0x20000u ||
        Workspace->PhysicalBase > 0xA0000u - RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        !(Paging->Cr0 & AMD64_CR0_PE) ||
        !(Paging->Cr0 & AMD64_CR0_PG) ||
        !(Paging->Cr4 & AMD64_CR4_PAE) ||
        !(Paging->Efer & AMD64_EFER_LMA) ||
        !(Paging->Efer & AMD64_EFER_NXE) ||
        Paging->PhysicalAddressBits < 36u ||
        Paging->PhysicalAddressBits > 52u)
        return Rc95LdrInvalidParameter;

    Levels = (Paging->Cr4 & AMD64_CR4_LA57) ? 5u : 4u;
    VirtualBits = Levels == 5u ? 57u : 48u;
    if (Paging->VirtualAddressBits != VirtualBits)
        return Rc95LdrInvalidParameter;

    PhysicalMask = ((1ULL << Paging->PhysicalAddressBits) - 1ULL) &
        ~0xFFFULL;
    if (Paging->Cr3 & ~(PhysicalMask | 0xFFFULL))
        return Rc95LdrOutOfBounds;

    /*
     * Without PCIDE, CR3[11:5] and CR3[2:0] are reserved; PWT/PCD
     * (bits 3/4) remain valid. Do not silently mask malformed CR3 values
     * before walking the root table.
     */
    if (!(Paging->Cr4 & AMD64_CR4_PCIDE) &&
        (Paging->Cr3 & 0xFE7ULL))
        return Rc95LdrInvalidParameter;
    if ((Workspace->PhysicalBase & ~PhysicalMask) ||
        Workspace->PhysicalBase > UINT64_MAX - Workspace->Length)
        return Rc95LdrOutOfBounds;
    End = Workspace->PhysicalBase + Workspace->Length;
    if (End - 1u > (PhysicalMask | 0xFFFULL))
        return Rc95LdrOutOfBounds;

    VirtualBase = (uint64_t)(uintptr_t)Workspace->VirtualBase;
    if ((VirtualBase & 0xFFFu) ||
        VirtualBase > UINT64_MAX - Workspace->Length)
        return Rc95LdrInvalidParameter;
    if (!Amd64CanonicalAddress(VirtualBase, VirtualBits) ||
        !Amd64CanonicalAddress(VirtualBase + Workspace->Length - 1u,
            VirtualBits) ||
        !Amd64CanonicalAddress(Workspace->PhysicalBase, VirtualBits) ||
        !Amd64CanonicalAddress(End - 1u, VirtualBits))
        return Rc95LdrOutOfBounds;

    for (PageIndex = 0; PageIndex <
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH / 0x1000u;
         ++PageIndex) {
        int IsTransitionImage =
            PageIndex >= RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET / 0x1000u &&
            PageIndex < (RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET +
                RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH) / 0x1000u;
        int IsIsland =
            PageIndex >= RC95LDR_BIOS_AMD64_ISLAND_OFFSET / 0x1000u &&
            PageIndex < (RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
                RC95LDR_BIOS_AMD64_ISLAND_LENGTH) / 0x1000u;
        int IsExecutable = IsTransitionImage || IsIsland;
        uint64_t Expected = Workspace->PhysicalBase +
            (uint64_t)PageIndex * 0x1000u;
        uint64_t Virtual = VirtualBase + (uint64_t)PageIndex * 0x1000u;

        /* The low alias is the address at which real mode executes/reads. */
        RC95LDR_STATUS Status = Amd64TranslatePage(Paging, PhysicalMask,
            Expected, Expected, !IsExecutable, IsExecutable, !IsExecutable, NULL);
        if (Status != Rc95LdrSuccess)
            return Status;

        /* The long-mode alias must resolve to the same physical page. */
        Status = Amd64TranslatePage(Paging, PhysicalMask, Virtual,
            Expected, !IsExecutable, IsExecutable, !IsExecutable, NULL);
        if (Status != Rc95LdrSuccess)
            return Status;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64FindWorkspace(
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    const RC95LDR_MEMORY_RESERVATION_SET *Reservations,
    uint64_t *PhysicalBase)
{
    size_t RangeIndex;
    uint64_t BestCandidate = 0;
    int FoundCandidate = 0;

    if (!FirmwareRanges || !FirmwareRangeCount || !Reservations ||
        !PhysicalBase)
        return Rc95LdrInvalidParameter;
    if (Reservations->Count > RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return Rc95LdrCorruptData;

    *PhysicalBase = 0;
    for (RangeIndex = 0; RangeIndex < FirmwareRangeCount; ++RangeIndex) {
        const RC95LDR_FIRMWARE_MEMORY_RANGE *Range =
            &FirmwareRanges[RangeIndex];
        uint64_t RangeEnd, Low, High;

        if (Range->Kind != Rc95LdrFirmwareMemoryAvailable ||
            !Range->Length ||
            !AddU64(Range->Base, Range->Length, &RangeEnd))
            continue;

        Low = Range->Base < 0x20000u ? 0x20000u : Range->Base;
        High = RangeEnd > 0xA0000u ? 0xA0000u : RangeEnd;
        if (High <= Low ||
            High - Low < RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
            continue;

        for (;;) {
            uint64_t Candidate;
            size_t ReservationIndex;
            int Conflict = 0;

            if (High <= Low ||
                High - Low < RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
                break;
            Candidate = AlignDownPage(
                High - RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
            if (Candidate < Low)
                break;

            for (ReservationIndex = 0;
                 ReservationIndex < Reservations->Count;
                 ++ReservationIndex) {
                const RC95LDR_MEMORY_RESERVATION *Reserved =
                    &Reservations->Entries[ReservationIndex];
                if (!Reserved->Length ||
                    Reserved->Base > UINT64_MAX - Reserved->Length)
                    return Rc95LdrCorruptData;

                if (RangesOverlap(Candidate,
                        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH,
                        Reserved->Base, Reserved->Length)) {
                    High = Reserved->Base;
                    Conflict = 1;
                    break;
                }
            }

            if (!Conflict) {
                if (!FoundCandidate || Candidate > BestCandidate) {
                    BestCandidate = Candidate;
                    FoundCandidate = 1;
                }
                break;
            }
        }
    }

    if (FoundCandidate) {
        *PhysicalBase = BestCandidate;
        return Rc95LdrSuccess;
    }
    return Rc95LdrOutOfMemory;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ReserveWorkspace(
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace,
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations)
{
    uint64_t End;
    size_t Index;
    int AlreadyReserved = 0;

    if (!Workspace || !FirmwareRanges || !FirmwareRangeCount ||
        !Reservations ||
        Workspace->StructureSize < sizeof(*Workspace) ||
        Workspace->Version != RC95LDR_BIOS_AMD64_WORKSPACE_VERSION ||
        Workspace->Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        (Workspace->PhysicalBase & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
        (Workspace->Length & (RC95LDR_MEMORYMAP_PAGE_SIZE - 1u)) ||
        Workspace->PhysicalBase < 0x20000u ||
        !AddU64(Workspace->PhysicalBase, Workspace->Length, &End) ||
        End > 0xA0000u)
        return Rc95LdrInvalidParameter;

    if (Reservations->Count > RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return Rc95LdrCorruptData;

    /*
     * Do not reserve firmware-owned or unreported conventional memory.
     * Requiring one E820 available descriptor to cover the full island keeps
     * the initial implementation conservative around descriptor boundaries.
     */
    if (!FirmwareMapContainsWorkspace(FirmwareRanges, FirmwareRangeCount,
            Workspace->PhysicalBase, Workspace->Length))
        return Rc95LdrOutOfBounds;

    for (Index = 0; Index < Reservations->Count; ++Index) {
        const RC95LDR_MEMORY_RESERVATION *Existing =
            &Reservations->Entries[Index];

        if (Existing->Base == Workspace->PhysicalBase &&
            Existing->Length == Workspace->Length &&
            Existing->MemoryType == LoaderMemoryData) {
            if (AlreadyReserved)
                return Rc95LdrCorruptData;
            AlreadyReserved = 1;
            continue;
        }

        if (RangesOverlap(Workspace->PhysicalBase, Workspace->Length,
                Existing->Base, Existing->Length))
            return Rc95LdrCorruptData;
    }

    if (AlreadyReserved)
        return Rc95LdrSuccess;

    return Rc95LdrReserveMemoryRange(Reservations,
        Workspace->PhysicalBase, Workspace->Length, LoaderMemoryData);
}

static void
ReleaseWorkspaceReservation(
    RC95LDR_MEMORY_RESERVATION_SET *Reservations,
    uint64_t PhysicalBase)
{
    size_t Index;

    if (!Reservations ||
        Reservations->Count > RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return;

    for (Index = 0; Index < Reservations->Count; ++Index) {
        RC95LDR_MEMORY_RESERVATION *Entry = &Reservations->Entries[Index];
        if (Entry->Base == PhysicalBase &&
            Entry->Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH &&
            Entry->MemoryType == LoaderMemoryData) {
            size_t MoveCount = Reservations->Count - Index - 1u;
            if (MoveCount)
                memmove(Entry, Entry + 1,
                    MoveCount * sizeof(Reservations->Entries[0]));
            --Reservations->Count;
            memset(&Reservations->Entries[Reservations->Count], 0,
                sizeof(Reservations->Entries[0]));
            return;
        }
    }
}

RC95LDR_STATUS
Rc95LdrBiosAmd64MapWorkspace(
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations,
    void *MappingContext,
    RC95LDR_BIOS_MAP_LOW_MEMORY MapLowMemory,
    RC95LDR_BIOS_UNMAP_LOW_MEMORY UnmapLowMemory,
    RC95LDR_BIOS_AMD64_VALIDATE_MAPPING ValidateMapping,
    RC95LDR_BIOS_AMD64_WORKSPACE *Workspace)
{
    RC95LDR_BIOS_AMD64_WORKSPACE MappedWorkspace;
    RC95LDR_STATUS Status;
    uint64_t PhysicalBase;
    void *Mapping = NULL;

    if (!FirmwareRanges || !FirmwareRangeCount || !Reservations ||
        !MapLowMemory || !UnmapLowMemory || !ValidateMapping || !Workspace)
        return Rc95LdrInvalidParameter;

    Status = Rc95LdrBiosAmd64FindWorkspace(FirmwareRanges,
        FirmwareRangeCount, Reservations, &PhysicalBase);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(&MappedWorkspace, 0, sizeof(MappedWorkspace));
    MappedWorkspace.StructureSize = sizeof(MappedWorkspace);
    MappedWorkspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    MappedWorkspace.PhysicalBase = PhysicalBase;
    MappedWorkspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;

    /* Reserve before invoking a mapper that may allocate page-table pages. */
    Status = Rc95LdrBiosAmd64ReserveWorkspace(&MappedWorkspace,
        FirmwareRanges, FirmwareRangeCount, Reservations);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = MapLowMemory(MappingContext, (uint32_t)PhysicalBase,
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH, &Mapping);
    if (Status != Rc95LdrSuccess) {
        ReleaseWorkspaceReservation(Reservations, PhysicalBase);
        return Status;
    }
    if (!Mapping) {
        ReleaseWorkspaceReservation(Reservations, PhysicalBase);
        return Rc95LdrInvalidParameter;
    }

    MappedWorkspace.VirtualBase = Mapping;
    Status = ValidateMapping(MappingContext, PhysicalBase, Mapping,
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    if (Status == Rc95LdrSuccess) {
        /* Recheck the E820 and reservation contract after mapper activity. */
        Status = Rc95LdrBiosAmd64ReserveWorkspace(&MappedWorkspace,
            FirmwareRanges, FirmwareRangeCount, Reservations);
    }
    if (Status != Rc95LdrSuccess) {
        UnmapLowMemory(MappingContext, Mapping,
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
        ReleaseWorkspaceReservation(Reservations, PhysicalBase);
        return Status;
    }

    *Workspace = MappedWorkspace;
    return Rc95LdrSuccess;
}


/*
 * Keep the diagnostic phase monotonic. Once the processor has crossed the
 * state-save boundary, failures are terminal because a mode switch may have
 * started between publishing phase values. PREPARED failures remain
 * recoverable and therefore cannot be recorded as FAILED.
 */
RC95LDR_STATUS
Rc95LdrBiosAmd64AdvancePhase(
    uint32_t *Phase,
    uint32_t NextPhase)
{
    uint32_t Current;

    if (!Phase)
        return Rc95LdrInvalidParameter;

    Current = *Phase;
    if (Current == RC95LDR_BIOS_AMD64_PHASE_FAILED ||
        Current > RC95LDR_BIOS_AMD64_PHASE_RESTORED ||
        (NextPhase != RC95LDR_BIOS_AMD64_PHASE_FAILED &&
         NextPhase > RC95LDR_BIOS_AMD64_PHASE_RESTORED))
        return Rc95LdrInvalidParameter;

    if (NextPhase == RC95LDR_BIOS_AMD64_PHASE_FAILED) {
        if (Current < RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED ||
            Current >= RC95LDR_BIOS_AMD64_PHASE_RESTORED)
            return Rc95LdrCorruptData;
    } else if (NextPhase != Current + 1u) {
        return Rc95LdrCorruptData;
    }

    *Phase = NextPhase;
    return Rc95LdrSuccess;
}


/*
 * Construct the assembler ABI from a mapped, reserved workspace. Build into
 * a local object and publish only after the common validator accepts it, so
 * invalid offsets or workspace metadata never leave a partially valid packet.
 */
RC95LDR_STATUS
Rc95LdrBiosAmd64BuildTransitionPacket(
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace,
    uint8_t Interrupt,
    const RC95LDR_BIOS_REGISTERS *Registers,
    uint32_t IslandEntryOffset,
    uint32_t IslandReturnOffset,
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet)
{
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Candidate;
    uint64_t Address;

    if (!Workspace || !Registers || !Packet ||
        Workspace->StructureSize < sizeof(*Workspace) ||
        Workspace->Version != RC95LDR_BIOS_AMD64_WORKSPACE_VERSION ||
        Workspace->Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        !Workspace->VirtualBase ||
        (Workspace->PhysicalBase & 0xFFFu) ||
        Workspace->PhysicalBase < 0x20000u ||
        Workspace->PhysicalBase > 0xA0000u -
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return Rc95LdrInvalidParameter;

    memset(&Candidate, 0, sizeof(Candidate));
    Candidate.Signature = RC95LDR_BIOS_AMD64_PACKET_SIGNATURE;
    Candidate.StructureSize = sizeof(Candidate);
    Candidate.Version = RC95LDR_BIOS_AMD64_PACKET_VERSION;
    Candidate.Flags = RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    Candidate.WorkspacePhysicalBase = Workspace->PhysicalBase;
    Candidate.Interrupt = Interrupt;
    Candidate.IslandEntryOffset = IslandEntryOffset;
    Candidate.IslandReturnOffset = IslandReturnOffset;

    if (!AddU64(Workspace->PhysicalBase,
            RC95LDR_BIOS_AMD64_ISLAND_OFFSET, &Address))
        return Rc95LdrOutOfBounds;
    Candidate.IslandPhysicalBase = Address;

    if (!AddU64(Workspace->PhysicalBase,
            RC95LDR_BIOS_AMD64_STACK_OFFSET +
            RC95LDR_BIOS_AMD64_STACK_LENGTH, &Address))
        return Rc95LdrOutOfBounds;
    Candidate.RealModeStackTop = Address;

    if (!AddU64(Workspace->PhysicalBase,
            RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET, &Address))
        return Rc95LdrOutOfBounds;
    Candidate.DescriptorPhysicalBase = Address;

    if (!AddU64(Workspace->PhysicalBase,
            RC95LDR_BIOS_AMD64_STATE_OFFSET, &Address))
        return Rc95LdrOutOfBounds;
    Candidate.CpuStatePhysical = Address;

    if (!AddU64(Workspace->PhysicalBase,
            RC95LDR_BIOS_AMD64_PACKET_OFFSET +
            RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET, &Address))
        return Rc95LdrOutOfBounds;
    Candidate.RegistersPhysical = Address;
    Candidate.Registers = *Registers;

    if (Rc95LdrBiosAmd64ValidateTransitionPacket(&Candidate) !=
            Rc95LdrSuccess)
        return Rc95LdrOutOfBounds;

    *Packet = Candidate;
    return Rc95LdrSuccess;
}

/*
 * Check the packet's versioned ABI and require every physical pointer to
 * identify its fixed slot in the reserved workspace. Keeping this check
 * independent of assembly lets callers reject malformed packets before any
 * privileged transition instruction is executed.
 */
RC95LDR_STATUS
Rc95LdrBiosAmd64ValidateTransitionPacket(
    const RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet)
{
    uint64_t WorkspaceEnd;
    uint64_t Expected;

    if (!Packet)
        return Rc95LdrInvalidParameter;

    if (Packet->Signature != RC95LDR_BIOS_AMD64_PACKET_SIGNATURE ||
        Packet->StructureSize != sizeof(*Packet) ||
        Packet->StructureSize != RC95LDR_BIOS_AMD64_PACKET_SIZE ||
        Packet->Version != RC95LDR_BIOS_AMD64_PACKET_VERSION ||
        !(Packet->Flags & RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY) ||
        (Packet->Flags & ~(RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY |
            RC95LDR_BIOS_AMD64_PACKET_FLAG_NMI_MASKED)) != 0)
        return Rc95LdrCorruptData;

    if (Packet->Reserved[0] || Packet->Reserved[1] ||
        Packet->Reserved[2] || Packet->Reserved[3] ||
        Packet->Reserved[4] || Packet->Reserved[5] ||
        Packet->Reserved[6])
        return Rc95LdrCorruptData;

    if ((Packet->WorkspacePhysicalBase & 0xFFFu) ||
        Packet->WorkspacePhysicalBase < 0x20000u ||
        !AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH, &WorkspaceEnd) ||
        WorkspaceEnd > 0xA0000u)
        return Rc95LdrOutOfBounds;

    if (!AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_ISLAND_OFFSET, &Expected) ||
        Packet->IslandPhysicalBase != Expected ||
        Packet->IslandEntryOffset != RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET ||
        Packet->IslandReturnOffset != RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET)
        return Rc95LdrOutOfBounds;

    if (!AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_STACK_OFFSET +
            RC95LDR_BIOS_AMD64_STACK_LENGTH, &Expected) ||
        Packet->RealModeStackTop != Expected)
        return Rc95LdrOutOfBounds;

    if (!AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET, &Expected) ||
        Packet->DescriptorPhysicalBase != Expected)
        return Rc95LdrOutOfBounds;

    if (!AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_STATE_OFFSET, &Expected) ||
        Packet->CpuStatePhysical != Expected)
        return Rc95LdrOutOfBounds;

    if (!AddU64(Packet->WorkspacePhysicalBase,
            RC95LDR_BIOS_AMD64_PACKET_OFFSET +
            RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET, &Expected) ||
        Packet->RegistersPhysical != Expected)
        return Rc95LdrOutOfBounds;

    return Rc95LdrSuccess;
}


/*
 * Canonicality is determined by CR4.LA57 in the captured paging state:
 * bit 47 is the sign bit for four-level paging, bit 56 for five-level.
 */
static int
Amd64IsCanonicalAddress(uint64_t Address, uint32_t VirtualAddressBits)
{
    uint32_t SignBit = VirtualAddressBits - 1u;
    uint64_t Upper = Address >> VirtualAddressBits;
    uint64_t Sign = (Address >> SignBit) & 1u;
    uint64_t ExpectedUpper = Sign ?
        (UINT64_MAX >> VirtualAddressBits) : 0u;
    return Upper == ExpectedUpper;
}

/*
 * Descriptor-table pseudo-descriptors describe an inclusive byte range.
 * Checking only the base is insufficient: a valid base near the top of the
 * lower canonical half can have a limit that reaches the non-canonical hole.
 */
static int
Amd64IsCanonicalRange(
    uint64_t Base, uint32_t Length, uint32_t VirtualAddressBits)
{
    uint64_t End;

    if (Length == 0 || Base > UINT64_MAX - (Length - 1u))
        return 0;

    End = Base + Length - 1u;
    return Amd64IsCanonicalAddress(Base, VirtualAddressBits) &&
        Amd64IsCanonicalAddress(End, VirtualAddressBits);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64ValidateCpuState(
    const RC95LDR_BIOS_AMD64_CPU_STATE *State)
{
    uint64_t GdtrBase;
    uint64_t IdtrBase;
    uint32_t GdtrLength;
    uint32_t IdtrLength;
    uint32_t VirtualAddressBits;

    if (!State)
        return Rc95LdrInvalidParameter;

    if (State->Flags != RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED ||
        State->Reserved0 != 0 ||
        State->Reserved1 != 0 ||
        State->Reserved2 != 0)
        return Rc95LdrCorruptData;

    /* The adapter only captures a live 64-bit paging environment. */
    if ((State->Cr0 & ((uint64_t)1u | ((uint64_t)1u << 31))) !=
            ((uint64_t)1u | ((uint64_t)1u << 31)) ||
        (State->Cr0 & (((uint64_t)1u << 2) | ((uint64_t)1u << 3))) != 0 ||
        (State->Cr4 & (((uint64_t)1u << 5) | ((uint64_t)1u << 9))) !=
            (((uint64_t)1u << 5) | ((uint64_t)1u << 9)) ||
        /*
         * Without PCIDE, CR3[11:5] and CR3[2:0] are reserved. Bits 3/4
         * remain the architecturally defined PWT/PCD controls. Validate this
         * here as well as in the page-table walker so a standalone state
         * image cannot be accepted with a malformed restore root.
         */
        (!(State->Cr4 & AMD64_CR4_PCIDE) &&
         (State->Cr3 & 0xFE7ULL) != 0) ||
        /* Long mode must be active and NXE must remain enabled because
           workspace data pages are deliberately mapped non-executable. */
        (State->Efer & (((uint64_t)1u << 8) |
                        ((uint64_t)1u << 10) |
                        ((uint64_t)1u << 11))) !=
            (((uint64_t)1u << 8) |
             ((uint64_t)1u << 10) |
             ((uint64_t)1u << 11)))
        return Rc95LdrCorruptData;

    /*
     * RFLAGS bit 1 is fixed; VM=1 is not a valid long-mode return state.
     * Bits 3, 5, 15, and 22..63 are reserved and must not be restored as
     * caller-controlled state. Keep AC, VIF/VIP, ID, IOPL and arithmetic
     * status bits available where the processor permits them.
     */
    if (!(State->Rflags & ((uint64_t)1u << 1)) ||
        (State->Rflags & ((uint64_t)1u << 17)) ||
        (State->Rflags & UINT64_C(0xFFFFFFFFFFC08028)))
        return Rc95LdrCorruptData;

    GdtrBase = Amd64ReadLe64(State->Gdtr + 2u);
    IdtrBase = Amd64ReadLe64(State->Idtr + 2u);
    GdtrLength = (uint32_t)Amd64ReadLe16(State->Gdtr) + 1u;
    IdtrLength = (uint32_t)Amd64ReadLe16(State->Idtr) + 1u;
    VirtualAddressBits = (State->Cr4 & ((uint64_t)1u << 12)) ? 57u : 48u;
    if (!Amd64IsCanonicalAddress(State->Rip, VirtualAddressBits) ||
        !Amd64IsCanonicalAddress(
            State->Gpr[RC95LDR_BIOS_AMD64_GPR_RSP], VirtualAddressBits) ||
        !Amd64IsCanonicalAddress(State->FsBase, VirtualAddressBits) ||
        !Amd64IsCanonicalAddress(State->GsBase, VirtualAddressBits) ||
        !Amd64IsCanonicalAddress(State->KernelGsBase, VirtualAddressBits) ||
        !Amd64IsCanonicalRange(GdtrBase, GdtrLength, VirtualAddressBits) ||
        !Amd64IsCanonicalRange(IdtrBase, IdtrLength, VirtualAddressBits))
        return Rc95LdrCorruptData;

    return Rc95LdrSuccess;
}
