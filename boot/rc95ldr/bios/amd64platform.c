#include "include/rc95ldrbiosamd64provider.h"
#include "include/rc95ldrbiosamd64stage1.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

/*
 * Default platform operations for an AMD64 loader that runs identity-mapped
 * (virtual == physical for low memory and page-table pages), which is the
 * normal firmware hand-off environment. Loaders with a different mapping
 * model fill RC95LDR_BIOS_AMD64_PLATFORM_OPS themselves.
 *
 * The flat RT64/island images these ops embed are produced by the platform
 * build for either toolchain: GNU assembles gas/transition_image.S, MSVC
 * extracts the byte-identical MASM twin (tools/masm_image_to_bin.py); both
 * are embedded by tools/embed_amd64_images.cmake (see bios/CMakeLists.txt).
 *
 * Privileged-instruction access goes through the small wrappers below so the
 * rest of the file is toolchain neutral: MSVC intrinsics on cl, inline
 * assembly on GNU x86-64.
 */
#if defined(_MSC_VER) && defined(_M_X64)
#define PLATFORM_HAVE_MSVC_INTRINSICS 1
#elif !defined(__GNUC__) || !defined(__x86_64__)
#error "amd64platform.c requires an x86-64 MSVC or GNU toolchain"
#endif

extern const unsigned char Rc95LdrBiosAmd64EmbeddedTransitionImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedTransitionImageSize;
extern const unsigned char Rc95LdrBiosAmd64EmbeddedIslandImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedIslandImageSize;

#define PLATFORM_CR0_WP (1ULL << 16)
#define PLATFORM_CR4_LA57 (1ULL << 12)

#define PLATFORM_MSR_EFER 0xC0000080u

static uint64_t
PlatformReadCr0(void)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    return (uint64_t)__readcr0();
#else
    uint64_t Value;
    __asm__ volatile("mov %%cr0, %0" : "=r"(Value));
    return Value;
#endif
}

static void
PlatformWriteCr0(uint64_t Value)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    __writecr0(Value);
#else
    __asm__ volatile("mov %0, %%cr0" : : "r"(Value) : "memory");
#endif
}

static uint64_t
PlatformReadCr3(void)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    return (uint64_t)__readcr3();
#else
    uint64_t Value;
    __asm__ volatile("mov %%cr3, %0" : "=r"(Value));
    return Value;
#endif
}

static void
PlatformWriteCr3(uint64_t Value)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    __writecr3(Value);
#else
    __asm__ volatile("mov %0, %%cr3" : : "r"(Value) : "memory");
#endif
}

static uint64_t
PlatformReadCr4(void)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    return (uint64_t)__readcr4();
#else
    uint64_t Value;
    __asm__ volatile("mov %%cr4, %0" : "=r"(Value));
    return Value;
#endif
}

static uint64_t
PlatformReadEfer(void)
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    return (uint64_t)__readmsr(PLATFORM_MSR_EFER);
#else
    uint32_t Low, High;
    __asm__ volatile("rdmsr" : "=a"(Low), "=d"(High) : "c"(PLATFORM_MSR_EFER));
    return ((uint64_t)High << 32) | Low;
#endif
}

/* Leaf is queried with ECX = 0. */
static void
PlatformCpuid(uint32_t Leaf, uint32_t Registers[4])
{
#if defined(PLATFORM_HAVE_MSVC_INTRINSICS)
    int Raw[4];
    __cpuidex(Raw, (int)Leaf, 0);
    Registers[0] = (uint32_t)Raw[0];
    Registers[1] = (uint32_t)Raw[1];
    Registers[2] = (uint32_t)Raw[2];
    Registers[3] = (uint32_t)Raw[3];
#else
    __asm__ volatile("cpuid"
        : "=a"(Registers[0]), "=b"(Registers[1]), "=c"(Registers[2]),
          "=d"(Registers[3])
        : "a"(Leaf), "c"(0));
#endif
}

static RC95LDR_STATUS
IdentityMapLow(void *Context, uint32_t PhysicalAddress, size_t Length,
    void **Mapping)
{
    (void)Context;
    (void)Length;
    if (!Mapping)
        return Rc95LdrInvalidParameter;
    *Mapping = (void *)(uintptr_t)PhysicalAddress;
    return Rc95LdrSuccess;
}

static void
IdentityUnmapLow(void *Context, void *Mapping, size_t Length)
{
    (void)Context;
    (void)Mapping;
    (void)Length;
}

static RC95LDR_STATUS
IdentityMapPtPage(void *Context, uint64_t PhysicalPage, const uint64_t **Entries)
{
    (void)Context;
    if (!Entries)
        return Rc95LdrInvalidParameter;
    *Entries = (const uint64_t *)(uintptr_t)PhysicalPage;
    return Rc95LdrSuccess;
}

static void
IdentityUnmapPtPage(void *Context, const uint64_t *Entries)
{
    (void)Context;
    (void)Entries;
}

static RC95LDR_STATUS
ReadLivePaging(void *Context, RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging)
{
    uint32_t Cpu[4];
    uint64_t Cr4;

    (void)Context;
    if (!Paging)
        return Rc95LdrInvalidParameter;
    Cr4 = PlatformReadCr4();

    /* Physical width from CPUID 0x80000008 when present, else the 36-bit
     * architectural floor the validator accepts. */
    PlatformCpuid(0x80000000u, Cpu);
    Paging->PhysicalAddressBits = 36u;
    if (Cpu[0] >= 0x80000008u) {
        PlatformCpuid(0x80000008u, Cpu);
        Paging->PhysicalAddressBits = Cpu[0] & 0xFFu;
        if (Paging->PhysicalAddressBits < 36u)
            Paging->PhysicalAddressBits = 36u;
        if (Paging->PhysicalAddressBits > 52u)
            Paging->PhysicalAddressBits = 52u;
    }

    Paging->Cr0 = PlatformReadCr0();
    Paging->Cr3 = PlatformReadCr3();
    Paging->Cr4 = Cr4;
    Paging->Efer = PlatformReadEfer();
    Paging->VirtualAddressBits = (Cr4 & PLATFORM_CR4_LA57) ? 57u : 48u;
    Paging->Context = NULL;
    Paging->MapPage = IdentityMapPtPage;
    Paging->UnmapPage = IdentityUnmapPtPage;
    return Rc95LdrSuccess;
}

static uint64_t
BeginWorkspaceWrite(void *Context)
{
    uint64_t Cr0;
    (void)Context;
    Cr0 = PlatformReadCr0();
    PlatformWriteCr0(Cr0 & ~PLATFORM_CR0_WP);
    return Cr0;
}

static void
EndWorkspaceWrite(void *Context, uint64_t Cookie)
{
    uint64_t Cr0;
    (void)Context;
    /* Restore only the WP bit from the cookie; leave anything else the
     * firmware/loader changed in the meantime alone. */
    Cr0 = PlatformReadCr0();
    Cr0 = (Cr0 & ~PLATFORM_CR0_WP) | (Cookie & PLATFORM_CR0_WP);
    PlatformWriteCr0(Cr0);
}

static uint64_t
CallTransition(void *Context, uint64_t ImagePhysicalBase, uint64_t PacketPhysical)
{
    (void)Context;
    return Rc95LdrBiosAmd64CallTransitionImage(ImagePhysicalBase, PacketPhysical);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InitializeIdentityPlatformOps(
    RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops,
    const RC95LDR_BIOS_AMD64_LOW_EXCLUSION *Exclusions,
    size_t ExclusionCount)
{
    if (!Ops || (ExclusionCount && !Exclusions))
        return Rc95LdrInvalidParameter;

    memset(Ops, 0, sizeof(*Ops));
    Ops->StructureSize = sizeof(*Ops);
    Ops->Version = RC95LDR_BIOS_AMD64_PROVIDER_VERSION;
    Ops->MapLowMemory = IdentityMapLow;
    Ops->UnmapLowMemory = IdentityUnmapLow;
    Ops->ReadPagingContext = ReadLivePaging;
    Ops->BeginWorkspaceWrite = BeginWorkspaceWrite;
    Ops->EndWorkspaceWrite = EndWorkspaceWrite;
    Ops->CallTransition = CallTransition;
    Ops->TransitionImage = Rc95LdrBiosAmd64EmbeddedTransitionImage;
    Ops->TransitionImageSize = Rc95LdrBiosAmd64EmbeddedTransitionImageSize;
    Ops->IslandImage = Rc95LdrBiosAmd64EmbeddedIslandImage;
    Ops->IslandImageSize = Rc95LdrBiosAmd64EmbeddedIslandImageSize;
    Ops->Exclusions = Exclusions;
    Ops->ExclusionCount = ExclusionCount;
    return Rc95LdrSuccess;
}

/*
 * Stage-1 address-space operations.
 *
 * The AMD64 Stage-1 loader (arch/i386/{,gas/}stage1.S, see
 * rc95ldrbiosamd64stage1.h) hands the payload an identity map whose first
 * 2 MiB uses 4-KiB PTEs: conventional memory is RW+NX. The BIOS bridge,
 * however, needs its 32-KiB workspace in a specific shape: the RT64 and island
 * pages executable and read-only, every other page writable and NX (see
 * Rc95LdrBiosAmd64ValidatePageTables). The workspace location is chosen at
 * run time from the E820 map, so no static mapping can be right. These ops
 * therefore apply that shape to Stage 1's PT0 when the provider maps the
 * workspace and restore the default when it unmaps it.
 *
 * The provider maps a bootstrap workspace first and the final one before it
 * releases the bootstrap, usually at the same base but possibly overlapping
 * at a different one. Windows are therefore reference counted by base, a page
 * claimed by a later window keeps its newest policy, and an unmap restores
 * only the pages no other live window still covers.
 */
#define S1_PTE_P  1ULL
#define S1_PTE_RW 2ULL
#define S1_PTE_NX (1ULL << 63)
#define S1_PAGE_SHIFT 12u
#define S1_WORKSPACE_PAGES (RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH >> S1_PAGE_SHIFT)
#define S1_LOW_LIMIT 0xA0000u
#define S1_FIRST_WORKSPACE_BASE \
    (RC95LDR_BIOS_AMD64_S1_AREA_BASE + RC95LDR_BIOS_AMD64_S1_AREA_LENGTH)

static void
Stage1FlushTlb(void *Context)
{
    (void)Context;
    /* No PTE is global, so a CR3 reload drops every stale translation. */
    PlatformWriteCr3(PlatformReadCr3());
}

void
Rc95LdrBiosAmd64InvalidateStage1Mappings(
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper)
{
    /* Never reuse an epoch after wraparound. Zero permanently opts out. */
    if (Mapper && Mapper->MappingGeneration)
        ++Mapper->MappingGeneration;
}

static uint64_t
Stage1ReadMappingGeneration(void *Context)
{
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper = Context;
    return Mapper ? Mapper->MappingGeneration : 0;
}

static uint64_t
Stage1CallTransition(void *Context, uint64_t ImagePhysicalBase,
    uint64_t PacketPhysical)
{
    uint64_t Result;
    /* Firmware is outside our page-table ownership contract. */
    Rc95LdrBiosAmd64InvalidateStage1Mappings(Context);
    Result = CallTransition(Context, ImagePhysicalBase, PacketPhysical);
    Rc95LdrBiosAmd64InvalidateStage1Mappings(Context);
    return Result;
}

static uint64_t
Stage1PageEntry(uint32_t Page, int Executable)
{
    uint64_t Entry = ((uint64_t)Page << S1_PAGE_SHIFT) | S1_PTE_P;
    if (Executable)
        return Entry;                 /* read-only, executable */
    return Entry | S1_PTE_RW | S1_PTE_NX;
}

static int
Stage1PageCoveredByOther(const RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper,
    size_t Skip, uint32_t Page)
{
    size_t I;
    for (I = 0; I < RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS; ++I) {
        uint32_t First;
        if (I == Skip || !Mapper->Windows[I].References)
            continue;
        First = Mapper->Windows[I].Base >> S1_PAGE_SHIFT;
        if (Page >= First && Page < First + S1_WORKSPACE_PAGES)
            return 1;
    }
    return 0;
}

static RC95LDR_STATUS
Stage1MapOrdinaryLow(void *Context, uint32_t PhysicalAddress, size_t Length,
    void **Mapping)
{
    if (!Context || !Mapping || !Length) return Rc95LdrInvalidParameter;
    *Mapping = NULL;
    if (PhysicalAddress >= 0x100000u || Length > 0x100000u - PhysicalAddress)
        return Rc95LdrOutOfBounds;
    *Mapping = (void *)(uintptr_t)PhysicalAddress;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Stage1MapWorkspace(void *Context, uint32_t PhysicalAddress, size_t Length,
    void **Mapping)
{
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper = Context;
    size_t I, Free = RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS;
    uint32_t Page, FirstPage;

    if (!Mapper || !Mapper->PageTable || !Mapping ||
        Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return Rc95LdrInvalidParameter;
    *Mapping = NULL;
    /* Only low memory below the VGA aperture is covered by PT0 policy. */
    if (PhysicalAddress >= S1_LOW_LIMIT || Length > S1_LOW_LIMIT - PhysicalAddress)
        return Rc95LdrOutOfBounds;
    if ((PhysicalAddress & 0xFFFu) || PhysicalAddress < S1_FIRST_WORKSPACE_BASE)
        return Rc95LdrInvalidParameter;
    for (I = 0; I < RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS; ++I) {
        if (!Mapper->Windows[I].References) {
            if (Free == RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS)
                Free = I;
        } else if (Mapper->Windows[I].Base == PhysicalAddress) {
            Mapper->Windows[I].References++;
            *Mapping = (void *)(uintptr_t)PhysicalAddress;
            return Rc95LdrSuccess;
        }
    }
    if (Free == RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS)
        return Rc95LdrOutOfMemory;

    Rc95LdrBiosAmd64InvalidateStage1Mappings(Mapper);
    FirstPage = PhysicalAddress >> S1_PAGE_SHIFT;
    for (Page = 0; Page < S1_WORKSPACE_PAGES; ++Page)
        Mapper->PageTable[FirstPage + Page] = Stage1PageEntry(FirstPage + Page,
            Page < (RC95LDR_BIOS_AMD64_ISLAND_OFFSET +
                    RC95LDR_BIOS_AMD64_ISLAND_LENGTH) >> S1_PAGE_SHIFT);
    Mapper->Windows[Free].Base = PhysicalAddress;
    Mapper->Windows[Free].References = 1;
    Mapper->FlushTlb(Mapper->FlushContext);
    *Mapping = (void *)(uintptr_t)PhysicalAddress;
    return Rc95LdrSuccess;
}

static void
Stage1UnmapWorkspace(void *Context, void *Mapping, size_t Length)
{
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper = Context;
    size_t I;
    uint32_t Page, FirstPage;
    uint32_t Base = (uint32_t)(uintptr_t)Mapping;

    if (!Mapper || !Mapper->PageTable ||
        Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return;
    for (I = 0; I < RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS; ++I) {
        if (Mapper->Windows[I].References && Mapper->Windows[I].Base == Base)
            break;
    }
    if (I == RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS)
        return;
    if (--Mapper->Windows[I].References)
        return;

    Rc95LdrBiosAmd64InvalidateStage1Mappings(Mapper);
    FirstPage = Base >> S1_PAGE_SHIFT;
    for (Page = 0; Page < S1_WORKSPACE_PAGES; ++Page) {
        if (!Stage1PageCoveredByOther(Mapper, I, FirstPage + Page))
            Mapper->PageTable[FirstPage + Page] =
                Stage1PageEntry(FirstPage + Page, 0);
    }
    Mapper->Windows[I].Base = 0;
    Mapper->FlushTlb(Mapper->FlushContext);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InitializeStage1Mapper(
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper)
{
    if (!Mapper)
        return Rc95LdrInvalidParameter;
    memset(Mapper, 0, sizeof(*Mapper));
    Mapper->MappingGeneration = 1;
    Mapper->PageTable = (uint64_t *)(uintptr_t)RC95LDR_BIOS_AMD64_S1_PT;
    Mapper->FlushTlb = Stage1FlushTlb;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InitializeStage1PlatformOps(
    RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops,
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper,
    const RC95LDR_BIOS_AMD64_LOW_EXCLUSION *Exclusions,
    size_t ExclusionCount)
{
    RC95LDR_STATUS Status;

    if (!Ops || !Mapper || !Mapper->PageTable || !Mapper->FlushTlb)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrBiosAmd64InitializeIdentityPlatformOps(
        Ops, Exclusions, ExclusionCount);
    if (Status != Rc95LdrSuccess)
        return Status;
    Ops->Context = Mapper;
    Ops->MapLowMemory = Stage1MapOrdinaryLow;
    Ops->UnmapLowMemory = IdentityUnmapLow;
    Ops->MapWorkspace = Stage1MapWorkspace;
    Ops->UnmapWorkspace = Stage1UnmapWorkspace;
    Ops->ReadMappingGeneration = Stage1ReadMappingGeneration;
    Ops->CallTransition = Stage1CallTransition;
    return Rc95LdrSuccess;
}
