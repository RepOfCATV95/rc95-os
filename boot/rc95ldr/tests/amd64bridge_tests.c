#include "rc95ldrbiosamd64bridge.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_IMAGE_SIZE 272u
#define TEST_RELOCATION_OFFSET 264u
#define TEST_RELOCATION_TARGET 40u
#define TEST_PHYSICAL_BASE 0x30000ULL
#define TEST_FAIL_STOP_IMAGE_SIZE 260u

static void
WriteLe32(uint8_t *Bytes, uint32_t Value)
{
    Bytes[0] = (uint8_t)Value;
    Bytes[1] = (uint8_t)(Value >> 8);
    Bytes[2] = (uint8_t)(Value >> 16);
    Bytes[3] = (uint8_t)(Value >> 24);
}

static void
WriteLe16(uint8_t *Bytes, uint16_t Value)
{
    Bytes[0] = (uint8_t)Value;
    Bytes[1] = (uint8_t)(Value >> 8);
}

static void
WriteLe64(uint8_t *Bytes, uint64_t Value)
{
    WriteLe32(Bytes, (uint32_t)Value);
    WriteLe32(Bytes + 4, (uint32_t)(Value >> 32));
}

static uint16_t
ReadLe16(const uint8_t *Bytes)
{
    return (uint16_t)Bytes[0] | ((uint16_t)Bytes[1] << 8);
}

static uint64_t
ReadLe64(const uint8_t *Bytes)
{
    return (uint64_t)Bytes[0] |
        ((uint64_t)Bytes[1] << 8) |
        ((uint64_t)Bytes[2] << 16) |
        ((uint64_t)Bytes[3] << 24) |
        ((uint64_t)Bytes[4] << 32) |
        ((uint64_t)Bytes[5] << 40) |
        ((uint64_t)Bytes[6] << 48) |
        ((uint64_t)Bytes[7] << 56);
}

static void
BuildTestImage(uint8_t *Image)
{
    memset(Image, 0, TEST_IMAGE_SIZE);
    WriteLe32(Image, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE);
    WriteLe32(Image + 4, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
    WriteLe32(Image + 8, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION);
    WriteLe32(Image + 12, TEST_IMAGE_SIZE);
    WriteLe32(Image + 16, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    WriteLe32(Image + 20, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    WriteLe32(Image + 24, TEST_RELOCATION_OFFSET);
    WriteLe32(Image + 28, 1);
    WriteLe64(Image + TEST_RELOCATION_TARGET, 64);
    WriteLe32(Image + TEST_RELOCATION_OFFSET, TEST_RELOCATION_TARGET);
    WriteLe32(Image + TEST_RELOCATION_OFFSET + 4,
        RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE);
}

static void
BuildFailStopTransitionImage(uint8_t *Image)
{
    memset(Image, 0, TEST_FAIL_STOP_IMAGE_SIZE);
    WriteLe32(Image, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE);
    WriteLe32(Image + 4, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
    WriteLe32(Image + 8, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION);
    WriteLe32(Image + 12, TEST_FAIL_STOP_IMAGE_SIZE);
    WriteLe32(Image + 16, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    WriteLe32(Image + 20, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    WriteLe32(Image + 24, TEST_FAIL_STOP_IMAGE_SIZE);
    WriteLe32(Image + 28, 0);

    /* CLI; CLD; HLT; JMP -3 -- the deliberate non-returning entry. */
    Image[RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET + 0] = 0xFA;
    Image[RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET + 1] = 0xFC;
    Image[RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET + 2] = 0xF4;
    Image[RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET + 3] = 0xEB;
    Image[RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET + 4] = 0xFD;
    Image[RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET] = 0xC3;
}

static int
ExpectStatus(const char *Name, RC95LDR_STATUS Actual, RC95LDR_STATUS Expected)
{
    if (Actual == Expected)
        return 0;
    fprintf(stderr, "%s: expected status %d, got %d\n",
        Name, (int)Expected, (int)Actual);
    return 1;
}

int
main(void)
{
    uint8_t Source[TEST_IMAGE_SIZE];
    uint8_t Destination[TEST_IMAGE_SIZE];
    uint8_t Snapshot[TEST_IMAGE_SIZE];
    uint8_t FailStopImage[TEST_FAIL_STOP_IMAGE_SIZE];
    size_t ImageSize = 0;
    size_t RelocatedSize = 0;
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet;
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE DescriptorImage;
    RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE DescriptorSnapshot;
    RC95LDR_BIOS_REGISTERS Registers;
    RC95LDR_BIOS_AMD64_CPU_STATE CpuState;
#if defined(_M_AMD64) || defined(__x86_64__)
    RC95LDR_BIOS_AMD64_TRANSITION_INPUT TransitionInput;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
#endif
    RC95LDR_FIRMWARE_MEMORY_RANGE FirmwareRange;
    RC95LDR_MEMORY_RESERVATION_SET Reservations;
    uint64_t WorkspacePhysical;
    uint64_t HandlerPhysical;
    uint32_t Vector;
    int Failures = 0;

#if defined(_M_AMD64) || defined(__x86_64__)
    memset(&TransitionInput, 0, sizeof(TransitionInput));
    Failures += ExpectStatus("AMD64 prepare rejects null input",
        Rc95LdrBiosAmd64PrepareTransition(NULL, &Packet),
        Rc95LdrInvalidParameter);
    Failures += ExpectStatus("AMD64 prepare rejects null packet",
        Rc95LdrBiosAmd64PrepareTransition(&TransitionInput, NULL),
        Rc95LdrInvalidParameter);
    TransitionInput.Workspace = &Workspace;
    TransitionInput.Paging = &Paging; /* Non-null sentinel; not dereferenced. */
    TransitionInput.TransitionImage = Source;
    TransitionInput.TransitionImageSize = sizeof(Source);
    TransitionInput.IslandImage = FailStopImage;
    TransitionInput.IslandImageSize = sizeof(FailStopImage);
    TransitionInput.Registers = &Registers;
    {
        RC95LDR_BIOS_AMD64_TRANSITION_PACKET PacketSnapshot;
        size_t ReservedIndex;

        memset(&Packet, 0xA5, sizeof(Packet));
        memcpy(&PacketSnapshot, &Packet, sizeof(PacketSnapshot));
        for (ReservedIndex = 0;
             ReservedIndex < sizeof(TransitionInput.Reserved);
             ++ReservedIndex) {
            memset(TransitionInput.Reserved, 0,
                sizeof(TransitionInput.Reserved));
            TransitionInput.Reserved[ReservedIndex] = 1;
            Failures += ExpectStatus(
                "AMD64 prepare rejects each reserved input byte",
                Rc95LdrBiosAmd64PrepareTransition(&TransitionInput, &Packet),
                Rc95LdrInvalidParameter);
            if (memcmp(&Packet, &PacketSnapshot, sizeof(Packet)) != 0) {
                fprintf(stderr,
                    "AMD64 prepare modified packet after reserved input rejection\n");
                ++Failures;
                memcpy(&Packet, &PacketSnapshot, sizeof(Packet));
            }
        }
        memset(TransitionInput.Reserved, 0,
            sizeof(TransitionInput.Reserved));
    }
#endif

    BuildFailStopTransitionImage(FailStopImage);
    Failures += ExpectStatus("valid fail-stop RT64 v1 image",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            FailStopImage, sizeof(FailStopImage), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrSuccess);
    if (ImageSize != TEST_FAIL_STOP_IMAGE_SIZE) {
        fprintf(stderr, "fail-stop RT64 image: expected size %u, got %u\n",
            TEST_FAIL_STOP_IMAGE_SIZE, (unsigned)ImageSize);
        ++Failures;
    }

    BuildTestImage(Source);
    Failures += ExpectStatus("valid image",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrSuccess);
    if (ImageSize != TEST_IMAGE_SIZE) {
        fprintf(stderr, "valid image: expected size %u, got %u\n",
            TEST_IMAGE_SIZE, (unsigned)ImageSize);
        ++Failures;
    }

    memset(Destination, 0xA5, sizeof(Destination));
    Failures += ExpectStatus("relocate image",
        Rc95LdrBiosAmd64RelocateTransitionImage(
            Source, sizeof(Source), Destination, sizeof(Destination),
            TEST_PHYSICAL_BASE, &RelocatedSize),
        Rc95LdrSuccess);
    if (RelocatedSize != TEST_IMAGE_SIZE ||
        ReadLe64(Destination + TEST_RELOCATION_TARGET) !=
            TEST_PHYSICAL_BASE + 64u) {
        fprintf(stderr, "relocate image: relocated image or ABS64 value mismatch\n");
        ++Failures;
    }

    /*
     * A short destination is rejected before copying, and the caller's
     * output-size value is published only after a complete relocation.
     */
    memcpy(Snapshot, Destination, sizeof(Snapshot));
    RelocatedSize = 0x9ABCu;
    Failures += ExpectStatus("short destination",
        Rc95LdrBiosAmd64RelocateTransitionImage(
            Source, sizeof(Source), Destination, sizeof(Destination) - 1u,
            TEST_PHYSICAL_BASE, &RelocatedSize),
        Rc95LdrBufferTooSmall);
    if (memcmp(Destination, Snapshot, sizeof(Snapshot)) != 0 ||
        RelocatedSize != 0x9ABCu) {
        fprintf(stderr,
            "short relocation modified destination or output size\n");
        ++Failures;
    }

    Failures += ExpectStatus("overlapping buffers",
        Rc95LdrBiosAmd64RelocateTransitionImage(
            Source, sizeof(Source), Source, sizeof(Source),
            TEST_PHYSICAL_BASE, &RelocatedSize),
        Rc95LdrInvalidParameter);

    memcpy(Snapshot, Destination, sizeof(Snapshot));
    Source[0] ^= 0xFFu;
    Failures += ExpectStatus("bad signature",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    Source[0] ^= 0xFFu;

    WriteLe32(Source + TEST_RELOCATION_OFFSET + 4, 0xFFFFFFFFu);
    Failures += ExpectStatus("unknown relocation type",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    BuildTestImage(Source);

    WriteLe64(Source + TEST_RELOCATION_TARGET, TEST_IMAGE_SIZE);
    Failures += ExpectStatus("out-of-image relocation addend",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    BuildTestImage(Source);

    WriteLe32(Source + 24, TEST_RELOCATION_OFFSET + 4u);
    Failures += ExpectStatus("truncated relocation table",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    BuildTestImage(Source);

    WriteLe32(Source + 24,
        RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    Failures += ExpectStatus("relocation table overlaps return slot",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    BuildTestImage(Source);

    WriteLe32(Source + TEST_RELOCATION_OFFSET,
        RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    Failures += ExpectStatus("relocation target overlaps return slot",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    BuildTestImage(Source);

    if (memcmp(Snapshot, Destination, sizeof(Snapshot)) != 0) {
        fprintf(stderr, "validation failures modified the previous destination image\n");
        ++Failures;
    }


    /* The packet builder must populate only the fixed, validated workspace slots. */
    memset(&Workspace, 0, sizeof(Workspace));
    memset(&Registers, 0, sizeof(Registers));
    memset(&Packet, 0, sizeof(Packet));
    memset(&DescriptorImage, 0, sizeof(DescriptorImage));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = TEST_PHYSICAL_BASE;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = Source;
    Failures += ExpectStatus("build transition packet",
        Rc95LdrBiosAmd64BuildTransitionPacket(
            &Workspace, 0x10, &Registers,
            RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET,
            RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET, &Packet),
        Rc95LdrSuccess);
    Failures += ExpectStatus("validate transition packet",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrSuccess);
    Packet.RegistersPhysical++;
    Failures += ExpectStatus("reject packet pointer outside fixed slot",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrOutOfBounds);
    Packet.RegistersPhysical--;

    Packet.IslandPhysicalBase++;
    Failures += ExpectStatus("reject incorrect island base",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrOutOfBounds);
    Packet.IslandPhysicalBase--;

    Packet.RealModeStackTop++;
    Failures += ExpectStatus("reject incorrect real-mode stack top",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrOutOfBounds);
    Packet.RealModeStackTop--;

    Packet.DescriptorPhysicalBase++;
    Failures += ExpectStatus("reject incorrect descriptor base",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrOutOfBounds);
    Packet.DescriptorPhysicalBase--;

    Packet.CpuStatePhysical++;
    Failures += ExpectStatus("reject incorrect CPU-state base",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrOutOfBounds);
    Packet.CpuStatePhysical--;

    Packet.Reserved[3] = 1;
    Failures += ExpectStatus("reject nonzero packet reserved byte",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrCorruptData);
    Packet.Reserved[3] = 0;

    {
        RC95LDR_BIOS_AMD64_TRANSITION_PACKET SnapshotPacket;
        memcpy(&SnapshotPacket, &Packet, sizeof(SnapshotPacket));
        Workspace.Version++;
        Failures += ExpectStatus("invalid workspace leaves packet unchanged",
            Rc95LdrBiosAmd64BuildTransitionPacket(
                &Workspace, 0x10, &Registers,
                RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET,
                RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET, &Packet),
            Rc95LdrInvalidParameter);
        if (memcmp(&Packet, &SnapshotPacket, sizeof(Packet)) != 0) {
            fprintf(stderr, "failed packet build modified output packet\n");
            ++Failures;
        }
        Workspace.Version--;
    }
    Packet.Flags &= ~RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    Failures += ExpectStatus("reject packet without busy ownership",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrCorruptData);
    Packet.Flags |= RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    Packet.Flags |= 0x80000000u;
    Failures += ExpectStatus("reject unknown packet flags",
        Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
        Rc95LdrCorruptData);
    Packet.Flags &= ~0x80000000u;

    /* Verify descriptor encodings, all 256 fail-stop gates, and fixed offsets. */
    HandlerPhysical = TEST_PHYSICAL_BASE +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET;
    Failures += ExpectStatus("build descriptor image",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            TEST_PHYSICAL_BASE + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            HandlerPhysical),
        Rc95LdrSuccess);
    if (ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 8u) !=
            0x00CF9A000000FFFFULL ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 16u) !=
            0x00CF92000000FFFFULL) {
        fprintf(stderr, "descriptor image: flat 32-bit GDT descriptors mismatch\n");
        ++Failures;
    }
    if (ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 24u) !=
            0x00AF9A000000FFFFULL ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 32u) !=
            0x00CF92000000FFFFULL ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 40u) !=
            (0x00009A000000FFFFULL | ((TEST_PHYSICAL_BASE & 0xFFFFFFULL) << 16)) ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 48u) !=
            (0x000092000000FFFFULL | ((TEST_PHYSICAL_BASE & 0xFFFFFFULL) << 16))) {
        /* CODE16/DATA16 are based at the workspace (RT64 uses image-relative
         * 16-bit offsets) with a 64 KiB byte-granular limit (SDM 9.9.2). */
        fprintf(stderr, "descriptor image: 64-bit/data/16-bit GDT descriptors mismatch\n");
        ++Failures;
    }
    if (ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET) != 0 ||
        RC95LDR_BIOS_AMD64_SEL_CODE32 != 1u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_DATA32 != 2u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_CODE64 != 3u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_DATA64 != 4u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_CODE16 != 5u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_DATA16 != 6u * 8u ||
        RC95LDR_BIOS_AMD64_SEL_DATA16 >=
            RC95LDR_BIOS_AMD64_DESC_GDT_SIZE) {
        fprintf(stderr, "descriptor image: null GDT entry or selector ABI mismatch\n");
        ++Failures;
    }
    for (Vector = 7; Vector < RC95LDR_BIOS_AMD64_DESC_GDT_ENTRIES; ++Vector) {
        if (ReadLe64((const uint8_t *)&DescriptorImage +
                RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + Vector * 8u) != 0) {
            fprintf(stderr, "descriptor image: unexpected GDT entry %u\n",
                (unsigned)Vector);
            ++Failures;
            break;
        }
    }

    if (ReadLe16((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET) !=
            RC95LDR_BIOS_AMD64_DESC_GDT_SIZE - 1u ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET + 2u) !=
            TEST_PHYSICAL_BASE + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET ||
        ReadLe16((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET) !=
            RC95LDR_BIOS_AMD64_DESC_IDT_SIZE - 1u ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET + 2u) !=
            TEST_PHYSICAL_BASE + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET +
                RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET) {
        fprintf(stderr, "descriptor image: GDTR/IDTR pseudo-descriptors mismatch\n");
        ++Failures;
    }

    for (Vector = 0; Vector < RC95LDR_BIOS_AMD64_DESC_IDT_ENTRIES; ++Vector) {
        const uint8_t *Gate = (const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET +
            Vector * RC95LDR_BIOS_AMD64_DESC_IDT_ENTRY_SIZE;
        if (Gate[0] != (uint8_t)HandlerPhysical ||
            Gate[1] != (uint8_t)(HandlerPhysical >> 8) ||
            Gate[2] != RC95LDR_BIOS_AMD64_SEL_CODE32 ||
            Gate[3] != 0 || Gate[4] != 0 ||
            Gate[5] != RC95LDR_BIOS_AMD64_IDT_GATE_INTERRUPT32 ||
            Gate[6] != (uint8_t)(HandlerPhysical >> 16) ||
            Gate[7] != 0) {
            fprintf(stderr, "descriptor image: IDT vector %u mismatch\n",
                (unsigned)Vector);
            ++Failures;
            break;
        }
    }
    if (sizeof(DescriptorImage) != RC95LDR_BIOS_AMD64_DESC_IMAGE_SIZE) {
        fprintf(stderr, "descriptor image: structure size mismatch\n");
        ++Failures;
    }
    /*
     * The descriptor builder must enforce the same complete-workspace
     * low-memory bounds as allocation and packet preparation.
     */
    HandlerPhysical = UINT64_C(0x20000) +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET;
    Failures += ExpectStatus("accept descriptor at minimum workspace base",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            UINT64_C(0x20000) + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            HandlerPhysical),
        Rc95LdrSuccess);

    HandlerPhysical = UINT64_C(0x98000) +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET;
    Failures += ExpectStatus("accept descriptor at maximum workspace base",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            UINT64_C(0x98000) + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            HandlerPhysical),
        Rc95LdrSuccess);

    /* The 16-bit descriptors encode the workspace base across split fields;
     * the highest legal base exercises base[23:16]. */
    if (ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 40u) !=
            0x00009A098000FFFFULL ||
        ReadLe64((const uint8_t *)&DescriptorImage +
            RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET + 48u) !=
            0x000092098000FFFFULL) {
        fprintf(stderr, "descriptor image: base 0x98000 16-bit split mismatch\n");
        ++Failures;
    }

    memset(&DescriptorImage, 0xA7, sizeof(DescriptorImage));
    memcpy(&DescriptorSnapshot, &DescriptorImage, sizeof(DescriptorImage));
    Failures += ExpectStatus("reject descriptor below workspace window",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
                RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET),
        Rc95LdrInvalidParameter);
    if (memcmp(&DescriptorImage, &DescriptorSnapshot,
            sizeof(DescriptorImage)) != 0) {
        fprintf(stderr, "low descriptor rejection modified output image\n");
        ++Failures;
    }

    Failures += ExpectStatus("reject descriptor above workspace window",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            UINT64_C(0xA0000) + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            UINT64_C(0xA0000) + RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
                RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET),
        Rc95LdrInvalidParameter);
    if (memcmp(&DescriptorImage, &DescriptorSnapshot,
            sizeof(DescriptorImage)) != 0) {
        fprintf(stderr, "high descriptor rejection modified output image\\n");
        ++Failures;
    }

    /* Rejected descriptor builds must not partially overwrite the image. */
    HandlerPhysical = TEST_PHYSICAL_BASE +
        RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
        RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET;
    memset(&DescriptorImage, 0xA7, sizeof(DescriptorImage));
    memcpy(&DescriptorSnapshot, &DescriptorImage, sizeof(DescriptorImage));
    Failures += ExpectStatus("reject unrelated descriptor handler",
        Rc95LdrBiosAmd64BuildDescriptorImage(
            &DescriptorImage,
            TEST_PHYSICAL_BASE + RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET,
            HandlerPhysical + 1u),
        Rc95LdrInvalidParameter);
    if (memcmp(&DescriptorImage, &DescriptorSnapshot,
            sizeof(DescriptorImage)) != 0) {
        fprintf(stderr, "rejected descriptor build modified output image\n");
        ++Failures;
    }

    /* Fixed entry/return ABI offsets are not caller-selectable. */
    BuildTestImage(Source);
    WriteLe32(Source + 20u, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET + 1u);
    ImageSize = 0xA55Au;
    Failures += ExpectStatus("reject noncanonical transition return offset",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE, &ImageSize),
        Rc95LdrInvalidImage);
    if (ImageSize != 0xA55Au) {
        fprintf(stderr, "invalid image changed the output size\n");
        ++Failures;
    }

    BuildTestImage(Source);
    Failures += ExpectStatus("reject unaligned transition physical base",
        Rc95LdrBiosAmd64ValidateTransitionImage(
            Source, sizeof(Source), TEST_PHYSICAL_BASE + 1u, &ImageSize),
        Rc95LdrInvalidParameter);

    /*
     * A malformed relocation must be rejected before either destination bytes
     * or the caller's output-size value are changed.
     */
    BuildTestImage(Source);
    WriteLe32(Source + TEST_RELOCATION_OFFSET + 4u, 0xFFFFFFFFu);
    memset(Destination, 0x5A, sizeof(Destination));
    memcpy(Snapshot, Destination, sizeof(Snapshot));
    RelocatedSize = 0x1234u;
    Failures += ExpectStatus("malformed relocation is rejected atomically",
        Rc95LdrBiosAmd64RelocateTransitionImage(
            Source, sizeof(Source), Destination, sizeof(Destination),
            TEST_PHYSICAL_BASE, &RelocatedSize),
        Rc95LdrInvalidImage);
    if (memcmp(Destination, Snapshot, sizeof(Snapshot)) != 0 ||
        RelocatedSize != 0x1234u) {
        fprintf(stderr,
            "failed relocation modified destination or output size\n");
        ++Failures;
    }

    /*
     * A relocation patch may not alias its own relocation table. This also
     * exercises the validator through the public relocation entry point.
     */
    BuildTestImage(Source);
    WriteLe32(Source + TEST_RELOCATION_OFFSET, TEST_RELOCATION_OFFSET);
    memset(Destination, 0xC3, sizeof(Destination));
    memcpy(Snapshot, Destination, sizeof(Snapshot));
    RelocatedSize = 0x5678u;
    Failures += ExpectStatus("relocation table overlap is rejected atomically",
        Rc95LdrBiosAmd64RelocateTransitionImage(
            Source, sizeof(Source), Destination, sizeof(Destination),
            TEST_PHYSICAL_BASE, &RelocatedSize),
        Rc95LdrInvalidImage);
    if (memcmp(Destination, Snapshot, sizeof(Snapshot)) != 0 ||
        RelocatedSize != 0x5678u) {
        fprintf(stderr,
            "overlapping relocation modified destination or output size\n");
        ++Failures;
    }

    /* A save image is not restorable until all capture groups completed. */
    memset(&CpuState, 0, sizeof(CpuState));
    Failures += ExpectStatus("null CPU state",
        Rc95LdrBiosAmd64ValidateCpuState(NULL),
        Rc95LdrInvalidParameter);
    Failures += ExpectStatus("reject incomplete CPU state",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;
    CpuState.Rip = UINT64_C(0xFFFF800000001000);
    CpuState.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP] =
        UINT64_C(0xFFFF800000002000);
    CpuState.Rflags = UINT64_C(0x2);
    CpuState.Cr0 = UINT64_C(0x80000001); /* PE | PG */
    CpuState.Cr4 = UINT64_C(0x220);      /* PAE | OSFXSR */
    CpuState.Efer = UINT64_C(0xD00);     /* LME | LMA | NXE */
    Failures += ExpectStatus("accept complete long-mode CPU state with NXE",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);

    /*
     * Each capture group is independently required before the state image
     * can be consumed by a restore path. Pin every bit of the completion
     * bitmap, not just the all-zero and unknown-bit cases.
     */
    {
        uint32_t CaptureBit;
        for (CaptureBit = 1u; CaptureBit <=
                RC95LDR_BIOS_AMD64_STATE_CAPTURE_PLATFORM;
             CaptureBit <<= 1) {
            CpuState.Flags &= ~CaptureBit;
            Failures += ExpectStatus("reject CPU state missing capture group",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Flags |= CaptureBit;
        }
    }

    /*
     * Reserved bytes/words are part of the fixed 256-byte capture ABI.
     * Reject each independently so padding cannot silently become state.
     */
    CpuState.Reserved0 = 1u;
    Failures += ExpectStatus("reject nonzero CPU-state Reserved0",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Reserved0 = 0u;
    CpuState.Reserved1 = 1u;
    Failures += ExpectStatus("reject nonzero CPU-state Reserved1",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Reserved1 = 0u;
    CpuState.Reserved2 = 1u;
    Failures += ExpectStatus("reject nonzero CPU-state Reserved2",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Reserved2 = 0u;

    /*
     * CR3 low bits are mode-dependent: PWT/PCD (3/4) are valid without
     * PCIDE, while bits 0..2 and 5..11 must be zero. With PCIDE, bits
     * 11..0 are the process-context identifier and are all permitted.
     */
    CpuState.Cr3 = UINT64_C(0x18); /* PWT | PCD */
    Failures += ExpectStatus("accept CR3 PWT/PCD without PCIDE",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    {
        uint32_t Cr3Bit;
        for (Cr3Bit = 0; Cr3Bit < 12u; ++Cr3Bit) {
            uint64_t Bit = UINT64_C(1) << Cr3Bit;
            if (Cr3Bit == 3u || Cr3Bit == 4u)
                continue;
            CpuState.Cr3 = Bit;
            Failures += ExpectStatus("reject reserved CR3 low bit without PCIDE",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
        }
    }
    CpuState.Cr4 |= UINT64_C(1) << 17; /* PCIDE */
    CpuState.Cr3 = UINT64_C(0xABC); /* PCID bits 11:0 */
    Failures += ExpectStatus("accept CR3 PCID with PCIDE",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    /*
     * PCIDE makes the complete low twelve CR3 bits a PCID. Exhaustively
     * validate the identifier space so no individual identifier bit is
     * accidentally treated as reserved by a future preflight change.
     */
    {
        uint32_t Pcid;
        for (Pcid = 0; Pcid <= 0xFFFu; ++Pcid) {
            CpuState.Cr3 = Pcid;
            Failures += ExpectStatus("accept every CR3 PCID with PCIDE",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrSuccess);
        }
    }
    CpuState.Cr4 &= ~(UINT64_C(1) << 17);
    CpuState.Cr3 = 0;

    /*
     * Exercise every control-state prerequisite independently. These are
     * preflight invariants for the later privileged restore path, not merely
     * capture-format checks.
     */
    {
        static const uint64_t InvalidCr0Bits[] = {
            UINT64_C(1),             /* PE */
            UINT64_C(1) << 31,       /* PG */
            UINT64_C(1) << 2,        /* EM */
            UINT64_C(1) << 3         /* TS */
        };
        static const uint64_t RequiredCr4Bits[] = {
            UINT64_C(1) << 5,        /* PAE */
            UINT64_C(1) << 9         /* OSFXSR */
        };
        static const uint64_t RequiredEferBits[] = {
            UINT64_C(1) << 8,        /* LME */
            UINT64_C(1) << 10,       /* LMA */
            UINT64_C(1) << 11        /* NXE */
        };
        size_t StateBit;

        for (StateBit = 0;
             StateBit < sizeof(InvalidCr0Bits) / sizeof(InvalidCr0Bits[0]);
             ++StateBit) {
            uint64_t Saved = CpuState.Cr0;
            CpuState.Cr0 ^= InvalidCr0Bits[StateBit];
            Failures += ExpectStatus("reject invalid CR0 transition state",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Cr0 = Saved;
        }

        for (StateBit = 0;
             StateBit < sizeof(RequiredCr4Bits) / sizeof(RequiredCr4Bits[0]);
             ++StateBit) {
            uint64_t Saved = CpuState.Cr4;
            CpuState.Cr4 &= ~RequiredCr4Bits[StateBit];
            Failures += ExpectStatus("reject missing CR4 transition prerequisite",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Cr4 = Saved;
        }

        for (StateBit = 0;
             StateBit < sizeof(RequiredEferBits) / sizeof(RequiredEferBits[0]);
             ++StateBit) {
            uint64_t Saved = CpuState.Efer;
            CpuState.Efer &= ~RequiredEferBits[StateBit];
            Failures += ExpectStatus("reject missing EFER transition prerequisite",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Efer = Saved;
        }
    }

    /*
     * GDTR and IDTR limits are inclusive. A canonical base is not sufficient
     * if the described byte range crosses the canonical-address boundary.
     */

    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0x00007FFFFFFFFFE0));
    WriteLe16(CpuState.Gdtr, 0x001Fu);
    Failures += ExpectStatus("accept GDT ending at 48-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));

    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0x00007FFFFFFFFFF0));
    WriteLe16(CpuState.Gdtr, 0x0020u);
    Failures += ExpectStatus("reject GDT range crossing 48-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));

    WriteLe64(CpuState.Idtr + 2u, UINT64_C(0x00007FFFFFFFFFF0));
    WriteLe16(CpuState.Idtr, 0x0020u);
    Failures += ExpectStatus("reject IDT range crossing 48-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    memset(CpuState.Idtr, 0, sizeof(CpuState.Idtr));

    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0xFFFFFFFFFFFFFFF0));
    WriteLe16(CpuState.Gdtr, 0x0020u);
    Failures += ExpectStatus("reject GDT range wrapping address space",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));

    CpuState.Cr4 |= UINT64_C(1) << 12; /* Five-level canonical boundary. */
    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0x00FFFFFFFFFFFFE0));
    WriteLe16(CpuState.Gdtr, 0x001Fu);
    Failures += ExpectStatus("accept GDT ending at 57-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));
    WriteLe64(CpuState.Idtr + 2u, UINT64_C(0x00FFFFFFFFFFFFF0));
    WriteLe16(CpuState.Idtr, 0x0020u);
    Failures += ExpectStatus("reject IDT range crossing 57-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    memset(CpuState.Idtr, 0, sizeof(CpuState.Idtr));

    WriteLe64(CpuState.Idtr + 2u, UINT64_C(0x00FFFFFFFFFFFFE0));
    WriteLe16(CpuState.Idtr, 0x001Fu);
    Failures += ExpectStatus("accept IDT ending at 57-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    memset(CpuState.Idtr, 0, sizeof(CpuState.Idtr));

    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0x00FFFFFFFFFFFFF0));
    WriteLe16(CpuState.Gdtr, 0x0020u);
    Failures += ExpectStatus("reject GDT range crossing 57-bit canonical boundary",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));

    /* The upper canonical half extends through UINT64_MAX for LA57. */
    WriteLe64(CpuState.Gdtr + 2u, UINT64_C(0xFFFFFFFFFFFFFFE0));
    WriteLe16(CpuState.Gdtr, 0x001Fu);
    Failures += ExpectStatus("accept GDT ending at top of 57-bit upper canonical range",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    memset(CpuState.Gdtr, 0, sizeof(CpuState.Gdtr));

    WriteLe64(CpuState.Idtr + 2u, UINT64_C(0xFFFFFFFFFFFFFFE0));
    WriteLe16(CpuState.Idtr, 0x001Fu);
    Failures += ExpectStatus("accept IDT ending at top of 57-bit upper canonical range",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    memset(CpuState.Idtr, 0, sizeof(CpuState.Idtr));
    CpuState.Cr4 &= ~(UINT64_C(1) << 12);
    CpuState.Efer &= ~UINT64_C(0x800);    /* Clear NXE. */
    Failures += ExpectStatus("reject return state without NXE",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Efer |= UINT64_C(0x800);
    CpuState.Reserved1 = 1;
    Failures += ExpectStatus("reject CPU state with reserved bits",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Reserved1 = 0;
    CpuState.Flags |= 0x80000000u;
    Failures += ExpectStatus("reject CPU state with unknown capture flags",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;
    CpuState.Cr4 &= ~UINT64_C(0x20);
    Failures += ExpectStatus("reject return state without PAE",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Cr4 |= UINT64_C(0x20);
    CpuState.Rip = UINT64_C(0x0100000000000000);
    Failures += ExpectStatus("reject non-canonical return RIP",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Rip = UINT64_C(0x0000800000000000);
    Failures += ExpectStatus("reject 48-bit non-canonical return RIP",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Rip = UINT64_C(0xFFFF800000001000);
    /*
     * Every address the transition will reload or dereference must obey
     * the active canonical width, not just RIP. Exercise the stack and all
     * three FS/GS base MSRs independently so a future validator regression
     * cannot leave a non-canonical base for the restore sequence.
     */
    {
        uint64_t *CanonicalFields[] = {
            &CpuState.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP],
            &CpuState.FsBase,
            &CpuState.GsBase,
            &CpuState.KernelGsBase
        };
        static const char *CanonicalNames[] = {
            "reject non-canonical saved RSP",
            "reject non-canonical FS base",
            "reject non-canonical GS base",
            "reject non-canonical KernelGS base"
        };
        size_t CanonicalIndex;
        for (CanonicalIndex = 0;
             CanonicalIndex < sizeof(CanonicalFields) /
                 sizeof(CanonicalFields[0]);
             ++CanonicalIndex) {
            uint64_t SavedAddress = *CanonicalFields[CanonicalIndex];
            *CanonicalFields[CanonicalIndex] =
                UINT64_C(0x0000800000000000);
            Failures += ExpectStatus(CanonicalNames[CanonicalIndex],
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            *CanonicalFields[CanonicalIndex] = SavedAddress;
        }
    }
    CpuState.Cr4 |= UINT64_C(1) << 12; /* LA57 */
    CpuState.Rip = UINT64_C(0x0001000000000000);
    Failures += ExpectStatus("accept five-level canonical return RIP",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);
    /*
     * Addresses above the 48-bit boundary are valid in the lower 57-bit
     * canonical half. Confirm the LA57 rule applies consistently to every
     * restored stack/base address, rather than only to the continuation RIP.
     */
    {
        uint64_t *CanonicalFields[] = {
            &CpuState.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP],
            &CpuState.FsBase,
            &CpuState.GsBase,
            &CpuState.KernelGsBase
        };
        static const char *CanonicalNames[] = {
            "accept five-level canonical saved RSP",
            "accept five-level canonical FS base",
            "accept five-level canonical GS base",
            "accept five-level canonical KernelGS base"
        };
        size_t CanonicalIndex;
        for (CanonicalIndex = 0;
             CanonicalIndex < sizeof(CanonicalFields) /
                 sizeof(CanonicalFields[0]);
             ++CanonicalIndex) {
            uint64_t SavedAddress = *CanonicalFields[CanonicalIndex];
            *CanonicalFields[CanonicalIndex] =
                UINT64_C(0x0001000000000000);
            Failures += ExpectStatus(CanonicalNames[CanonicalIndex],
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrSuccess);
            *CanonicalFields[CanonicalIndex] = SavedAddress;
        }
    }
    /* The upper canonical half must be accepted under LA57 as well. */
    {
        uint64_t *CanonicalFields[] = {
            &CpuState.Rip,
            &CpuState.Gpr[RC95LDR_BIOS_AMD64_GPR_RSP],
            &CpuState.FsBase,
            &CpuState.GsBase,
            &CpuState.KernelGsBase
        };
        static const char *CanonicalNames[] = {
            "accept five-level upper-canonical RIP",
            "accept five-level upper-canonical saved RSP",
            "accept five-level upper-canonical FS base",
            "accept five-level upper-canonical GS base",
            "accept five-level upper-canonical KernelGS base"
        };
        size_t CanonicalIndex;
        for (CanonicalIndex = 0;
             CanonicalIndex < sizeof(CanonicalFields) /
                 sizeof(CanonicalFields[0]);
             ++CanonicalIndex) {
            uint64_t SavedAddress = *CanonicalFields[CanonicalIndex];
            *CanonicalFields[CanonicalIndex] =
                UINT64_C(0xFF00000000000000);
            Failures += ExpectStatus(CanonicalNames[CanonicalIndex],
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrSuccess);
            *CanonicalFields[CanonicalIndex] = SavedAddress;
        }
    }
    CpuState.Cr4 &= ~(UINT64_C(1) << 12);
    CpuState.Rip = UINT64_C(0xFFFF800000001000);
    CpuState.Rflags |= UINT64_C(1) << 17;
    Failures += ExpectStatus("reject virtual-8086 return flags",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrCorruptData);
    CpuState.Rflags &= ~(UINT64_C(1) << 17);
    /*
     * RFLAGS bit 1 is architecturally fixed to one. Bits 3, 5, 15 and
     * 22..63 are reserved for this restore contract; test every bit rather
     * than a representative sample so the validator's full mask is pinned.
     */
    {
        static const uint8_t ReservedLowBits[] = { 3u, 5u, 15u };
        size_t RflagsIndex;
        uint32_t ReservedBit;

        CpuState.Rflags &= ~(UINT64_C(1) << 1);
        Failures += ExpectStatus("reject missing fixed RFLAGS bit 1",
            Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
            Rc95LdrCorruptData);
        CpuState.Rflags |= UINT64_C(1) << 1;

        for (RflagsIndex = 0;
             RflagsIndex < sizeof(ReservedLowBits) /
                 sizeof(ReservedLowBits[0]);
             ++RflagsIndex) {
            uint64_t ReservedMask =
                UINT64_C(1) << ReservedLowBits[RflagsIndex];

            CpuState.Rflags |= ReservedMask;
            Failures += ExpectStatus("reject reserved low RFLAGS bit",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Rflags &= ~ReservedMask;
        }

        for (ReservedBit = 22u; ReservedBit < 64u; ++ReservedBit) {
            uint64_t ReservedMask = UINT64_C(1) << ReservedBit;

            CpuState.Rflags |= ReservedMask;
            Failures += ExpectStatus("reject every reserved high RFLAGS bit",
                Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
                Rc95LdrCorruptData);
            CpuState.Rflags &= ~ReservedMask;
        }
    }
    Failures += ExpectStatus("accept restored architectural RFLAGS",
        Rc95LdrBiosAmd64ValidateCpuState(&CpuState),
        Rc95LdrSuccess);

    /* Invalid phase words and non-sequential progress must be rejected. */
    {
        uint32_t Phase;

        Failures += ExpectStatus("reject null phase pointer",
            Rc95LdrBiosAmd64AdvancePhase(
                NULL, RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED),
            Rc95LdrInvalidParameter);

        Phase = 0x7FFFFFFFu;
        Failures += ExpectStatus("reject unknown current phase",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED),
            Rc95LdrInvalidParameter);
        if (Phase != 0x7FFFFFFFu) {
            fprintf(stderr, "invalid current phase was modified\n");
            ++Failures;
        }

        Phase = RC95LDR_BIOS_AMD64_PHASE_PREPARED;
        Failures += ExpectStatus("reject unknown next phase",
            Rc95LdrBiosAmd64AdvancePhase(&Phase, 7u),
            Rc95LdrInvalidParameter);
        Failures += ExpectStatus("reject skipped transition phase",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY),
            Rc95LdrCorruptData);
        if (Phase != RC95LDR_BIOS_AMD64_PHASE_PREPARED) {
            fprintf(stderr, "rejected phase progression changed phase word\n");
            ++Failures;
        }

        Phase = RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED;
        Failures += ExpectStatus("reject backwards transition phase",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_PREPARED),
            Rc95LdrCorruptData);
        if (Phase != RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED) {
            fprintf(stderr, "backwards phase update changed phase word\n");
            ++Failures;
        }
    }

    /* Transition diagnostics advance monotonically; FAILED is terminal. */
    {
        uint32_t Phase = RC95LDR_BIOS_AMD64_PHASE_PREPARED;
        Failures += ExpectStatus("reject failure before state capture",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_FAILED),
            Rc95LdrCorruptData);
        if (Phase != RC95LDR_BIOS_AMD64_PHASE_PREPARED) {
            fprintf(stderr, "rejected phase update changed the phase word\\n");
            ++Failures;
        }
        Failures += ExpectStatus("advance to state saved",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED),
            Rc95LdrSuccess);
        Failures += ExpectStatus("record failure after state capture",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_FAILED),
            Rc95LdrSuccess);
        Failures += ExpectStatus("reject transition out of failed phase",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY),
            Rc95LdrInvalidParameter);
        if (Phase != RC95LDR_BIOS_AMD64_PHASE_FAILED) {
            fprintf(stderr, "terminal failed phase was modified\\n");
            ++Failures;
        }
    }
    {
        uint32_t Phase = RC95LDR_BIOS_AMD64_PHASE_PREPARED;
        uint32_t Next;
        for (Next = RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED;
             Next <= RC95LDR_BIOS_AMD64_PHASE_RESTORED; ++Next) {
            Failures += ExpectStatus("advance sequential transition phase",
                Rc95LdrBiosAmd64AdvancePhase(&Phase, Next), Rc95LdrSuccess);
        }
        Failures += ExpectStatus("reject failure after restored state",
            Rc95LdrBiosAmd64AdvancePhase(
                &Phase, RC95LDR_BIOS_AMD64_PHASE_FAILED),
            Rc95LdrCorruptData);
    }

    /*
     * Workspace placement chooses the highest available conventional-memory
     * extent and walks below an existing reservation without overlapping it.
     */
    memset(&FirmwareRange, 0, sizeof(FirmwareRange));
    memset(&Reservations, 0, sizeof(Reservations));
    FirmwareRange.Kind = Rc95LdrFirmwareMemoryAvailable;
    FirmwareRange.Base = 0x10000u;
    FirmwareRange.Length = 0x80000u;
    Failures += ExpectStatus("find highest available workspace",
        Rc95LdrBiosAmd64FindWorkspace(
            &FirmwareRange, 1u, &Reservations, &WorkspacePhysical),
        Rc95LdrSuccess);
    if (WorkspacePhysical != 0x88000u) {
        fprintf(stderr, "workspace placement: expected 0x88000, got 0x%llx\n",
            (unsigned long long)WorkspacePhysical);
        ++Failures;
    }

    Reservations.Count = 1u;
    Reservations.Entries[0].Base = 0x88000u;
    Reservations.Entries[0].Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Reservations.Entries[0].MemoryType = LoaderMemoryData;
    Failures += ExpectStatus("find workspace below existing reservation",
        Rc95LdrBiosAmd64FindWorkspace(
            &FirmwareRange, 1u, &Reservations, &WorkspacePhysical),
        Rc95LdrSuccess);
    if (WorkspacePhysical != 0x80000u) {
        fprintf(stderr, "reserved workspace was not skipped; got 0x%llx\n",
            (unsigned long long)WorkspacePhysical);
        ++Failures;
    }

    memset(&Reservations, 0, sizeof(Reservations));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = 0x88000u;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = Source;
    Failures += ExpectStatus("reserve available workspace",
        Rc95LdrBiosAmd64ReserveWorkspace(
            &Workspace, &FirmwareRange, 1u, &Reservations),
        Rc95LdrSuccess);
    if (Reservations.Count != 1u ||
        Reservations.Entries[0].Base != Workspace.PhysicalBase ||
        Reservations.Entries[0].Length != Workspace.Length ||
        Reservations.Entries[0].MemoryType != LoaderMemoryData) {
        fprintf(stderr, "workspace reservation was not published correctly\n");
        ++Failures;
    }
    Failures += ExpectStatus("workspace reservation is idempotent",
        Rc95LdrBiosAmd64ReserveWorkspace(
            &Workspace, &FirmwareRange, 1u, &Reservations),
        Rc95LdrSuccess);
    if (Reservations.Count != 1u) {
        fprintf(stderr, "idempotent workspace reservation duplicated the entry\n");
        ++Failures;
    }

    if (Failures != 0)
        return 1;
    puts("AMD64 transition image, packet, descriptor, and workspace tests passed");
    return 0;
}
