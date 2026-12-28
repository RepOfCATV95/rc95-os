#include "include/rc95ldrbiosamd64bridge.h"
#include <stdint.h>
#include <string.h>

static int
Amd64RangesOverlap(
    const void *First,
    size_t FirstLength,
    const void *Second,
    size_t SecondLength)
{
    uintptr_t FirstStart = (uintptr_t)First;
    uintptr_t SecondStart = (uintptr_t)Second;
    uintptr_t FirstEnd;
    uintptr_t SecondEnd;

    if (!First || !Second || !FirstLength || !SecondLength ||
        FirstStart > UINTPTR_MAX - FirstLength ||
        SecondStart > UINTPTR_MAX - SecondLength)
        return 1;

    FirstEnd = FirstStart + FirstLength;
    SecondEnd = SecondStart + SecondLength;
    return FirstStart < SecondEnd && SecondStart < FirstEnd;
}

static int
Amd64RangeOverlapsWorkspace(
    const void *Pointer,
    size_t Length,
    uintptr_t WorkspaceBase,
    size_t WorkspaceLength)
{
    uintptr_t Start = (uintptr_t)Pointer;
    uintptr_t End;
    uintptr_t WorkspaceEnd;

    if (!Pointer || !Length ||
        Start > UINTPTR_MAX - Length ||
        WorkspaceBase > UINTPTR_MAX - WorkspaceLength)
        return 1;

    End = Start + Length;
    WorkspaceEnd = WorkspaceBase + WorkspaceLength;
    return Start < WorkspaceEnd && WorkspaceBase < End;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64PrepareTransition(
    const RC95LDR_BIOS_AMD64_TRANSITION_INPUT *Input,
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet)
{
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace;
    uintptr_t WorkspaceVirtual;
    uint64_t DescriptorPhysical;
    uint64_t HandlerPhysical;
    uint8_t *WorkspaceBytes;
    size_t TransitionImageSize;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Candidate;
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE DescriptorImage;
    RC95LDR_STATUS Status;
    size_t Index;

    if (!Input || !Packet || !Input->Workspace || !Input->Paging ||
        !Input->TransitionImage || !Input->TransitionImageSize ||
        !Input->IslandImage || !Input->IslandImageSize || !Input->Registers)
        return Rc95LdrInvalidParameter;

    for (Index = 0; Index < sizeof(Input->Reserved); ++Index) {
        if (Input->Reserved[Index] != 0)
            return Rc95LdrInvalidParameter;
    }

    Workspace = Input->Workspace;
    if (Workspace->StructureSize < sizeof(*Workspace) ||
        Workspace->Version != RC95LDR_BIOS_AMD64_WORKSPACE_VERSION ||
        Workspace->Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH ||
        !Workspace->VirtualBase ||
        (Workspace->PhysicalBase & 0xFFFu) ||
        Workspace->PhysicalBase < 0x20000u ||
        Workspace->PhysicalBase >
            0xA0000u - RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return Rc95LdrInvalidParameter;

    if (Input->IslandImageSize >
            RC95LDR_BIOS_AMD64_ISLAND_LENGTH ||
        Input->IslandImageSize <=
            RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET + 4u ||
        Input->IslandImageSize <=
            RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET)
        return Rc95LdrInvalidImage;

    WorkspaceVirtual = (uintptr_t)Workspace->VirtualBase;
    if (Amd64RangeOverlapsWorkspace(Input, sizeof(*Input),
            WorkspaceVirtual, (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Workspace, sizeof(*Workspace),
            WorkspaceVirtual, (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Input->Paging, sizeof(*Input->Paging),
            WorkspaceVirtual, (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Input->Registers, sizeof(*Input->Registers),
            WorkspaceVirtual, (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Input->TransitionImage,
            Input->TransitionImageSize, WorkspaceVirtual,
            (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Input->IslandImage,
            Input->IslandImageSize, WorkspaceVirtual,
            (size_t)Workspace->Length) ||
        Amd64RangeOverlapsWorkspace(Packet, sizeof(*Packet),
            WorkspaceVirtual, (size_t)Workspace->Length) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Input, sizeof(*Input)) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Workspace, sizeof(*Workspace)) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Input->Paging,
            sizeof(*Input->Paging)) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Input->Registers,
            sizeof(*Input->Registers)) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Input->TransitionImage,
            Input->TransitionImageSize) ||
        Amd64RangesOverlap(Packet, sizeof(*Packet), Input->IslandImage,
            Input->IslandImageSize))
        return Rc95LdrInvalidParameter;

    /*
     * Complete every fallible metadata check before touching the workspace.
     * The active page tables must provide executable image/island aliases and
     * writable NX aliases for all data slots.
     */
    Status = Rc95LdrBiosAmd64ValidateTransitionImage(
        Input->TransitionImage, Input->TransitionImageSize,
        Workspace->PhysicalBase, &TransitionImageSize);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95LdrBiosAmd64ValidatePageTables(Input->Paging, Workspace);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95LdrBiosAmd64BuildTransitionPacket(
        Workspace, Input->Interrupt, Input->Registers,
        RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET,
        RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET, &Candidate);
    if (Status != Rc95LdrSuccess)
        return Status;

    if (Workspace->PhysicalBase >
            UINT64_MAX - RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET)
        return Rc95LdrOutOfBounds;
    DescriptorPhysical = Workspace->PhysicalBase +
        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET;
    if (DescriptorPhysical >
            UINT64_MAX - RC95LDR_BIOS_AMD64_ISLAND_OFFSET -
                RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET)
        return Rc95LdrOutOfBounds;
    HandlerPhysical = Workspace->PhysicalBase +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET;

    /*
     * Build the descriptor page off-workspace. Descriptor construction is
     * fallible, so it must finish before the first low-workspace write; a
     * rejected descriptor image must leave the caller's workspace untouched.
     */
    Status = Rc95LdrBiosAmd64BuildDescriptorImage(
        &DescriptorImage, DescriptorPhysical, HandlerPhysical);
    if (Status != Rc95LdrSuccess)
        return Status;

    WorkspaceBytes = (uint8_t *)Workspace->VirtualBase;

    /*
     * Relocation validates the complete source before writing and rejects
     * overlap. All remaining operations below have already-validated bounds
     * and fixed addresses, so no recoverable error is possible after staging
     * begins.
     */
    Status = Rc95LdrBiosAmd64RelocateTransitionImage(
        Input->TransitionImage, Input->TransitionImageSize,
        WorkspaceBytes + RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET,
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH,
        Workspace->PhysicalBase, &TransitionImageSize);
    if (Status != Rc95LdrSuccess)
        return Status;
    memset(WorkspaceBytes + TransitionImageSize, 0,
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH - TransitionImageSize);

    memset(WorkspaceBytes + RC95LDR_BIOS_AMD64_ISLAND_OFFSET, 0,
        RC95LDR_BIOS_AMD64_ISLAND_LENGTH);
    memcpy(WorkspaceBytes + RC95LDR_BIOS_AMD64_ISLAND_OFFSET,
        Input->IslandImage, Input->IslandImageSize);

    memcpy(WorkspaceBytes + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
        &DescriptorImage, sizeof(DescriptorImage));

    memset(WorkspaceBytes + RC95LDR_BIOS_AMD64_PACKET_OFFSET, 0,
        RC95LDR_BIOS_AMD64_PACKET_LENGTH);
    memcpy(WorkspaceBytes + RC95LDR_BIOS_AMD64_PACKET_OFFSET,
        &Candidate, sizeof(Candidate));
    memset(WorkspaceBytes + RC95LDR_BIOS_AMD64_STACK_OFFSET, 0,
        RC95LDR_BIOS_AMD64_STACK_LENGTH);
    memset(WorkspaceBytes + RC95LDR_BIOS_AMD64_STATE_OFFSET, 0,
        RC95LDR_BIOS_AMD64_STATE_LENGTH);
    /* PHASE_PREPARED (0), no completion token, no error: RT64 success is
     * defined solely by what the image publishes into this page. */
    memset(WorkspaceBytes + RC95LDR_BIOS_AMD64_META_OFFSET, 0,
        RC95LDR_BIOS_AMD64_META_LENGTH);

    *Packet = Candidate;
    return Rc95LdrSuccess;
}
