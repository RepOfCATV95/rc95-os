#include "rc95ldrbiosamd64bridge.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PAGE_SIZE 4096u
#define PAGE_COUNT (RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH / PAGE_SIZE)
#define NODE_COUNT 64u
#define PT_PRESENT 0x001ULL
#define PT_WRITE   0x002ULL
#define PT_USER    0x004ULL
#define PT_LARGE   0x080ULL
#define PT_NX      (1ULL << 63)
#define CR0_PE     (1ULL << 0)
#define CR0_PG     (1ULL << 31)
#define CR4_PAE    (1ULL << 5)
#define CR4_LA57   (1ULL << 12)
#define CR4_PCIDE  (1ULL << 17)
#define EFER_LMA   (1ULL << 10)
#define EFER_NXE   (1ULL << 11)

#if defined(_MSC_VER)
__declspec(align(4096)) static uint8_t WorkspaceMemory[RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH];
#else
static uint8_t WorkspaceMemory[RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH]
    __attribute__((aligned(4096)));
#endif

typedef struct _PT_NODE {
    uint64_t Physical;
    uint64_t Entries[512];
    int Used;
} PT_NODE;

typedef struct _PT_FIXTURE {
    PT_NODE Nodes[NODE_COUNT];
    uint64_t NextPhysical;
    unsigned MapCount;
    unsigned UnmapCount;
    unsigned FailMapAt;
} PT_FIXTURE;

static PT_NODE *
FindNode(PT_FIXTURE *Fixture, uint64_t Physical)
{
    unsigned Index;
    for (Index = 0; Index < NODE_COUNT; ++Index) {
        if (Fixture->Nodes[Index].Used &&
            Fixture->Nodes[Index].Physical == Physical)
            return &Fixture->Nodes[Index];
    }
    return NULL;
}

static PT_NODE *
CreateNode(PT_FIXTURE *Fixture)
{
    unsigned Index;
    for (Index = 0; Index < NODE_COUNT; ++Index) {
        if (!Fixture->Nodes[Index].Used) {
            PT_NODE *Node = &Fixture->Nodes[Index];
            memset(Node, 0, sizeof(*Node));
            Node->Used = 1;
            Node->Physical = Fixture->NextPhysical;
            Fixture->NextPhysical += PAGE_SIZE;
            return Node;
        }
    }
    return NULL;
}

static RC95LDR_STATUS
MapPage(void *Context, uint64_t Physical, const uint64_t **Entries)
{
    PT_FIXTURE *Fixture = (PT_FIXTURE *)Context;
    PT_NODE *Node = FindNode(Fixture, Physical);
    ++Fixture->MapCount;
    if (Fixture->FailMapAt && Fixture->MapCount == Fixture->FailMapAt)
        return Rc95LdrOutOfBounds;
    if (!Node)
        return Rc95LdrOutOfBounds;
    *Entries = Node->Entries;
    return Rc95LdrSuccess;
}

static void
UnmapPage(void *Context, const uint64_t *Entries)
{
    PT_FIXTURE *Fixture = (PT_FIXTURE *)Context;
    (void)Entries;
    ++Fixture->UnmapCount;
}

static int
MapVirtualPage(PT_FIXTURE *Fixture, PT_NODE *Root,
    uint64_t Virtual, uint64_t Physical, unsigned Levels,
    int Writable, int Executable)
{
    unsigned Level;
    PT_NODE *Node = Root;

    for (Level = Levels; Level > 1; --Level) {
        unsigned Shift = 12u + 9u * (Level - 1u);
        unsigned Index = (unsigned)((Virtual >> Shift) & 0x1FFu);
        uint64_t ChildPhysical = Node->Entries[Index] & ~0xFFFULL;
        PT_NODE *Child;

        if (!(Node->Entries[Index] & PT_PRESENT)) {
            Child = CreateNode(Fixture);
            if (!Child)
                return 0;
            Node->Entries[Index] = Child->Physical | PT_PRESENT | PT_WRITE;
        } else {
            Child = FindNode(Fixture, ChildPhysical);
            if (!Child)
                return 0;
        }
        Node = Child;
    }

    {
        unsigned Index = (unsigned)((Virtual >> 12) & 0x1FFu);
        Node->Entries[Index] = (Physical & ~0xFFFULL) | PT_PRESENT;
        if (Writable)
            Node->Entries[Index] |= PT_WRITE;
        if (!Executable)
            Node->Entries[Index] |= PT_NX;
    }
    return 1;
}

/* Install a 2-MiB leaf mapping for the 2-MiB region containing Virtual. */
static int
MapVirtualLarge2M(PT_FIXTURE *Fixture, PT_NODE *Root,
    uint64_t Virtual, uint64_t Physical, unsigned Levels,
    int Writable, int Executable)
{
    unsigned Level;
    PT_NODE *Node = Root;

    for (Level = Levels; Level > 2u; --Level) {
        unsigned Shift = 12u + 9u * (Level - 1u);
        unsigned Index = (unsigned)((Virtual >> Shift) & 0x1FFu);
        uint64_t ChildPhysical = Node->Entries[Index] & ~0xFFFULL;
        PT_NODE *Child;

        if (!(Node->Entries[Index] & PT_PRESENT)) {
            Child = CreateNode(Fixture);
            if (!Child)
                return 0;
            Node->Entries[Index] = Child->Physical | PT_PRESENT | PT_WRITE;
        } else {
            Child = FindNode(Fixture, ChildPhysical);
            if (!Child)
                return 0;
        }
        Node = Child;
    }

    {
        unsigned Index = (unsigned)((Virtual >> 21) & 0x1FFu);
        Node->Entries[Index] = (Physical & ~0x1FFFFFULL) |
            PT_PRESENT | 0x080ULL;
        if (Writable)
            Node->Entries[Index] |= PT_WRITE;
        if (!Executable)
            Node->Entries[Index] |= PT_NX;
    }
    return 1;
}

static int
InitializeFixture(PT_FIXTURE *Fixture,
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging,
    RC95LDR_BIOS_AMD64_WORKSPACE *Workspace,
    unsigned Levels)
{
    PT_NODE *Root;
    uint64_t Virtual = (uint64_t)(uintptr_t)WorkspaceMemory;
    uint64_t Physical = 0x30000u;
    unsigned Index;

    memset(Fixture, 0, sizeof(*Fixture));
    memset(Paging, 0, sizeof(*Paging));
    memset(Workspace, 0, sizeof(*Workspace));
    Fixture->NextPhysical = 0x100000u;
    Root = CreateNode(Fixture);
    if (!Root)
        return 0;

    for (Index = 0; Index < PAGE_COUNT; ++Index) {
        uint64_t PagePhysical = Physical + (uint64_t)Index * PAGE_SIZE;
        int IsExecutable = Index <
            (RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH +
             RC95LDR_BIOS_AMD64_ISLAND_LENGTH) / PAGE_SIZE;
        if (!MapVirtualPage(Fixture, Root, PagePhysical, PagePhysical,
                Levels, !IsExecutable, IsExecutable) ||
            !MapVirtualPage(Fixture, Root,
                Virtual + (uint64_t)Index * PAGE_SIZE, PagePhysical,
                Levels, !IsExecutable, IsExecutable))
            return 0;
    }

    Paging->Cr0 = CR0_PE | CR0_PG;
    Paging->Cr3 = Root->Physical;
    Paging->Cr4 = CR4_PAE | (Levels == 5u ? CR4_LA57 : 0u);
    Paging->Efer = EFER_LMA | EFER_NXE;
    Paging->PhysicalAddressBits = 48;
    Paging->VirtualAddressBits = Levels == 5u ? 57u : 48u;
    Paging->Context = Fixture;
    Paging->MapPage = MapPage;
    Paging->UnmapPage = UnmapPage;

    Workspace->StructureSize = sizeof(*Workspace);
    Workspace->Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace->PhysicalBase = Physical;
    Workspace->Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace->VirtualBase = WorkspaceMemory;
    return 1;
}

#define TEST_TRANSITION_IMAGE_SIZE 272u
#define TEST_RELOCATION_OFFSET 264u
#define TEST_RELOCATION_TARGET 40u

static void
WriteLe32(uint8_t *Bytes, uint32_t Value)
{
    Bytes[0] = (uint8_t)Value;
    Bytes[1] = (uint8_t)(Value >> 8);
    Bytes[2] = (uint8_t)(Value >> 16);
    Bytes[3] = (uint8_t)(Value >> 24);
}

static void
WriteLe64(uint8_t *Bytes, uint64_t Value)
{
    WriteLe32(Bytes, (uint32_t)Value);
    WriteLe32(Bytes + 4, (uint32_t)(Value >> 32));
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
BuildTransitionImage(uint8_t *Image)
{
    memset(Image, 0, TEST_TRANSITION_IMAGE_SIZE);
    WriteLe32(Image, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE);
    WriteLe32(Image + 4, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
    WriteLe32(Image + 8, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION);
    WriteLe32(Image + 12, TEST_TRANSITION_IMAGE_SIZE);
    WriteLe32(Image + 16, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    WriteLe32(Image + 20, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    WriteLe32(Image + 24, TEST_RELOCATION_OFFSET);
    WriteLe32(Image + 28, 1u);
    WriteLe64(Image + TEST_RELOCATION_TARGET, 64u);
    WriteLe32(Image + TEST_RELOCATION_OFFSET, TEST_RELOCATION_TARGET);
    WriteLe32(Image + TEST_RELOCATION_OFFSET + 4u,
        RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE);
}

static int
Expect(const char *Name, RC95LDR_STATUS Actual, RC95LDR_STATUS Expected)
{
    if (Actual == Expected)
        return 0;
    fprintf(stderr, "%s: expected %d, got %d\n",
        Name, (int)Expected, (int)Actual);
    return 1;
}

static int
TestTranslationCache(void)
{
    static PT_FIXTURE F;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT P;
    RC95LDR_BIOS_AMD64_WORKSPACE W;
    RC95LDR_BIOS_AMD64_TRANSLATION_CACHE C;
    PT_NODE *Root;
    unsigned N, I;
    int Failures = 0;
    const uint64_t B = 0x400000ULL;
    if (!InitializeFixture(&F, &P, &W, 4))
        return 1;
    Root = FindNode(&F, P.Cr3);
    memset(&C, 0, sizeof(C));
    if (!MapVirtualLarge2M(&F, Root, B, B, 4, 1, 0))
        return 1;
    N = F.MapCount;
    Failures += Expect("cold large leaf", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 0x200000, &C, 1), Rc95LdrSuccess);
    if (F.MapCount - N != 3) ++Failures;
    N = F.MapCount;
    Failures += Expect("warm partial leaf", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B + 4096, 4096, &C, 1), Rc95LdrSuccess);
    if (F.MapCount != N) ++Failures;
    Failures += Expect("cross unmapped boundary", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B + 0x1ff000, 8192, &C, 1), Rc95LdrInvalidImage);
    if (!MapVirtualLarge2M(&F, Root, B, B, 4, 0, 0))
        return 1;
    Failures += Expect("generation permission revocation", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 4096, &C, 2), Rc95LdrInvalidImage);
    if (!MapVirtualLarge2M(&F, Root, B, B + 0x200000, 4, 1, 0))
        return 1;
    Failures += Expect("generation nonidentity remap", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 4096, &C, 3), Rc95LdrInvalidImage);
    if (!MapVirtualLarge2M(&F, Root, B, B, 4, 1, 0))
        return 1;
    Failures += Expect("restore identity", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 4096, &C, 4), Rc95LdrSuccess);
    if (!MapVirtualLarge2M(&F, Root, B, B, 4, 0, 0))
        return 1;
    Failures += Expect("zero generation bypass", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 4096, &C, 0), Rc95LdrInvalidImage);
    Failures += Expect("resume old generation cannot reuse", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, B, 4096, &C, 4), Rc95LdrInvalidImage);
    for (I = 0; I < 65; ++I) {
        uint64_t A = 0x800000ULL + I * 4096ULL;
        if (!MapVirtualPage(&F, Root, A, A, 4, 1, 0))
            return 1;
        Failures += Expect("fill cache", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
            &P, A, 4096, &C, 5), Rc95LdrSuccess);
    }
    N = F.MapCount;
    Failures += Expect("evicted entry rewalk", Rc95LdrBiosAmd64ValidateCachedIdentityExtent(
        &P, 0x800000, 4096, &C, 5), Rc95LdrSuccess);
    if (F.MapCount == N || F.MapCount != F.UnmapCount) ++Failures;
    return Failures;
}

int
main(void)
{
    PT_FIXTURE Fixture;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    PT_NODE *Root;
    PT_NODE *Leaf;
    uint64_t Virtual;
    unsigned Levels;
    int Failures = 0;

    for (Levels = 4; Levels <= 5; ++Levels) {
        if (!InitializeFixture(&Fixture, &Paging, &Workspace, Levels)) {
            fprintf(stderr, "could not construct %u-level page tables\n", Levels);
            return 1;
        }

        Failures += Expect(Levels == 4 ? "four-level mappings" : "five-level mappings",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrSuccess);

        if (Fixture.MapCount != Fixture.UnmapCount) {
            fprintf(stderr, "page-table map/unmap imbalance\n");
            ++Failures;
        }

        /*
         * Inject MapPage failure at every callback boundary reached by a
         * successful walk. Failed callbacks transfer no ownership; all
         * earlier successful mappings must be unmapped exactly once.
         */
        {
            unsigned SuccessfulWalkStart = Fixture.MapCount;
            unsigned SuccessfulWalkMaps;
            unsigned FailureOffset;
            Failures += Expect("measure successful page-table walk",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrSuccess);
            SuccessfulWalkMaps = Fixture.MapCount - SuccessfulWalkStart;
            for (FailureOffset = 1; FailureOffset <= SuccessfulWalkMaps;
                 ++FailureOffset) {
                unsigned MapsBefore = Fixture.MapCount;
                unsigned UnmapsBefore = Fixture.UnmapCount;
                Fixture.FailMapAt = MapsBefore + FailureOffset;
                Failures += Expect("propagate page-table map failure at each depth",
                    Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                    Rc95LdrOutOfBounds);
                Fixture.FailMapAt = 0;
                if (Fixture.MapCount - MapsBefore != FailureOffset ||
                    Fixture.UnmapCount - UnmapsBefore != FailureOffset - 1u) {
                    fprintf(stderr,
                        "page-table map failure leaked or double-unmapped a mapping at callback %u\n",
                        FailureOffset);
                    ++Failures;
                }
                {
                    unsigned RecoveryMapsBefore = Fixture.MapCount;
                    unsigned RecoveryUnmapsBefore = Fixture.UnmapCount;
                    Failures += Expect("page-table validation recovers after injected failure",
                        Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                        Rc95LdrSuccess);
                    if (Fixture.MapCount - RecoveryMapsBefore != SuccessfulWalkMaps ||
                        Fixture.UnmapCount - RecoveryUnmapsBefore != SuccessfulWalkMaps) {
                        fprintf(stderr,
                            "page-table recovery did not release every successful mapping "
                            "after failure at callback %u\n", FailureOffset);
                        ++Failures;
                    }
                }
            }
        }

        /*
         * IA-32e paging cannot be active with CR0.PE clear. Reject an
         * impossible synthetic CPU context before walking its page tables.
         */
        Paging.Cr0 &= ~CR0_PE;
        Failures += Expect("reject long-mode paging with CR0.PE clear",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrInvalidParameter);
        Paging.Cr0 |= CR0_PE;

        /* CR3 low bits are flags only when their architectural mode permits. */
        Paging.Cr3 |= 1ULL << 5;
        Failures += Expect("reject reserved CR3 bit without PCIDE",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrInvalidParameter);
        Paging.Cr3 &= ~(1ULL << 5);

        Paging.Cr3 |= 1ULL;
        Failures += Expect("reject reserved low CR3 bit without PCIDE",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrInvalidParameter);
        Paging.Cr3 &= ~1ULL;

        Paging.Cr3 |= 0x18ULL;
        Failures += Expect("accept CR3 PWT/PCD without PCIDE",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrSuccess);
        Paging.Cr3 &= ~0x18ULL;

        Paging.Cr4 |= CR4_PCIDE;
        Paging.Cr3 |= 0xABCu;
        Failures += Expect("accept CR3 PCID when PCIDE is enabled",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrSuccess);
        Paging.Cr3 &= ~0xFFFULL;
        Paging.Cr4 &= ~CR4_PCIDE;

        Root = FindNode(&Fixture, Paging.Cr3);
        Virtual = (uint64_t)(uintptr_t)WorkspaceMemory;

        /*
         * PS is reserved in PML4E/PML5E entries. A malformed upper-level
         * large-page bit must be rejected before following its address as a
         * page-table pointer, for both four- and five-level paging.
         */
        {
            unsigned RootShift = 12u + 9u * (Levels - 1u);
            unsigned RootIndex =
                (unsigned)((Virtual >> RootShift) & 0x1FFu);
            uint64_t SavedEntry = Root->Entries[RootIndex];
            Root->Entries[RootIndex] |= PT_LARGE;
            Failures += Expect("reject upper-level reserved PS bit",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrCorruptData);
            Root->Entries[RootIndex] = SavedEntry;
        }

        /* Remove a data-page mapping in the long-mode alias. */
        {
            uint64_t Address = Virtual +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            PT_NODE *Node = Root;
            for (Level = Levels; Level > 1; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Node = FindNode(&Fixture, Node->Entries[Index] & ~0xFFFULL);
            }
            Node->Entries[(Address >> 12) & 0x1FFu] &= ~PT_PRESENT;
            Failures += Expect("reject missing virtual alias",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Node->Entries[(Address >> 12) & 0x1FFu] |= PT_PRESENT;
        }

        /* Make an island page NX through the low physical alias. */
        {
            uint64_t Address = Workspace.PhysicalBase;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_NX;
            Failures += Expect("reject non-executable island",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_NX;
        }

        /*
         * The transition executes at CPL0 and does not establish SMEP/SMAP
         * policy for user mappings. Require supervisor mappings at every
         * paging level for both aliases.
         */
        {
            uint64_t Address = Workspace.PhysicalBase;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf->Entries[Index] |= PT_USER;
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_USER;
            Failures += Expect("reject user low executable mapping",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_USER;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf->Entries[Index] &= ~PT_USER;
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
        }
        {
            uint64_t Address = Virtual;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf->Entries[Index] |= PT_USER;
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_USER;
            Failures += Expect("reject user virtual executable mapping",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_USER;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf->Entries[Index] &= ~PT_USER;
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
        }

        /* Executable transition pages must not be writable (W^X). */
        {
            uint64_t Address = Workspace.PhysicalBase;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_WRITE;
            Failures += Expect("reject writable low executable page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_WRITE;
        }

        {
            uint64_t Address = Virtual;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_WRITE;
            Failures += Expect("reject writable virtual executable page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_WRITE;
        }

        /* Remove the final low identity mapping; the real-mode alias is mandatory. */
        {
            uint64_t Address = Workspace.PhysicalBase +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_PRESENT;
            Failures += Expect("reject missing low identity alias",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_PRESENT;
        }

        /* The real-mode identity alias must also remain writable for data. */
        {
            uint64_t Address = Workspace.PhysicalBase +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_WRITE;
            Failures += Expect("reject read-only low identity data page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_WRITE;
        }

        /* Make a workspace data page read-only through its virtual alias. */
        {
            uint64_t Address = Virtual +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_WRITE;
            Failures += Expect("reject read-only data page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_WRITE;
        }

        /* Data pages must not be executable through either alias. */
        {
            uint64_t Address = Workspace.PhysicalBase +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_NX;
            Failures += Expect("reject executable low identity data page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_NX;
        }

        {
            uint64_t Address = Virtual +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Level;
            Leaf = Root;
            for (Level = Levels; Level > 1u; --Level) {
                unsigned Shift = 12u + 9u * (Level - 1u);
                unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
                Leaf = FindNode(&Fixture, Leaf->Entries[Index] & ~0xFFFULL);
            }
            Leaf->Entries[(Address >> 12) & 0x1FFu] &= ~PT_NX;
            Failures += Expect("reject executable virtual data page",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Leaf->Entries[(Address >> 12) & 0x1FFu] |= PT_NX;
        }

        /*
         * NX is cumulative across every paging level. Exercise upper-level
         * NX on the low alias and virtual alias, not only the final PTE.
         */
        {
            uint64_t Address = Workspace.PhysicalBase +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Shift = 12u + 9u * (Levels - 1u);
            unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
            Root->Entries[Index] |= PT_NX;
            Failures += Expect("reject inherited NX on low mapping subtree",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Root->Entries[Index] &= ~PT_NX;
        }

        {
            uint64_t Address = Virtual +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Shift = 12u + 9u * (Levels - 1u);
            unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
            Root->Entries[Index] |= PT_NX;
            Failures += Expect("reject inherited NX on virtual mapping subtree",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Root->Entries[Index] &= ~PT_NX;
        }

        /* Writable permission is also cumulative across paging levels. */
        {
            uint64_t Address = Workspace.PhysicalBase +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Shift = 12u + 9u * (Levels - 1u);
            unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
            Root->Entries[Index] &= ~PT_WRITE;
            Failures += Expect("reject read-only upper-level low alias",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Root->Entries[Index] |= PT_WRITE;
        }

        {
            uint64_t Address = Virtual +
                (uint64_t)(PAGE_COUNT - 1u) * PAGE_SIZE;
            unsigned Shift = 12u + 9u * (Levels - 1u);
            unsigned Index = (unsigned)((Address >> Shift) & 0x1FFu);
            Root->Entries[Index] &= ~PT_WRITE;
            Failures += Expect("reject read-only upper-level virtual alias",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Root->Entries[Index] |= PT_WRITE;
        }

        /* NXE is mandatory: without it, data-page execute protection is absent. */
        Paging.Efer &= ~EFER_NXE;
        Failures += Expect("reject paging without NXE",
            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
            Rc95LdrInvalidParameter);
        Paging.Efer |= EFER_NXE;

        /*
         * Fail each page-table mapping depth in turn. A failed MapPage owns
         * no mapping; every earlier successful level must be unmapped.
         */
        {
            unsigned FailAt;
            unsigned MapsBeforeBatch = Fixture.MapCount;
            unsigned UnmapsBeforeBatch = Fixture.UnmapCount;
            for (FailAt = 1u; FailAt <= Levels; ++FailAt) {
                unsigned MapsBefore = Fixture.MapCount;
                unsigned UnmapsBefore = Fixture.UnmapCount;
                Fixture.FailMapAt = MapsBefore + FailAt;
                Failures += Expect("propagate page-table map failure",
                    Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                    Rc95LdrOutOfBounds);
                Fixture.FailMapAt = 0;
                if (Fixture.MapCount - MapsBefore != FailAt ||
                    Fixture.UnmapCount - UnmapsBefore != FailAt - 1u) {
                    fprintf(stderr,
                        "page-table mapping failure cleanup mismatch at level %u\\n",
                        FailAt);
                    ++Failures;
                }
            }

            /*
             * Each injected callback failure owns no mapping. Earlier
             * successful mappings are released, so this batch contributes
             * exactly one unmatched MapPage attempt per injected depth.
             * Compare deltas because earlier test batches have their own
             * intentionally unmatched failed callbacks.
             */
            if (Fixture.MapCount - MapsBeforeBatch !=
                    Fixture.UnmapCount - UnmapsBeforeBatch + Levels) {
                fprintf(stderr,
                    "page-table map/unmap imbalance in depth-failure batch\\n");
                ++Failures;
            }
        }

        /*
         * Exercise full transition staging against both paging depths. A
         * page-table walk failure must leave both the caller packet and every
         * workspace byte untouched because preparation has not begun staging.
         */
        {
            uint8_t TransitionImage[TEST_TRANSITION_IMAGE_SIZE];
            uint8_t IslandImage[RC95LDR_BIOS_AMD64_ISLAND_LENGTH];
            uint8_t WorkspaceSnapshot[RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH];
            RC95LDR_BIOS_AMD64_TRANSITION_INPUT Input;
            RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet;
            RC95LDR_BIOS_AMD64_TRANSITION_PACKET PacketSnapshot;
            RC95LDR_BIOS_REGISTERS Registers;
            unsigned MapsBefore;
            unsigned UnmapsBefore;

            BuildTransitionImage(TransitionImage);
            memset(IslandImage, 0x5A, sizeof(IslandImage));
            memset(&Registers, 0, sizeof(Registers));
            memset(&Input, 0, sizeof(Input));
            Input.Workspace = &Workspace;
            Input.Paging = &Paging;
            Input.TransitionImage = TransitionImage;
            Input.TransitionImageSize = sizeof(TransitionImage);
            Input.IslandImage = IslandImage;
            Input.IslandImageSize = sizeof(IslandImage);
            Input.Interrupt = 0x10u;
            Input.Registers = &Registers;

            memset(WorkspaceMemory, 0x6D, sizeof(WorkspaceMemory));
            memset(&Packet, 0xA5, sizeof(Packet));
            Failures += Expect("prepare complete transition image",
                Rc95LdrBiosAmd64PrepareTransition(&Input, &Packet),
                Rc95LdrSuccess);
            Failures += Expect("prepared transition packet validates",
                Rc95LdrBiosAmd64ValidateTransitionPacket(&Packet),
                Rc95LdrSuccess);
            if (ReadLe64(WorkspaceMemory +
                    RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET +
                    TEST_RELOCATION_TARGET) !=
                    Workspace.PhysicalBase + 64u ||
                memcmp(WorkspaceMemory + RC95LDR_BIOS_AMD64_ISLAND_OFFSET,
                    IslandImage, sizeof(IslandImage)) != 0 ||
                memcmp(WorkspaceMemory + RC95LDR_BIOS_AMD64_PACKET_OFFSET,
                    &Packet, sizeof(Packet)) != 0) {
                fprintf(stderr,
                    "prepared transition staging did not publish the relocated image, island, and packet\n");
                ++Failures;
            }

            memset(WorkspaceMemory, 0x6D, sizeof(WorkspaceMemory));
            memcpy(WorkspaceSnapshot, WorkspaceMemory,
                sizeof(WorkspaceSnapshot));
            memset(&Packet, 0xA5, sizeof(Packet));
            memcpy(&PacketSnapshot, &Packet, sizeof(PacketSnapshot));
            MapsBefore = Fixture.MapCount;
            UnmapsBefore = Fixture.UnmapCount;
            Fixture.FailMapAt = MapsBefore + 1u;
            Failures += Expect("page-table failure rejects transition preparation",
                Rc95LdrBiosAmd64PrepareTransition(&Input, &Packet),
                Rc95LdrOutOfBounds);
            Fixture.FailMapAt = 0;
            if (memcmp(WorkspaceMemory, WorkspaceSnapshot,
                    sizeof(WorkspaceSnapshot)) != 0 ||
                memcmp(&Packet, &PacketSnapshot, sizeof(Packet)) != 0) {
                fprintf(stderr,
                    "failed transition preparation modified workspace or packet\n");
                ++Failures;
            }
            if (Fixture.MapCount - MapsBefore != 1u ||
                Fixture.UnmapCount != UnmapsBefore) {
                fprintf(stderr,
                    "failed transition preparation did not preserve page-table map ownership\n");
                ++Failures;
            }
        }

        /*
         * Keep the executable pages in 4-KiB leaves and map the remaining
         * data pages through a 2-MiB leaf. Matching the virtual and physical
         * offsets makes this a valid large-page alias for the workspace.
         */
        if (!InitializeFixture(&Fixture, &Paging, &Workspace, Levels)) {
            fprintf(stderr, "could not rebuild %u-level large-page fixture\n", Levels);
            return 1;
        }
        {
            uint64_t LargePageVirtualBase = 0x40030000ULL;
            uint64_t DataVirtual = LargePageVirtualBase + 2u * PAGE_SIZE;
            unsigned RootShift = 12u + 9u * (Levels - 1u);
            unsigned RootIndex = (unsigned)((DataVirtual >> RootShift) & 0x1FFu);
            PT_NODE *LargeLeafTable;
            unsigned LeafIndex;
            unsigned WalkLevel;

            Root = FindNode(&Fixture, Paging.Cr3);
            Workspace.VirtualBase = (void *)(uintptr_t)LargePageVirtualBase;

            for (unsigned Page = 0; Page < 2u; ++Page) {
                uint64_t VirtualPage = LargePageVirtualBase +
                    (uint64_t)Page * PAGE_SIZE;
                uint64_t PhysicalPage = Workspace.PhysicalBase +
                    (uint64_t)Page * PAGE_SIZE;
                if (!MapVirtualPage(&Fixture, Root, VirtualPage,
                        PhysicalPage, Levels, 0, 1)) {
                    fprintf(stderr, "could not map executable alias page\n");
                    return 1;
                }
            }

            if (!MapVirtualLarge2M(&Fixture, Root, DataVirtual,
                    0, Levels, 1, 0)) {
                fprintf(stderr, "could not map valid large-page alias\n");
                return 1;
            }
            /* A single 2-MiB PDE cannot split executable and NX data pages. */
            Failures += Expect("reject 2-MiB leaf spanning mixed-permission workspace pages",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);

            /*
             * Bits 13..20 are reserved in a 2-MiB PDE address. Bit 12 is
             * excluded because it is the large-page PAT bit.
             */
            LargeLeafTable = Root;
            for (WalkLevel = Levels; WalkLevel > 2u; --WalkLevel) {
                unsigned Shift = 12u + 9u * (WalkLevel - 1u);
                unsigned Index = (unsigned)((DataVirtual >> Shift) & 0x1FFu);
                LargeLeafTable = FindNode(&Fixture,
                    LargeLeafTable->Entries[Index] & ~0xFFFULL);
                if (!LargeLeafTable) {
                    fprintf(stderr, "could not locate large-page leaf table for reserved-bit test\n");
                    return 1;
                }
            }
            LeafIndex = (unsigned)((DataVirtual >> 21) & 0x1FFu);
            {
                uint64_t SavedLeaf = LargeLeafTable->Entries[LeafIndex];

                /* Bit 12 is the large-page PAT selector, not an address bit. */
                LargeLeafTable->Entries[LeafIndex] |= 0x1000ULL;
                /* PAT is not a reserved address bit; mixed permissions still reject. */
                Failures += Expect("accept PAT encoding but reject mixed-permission 2-MiB leaf",
                    Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                    Rc95LdrInvalidImage);
                LargeLeafTable->Entries[LeafIndex] = SavedLeaf;

                {
                    unsigned ReservedBit;
                    for (ReservedBit = 13u; ReservedBit <= 20u; ++ReservedBit) {
                        LargeLeafTable->Entries[LeafIndex] =
                            SavedLeaf | (1ULL << ReservedBit);
                        Failures += Expect("reject reserved 2-MiB physical-address bit",
                            Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                            Rc95LdrCorruptData);
                    }
                }
                LargeLeafTable->Entries[LeafIndex] = SavedLeaf;
            }

            /*
             * A large-page translation must preserve the virtual offset.
             * Shift the physical 2-MiB base while keeping the leaf aligned;
             * the target workspace page then resolves to the wrong physical
             * page even though the mapping remains present and writable.
             */
            LargeLeafTable = Root;
            for (WalkLevel = Levels; WalkLevel > 2u; --WalkLevel) {
                unsigned Shift = 12u + 9u * (WalkLevel - 1u);
                unsigned Index = (unsigned)((DataVirtual >> Shift) & 0x1FFu);
                LargeLeafTable = FindNode(&Fixture,
                    LargeLeafTable->Entries[Index] & ~0xFFFULL);
                if (!LargeLeafTable) {
                    fprintf(stderr, "could not locate large-page leaf table for offset test\n");
                    return 1;
                }
            }
            LeafIndex = (unsigned)((DataVirtual >> 21) & 0x1FFu);
            {
                uint64_t SavedLeaf = LargeLeafTable->Entries[LeafIndex];
                LargeLeafTable->Entries[LeafIndex] =
                    (SavedLeaf & ~0x000FFFFFFFE00000ULL) | 0x00200000ULL;
                Failures += Expect("reject mismatched 2-MiB physical offset",
                    Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                    Rc95LdrInvalidImage);
                LargeLeafTable->Entries[LeafIndex] = SavedLeaf;
            }

            /* U/S on the large-page leaf makes the effective mapping user. */
            LargeLeafTable = Root;
            for (WalkLevel = Levels; WalkLevel > 2u; --WalkLevel) {
                unsigned Shift = 12u + 9u * (WalkLevel - 1u);
                unsigned Index = (unsigned)((DataVirtual >> Shift) & 0x1FFu);
                LargeLeafTable = FindNode(&Fixture,
                    LargeLeafTable->Entries[Index] & ~0xFFFULL);
                if (!LargeLeafTable) {
                    fprintf(stderr, "could not locate large-page leaf table\n");
                    return 1;
                }
            }
            LeafIndex = (unsigned)((DataVirtual >> 21) & 0x1FFu);
            LargeLeafTable->Entries[LeafIndex] |= PT_USER;
            Failures += Expect("reject user-accessible 2-MiB leaf",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            LargeLeafTable->Entries[LeafIndex] &= ~PT_USER;

            /* U/S at an ancestor also makes every descendant user-accessible. */
            Root->Entries[RootIndex] |= PT_USER;
            Failures += Expect("reject user-accessible 2-MiB ancestor",
                Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace),
                Rc95LdrInvalidImage);
            Root->Entries[RootIndex] &= ~PT_USER;
        }
    }

    Failures += TestTranslationCache();
    if (Failures)
        return 1;
    puts("AMD64 four-/five-level page-table validation tests passed");
    return 0;
}
