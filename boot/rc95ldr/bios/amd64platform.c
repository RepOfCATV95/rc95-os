#include "include/rc95ldrbiosamd64provider.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * Default platform operations for an AMD64 loader that runs identity-mapped
 * (virtual == physical for low memory and page-table pages), which is the
 * normal firmware hand-off environment. Loaders with a different mapping
 * model fill RC95LDR_BIOS_AMD64_PLATFORM_OPS themselves.
 *
 * GNU x86-64 only: the flat RT64/island images these ops embed are produced
 * by the GNU platform build (see bios/CMakeLists.txt).
 */
#if !defined(__GNUC__) || !defined(__x86_64__)
#error "amd64platform.c requires a GNU x86-64 toolchain"
#endif

extern const unsigned char Rc95LdrBiosAmd64EmbeddedTransitionImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedTransitionImageSize;
extern const unsigned char Rc95LdrBiosAmd64EmbeddedIslandImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedIslandImageSize;

#define PLATFORM_CR0_WP (1ULL << 16)
#define PLATFORM_CR4_LA57 (1ULL << 12)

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
    uint32_t Eax, Ebx, Ecx, Edx, EferLow, EferHigh;
    uint64_t Cr0, Cr3, Cr4;

    (void)Context;
    if (!Paging)
        return Rc95LdrInvalidParameter;
    __asm__ volatile("mov %%cr0, %0" : "=r"(Cr0));
    __asm__ volatile("mov %%cr3, %0" : "=r"(Cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(Cr4));
    __asm__ volatile("rdmsr" : "=a"(EferLow), "=d"(EferHigh) : "c"(0xC0000080u));

    /* Physical width from CPUID 0x80000008 when present, else the 36-bit
     * architectural floor the validator accepts. */
    __asm__ volatile("cpuid" : "=a"(Eax), "=b"(Ebx), "=c"(Ecx), "=d"(Edx)
        : "a"(0x80000000u), "c"(0));
    Paging->PhysicalAddressBits = 36u;
    if (Eax >= 0x80000008u) {
        __asm__ volatile("cpuid" : "=a"(Eax), "=b"(Ebx), "=c"(Ecx), "=d"(Edx)
            : "a"(0x80000008u), "c"(0));
        Paging->PhysicalAddressBits = Eax & 0xFFu;
        if (Paging->PhysicalAddressBits < 36u)
            Paging->PhysicalAddressBits = 36u;
        if (Paging->PhysicalAddressBits > 52u)
            Paging->PhysicalAddressBits = 52u;
    }

    Paging->Cr0 = Cr0;
    Paging->Cr3 = Cr3;
    Paging->Cr4 = Cr4;
    Paging->Efer = ((uint64_t)EferHigh << 32) | EferLow;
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
    __asm__ volatile("mov %%cr0, %0" : "=r"(Cr0));
    __asm__ volatile("mov %0, %%cr0" : : "r"(Cr0 & ~PLATFORM_CR0_WP) : "memory");
    return Cr0;
}

static void
EndWorkspaceWrite(void *Context, uint64_t Cookie)
{
    uint64_t Cr0;
    (void)Context;
    /* Restore only the WP bit from the cookie; leave anything else the
     * firmware/loader changed in the meantime alone. */
    __asm__ volatile("mov %%cr0, %0" : "=r"(Cr0));
    Cr0 = (Cr0 & ~PLATFORM_CR0_WP) | (Cookie & PLATFORM_CR0_WP);
    __asm__ volatile("mov %0, %%cr0" : : "r"(Cr0) : "memory");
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
