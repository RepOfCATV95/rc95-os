#include "../bios/include/rc95ldrbiosamd64bridge.h"
#include <stddef.h>
#include <assert.h>
#include <string.h>

static unsigned char Mapping[RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH];

static RC95LDR_BIOS_AMD64_WORKSPACE
ValidWorkspace(void)
{
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    memset(&Workspace, 0, sizeof(Workspace));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = 0x30000u;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = Mapping;
    return Workspace;
}

typedef struct _TEST_MAPPING_CONTEXT {
    int MapCalls;
    int UnmapCalls;
    int ValidateCalls;
    int ReturnNull;
    RC95LDR_STATUS MapStatus;
    RC95LDR_STATUS ValidateStatus;
    RC95LDR_FIRMWARE_MEMORY_RANGE *ChangeRange;
    RC95LDR_MEMORY_RESERVATION_SET *ChangeReservations;
} TEST_MAPPING_CONTEXT;

static RC95LDR_STATUS
TestMapLowMemory(void *Opaque, uint32_t PhysicalAddress,
    size_t Length, void **Result)
{
    TEST_MAPPING_CONTEXT *Context = (TEST_MAPPING_CONTEXT *)Opaque;
    ++Context->MapCalls;
    assert(PhysicalAddress >= 0x20000u);
    assert(Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    *Result = NULL;
    if (Context->MapStatus != Rc95LdrSuccess)
        return Context->MapStatus;
    if (Context->ChangeRange)
        Context->ChangeRange->Kind = Rc95LdrFirmwareMemoryReserved;
    if (Context->ChangeReservations) {
        RC95LDR_MEMORY_RESERVATION_SET *Set = Context->ChangeReservations;
        assert(Set->Count < RC95LDR_MEMORYMAP_MAX_RESERVATIONS);
        Set->Entries[Set->Count].Base = (uint64_t)PhysicalAddress + 0x1000u;
        Set->Entries[Set->Count].Length = 0x1000u;
        Set->Entries[Set->Count].MemoryType = LoaderMemoryData;
        ++Set->Count;
    }
    if (!Context->ReturnNull)
        *Result = Mapping;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
TestValidateWorkspaceMapping(void *Opaque, uint64_t PhysicalBase,
    const void *VirtualBase, size_t Length)
{
    TEST_MAPPING_CONTEXT *Context = (TEST_MAPPING_CONTEXT *)Opaque;
    ++Context->ValidateCalls;
    assert(PhysicalBase >= 0x20000u);
    assert(VirtualBase == Mapping);
    assert(Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    return Context->ValidateStatus;
}

static void
TestUnmapLowMemory(void *Opaque, void *Address, size_t Length)
{
    TEST_MAPPING_CONTEXT *Context = (TEST_MAPPING_CONTEXT *)Opaque;
    assert(Address == Mapping);
    assert(Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    ++Context->UnmapCalls;
}

#define TEST_PT_ROOT_PA 0x100000ULL
#define TEST_PT_MIDDLE_PA 0x101000ULL
#define TEST_PT_LEAF_PA 0x102000ULL
#define TEST_PT_FINAL_PA 0x103000ULL
#define TEST_PT_EXTRA_PA 0x104000ULL
#define TEST_CR0_PG (1ULL << 31)
#define TEST_CR4_PAE (1ULL << 5)
#define TEST_CR4_LA57 (1ULL << 12)
#define TEST_EFER_LMA (1ULL << 10)
#define TEST_EFER_NXE (1ULL << 11)

typedef struct _TEST_PT_CONTEXT {
    uint64_t Tables[5][512];
    uint32_t TableCount;
} TEST_PT_CONTEXT;

static RC95LDR_STATUS
TestMapPageTable(void *Opaque, uint64_t PhysicalPage,
    const uint64_t **Entries)
{
    TEST_PT_CONTEXT *Context = (TEST_PT_CONTEXT *)Opaque;
    uint32_t Index;
    for (Index = 0; Index < Context->TableCount; ++Index) {
        if (PhysicalPage == TEST_PT_ROOT_PA + (uint64_t)Index * 0x1000u) {
            *Entries = Context->Tables[Index];
            return Rc95LdrSuccess;
        }
    }
    *Entries = NULL;
    return Rc95LdrOutOfBounds;
}

static void
TestUnmapPageTable(void *Opaque, const uint64_t *Entries)
{
    (void)Opaque;
    (void)Entries;
}



static void
TestWriteLe32(uint8_t *Bytes, uint32_t Value)
{
    Bytes[0] = (uint8_t)Value;
    Bytes[1] = (uint8_t)(Value >> 8);
    Bytes[2] = (uint8_t)(Value >> 16);
    Bytes[3] = (uint8_t)(Value >> 24);
}

static void
TestWriteLe64(uint8_t *Bytes, uint64_t Value)
{
    TestWriteLe32(Bytes, (uint32_t)Value);
    TestWriteLe32(Bytes + 4u, (uint32_t)(Value >> 32));
}

static uint64_t
TestReadLe64(const uint8_t *Bytes)
{
    uint64_t Low = (uint64_t)Bytes[0] |
        ((uint64_t)Bytes[1] << 8) |
        ((uint64_t)Bytes[2] << 16) |
        ((uint64_t)Bytes[3] << 24);
    uint64_t High = (uint64_t)Bytes[4] |
        ((uint64_t)Bytes[5] << 8) |
        ((uint64_t)Bytes[6] << 16) |
        ((uint64_t)Bytes[7] << 24);
    return Low | (High << 32);
}

static void
TestAmd64TransitionImageRelocation(void)
{
    uint8_t Source[320];
    uint8_t Destination[320];
    uint8_t Before[320];
    size_t ImageSize = 0;

    memset(Source, 0, sizeof(Source));
    memset(Destination, 0xA5, sizeof(Destination));
    TestWriteLe32(Source + 0u, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE);
    TestWriteLe32(Source + 4u, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
    TestWriteLe32(Source + 8u, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION);
    TestWriteLe32(Source + 12u, sizeof(Source));
    TestWriteLe32(Source + 16u, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    TestWriteLe32(Source + 20u, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    TestWriteLe32(Source + 24u, 288u);
    TestWriteLe32(Source + 28u, 1u);
    TestWriteLe64(Source + 264u, 0x100u);
    TestWriteLe32(Source + 288u, 264u);
    TestWriteLe32(Source + 292u, RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE);

    assert(Rc95LdrBiosAmd64ValidateTransitionImage(
        Source, sizeof(Source), 0x30000u, &ImageSize) == Rc95LdrSuccess);
    assert(ImageSize == sizeof(Source));
    assert(Rc95LdrBiosAmd64RelocateTransitionImage(
        Source, sizeof(Source), Destination, sizeof(Destination),
        0x30000u, &ImageSize) == Rc95LdrSuccess);
    assert(ImageSize == sizeof(Source));
    assert(TestReadLe64(Destination + 264u) == 0x30100u);
    assert(TestReadLe64(Source + 264u) == 0x100u);

    memset(Destination, 0xA5, sizeof(Destination));
    memcpy(Before, Destination, sizeof(Before));
    assert(Rc95LdrBiosAmd64RelocateTransitionImage(
        Source, sizeof(Source), Destination, sizeof(Destination) - 1u,
        0x30000u, &ImageSize) == Rc95LdrBufferTooSmall);
    assert(memcmp(Destination, Before, sizeof(Before)) == 0);

    TestWriteLe32(Source + 292u, 99u);
    assert(Rc95LdrBiosAmd64RelocateTransitionImage(
        Source, sizeof(Source), Destination, sizeof(Destination),
        0x30000u, &ImageSize) == Rc95LdrInvalidImage);
    assert(memcmp(Destination, Before, sizeof(Before)) == 0);
    TestWriteLe32(Source + 292u, RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE);
    TestWriteLe64(Source + 264u, sizeof(Source));
    assert(Rc95LdrBiosAmd64ValidateTransitionImage(
        Source, sizeof(Source), 0x30000u, &ImageSize) == Rc95LdrInvalidImage);
    TestWriteLe64(Source + 264u, 0x100u);

    TestWriteLe32(Source + 16u, 8u);
    assert(Rc95LdrBiosAmd64ValidateTransitionImage(
        Source, sizeof(Source), 0x30000u, &ImageSize) == Rc95LdrInvalidImage);
    TestWriteLe32(Source + 16u, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    assert(Rc95LdrBiosAmd64ValidateTransitionImage(
        Source, sizeof(Source), 0x30001u, &ImageSize) == Rc95LdrInvalidParameter);
}

static void
TestAmd64AbiLayout(void)
{
    assert(RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET == 0u);
    assert(RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET == 0x400u);
    assert(RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET == 0x700u);
    assert(RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET < RC95LDR_BIOS_AMD64_ISLAND_LENGTH);
    assert(RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET < RC95LDR_BIOS_AMD64_ISLAND_LENGTH);
    assert(sizeof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET) == RC95LDR_BIOS_AMD64_PACKET_SIZE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Signature) == RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, StructureSize) == RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Version) == RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Flags) == RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, WorkspacePhysicalBase) == RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandPhysicalBase) == RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, RealModeStackTop) == RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, DescriptorPhysicalBase) == RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, CpuStatePhysical) == RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, RegistersPhysical) == RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandEntryOffset) == RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, IslandReturnOffset) == RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Interrupt) == RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Reserved) == RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET, Registers) == RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET);
    assert(sizeof(RC95LDR_BIOS_REGISTERS) == RC95LDR_BIOS_AMD64_REG_SIZE);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Eax) == RC95LDR_BIOS_AMD64_REG_OFF_EAX);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Ebx) == RC95LDR_BIOS_AMD64_REG_OFF_EBX);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Ecx) == RC95LDR_BIOS_AMD64_REG_OFF_ECX);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Edx) == RC95LDR_BIOS_AMD64_REG_OFF_EDX);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Esi) == RC95LDR_BIOS_AMD64_REG_OFF_ESI);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Edi) == RC95LDR_BIOS_AMD64_REG_OFF_EDI);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Ebp) == RC95LDR_BIOS_AMD64_REG_OFF_EBP);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Eflags) == RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Ds) == RC95LDR_BIOS_AMD64_REG_OFF_DS);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Es) == RC95LDR_BIOS_AMD64_REG_OFF_ES);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Fs) == RC95LDR_BIOS_AMD64_REG_OFF_FS);
    assert(offsetof(RC95LDR_BIOS_REGISTERS, Gs) == RC95LDR_BIOS_AMD64_REG_OFF_GS);
    assert(sizeof(RC95LDR_BIOS_AMD64_CPU_STATE) == RC95LDR_BIOS_AMD64_STATE_SIZE);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gpr) == RC95LDR_BIOS_AMD64_STATE_OFF_GPR);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rip) == RC95LDR_BIOS_AMD64_STATE_OFF_RIP);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rflags) == RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr0) == RC95LDR_BIOS_AMD64_STATE_OFF_CR0);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr2) == RC95LDR_BIOS_AMD64_STATE_OFF_CR2);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr3) == RC95LDR_BIOS_AMD64_STATE_OFF_CR3);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr4) == RC95LDR_BIOS_AMD64_STATE_OFF_CR4);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Efer) == RC95LDR_BIOS_AMD64_STATE_OFF_EFER);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, FsBase) == RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, GsBase) == RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, KernelGsBase) == RC95LDR_BIOS_AMD64_STATE_OFF_KERNEL_GS_BASE);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cs) == RC95LDR_BIOS_AMD64_STATE_OFF_CS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ss) == RC95LDR_BIOS_AMD64_STATE_OFF_SS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ds) == RC95LDR_BIOS_AMD64_STATE_OFF_DS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Es) == RC95LDR_BIOS_AMD64_STATE_OFF_ES);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Fs) == RC95LDR_BIOS_AMD64_STATE_OFF_FS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gs) == RC95LDR_BIOS_AMD64_STATE_OFF_GS);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Tr) == RC95LDR_BIOS_AMD64_STATE_OFF_TR);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Ldtr) == RC95LDR_BIOS_AMD64_STATE_OFF_LDTR);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gdtr) == RC95LDR_BIOS_AMD64_STATE_OFF_GDTR);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Idtr) == RC95LDR_BIOS_AMD64_STATE_OFF_IDTR);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, CmosIndex) == RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved0) == RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED0);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved1) == RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED1);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Flags) == RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS);

    /* The MASM and GAS adapters share one 304-byte extended entry frame. */
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE == 304u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE == 128u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI == 64u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI == 72u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX == 96u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX == 104u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI ==
        RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI +
            RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX ==
        RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX +
            RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET == 112u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE == 176u);
    assert((RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE & 15u) == 0u);
    assert((RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE & 15u) == 0u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 == 0u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15 == 144u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR == 160u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW == 164u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15 == 176u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI == 240u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI == 248u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX == 272u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX == 280u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX == 288u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS == 296u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS + 8u ==
        RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE == 8u);
    assert(RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE == 40u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Reserved2) == RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2);
}

static uint16_t
TestReadLe16(const uint8_t *Bytes)
{
    return (uint16_t)(Bytes[0] | ((uint16_t)Bytes[1] << 8));
}

static uint32_t
TestReadLe32(const uint8_t *Bytes)
{
    return (uint32_t)Bytes[0] |
        ((uint32_t)Bytes[1] << 8) |
        ((uint32_t)Bytes[2] << 16) |
        ((uint32_t)Bytes[3] << 24);
}

static void
TestAmd64DescriptorImage(void)
{
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE Image;
    const uint8_t *Bytes = (const uint8_t *)&Image;
    const uint8_t *Gate;
    uint32_t Vector;

    memset(&Image, 0xA5, sizeof(Image));
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x35000u, 0x32000u + RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
            RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET) == Rc95LdrSuccess);
    assert(sizeof(Image) == RC95LDR_BIOS_AMD64_DESC_IMAGE_SIZE);
    assert(TestReadLe16(Bytes + RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET) ==
        RC95LDR_BIOS_AMD64_DESC_GDT_SIZE - 1u);
    assert(TestReadLe32(Bytes + RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET + 2u) ==
        0x35000u);
    assert(TestReadLe16(Bytes + RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET) ==
        RC95LDR_BIOS_AMD64_DESC_IDT_SIZE - 1u);
    assert(TestReadLe32(Bytes + RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET + 2u) ==
        0x35100u);

    /* Null descriptor and flat 32-bit, 64-bit, and 16-bit code/data entries. */
    assert(TestReadLe32(Bytes) == 0u);
    assert(TestReadLe32(Bytes + 4u) == 0u);
    assert(Bytes[13u] == 0x9Au && Bytes[14u] == 0xCFu);
    assert(Bytes[21u] == 0x92u && Bytes[22u] == 0xCFu);
    assert(Bytes[29u] == 0x9Au && Bytes[30u] == 0xAFu);
    assert(Bytes[37u] == 0x92u && Bytes[38u] == 0xCFu);
    assert(Bytes[45u] == 0x9Au && Bytes[46u] == 0x00u);

    for (Vector = 0; Vector < RC95LDR_BIOS_AMD64_DESC_IDT_ENTRIES; ++Vector) {
        Gate = Bytes + RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET +
            Vector * RC95LDR_BIOS_AMD64_DESC_IDT_ENTRY_SIZE;
        assert(TestReadLe16(Gate) ==
            (uint16_t)(0x32000u + RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
                RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET));
        assert(TestReadLe16(Gate + 2u) == RC95LDR_BIOS_AMD64_SEL_CODE32);
        assert(Gate[4] == 0u);
        assert(Gate[5] == RC95LDR_BIOS_AMD64_IDT_GATE_INTERRUPT32);
        assert(TestReadLe16(Gate + 6u) == 0x0003u);
    }

    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x35001u, 0x30700u) == Rc95LdrInvalidParameter);
    /* A valid descriptor page must point back into its own workspace island. */
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x35000u, 0x33701u) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x35000u, 0x30700u) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x4000u, 0x1700u) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0x30000u, 0x100000000ULL) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        &Image, 0xFFFFFF000ULL, 0xFFFFFF000ULL) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildDescriptorImage(
        NULL, 0x35000u, 0x33700u) == Rc95LdrInvalidParameter);
}

static void
TestAmd64TransitionPacketBuilder(void)
{
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    RC95LDR_BIOS_REGISTERS Registers;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet, Original;

    memset(&Workspace, 0, sizeof(Workspace));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = 0x30000u;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = (void *)(uintptr_t)0x40030000u;
    memset(&Registers, 0, sizeof(Registers));
    Registers.Eax = 0x12345678u;
    Registers.Eflags = 1u;

    memset(&Packet, 0xA5, sizeof(Packet));
    assert(Rc95LdrBiosAmd64BuildTransitionPacket(&Workspace, 0x10u,
        &Registers, RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET,
        RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET, &Packet) == Rc95LdrSuccess);
    assert(Packet.Signature == RC95LDR_BIOS_AMD64_PACKET_SIGNATURE);
    assert(Packet.Flags == RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY);
    assert(Packet.WorkspacePhysicalBase == Workspace.PhysicalBase);
    assert(Packet.IslandPhysicalBase == Workspace.PhysicalBase +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET);
    assert(Packet.RealModeStackTop == Workspace.PhysicalBase + 0x3000u);
    assert(Packet.DescriptorPhysicalBase == Workspace.PhysicalBase + 0x3000u);
    assert(Packet.CpuStatePhysical == Workspace.PhysicalBase + 0x5000u);
    assert(Packet.RegistersPhysical == Workspace.PhysicalBase + 0x4050u);
    assert(Packet.Interrupt == 0x10u);
    assert(Packet.Registers.Eax == Registers.Eax);
    assert(Packet.Registers.Eflags == Registers.Eflags);

    Original = Packet;
    assert(Rc95LdrBiosAmd64BuildTransitionPacket(&Workspace, 0x10u,
        &Registers, 0x100u, RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET,
        &Packet) == Rc95LdrOutOfBounds);
    assert(memcmp(&Packet, &Original, sizeof(Packet)) == 0);
    assert(Rc95LdrBiosAmd64BuildTransitionPacket(&Workspace, 0x10u,
        &Registers, RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET, 0x200u,
        &Packet) == Rc95LdrOutOfBounds);
    assert(memcmp(&Packet, &Original, sizeof(Packet)) == 0);

    assert(Rc95LdrBiosAmd64BuildTransitionPacket(&Workspace, 0x13u,
        &Registers, RC95LDR_BIOS_AMD64_ISLAND_LENGTH,
        RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET,
        &Packet) == Rc95LdrOutOfBounds);
    assert(memcmp(&Packet, &Original, sizeof(Packet)) == 0);

    Workspace.VirtualBase = NULL;
    assert(Rc95LdrBiosAmd64BuildTransitionPacket(&Workspace, 0x10u,
        &Registers, 0x100u, 0x200u, &Packet) == Rc95LdrInvalidParameter);
    assert(memcmp(&Packet, &Original, sizeof(Packet)) == 0);
}

static void
TestAmd64TransitionPacketValidation(void)
{
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet;
    uint64_t Base = 0x30000u;

    memset(&Packet, 0, sizeof(Packet));
    Packet.Signature = RC95LDR_BIOS_AMD64_PACKET_SIGNATURE;
    Packet.StructureSize = sizeof(Packet);
    Packet.Version = RC95LDR_BIOS_AMD64_PACKET_VERSION;
    Packet.Flags = RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    Packet.WorkspacePhysicalBase = Base;
    Packet.IslandPhysicalBase = Base + RC95LDR_BIOS_AMD64_ISLAND_OFFSET;
    Packet.RealModeStackTop = Base + RC95LDR_BIOS_AMD64_STACK_OFFSET +
        RC95LDR_BIOS_AMD64_STACK_LENGTH;
    Packet.DescriptorPhysicalBase = Base +
        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET;
    Packet.CpuStatePhysical = Base + RC95LDR_BIOS_AMD64_STATE_OFFSET;
    Packet.RegistersPhysical = Base + RC95LDR_BIOS_AMD64_PACKET_OFFSET +
        RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET;
    Packet.IslandEntryOffset = RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET;
    Packet.IslandReturnOffset = RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET;
    Packet.Interrupt = 0x10u;

    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrSuccess);
    Packet.IslandEntryOffset = 0x100u;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandEntryOffset = RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET;
    Packet.IslandReturnOffset = 0x200u;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandReturnOffset = RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(NULL) ==
        Rc95LdrInvalidParameter);

    Packet.Signature ^= 1u;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrCorruptData);
    Packet.Signature = RC95LDR_BIOS_AMD64_PACKET_SIGNATURE;

    Packet.StructureSize--;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrCorruptData);
    Packet.StructureSize = sizeof(Packet);

    Packet.Version++;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrCorruptData);
    Packet.Version = RC95LDR_BIOS_AMD64_PACKET_VERSION;

    Packet.Flags |= 0x80000000u;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrCorruptData);
    Packet.Flags = RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;

    {
        unsigned ReservedIndex;
        for (ReservedIndex = 0; ReservedIndex < sizeof(Packet.Reserved);
             ++ReservedIndex) {
            Packet.Reserved[ReservedIndex] = 1u;
            assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
                Rc95LdrCorruptData);
            Packet.Reserved[ReservedIndex] = 0u;
        }
    }

    Packet.IslandPhysicalBase++;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandPhysicalBase--;
    Packet.RealModeStackTop--;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.RealModeStackTop++;
    Packet.DescriptorPhysicalBase++;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.DescriptorPhysicalBase--;
    Packet.CpuStatePhysical++;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.CpuStatePhysical--;

    Packet.RegistersPhysical++;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.RegistersPhysical--;

    Packet.IslandEntryOffset = RC95LDR_BIOS_AMD64_ISLAND_LENGTH;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandEntryOffset = 0x100u;

    Packet.IslandReturnOffset = RC95LDR_BIOS_AMD64_ISLAND_LENGTH;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandReturnOffset = 0x200u;
    Packet.IslandReturnOffset = Packet.IslandEntryOffset;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
    Packet.IslandReturnOffset = 0x200u;

    Packet.WorkspacePhysicalBase = 0xA0000u;
    assert(Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet) ==
        Rc95LdrOutOfBounds);
}

static void
TestAmd64PageTableValidation(void)
{
    TEST_PT_CONTEXT Context;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    RC95LDR_STATUS Status;
    uint32_t Page;

    memset(&Context, 0, sizeof(Context));
    Context.TableCount = 2u;
    /* 1-GiB leaves cannot enforce separate executable and NX workspace pages. */
    Context.Tables[0][0] = TEST_PT_MIDDLE_PA | 0x003u;
    Context.Tables[1][0] = 0x083u;
    Context.Tables[1][1] = 0x083u;

    memset(&Paging, 0, sizeof(Paging));
    Paging.Cr0 = TEST_CR0_PG | 1u;
    Paging.Cr3 = TEST_PT_ROOT_PA;
    Paging.Cr4 = TEST_CR4_PAE;
    Paging.Efer = TEST_EFER_LMA | TEST_EFER_NXE;
    Paging.PhysicalAddressBits = 48u;
    Paging.VirtualAddressBits = 48u;
    Paging.Context = &Context;
    Paging.MapPage = TestMapPageTable;
    Paging.UnmapPage = TestUnmapPageTable;

    memset(&Workspace, 0, sizeof(Workspace));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = 0x20000u;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = (void *)(uintptr_t)0x40020000u;

    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);
    /* Large-page PAT is valid, but cannot make mixed RX/RW-NX slots safe. */
    Context.Tables[1][0] |= (1ULL << 12);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);
    Context.Tables[1][0] &= ~(1ULL << 12);
    Context.Tables[1][0] |= (1ULL << 13);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrCorruptData);
    Context.Tables[1][0] &= ~(1ULL << 13);

    /* Reject the non-canonical hole: bit 47 is set but upper bits are zero. */
    Workspace.VirtualBase = (void *)(uintptr_t)0x0000800000000000ULL;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrOutOfBounds);
    Workspace.VirtualBase = (void *)(uintptr_t)0x40020000u;

    /* The walker requires live long mode and EFER.NXE. */
    Paging.Cr0 = 0;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidParameter);
    Paging.Cr0 = TEST_CR0_PG | 1u;
    Paging.Efer = TEST_EFER_LMA;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidParameter);
    Paging.Efer = TEST_EFER_LMA | TEST_EFER_NXE;

    /* NX on the virtual transition-image alias rejects executable code. */
    Context.Tables[1][1] |= (1ULL << 63);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);
    Context.Tables[1][1] &= ~(1ULL << 63);

    /* Writable permission is required for stack/descriptor/packet/state pages. */
    Context.Tables[1][1] = 0x081u;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);

    /*
     * Five-level paging uses 4-KiB leaves too: the first two workspace pages
     * are executable, while all remaining workspace pages are RW and NX.
     */
    memset(&Context, 0, sizeof(Context));
    Context.TableCount = 5u;
    Context.Tables[0][0] = TEST_PT_MIDDLE_PA | 0x003u;
    Context.Tables[1][0] = TEST_PT_LEAF_PA | 0x003u;
    Context.Tables[2][0] = TEST_PT_FINAL_PA | 0x003u;
    Context.Tables[2][1] = TEST_PT_FINAL_PA | 0x003u;
    Context.Tables[3][0] = TEST_PT_EXTRA_PA | 0x003u;
    for (Page = 0; Page < 8u; ++Page) {
        uint64_t Entry = (0x20000u + (uint64_t)Page * 0x1000u) |
            (Page < 2u ? 0x001u : 0x003u);
        if (Page >= 2u)
            Entry |= (1ULL << 63);
        Context.Tables[4][32u + Page] = Entry;
    }
    Paging.Cr3 = TEST_PT_ROOT_PA;
    Paging.Cr4 = TEST_CR4_PAE | TEST_CR4_LA57;
    Paging.Efer = TEST_EFER_LMA | TEST_EFER_NXE;
    Paging.VirtualAddressBits = 57u;
    Status = Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace);
    assert(Status == Rc95LdrSuccess);

    /* Five-level paging has a separate non-canonical hole above bit 56. */
    Workspace.VirtualBase = (void *)(uintptr_t)0x0100000000000000ULL;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrOutOfBounds);
    Workspace.VirtualBase = (void *)(uintptr_t)0x40020000u;

    /* An unmapped high alias must fail closed. */
    Context.Tables[2][1] = 0;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);

    /* Exercise 2-MiB PDE leaves; mixed workspace permissions must reject them. */
    memset(&Context, 0, sizeof(Context));
    Context.TableCount = 3u;
    Context.Tables[0][0] = TEST_PT_MIDDLE_PA | 0x003u;
    Context.Tables[1][0] = TEST_PT_LEAF_PA | 0x003u;
    Context.Tables[1][1] = TEST_PT_LEAF_PA | 0x003u;
    Context.Tables[2][0] = 0x083u;
    Paging.Cr4 = TEST_CR4_PAE;
    Paging.VirtualAddressBits = 48u;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);

    /* Exercise 4-KiB PTE leaves with distinct executable and data pages. */
    memset(&Context, 0, sizeof(Context));
    Context.TableCount = 4u;
    Context.Tables[0][0] = TEST_PT_MIDDLE_PA | 0x003u;
    Context.Tables[1][0] = TEST_PT_LEAF_PA | 0x003u;
    Context.Tables[1][1] = TEST_PT_LEAF_PA | 0x003u;
    Context.Tables[2][0] = TEST_PT_FINAL_PA | 0x003u;
    for (Page = 0; Page < 8u; ++Page) {
        uint64_t Entry = (0x20000u + (uint64_t)Page * 0x1000u) |
            (Page < 2u ? 0x081u : 0x083u);
        if (Page >= 2u)
            Entry |= (1ULL << 63);
        Context.Tables[3][32u + Page] = Entry; /* PTE.PAT */
    }
    Paging.Cr4 = TEST_CR4_PAE;
    Paging.VirtualAddressBits = 48u;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrSuccess);
    Context.Tables[3][35] = 0x26083u;
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidImage);
    Context.Tables[3][35] = 0x23083u | (1ULL << 63);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrSuccess);
    Context.Tables[3][32] |= (1ULL << 50);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrCorruptData);
    Context.Tables[3][32] &= ~(1ULL << 50);

    /* NXE is mandatory before the walker may validate NX-protected data pages. */
    Paging.Efer = TEST_EFER_LMA;
    Context.Tables[3][32] |= (1ULL << 63);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrInvalidParameter);
    Context.Tables[3][32] &= ~(1ULL << 63);
    Paging.Efer = TEST_EFER_LMA | TEST_EFER_NXE;

    /* CR3 must not name a root above the configured physical-address width. */
    Paging.Cr3 |= (1ULL << 48);
    assert(Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace) ==
        Rc95LdrOutOfBounds);
    Paging.Cr3 &= ~(1ULL << 48);
}


static void
TestAmd64CpuStateValidation(void)
{
    RC95LDR_BIOS_AMD64_CPU_STATE State;

    memset(&State, 0, sizeof(State));
    State.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP] = 0x100000u;
    State.Rip = 0x101000u;
    State.Rflags = 2u;
    State.Cr0 = (1ULL << 0) | (1ULL << 31);
    State.Cr4 = (1ULL << 5) | (1ULL << 9);
    State.Efer = (1ULL << 8) | (1ULL << 10) | (1ULL << 11);
    State.FsBase = 0x102000u;
    State.GsBase = 0x103000u;
    State.KernelGsBase = 0x104000u;
    State.Gdtr[0] = 0x7Fu;
    State.Gdtr[1] = 0u;
    TestWriteLe64(State.Gdtr + 2u, 0x105000u);
    State.Idtr[0] = 0xFFu;
    State.Idtr[1] = 0x0Fu;
    TestWriteLe64(State.Idtr + 2u, 0x106000u);
    State.Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;

    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64ValidateCpuState(NULL) ==
        Rc95LdrInvalidParameter);

    State.Flags &= ~RC95LDR_BIOS_AMD64_STATE_CAPTURE_TABLES;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;

    State.Flags |= 0x80000000u;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;

    State.Reserved0 = 1u;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Reserved0 = 0u;
    State.Reserved1 = 1u;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Reserved1 = 0u;
    State.Reserved2 = 1u;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Reserved2 = 0u;

    State.Cr0 &= ~(1ULL << 31);
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Cr0 |= (1ULL << 31);
    State.Cr0 |= (1ULL << 3);
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Cr0 &= ~(1ULL << 3);

    State.Cr4 &= ~(1ULL << 5);
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Cr4 |= (1ULL << 5);

    State.Efer &= ~(1ULL << 11);
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Efer |= (1ULL << 11);

    State.Rflags |= (1ULL << 17);
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Rflags = 2u;

    State.Rip = 0x0000800000000000ULL;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Rip = 0x101000u;

    State.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP] = 0x0000800000000000ULL;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
    State.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP] = 0x100000u;

    /* LA57 changes the canonical sign bit from 47 to 56. */
    State.Cr4 |= (1ULL << 12);
    State.Rip = 0x0000800000000000ULL;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) == Rc95LdrSuccess);
    State.Rip = 0x0200800000000000ULL;
    assert(Rc95LdrBiosAmd64ValidateCpuState(&State) ==
        Rc95LdrCorruptData);
}

static void
TestAmd64TransitionPhaseMachine(void)
{
    uint32_t Phase = RC95LDR_BIOS_AMD64_PHASE_PREPARED;

    assert(Rc95LdrBiosAmd64AdvancePhase(NULL,
        RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY) == Rc95LdrCorruptData);
    assert(Phase == RC95LDR_BIOS_AMD64_PHASE_PREPARED);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_FAILED) == Rc95LdrCorruptData);
    assert(Phase == RC95LDR_BIOS_AMD64_PHASE_PREPARED);

    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_FAILED) == Rc95LdrSuccess);
    assert(Phase == RC95LDR_BIOS_AMD64_PHASE_FAILED);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_RESTORED) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_FAILED) == Rc95LdrInvalidParameter);

    Phase = RC95LDR_BIOS_AMD64_PHASE_PREPARED;
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_REAL_MODE) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_RETURN_PROTECTED) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_RETURN_LONG_MODE) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_RESTORED) == Rc95LdrSuccess);
    assert(Phase == RC95LDR_BIOS_AMD64_PHASE_RESTORED);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_FAILED) == Rc95LdrCorruptData);
    assert(Rc95LdrBiosAmd64AdvancePhase(&Phase,
        RC95LDR_BIOS_AMD64_PHASE_PREPARED) == Rc95LdrCorruptData);
}

int
main(void)
{
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace = ValidWorkspace();
    RC95LDR_FIRMWARE_MEMORY_RANGE Firmware[1];
    RC95LDR_FIRMWARE_MEMORY_RANGE SplitFirmware[2];
    RC95LDR_MEMORY_RESERVATION_SET Reservations;
    uint64_t PhysicalBase;

    TestAmd64TransitionImageRelocation();
    TestAmd64AbiLayout();
    TestAmd64DescriptorImage();
    TestAmd64TransitionPacketBuilder();
    TestAmd64TransitionPacketValidation();
    TestAmd64PageTableValidation();
    TestAmd64CpuStateValidation();
    TestAmd64TransitionPhaseMachine();

    assert(sizeof(RC95LDR_BIOS_REGISTERS) == 40u);
    assert(sizeof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET) ==
        RC95LDR_BIOS_AMD64_PACKET_SIZE);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        WorkspacePhysicalBase) == 16u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        IslandPhysicalBase) == 24u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        RealModeStackTop) == 32u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        DescriptorPhysicalBase) == 40u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        CpuStatePhysical) == 48u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        RegistersPhysical) == 56u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        IslandEntryOffset) == 64u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        Interrupt) == 72u);
    assert(offsetof(RC95LDR_BIOS_AMD64_TRANSITION_PACKET,
        Registers) == RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET);

    assert(sizeof(RC95LDR_BIOS_AMD64_CPU_STATE) == 256u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rip) == 128u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Rflags) == 136u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr0) == 144u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cr3) == 160u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Efer) == 176u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, FsBase) == 184u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Cs) == 208u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Gdtr) == 224u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Idtr) == 234u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, CmosIndex) == 244u);
    assert(offsetof(RC95LDR_BIOS_AMD64_CPU_STATE, Flags) == 248u);

    assert(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET == 0u);
    assert(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH == 0x1000u);
    assert(RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET +
        RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH ==
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET);
    assert(RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_ISLAND_LENGTH ==
        RC95LDR_BIOS_AMD64_STACK_OFFSET);
    assert(RC95LDR_BIOS_AMD64_STACK_OFFSET +
        RC95LDR_BIOS_AMD64_STACK_LENGTH ==
        RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET);
    assert(RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET +
        RC95LDR_BIOS_AMD64_DESCRIPTOR_LENGTH ==
        RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    assert(RC95LDR_BIOS_AMD64_PACKET_OFFSET +
        RC95LDR_BIOS_AMD64_PACKET_LENGTH ==
        RC95LDR_BIOS_AMD64_STATE_OFFSET);
    assert(RC95LDR_BIOS_AMD64_STATE_OFFSET +
        RC95LDR_BIOS_AMD64_STATE_LENGTH == 0x6000u);
    assert(RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH -
        (RC95LDR_BIOS_AMD64_STATE_OFFSET +
            RC95LDR_BIOS_AMD64_STATE_LENGTH) == 0x2000u);

    memset(Firmware, 0, sizeof(Firmware));
    Firmware[0].Base = 0x20000u;
    Firmware[0].Length = 0x80000u;
    Firmware[0].Kind = Rc95LdrFirmwareMemoryAvailable;

    /* E820 descriptors need not be consumed in ascending address order. */
    memset(SplitFirmware, 0, sizeof(SplitFirmware));
    SplitFirmware[0].Base = 0x20000u;
    SplitFirmware[0].Length = 0x60000u;
    SplitFirmware[0].Kind = Rc95LdrFirmwareMemoryAvailable;
    SplitFirmware[1].Base = 0x80000u;
    SplitFirmware[1].Length = 0x20000u;
    SplitFirmware[1].Kind = Rc95LdrFirmwareMemoryAvailable;
    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64FindWorkspace(
        SplitFirmware, 2, &Reservations, &PhysicalBase) == Rc95LdrSuccess);
    assert(PhysicalBase == 0x98000u);

    {
        TEST_MAPPING_CONTEXT MappingContext;
        RC95LDR_BIOS_AMD64_WORKSPACE MappedWorkspace;
        RC95LDR_BIOS_AMD64_WORKSPACE WorkspaceBefore;

        memset(&MappingContext, 0, sizeof(MappingContext));
        memset(&Reservations, 0, sizeof(Reservations));
        memset(&MappedWorkspace, 0, sizeof(MappedWorkspace));
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrSuccess);
        assert(MappingContext.MapCalls == 1);
        assert(MappingContext.UnmapCalls == 0);
        assert(MappingContext.ValidateCalls == 1);
        assert(MappedWorkspace.PhysicalBase == 0x98000u);
        assert(MappedWorkspace.VirtualBase == Mapping);
        assert(Reservations.Count == 1);

        memset(&MappingContext, 0, sizeof(MappingContext));
        MappingContext.MapStatus = Rc95LdrIoError;
        memset(&Reservations, 0, sizeof(Reservations));
        memset(&MappedWorkspace, 0xA5, sizeof(MappedWorkspace));
        WorkspaceBefore = MappedWorkspace;
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrIoError);
        assert(MappingContext.MapCalls == 1);
        assert(MappingContext.UnmapCalls == 0);
        assert(MappingContext.ValidateCalls == 0);
        assert(Reservations.Count == 0);
        assert(memcmp(&MappedWorkspace, &WorkspaceBefore,
            sizeof(MappedWorkspace)) == 0);

        memset(&MappingContext, 0, sizeof(MappingContext));
        MappingContext.ValidateStatus = Rc95LdrUnsupported;
        memset(&Reservations, 0, sizeof(Reservations));
        memset(&MappedWorkspace, 0x5A, sizeof(MappedWorkspace));
        WorkspaceBefore = MappedWorkspace;
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrUnsupported);
        assert(MappingContext.MapCalls == 1);
        assert(MappingContext.ValidateCalls == 1);
        assert(MappingContext.UnmapCalls == 1);
        assert(Reservations.Count == 0);
        assert(memcmp(&MappedWorkspace, &WorkspaceBefore,
            sizeof(MappedWorkspace)) == 0);

        memset(&MappingContext, 0, sizeof(MappingContext));
        MappingContext.ChangeRange = &Firmware[0];
        memset(&Reservations, 0, sizeof(Reservations));
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrOutOfBounds);
        assert(MappingContext.MapCalls == 1);
        assert(MappingContext.ValidateCalls == 1);
        assert(MappingContext.UnmapCalls == 1);
        assert(Reservations.Count == 0);
        Firmware[0].Kind = Rc95LdrFirmwareMemoryAvailable;

        /*
         * A mapper may allocate page-table memory and update the reservation
         * set. If that allocation conflicts with the workspace, rollback must
         * remove only the workspace reservation and retain the new entry.
         */
        memset(&MappingContext, 0, sizeof(MappingContext));
        memset(&Reservations, 0, sizeof(Reservations));
        MappingContext.ChangeReservations = &Reservations;
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrCorruptData);
        assert(MappingContext.MapCalls == 1);
        assert(MappingContext.ValidateCalls == 1);
        assert(MappingContext.UnmapCalls == 1);
        assert(Reservations.Count == 1);
        assert(Reservations.Entries[0].Base == 0x99000u);
        assert(Reservations.Entries[0].Length == 0x1000u);

        memset(&MappingContext, 0, sizeof(MappingContext));
        MappingContext.ReturnNull = 1;
        memset(&Reservations, 0, sizeof(Reservations));
        memset(&MappedWorkspace, 0x3C, sizeof(MappedWorkspace));
        WorkspaceBefore = MappedWorkspace;
        assert(Rc95LdrBiosAmd64MapWorkspace(Firmware, 1, &Reservations,
            &MappingContext, TestMapLowMemory, TestUnmapLowMemory,
            TestValidateWorkspaceMapping, &MappedWorkspace) == Rc95LdrInvalidParameter);
        assert(MappingContext.UnmapCalls == 0);
        assert(Reservations.Count == 0);
        assert(memcmp(&MappedWorkspace, &WorkspaceBefore,
            sizeof(MappedWorkspace)) == 0);
    }

    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrSuccess);
    assert(Reservations.Count == 1);
    assert(Reservations.Entries[0].Base == Workspace.PhysicalBase);
    assert(Reservations.Entries[0].Length == Workspace.Length);
    assert(Reservations.Entries[0].MemoryType == LoaderMemoryData);

    /* Reserving the same owned extent is idempotent. */
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrSuccess);
    assert(Reservations.Count == 1);

    Reservations.Entries[1] = Reservations.Entries[0];
    Reservations.Count = 2;
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrCorruptData);
    Reservations.Count = 0;

    Workspace = ValidWorkspace();
    Workspace.Version++;
    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrInvalidParameter);
    assert(Reservations.Count == 0);

    Workspace = ValidWorkspace();
    Workspace.PhysicalBase = 0x1F000u;
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrInvalidParameter);

    Workspace = ValidWorkspace();
    Workspace.PhysicalBase = 0x99000u;
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrInvalidParameter);

    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64FindWorkspace(
        Firmware, 1, &Reservations, &PhysicalBase) == Rc95LdrSuccess);
    assert(PhysicalBase == 0x98000u);

    /* A reservation at the top of conventional memory moves the choice down. */
    assert(Rc95LdrReserveMemoryRange(&Reservations, 0x98000u, 0x8000u,
        LoaderMemoryData) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64FindWorkspace(
        Firmware, 1, &Reservations, &PhysicalBase) == Rc95LdrSuccess);
    assert(PhysicalBase == 0x90000u);

    /* A low reservation spanning the conventional-memory floor cannot
       cause unsigned underflow while the search backs away from it. */
    memset(&Reservations, 0, sizeof(Reservations));
    Firmware[0].Base = 0x20000u;
    Firmware[0].Length = 0x30000u;
    assert(Rc95LdrReserveMemoryRange(&Reservations, 0x10000u, 0x40000u,
        LoaderMemoryData) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64FindWorkspace(
        Firmware, 1, &Reservations, &PhysicalBase) == Rc95LdrOutOfMemory);
    Firmware[0].Length = 0x80000u;

    /* A smaller conventional-memory map is honored without crossing its end. */
    memset(&Reservations, 0, sizeof(Reservations));
    Firmware[0].Length = 0x60000u;
    assert(Rc95LdrBiosAmd64FindWorkspace(
        Firmware, 1, &Reservations, &PhysicalBase) == Rc95LdrSuccess);
    assert(PhysicalBase == 0x78000u);
    Firmware[0].Length = 0x80000u;

    Workspace = ValidWorkspace();
    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrReserveMemoryRange(&Reservations, 0x31000u, 0x1000u,
        LoaderMemoryData) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrCorruptData);

    /* Physical reservation is independent of the later virtual mapping. */
    Workspace = ValidWorkspace();
    Workspace.VirtualBase = NULL;
    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrSuccess);
    assert(Reservations.Count == 1);

    Workspace = ValidWorkspace();
    Firmware[0].Kind = Rc95LdrFirmwareMemoryReserved;
    memset(&Reservations, 0, sizeof(Reservations));
    assert(Rc95LdrBiosAmd64FindWorkspace(
        Firmware, 1, &Reservations, &PhysicalBase) == Rc95LdrOutOfMemory);
    assert(Rc95LdrBiosAmd64ReserveWorkspace(
        &Workspace, Firmware, 1, &Reservations) == Rc95LdrOutOfBounds);
    assert(Reservations.Count == 0);

    return 0;
}
