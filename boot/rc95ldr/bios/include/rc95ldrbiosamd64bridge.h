#ifndef _RC95LDR_BIOS_AMD64_BRIDGE_H_
#define _RC95LDR_BIOS_AMD64_BRIDGE_H_

#include "rc95ldrbios.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_BIOS_AMD64_WORKSPACE_VERSION 2u
/* Keep the long-mode RT64 image and 16-bit service island in distinct pages. */
/* Workspace offsets and lengths are shared with the assembly ABI header. */

/*
 * Validate that the mapped virtual range and its low physical identity alias
 * remain accessible under the active long-mode page tables. The transition
 * RT64 transition image and real-mode service island must be executable
 * through their identity aliases after paging is restored. The mapping
 * returned by MapLowMemory must cover the same pages.
 */
typedef RC95LDR_STATUS (*RC95LDR_BIOS_AMD64_VALIDATE_MAPPING)(
    void *Context, uint64_t PhysicalBase, const void *VirtualBase,
    size_t Length);

/*
 * Physical page-table access supplied by the platform. MapPage returns a
 * read-only mapping of exactly one 4-KiB page containing 512 entries. On a
 * failed MapPage call it must not leave a mapping that needs to be released.
 */
typedef RC95LDR_STATUS (*RC95LDR_BIOS_AMD64_MAP_PT_PAGE)(
    void *Context, uint64_t PhysicalPage, const uint64_t **Entries);
typedef void (*RC95LDR_BIOS_AMD64_UNMAP_PT_PAGE)(
    void *Context, const uint64_t *Entries);

typedef struct _RC95LDR_BIOS_AMD64_PAGING_CONTEXT {
    uint64_t Cr0;
    uint64_t Cr3;
    uint64_t Cr4;
    uint64_t Efer;
    uint32_t PhysicalAddressBits;
    uint32_t VirtualAddressBits;
    void *Context;
    RC95LDR_BIOS_AMD64_MAP_PT_PAGE MapPage;
    RC95LDR_BIOS_AMD64_UNMAP_PT_PAGE UnmapPage;
} RC95LDR_BIOS_AMD64_PAGING_CONTEXT;

/*
 * Caller-owned description of one contiguous, low physical-memory mapping.
 * PhysicalBase is the address used by real mode; VirtualBase is the address
 * used by the long-mode C/assembly caller. They are deliberately independent:
 * the implementation must never assume an identity mapping.
 *
 * The 32-KiB physical extent must be page-aligned, lie wholly in conventional
 * memory below 0xA0000, and be covered by an E820 available-memory range. The
 * RT64 image and real-mode island occupy the first two pages; the stack,
 * descriptor image, packet, and CPU save image occupy the following pages.
 * The caller is responsible for establishing the VirtualBase mapping before
 * publishing this descriptor.
 */
typedef struct _RC95LDR_BIOS_AMD64_WORKSPACE {
    uint32_t StructureSize;
    uint32_t Version;
    uint64_t PhysicalBase;
    uint64_t Length;
    void *VirtualBase;
} RC95LDR_BIOS_AMD64_WORKSPACE;

/* GPR indices are defined once in rc95ldrbiosamd64abi.h below. */

/*
 * Versioned, position-independent transition packet shared by the AMD64 C
 * wrapper, RT64 transition image, and 16-bit BIOS service island. All address
 * fields are physical addresses or offsets from IslandPhysicalBase; none are
 * host C pointers. The packet is copied into the reserved low-memory packet
 * page before the first mode change.
 */
#define RC95LDR_BIOS_AMD64_PACKET_SIGNATURE 0x34364252u /* "RB64" */
#define RC95LDR_BIOS_AMD64_PACKET_VERSION   1u

/* Packet flag bits live in rc95ldrbiosamd64abi.h (shared with assembly). */

typedef struct _RC95LDR_BIOS_AMD64_TRANSITION_PACKET {
    uint32_t Signature;
    uint32_t StructureSize;
    uint32_t Version;
    uint32_t Flags;
    uint64_t WorkspacePhysicalBase;
    uint64_t IslandPhysicalBase;
    uint64_t RealModeStackTop;
    uint64_t DescriptorPhysicalBase;
    uint64_t CpuStatePhysical;
    uint64_t RegistersPhysical;
    uint32_t IslandEntryOffset;
    uint32_t IslandReturnOffset;
    uint8_t Interrupt;
    uint8_t Reserved[7];
    RC95LDR_BIOS_REGISTERS Registers;
} RC95LDR_BIOS_AMD64_TRANSITION_PACKET;

/*
 * The first 80 bytes are the assembler-visible fixed header. Keep these
 * offsets stable; tests assert them independently of the host pointer size.
 */
/* Shared C/GAS/MASM field offsets live in the assembler-safe ABI header. */
#include "rc95ldrbiosamd64abi.h"

/*
 * Relocatable low-memory transition image. The serialized 32-byte header
 * and 8-byte relocation records are little-endian and contain no host
 * pointers. ABS64_BASE entries hold an image-relative addend converted to
 * PhysicalBase + addend by the relocation routine.
 */
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_MAX_SIZE \
    RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH

typedef struct _RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER {
    uint32_t Signature;
    uint32_t HeaderSize;
    uint32_t Version;
    uint32_t ImageSize;
    uint32_t EntryOffset;
    uint32_t ReturnOffset;
    uint32_t RelocationOffset;
    uint32_t RelocationCount;
} RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER;

typedef struct _RC95LDR_BIOS_AMD64_TRANSITION_RELOCATION {
    uint32_t Offset;
    uint32_t Type;
} RC95LDR_BIOS_AMD64_TRANSITION_RELOCATION;

/*
 * Invoke a relocated transition image through the platform-specific call
 * adapter. ImagePhysicalBase and PacketPhysicalAddress are low physical
 * addresses with identity mappings established by the caller's preflight.
 * The adapter captures the complete CPU save image before invoking the RT64
 * entry. It also preserves XMM6-XMM15, MXCSR, and the x87 control word in
 * its private stack frame. It does not perform the CPU mode switch; a normal image return is
 * reserved for a pre-mode-change status path. After a successful round-trip,
 * the adapter returns with the original RAX value; BIOS status/results are
 * published through the transition packet.
 */
uint64_t Rc95LdrBiosAmd64CallTransitionImage(
    uint64_t ImagePhysicalBase, uint64_t PacketPhysicalAddress);

/*
 * Normalized long-mode entry ABI after the platform C-call adapter:
 * RCX=image physical base, RDX=transition packet physical address, IF=0,
 * DF=0, TF=0. Entry uses the platform's ordinary function-call stack contract
 * (including the return address at [RSP]); it saves that continuation and
 * original RSP before switching to the reserved workspace stack.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64ValidateTransitionImage(
    const void *Image, size_t ImageCapacity, uint64_t PhysicalBase,
    size_t *ImageSize);

RC95LDR_STATUS Rc95LdrBiosAmd64RelocateTransitionImage(
    const void *SourceImage, size_t SourceCapacity,
    void *DestinationImage, size_t DestinationCapacity,
    uint64_t PhysicalBase, size_t *RelocatedImageSize);

/*
 * Validate the fixed packet ABI and every workspace-relative physical
 * address before the packet is copied to low memory. The service island
 * accepts only entry offset zero and return offset 0x400; arbitrary in-range
 * offsets are rejected. This is metadata validation only; it does not enter
 * firmware or change processor state.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64BuildTransitionPacket(
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace,
    uint8_t Interrupt,
    const RC95LDR_BIOS_REGISTERS *Registers,
    uint32_t IslandEntryOffset,
    uint32_t IslandReturnOffset,
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet);

RC95LDR_STATUS Rc95LdrBiosAmd64ValidateTransitionPacket(
    const RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet);

/*
 * Fixed 256-byte save image captured by the platform call adapter and
 * consumed by the RT64 transition image.
 * Gdtr and Idtr are the exact 10-byte SGDT/SIDT memory images. Segment
 * selectors are stored separately because the hidden descriptor caches are
 * not recoverable from the selectors alone; the transition must reload them
 * only after restoring the original descriptor tables.
 */
typedef struct _RC95LDR_BIOS_AMD64_CPU_STATE {
    uint64_t Gpr[16];
    uint64_t Rip;
    uint64_t Rflags;
    uint64_t Cr0;
    uint64_t Cr2;
    uint64_t Cr3;
    uint64_t Cr4;
    uint64_t Efer;
    uint64_t FsBase;
    uint64_t GsBase;
    uint64_t KernelGsBase;
    uint16_t Cs;
    uint16_t Ss;
    uint16_t Ds;
    uint16_t Es;
    uint16_t Fs;
    uint16_t Gs;
    uint16_t Tr;
    uint16_t Ldtr;
    uint8_t Gdtr[10];
    uint8_t Idtr[10];
    uint8_t CmosIndex;
    uint8_t Reserved0;
    uint16_t Reserved1;
    uint32_t Flags;
    uint32_t Reserved2;
} RC95LDR_BIOS_AMD64_CPU_STATE;

/*
 * A CPU state image is restorable only after every capture group completed.
 * The validator checks long-mode control-state invariants and canonical
 * continuation/table/base addresses using CR4.LA57. It does not prove that
 * selectors resolve to the intended descriptors or that saved mappings stay
 * resident; the transition setup must validate those external conditions.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64ValidateCpuState(
    const RC95LDR_BIOS_AMD64_CPU_STATE *State);

/*
 * Advance the workspace diagnostic phase exactly one step. FAILED is
 * terminal and may be published only after state capture, when a
 * mode-changing sequence may have begun. The caller serializes writers.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64AdvancePhase(
    uint32_t *Phase, uint32_t NextPhase);

/*
 * Fixed layout of the temporary descriptor page. The GDT has sixteen
 * 8-byte slots; the IDT has 256 8-byte protected-mode gates. GDTR/IDTR are
 * 10-byte pseudo-descriptors containing a 16-bit limit and 64-bit base.
 * Transition setup must populate valid entries before loading either table.
 */
typedef struct _RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE {
    uint64_t Gdt[RC95LDR_BIOS_AMD64_DESC_GDT_ENTRIES];
    uint8_t Reserved0[
        RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET -
        RC95LDR_BIOS_AMD64_DESC_GDT_SIZE];
    uint64_t Idt[RC95LDR_BIOS_AMD64_DESC_IDT_ENTRIES];
    uint8_t Gdtr[10];
    uint8_t Idtr[10];
    uint8_t Reserved1[
        RC95LDR_BIOS_AMD64_DESC_IMAGE_SIZE -
        RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET - 10];
} RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE;

/*
 * Build a temporary flat GDT and fail-stop 32-bit IDT in the descriptor page.
 * ExceptionHandlerPhysical must name a position-independent 32-bit handler
 * that disables interrupts and halts without returning. The island exports
 * this handler at RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET. DescriptorPhysicalBase
 * must be the page-aligned low physical address of this image. The caller must
 * copy/execute the handler at that physical address before entering transition.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64BuildDescriptorImage(
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE *Image,
    uint64_t DescriptorPhysicalBase,
    uint64_t ExceptionHandlerPhysical);

/*
 * Walk the active 4- or 5-level page tables and verify every workspace page
 * through both its long-mode virtual alias and its low physical identity
 * alias. The RT64 transition-image and BIOS-island pages must be read-only
 * and executable; stack/descriptor/packet/state pages must be writable and
 * NX. Both aliases must be supervisor mappings at every paging level; the
 * transition does not establish SMEP/SMAP policy for user pages. NXE must be
 * enabled. No page tables are modified.
 */
/* Caller-owned positive cache. Generation must change on every mapping edit.
 * A zero generation disables caching. Callers serialize paging edits/walks. */
#define RC95LDR_BIOS_AMD64_TRANSLATION_CACHE_SIZE 64u
typedef struct _RC95LDR_BIOS_AMD64_TRANSLATION_CACHE {
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    uint64_t Generation;
    uint64_t Base[RC95LDR_BIOS_AMD64_TRANSLATION_CACHE_SIZE];
    uint64_t End[RC95LDR_BIOS_AMD64_TRANSLATION_CACHE_SIZE];
    unsigned int Next;
} RC95LDR_BIOS_AMD64_TRANSLATION_CACHE;

RC95LDR_STATUS Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t Base, uint64_t Length,
    RC95LDR_BIOS_AMD64_TRANSLATION_CACHE *Cache, uint64_t Generation);

/* Validate a writable supervisor identity extent in the live address space. */
RC95LDR_STATUS Rc95LdrBiosAmd64ValidateIdentityExtent(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    uint64_t Base, uint64_t Length);

RC95LDR_STATUS Rc95LdrBiosAmd64ValidatePageTables(
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace);

/*
 * Inputs for the AMD64 long-mode preparation phase. The transition image and
 * island are flat binary artifacts supplied by the AMD64 platform build.
 * Workspace must already be reserved, mapped, and validated by the caller.
 */
typedef struct _RC95LDR_BIOS_AMD64_TRANSITION_INPUT {
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace;
    const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging;
    const void *TransitionImage;
    size_t TransitionImageSize;
    const void *IslandImage;
    size_t IslandImageSize;
    uint8_t Interrupt;
    uint8_t Reserved[7];
    const RC95LDR_BIOS_REGISTERS *Registers;
} RC95LDR_BIOS_AMD64_TRANSITION_INPUT;

/*
 * Validate all inputs and active page-table aliases, then stage the relocated
 * RT64 image, real-mode island, temporary GDT/IDT, and versioned packet into
 * their fixed workspace slots. This routine does not change CPU state or
 * invoke firmware; it is safe to return errors normally.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64PrepareTransition(
    const RC95LDR_BIOS_AMD64_TRANSITION_INPUT *Input,
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Packet);

/*
 * Find the highest page-aligned 32-KiB extent in E820 type-1 conventional
 * memory, excluding existing reservations. This only selects a physical
 * address; it does not map or reserve the extent.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64FindWorkspace(
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    const RC95LDR_MEMORY_RESERVATION_SET *Reservations,
    uint64_t *PhysicalBase);

/*
 * Validate the physical extent against E820 and existing reservations, then
 * reserve it as LoaderMemoryData. This routine does not prove page-table
 * mappings; native setup should use MapWorkspace with ValidateMapping.
 * No allocation, firmware call, or CPU-mode change occurs here.
 */

RC95LDR_STATUS Rc95LdrBiosAmd64ReserveWorkspace(
    const RC95LDR_BIOS_AMD64_WORKSPACE *Workspace,
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations);

/*
 * Select and reserve the physical extent before invoking the mapper, so a
 * mapper that allocates page-table pages cannot consume the workspace itself.
 * Mapping/validation failure rolls back the reservation; validation is
 * repeated after mapping to detect changed E820/reservation state.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64MapWorkspace(
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareRangeCount,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations,
    void *MappingContext,
    RC95LDR_BIOS_MAP_LOW_MEMORY MapLowMemory,
    RC95LDR_BIOS_UNMAP_LOW_MEMORY UnmapLowMemory,
    RC95LDR_BIOS_AMD64_VALIDATE_MAPPING ValidateMapping,
    RC95LDR_BIOS_AMD64_WORKSPACE *Workspace);

#ifdef __cplusplus
}
#endif
#endif
