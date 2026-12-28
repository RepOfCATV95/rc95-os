#if defined(__linux__) && defined(__x86_64__)
#define _GNU_SOURCE
#include <sys/mman.h>
#endif
#include "rc95ldri386boot.h"
#include "rc95ldrrc95nativeprovider.h"
#include "rc95ldrphysmem.h"
#include <reactos/rc95ldr/efiruntime.h>
#include <reactos/rc95ldr/efihal_policy.h>
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint64_t *TableAt(RC95LDR_PHYSMEM_ALLOCATION *a, uint64_t pa)
{
    assert(pa >= a->PhysicalBase);
    assert(pa - a->PhysicalBase <= a->MappingLength - 4096u);
    return (uint64_t *)((uint8_t *)a->WritableMapping +
        (size_t)(pa - a->PhysicalBase));
}

static void TestBuildsAmd64Baseline(void)
{
    RC95LDR_PHYSMEM_ALLOCATION storage;
    RC95LDR_RC95_CPU_INFO cpu;
    RC95LDR_LOADED_MODULE module;
    RC95LDR_PE_SECTION_INFO sections[2];
    RC95LDR_FIRMWARE_MEMORY_RANGE ranges[4];
    uint8_t *raw, *aligned;
    size_t used = 0;
    uint64_t rootPa, *pml4, *pdpt, *pd, *pt, va;
    const size_t arenaSize = 4u * 1024u * 1024u;

    raw = (uint8_t *)malloc(arenaSize + 4095u);
    assert(raw != NULL);
    aligned = (uint8_t *)(((uintptr_t)raw + 4095u) & ~(uintptr_t)4095u);
    memset(aligned, 0, arenaSize);
    memset(&storage, 0, sizeof(storage));
    storage.PhysicalBase = (uint64_t)(uintptr_t)aligned;
    storage.PageCount = arenaSize / 4096u;
    storage.AllocationToken = raw;
    storage.WritableMapping = aligned;
    storage.MappingLength = arenaSize;
    storage.MappingFlags = RC95LDR_PHYSMEM_MAP_WRITABLE;
    storage.State = 3u;

    memset(&cpu, 0, sizeof(cpu));
    cpu.StructureSize = sizeof(cpu);
    cpu.Version = RC95LDR_RC95_CPU_INFO_VERSION;
    cpu.PagingMode = RC95LDR_CPU_PAGING_AMD64;
    cpu.PhysicalAddressBits = 48u;
    cpu.VirtualAddressBits = 48u;
    cpu.FeatureFlags = RC95LDR_CPU_FEATURE_LONG_MODE |
        RC95LDR_CPU_FEATURE_PAE | RC95LDR_CPU_FEATURE_CX8 |
        RC95LDR_CPU_FEATURE_NX | RC95LDR_CPU_FEATURE_MSR;

    memset(&module, 0, sizeof(module));
    module.ImageBase = 0xffff800000100000ULL;
    module.ImageSize = 0x20000u;
    module.PhysicalBase = 0x00300000u;
    module.PhysicalSize = 0x20000u;
    memset(sections, 0, sizeof(sections));
    sections[0].VirtualAddress = 0x1000u;
    sections[0].VirtualSize = 0x1000u;
    sections[0].MappedSize = 0x1000u;
    sections[0].Characteristics = RC95LDR_PE_SCN_MEM_READ |
        RC95LDR_PE_SCN_MEM_EXECUTE;
    sections[1].VirtualAddress = 0x2000u;
    sections[1].VirtualSize = 0x1000u;
    sections[1].MappedSize = 0x1000u;
    sections[1].Characteristics = RC95LDR_PE_SCN_MEM_READ |
        RC95LDR_PE_SCN_MEM_WRITE;
    module.PeSections = sections;
    module.PeSectionCount = 2u;
    module.PeSizeOfHeaders = 0x400u;

    memset(ranges, 0, sizeof(ranges));
    ranges[0].Base = 0x00200000u;
    ranges[0].Length = 0x00400000u;
    ranges[0].Kind = Rc95LdrFirmwareMemoryAvailable;
    ranges[1].Base = 0x00800000u;
    ranges[1].Length = 0x200000u;
    ranges[1].Kind = Rc95LdrFirmwareMemoryLoaderTemporary;
    ranges[2].Base = 0x00a00000u;
    ranges[2].Length = 0x200000u;
    ranges[2].Kind = Rc95LdrFirmwareMemoryRuntime;
    /* A 64-bit firmware range must not inherit the IA-32 4-GiB ceiling. */
    ranges[3].Base = UINT64_C(0x100200000);
    ranges[3].Length = 0x200000u;
    ranges[3].Kind = Rc95LdrFirmwareMemoryAvailable;

    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrSuccess);
    assert(rootPa == storage.PhysicalBase);
    assert(used >= 5u * 4096u);
    assert((used & 4095u) == 0u);
    assert(used <= storage.MappingLength);

    pml4 = TableAt(&storage, rootPa);
    /* Firmware transfer code/stack and runtime addresses must survive CR3. */
    pdpt = TableAt(&storage, pml4[0] & 0x000ffffffffff000ULL);
    pd = TableAt(&storage, pdpt[0] & 0x000ffffffffff000ULL);
    assert((pd[4] & 0x000fffffffe00083ULL) == 0x00800083ULL);
    assert((pd[5] & 0x000fffffffe00083ULL) == 0x00a00083ULL);
    assert(!(pd[4] & (1ULL << 63)));
    pd = TableAt(&storage, pdpt[4] & 0x000ffffffffff000ULL);
    assert((pd[1] & 0x000fffffffe00083ULL) == UINT64_C(0x100200083));
    assert(pml4[(module.ImageBase >> 39) & 0x1ffu] & 1u);
    pdpt = TableAt(&storage,
        pml4[(module.ImageBase >> 39) & 0x1ffu] & 0x000ffffffffff000ULL);
    pd = TableAt(&storage,
        pdpt[(module.ImageBase >> 30) & 0x1ffu] & 0x000ffffffffff000ULL);
    pt = TableAt(&storage,
        pd[(module.ImageBase >> 21) & 0x1ffu] & 0x000ffffffffff000ULL);
    va = module.ImageBase;
    assert((pt[(va >> 12) & 0x1ffu] & 0x000ffffffffff000ULL) ==
        module.PhysicalBase);
    assert(pt[(va >> 12) & 0x1ffu] & 1u);
    /* Headers are read-only; RX text is read-only; RW data is writable.
       Gaps in SizeOfImage are intentionally not mapped. */
    assert((pt[((module.ImageBase + 0x0000u) >> 12) & 0x1ffu] & 2u) == 0u);
    assert((pt[((module.ImageBase + 0x1000u) >> 12) & 0x1ffu] & 2u) == 0u);
    assert((pt[((module.ImageBase + 0x2000u) >> 12) & 0x1ffu] & 2u) != 0u);
    assert((pt[((module.ImageBase + 0x0000u) >> 12) & 0x1ffu] & (1ULL << 63)) != 0u);
    assert((pt[((module.ImageBase + 0x1000u) >> 12) & 0x1ffu] & (1ULL << 63)) == 0u);
    assert((pt[((module.ImageBase + 0x2000u) >> 12) & 0x1ffu] & (1ULL << 63)) != 0u);
    assert((pt[((module.ImageBase + 0x3000u) >> 12) & 0x1ffu] & 1u) == 0u);

    /* The kernel's recursive PTE address and early SharedUserData access
       must work immediately after CR3 is replaced. */
    assert((pml4[0x1ed] & 0x000ffffffffff000ULL) == rootPa);
    assert((pml4[0x1ed] & 7u) == 3u);
    va = UINT64_C(0xfffff78000000000);
    pdpt = TableAt(&storage, pml4[(va >> 39) & 511u] & 0x000ffffffffff000ULL);
    pd = TableAt(&storage, pdpt[(va >> 30) & 511u] & 0x000ffffffffff000ULL);
    pt = TableAt(&storage, pd[(va >> 21) & 511u] & 0x000ffffffffff000ULL);
    {
        uint64_t shared = pt[(va >> 12) & 511u];
        uint64_t *sharedPage = TableAt(&storage, shared & 0x000ffffffffff000ULL);
        assert((shared & 7u) == 3u);
        assert(shared & (UINT64_C(1) << 63));
        for (size_t n = 0; n < 512u; ++n) assert(sharedPage[n] == 0);
    }

    /* A caller must not pass IA-32 PAE/non-PAE settings or live descriptor
       allocation records while constructing AMD64 tables. */
    {
        RC95LDR_NATIVE_ALLOCATION i386 = {0};
        RC95LDR_PAE_VIRTUAL_WINDOW window = {0};
        i386.Kind = RC95LDR_ALLOC_I386_BOOT_TABLES;
        i386.PhysicalBase = 0x700000u;
        i386.Length = RC95LDR_I386_BOOT_TABLES_BYTES;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
            &cpu, NULL, &storage, &module, 1u, &i386, 1u, ranges, 4u,
            &used, &rootPa) == Rc95LdrInvalidImage);
        assert(!used && !rootPa);
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
            &cpu, &window, &storage, &module, 1u, NULL, 0u, ranges, 4u,
            &used, &rootPa) == Rc95LdrInvalidParameter);
        cpu.PagingMode = RC95LDR_CPU_PAGING_I386_PAE;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
            &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
            &used, &rootPa) == Rc95LdrUnsupported);
        cpu.PagingMode = RC95LDR_CPU_PAGING_AMD64;
    }

    /* Noncanonical upper addresses and the recursive slot may not be
       admitted as arbitrary image ranges. */
    module.ImageBase = UINT64_C(0x0000800000100000);
    used = 0;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrOutOfBounds);
    module.ImageBase = UINT64_C(0xfffff68000100000);
    used = 0;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrInvalidImage);
    assert(!used && !rootPa);
    module.ImageBase = UINT64_C(0xffff800000100000);

    /* The builder independently rejects a page-sharing layout even if a
       caller bypasses the PE parser. */
    sections[1].VirtualAddress = 0x1800u;
    used = 0;
    memset(aligned, 0, arenaSize);
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrInvalidImage);

    /* Without NX support, writable non-executable data must not become RWX. */
    sections[1].VirtualAddress = 0x2000u;
    cpu.FeatureFlags &= ~RC95LDR_CPU_FEATURE_NX;
    used = 0;
    memset(aligned, 0, arenaSize);
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrUnsupported);
    assert(used == 0 && rootPa == 0);
    for (size_t Index = 0; Index < arenaSize; ++Index)
        assert(aligned[Index] == 0);
    cpu.FeatureFlags |= RC95LDR_CPU_FEATURE_NX;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, ranges, 4u,
        &used, &rootPa) == Rc95LdrSuccess);

    /* Rebuild the same inactive root after a driver and ramdisk are admitted.
       The early broad RAM map must not survive as RWX for either object. */
    {
        RC95LDR_LOADED_MODULE lateModules[2];
        RC95LDR_NATIVE_ALLOCATION backing;
        lateModules[0] = module;
        lateModules[1] = module;
        lateModules[1].ImageBase = lateModules[1].PhysicalBase = 0x00400000u;
        memset(&backing, 0, sizeof(backing));
        backing.Kind = RC95LDR_ALLOC_RAMDISK;
        backing.PhysicalBase = 0x00500000u;
        backing.Length = 0x20000u;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
            &cpu, NULL, &storage, lateModules, 2u, &backing, 1u, ranges, 4u,
            &used, &rootPa) == Rc95LdrSuccess);
        assert(rootPa == storage.PhysicalBase);
        pml4 = TableAt(&storage, rootPa);
        pdpt = TableAt(&storage, pml4[0] & 0x000ffffffffff000ULL);
        pd = TableAt(&storage, pdpt[0] & 0x000ffffffffff000ULL);
        assert(!(pd[2] & 0x80u));
        pt = TableAt(&storage, pd[2] & 0x000ffffffffff000ULL);
        assert((pt[1] & 3u) == 1u && !(pt[1] & (1ULL << 63)));
        assert((pt[2] & 3u) == 3u && (pt[2] & (1ULL << 63)));
        assert((pt[256] & 3u) == 3u && (pt[256] & (1ULL << 63)));
    }

    /* Native BIOS mapping: kernel image and retained data have aliases in
       KSEG0, but unallocated RAM and physical WIM backing do not. */
    {
        RC95LDR_NATIVE_ALLOCATION retained[2] = {0};
        uint64_t bias = RC95LDR_RC95_AMD64_BOOT_BASE;
        module.Flags = RC95LDR_MODULE_KERNEL;
        module.ImageBase = bias + module.PhysicalBase;
        retained[0].Kind = RC95LDR_ALLOC_LOADER_BLOCK;
        retained[0].PhysicalBase = 0x00400000u;
        retained[0].Length = 0x2000u;
        retained[1].Kind = RC95LDR_ALLOC_RAMDISK;
        retained[1].PhysicalBase = 0x00500000u;
        retained[1].Length = 0x2000u;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
            &cpu, NULL, &storage, &module, 1, retained, 2, ranges, 4,
            &used, &rootPa) == Rc95LdrSuccess);
        pml4 = TableAt(&storage, rootPa);
        /* Simulate the kernel dropping every lower-half PXE. */
        memset(pml4,0,256u*sizeof(*pml4));
        pdpt = TableAt(&storage,pml4[(bias>>39)&511] & 0x000ffffffffff000ULL);
        pd = TableAt(&storage,pdpt[0] & 0x000ffffffffff000ULL);
        /* Native BIOS VGA diagnostic is a single supervisor-only uncached
           NX leaf, not an identity mapping of the entire ROM/MMIO hole. */
        pt = TableAt(&storage,pd[0] & 0x000ffffffffff000ULL);
        assert(pt[0xb8] == UINT64_C(0x80000000000b801b));
        assert(pt[0xb7] == 0 && pt[0xb9] == 0);
        pt = TableAt(&storage,pd[1] & 0x000ffffffffff000ULL);
        assert((pt[257] & 0x000ffffffffff000ULL)==0x00301000u);
        assert((pt[257] & 3u)==1u && !(pt[257] & (1ULL<<63)));
        pt = TableAt(&storage,pd[2] & 0x000ffffffffff000ULL);
        assert((pt[0] & 0x000ffffffffff000ULL)==0x00400000u);
        assert((pt[0] & 3u)==3u && (pt[0] & (1ULL<<63)));
        assert(!(pt[2] & 1u) && !(pt[256] & 1u));

        /* HAL accesses its PTEs by the recursive virtual mapping. All
           parent entries exist; the leaf entries are intentionally empty. */
        assert((pml4[511] & 0x87u) == 3u);
        pdpt = TableAt(&storage, pml4[511] & 0x000ffffffffff000ULL);
        assert((pdpt[511] & 0x87u) == 3u);
        pd = TableAt(&storage, pdpt[511] & 0x000ffffffffff000ULL);
        for (size_t n = 510u; n < 512u; ++n) {
            assert((pd[n] & 0x87u) == 3u);
            pt = TableAt(&storage, pd[n] & 0x000ffffffffff000ULL);
            for (size_t j = 0; j < 512u; ++j)
                assert(pt[j] == 0);
        }
        /* An early HAL-installed LAPIC mapping can now be translated
           without allocating another paging structure. */
        va = UINT64_C(0xfffffffffffe0000);
        pt[(va >> 12) & 511u] = UINT64_C(0x80000000fee0001b);
        assert((pt[(va >> 12) & 511u] & 0x000ffffffffff000ULL) == 0xfee00000u);
        assert(pt[((va >> 12) & 511u) + 1u] == 0);
    }

    free(raw);
}

static void TestRejectsEmptyAndWrongMode(void)
{
    RC95LDR_PHYSMEM_ALLOCATION storage;
    RC95LDR_RC95_CPU_INFO cpu;
    RC95LDR_LOADED_MODULE module;
    RC95LDR_FIRMWARE_MEMORY_RANGE range;
    size_t used = 0;
    uint64_t root = 0;
    memset(&storage, 0, sizeof(storage));
    memset(&cpu, 0, sizeof(cpu));
    memset(&module, 0, sizeof(module));
    memset(&range, 0, sizeof(range));
    cpu.StructureSize = sizeof(cpu);
    cpu.Version = RC95LDR_RC95_CPU_INFO_VERSION;
    cpu.PagingMode = RC95LDR_CPU_PAGING_I386_NONPAE;
    cpu.PhysicalAddressBits = 32u;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchAmd64,
        &cpu, NULL, &storage, &module, 1u, NULL, 0u, &range, 1u,
        &used, &root) == Rc95LdrInvalidParameter);
}

static uint32_t Get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
        (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void TestI386BootTables(void)
{
    uint8_t *buffer = malloc(RC95LDR_I386_BOOT_TABLES_BYTES);
    const uint32_t base = 0x81000000u, stack = 0x82000000u;
    const uint32_t trap = 0x101234u, root = 0x300000u;
    const uint8_t *gdt, *idt, *tss;
    unsigned i;
    assert(buffer);
    memset(buffer, 0xaa, RC95LDR_I386_BOOT_TABLES_BYTES);
    assert(Rc95LdrBuildI386BootTables(buffer, RC95LDR_I386_BOOT_TABLES_BYTES - 1,
        base, stack, root, trap) == Rc95LdrInvalidParameter);
    assert(buffer[0] == 0xaa);
    assert(Rc95LdrBuildI386BootTables(buffer, RC95LDR_I386_BOOT_TABLES_BYTES,
        base, stack - 4u, root, trap) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBuildI386BootTables(buffer, RC95LDR_I386_BOOT_TABLES_BYTES,
        0x1000000u, stack, root, trap) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBuildI386BootTables(buffer, RC95LDR_I386_BOOT_TABLES_BYTES,
        base, stack, root, 0x80000000u) == Rc95LdrInvalidParameter);
    assert(buffer[0] == 0xaa);
    assert(Rc95LdrBuildI386BootTables(buffer, RC95LDR_I386_BOOT_TABLES_BYTES,
        base, stack, root, trap) == Rc95LdrSuccess);
    assert(buffer[0] == 95 && buffer[1] == 0 &&
        Get32(buffer + 2) == base + RC95LDR_I386_BOOT_GDT_OFFSET);
    assert(buffer[6] == 255 && buffer[7] == 7 &&
        Get32(buffer + 8) == base + RC95LDR_I386_BOOT_IDT_OFFSET);
    assert((Get32(buffer + RC95LDR_I386_BOOT_PHYSICAL_GDTR_OFFSET) & 0xffffu)
        == RC95LDR_I386_BOOT_GDT_LIMIT);
    assert(Get32(buffer + RC95LDR_I386_BOOT_PHYSICAL_GDTR_OFFSET + 2)
        == base - RC95LDR_RC95_I386_BOOT_BASE + RC95LDR_I386_BOOT_GDT_OFFSET);
    assert((Get32(buffer + RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET) & 0xffffu)
        == RC95LDR_I386_BOOT_IDT_LIMIT);
    assert(Get32(buffer + RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET + 2)
        == base - RC95LDR_RC95_I386_BOOT_BASE + RC95LDR_I386_BOOT_IDT_OFFSET);
    assert(RC95LDR_I386_BOOT_FRAME_OFFSET >=
        RC95LDR_I386_BOOT_PHYSICAL_IDTR_OFFSET + 6u);
    assert(RC95LDR_I386_BOOT_FRAME_OFFSET + sizeof(RC95LDR_I386_REGISTER_FRAME)
        <= RC95LDR_I386_BOOT_PCR_OFFSET);
    gdt = buffer + RC95LDR_I386_BOOT_GDT_OFFSET;
    assert(gdt[0x0d] == 0x9a && gdt[0x15] == 0x92);
    assert(gdt[0x2d] == 0x89 && gdt[0x35] == 0x92);
    assert((Get32(gdt + 0x2a) & 0xffffffu) == ((base + RC95LDR_I386_BOOT_TSS_OFFSET) & 0xffffffu));
    assert(gdt[0x2f] == (base >> 24));
    assert((Get32(gdt + 0x32) & 0xffffffu) == ((base + RC95LDR_I386_BOOT_PCR_OFFSET) & 0xffffffu));
    assert(gdt[0x37] == (base >> 24));
    idt = buffer + RC95LDR_I386_BOOT_IDT_OFFSET;
    for (i = 0; i < 256; ++i) {
        const uint8_t *gate = idt + i * 8u;
        assert((Get32(gate) & 0xffffu) == (trap & 0xffffu));
        assert((Get32(gate) >> 16) == 8u);
        assert(Get32(gate + 4) == ((trap & 0xffff0000u) | 0x8e00u));
    }
    tss = buffer + RC95LDR_I386_BOOT_TSS_OFFSET;
    assert(Get32(tss + 4) == stack && Get32(tss + 8) == 0x10u);
    assert(Get32(tss + 28) == root);
    assert((Get32(tss + 100) >> 16) == RC95LDR_I386_BOOT_TSS_BYTES);
    assert(tss[104] == 0xff && tss[RC95LDR_I386_BOOT_TSS_BYTES - 1] == 0xff);
    free(buffer);
}

/* The baseline builder requires physical == writable virtual storage.
   On Linux/x64 MAP_32BIT gives us a real, low, page-aligned test arena. */
#if defined(__linux__) && defined(__x86_64__) && defined(MAP_32BIT)
static void PutEfiDescriptor(uint8_t *Entry, uint32_t Type, uint64_t Physical,
                             uint64_t Pages, uint64_t Attribute)
{
    memcpy(Entry, &Type, 4);
    memcpy(Entry + 8, &Physical, 8);
    memcpy(Entry + 24, &Pages, 8);
    memcpy(Entry + 32, &Attribute, 8);
}

static void TestI386EfiRuntime(void)
{
    /* Deliberately use a firmware stride larger than the fixed descriptor. */
    uint8_t Map[3 * 48] = {0};
    RC95_EFI_DESCRIPTOR D;
    const uint64_t First = 0x1000000u;
    const uint64_t Va = RC95LDR_I386_EFI_RUNTIME_BASE;
    RC95LDR_RC95_NATIVE_LOADER_BLOCK Block = {0};
    RC95LDR_RC95_MEMORY_DESCRIPTOR Range = {0};
    RC95LDR_RC95_ARCH_STATE Arch = {0};
    RC95LDR_KERNEL_HANDOFF_CONTEXT Handoff = {0};
    RC95LDR_PHYSMEM_ALLOCATION Storage = {0};
    const size_t Bytes = 64u * 1024;
    uint8_t *Arena = mmap(NULL, Bytes, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    unsigned Pae;
    assert(Arena != MAP_FAILED);
    Storage.PhysicalBase = (uintptr_t)Arena;
    Storage.WritableMapping = Arena;
    Storage.MappingLength = Bytes;
    Range.BasePage = First >> 12;
    Range.PageCount = 3;
    Range.MemoryType = RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT;
    Block.MemoryRangeCount = 1;
    Block.MemoryDescriptorListHead.Flink = (uintptr_t)&Range.ListEntry;
    Range.ListEntry.Flink = (uintptr_t)&Block.MemoryDescriptorListHead;
    Handoff.Firmware = Rc95LdrFirmwareUefi;
    Handoff.Architecture = Rc95LdrNtArchI386;
    Handoff.LoaderBlockAddress = (uintptr_t)&Block;
    Handoff.ArchitectureState = (uintptr_t)&Arch;
    Arch.PageTableRoot = Storage.PhysicalBase;
    Arch.I386PageTableBase = Storage.PhysicalBase;

    for (Pae = 0; Pae < 2; ++Pae) {
        size_t Used = 4096u;
        memset(Arena, 0, Bytes);
        memset(Map, 0, sizeof(Map));
        Arch.PagingMode = Pae ? RC95LDR_CPU_PAGING_I386_PAE :
                               RC95LDR_CPU_PAGING_I386_NONPAE;
        if (Pae) {
            ((uint64_t *)Arena)[Va >> 30] = (Storage.PhysicalBase + 4096u) | 1u;
            Used += 4096u;
        }
        assert(Rc95LdrReserveI386EfiRuntimeTables(&Storage, &Used,
            Arch.PagingMode) == Rc95LdrSuccess);
        Arch.I386PageTableBytes = Used;
        PutEfiDescriptor(Map, RC95_EFI_DATA, First + 4096u, 1,
                         RC95_EFI_RUNTIME | RC95_EFI_WB);
        PutEfiDescriptor(Map + 48, RC95_EFI_CODE, First, 1,
                         RC95_EFI_RUNTIME | RC95_EFI_WB | RC95_EFI_RO);
        PutEfiDescriptor(Map + 96, RC95_EFI_MMIO, First + 8192u, 1,
                         RC95_EFI_RUNTIME | RC95_EFI_UC);
        /* Reject duplicate/overlapping physical pages before any writes. */
        PutEfiDescriptor(Map + 96, RC95_EFI_MMIO, First, 1, RC95_EFI_RUNTIME);
        assert(Rc95LdrMapI386EfiRuntime(&Handoff, Map, sizeof(Map), 48) != Rc95LdrSuccess);
        Rc95EfiReadDescriptor(Map, &D);
        assert(!D.Virtual);
        PutEfiDescriptor(Map + 96, RC95_EFI_MMIO, First + 8192u, 1,
                         RC95_EFI_RUNTIME | RC95_EFI_UC);
        Range.MemoryType = RC95LDR_RC95_MEMORY_FREE;
        assert(Rc95LdrMapI386EfiRuntime(&Handoff, Map, sizeof(Map), 48) != Rc95LdrSuccess);
        Range.MemoryType = RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT;
        assert(Rc95LdrMapI386EfiRuntime(&Handoff, Map, sizeof(Map), 48) == Rc95LdrSuccess);
        Rc95EfiReadDescriptor(Map, &D);
        assert(D.Virtual == Va + 4096u);
        Rc95EfiReadDescriptor(Map + 48, &D);
        assert(D.Virtual == Va);
        assert(Rc95EfiResolveRuntime(Map, sizeof(Map), 48, First + 4096u,
            68, 0, 0) == Va + 4096u);
        assert(Rc95EfiResolveRuntime(Map, sizeof(Map), 48, Va, 1, 1, 1) == Va);
        assert(!Rc95EfiResolveRuntime(Map, sizeof(Map), 48, Va + 4096u, 1, 1, 1));
        if (Pae) {
            assert(Rc95LdrValidateI386PaeExecutableSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va, First, 4096u) == Rc95LdrSuccess);
            assert(Rc95LdrValidateI386PaeExecutableSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va + 4096u, First + 4096u, 4096u) != Rc95LdrSuccess);
            assert(Rc95LdrValidateI386PaePageSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va, First, 4096u, 1) != Rc95LdrSuccess);
        } else {
            assert(Rc95LdrValidateI386PageSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va + 4096u, First + 4096u, 4096u, 1) == Rc95LdrSuccess);
            assert(Rc95LdrValidateI386PageSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va, First, 4096u, 1) != Rc95LdrSuccess);
        }
        Rc95LdrDiscardI386EfiRuntimeTables(&Handoff);
        if (Pae)
            assert(Rc95LdrValidateI386PaePageSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va, First, 4096u, 0) != Rc95LdrSuccess);
        else
            assert(Rc95LdrValidateI386PageSpan(Arena, Storage.PhysicalBase,
                Used, Arch.PageTableRoot, Va, First, 4096u, 0) != Rc95LdrSuccess);
    }
    assert(munmap(Arena, Bytes) == 0);
}

static void TestAmd64EfiRuntime(void)
{
    uint8_t Map[3 * 48] = {0};
    RC95_EFI_DESCRIPTOR D;
    const uint64_t First = UINT64_C(0x100200000);
    const uint64_t Va = RC95LDR_AMD64_EFI_RUNTIME_BASE;
    RC95LDR_RC95_NATIVE_LOADER_BLOCK Block = {0};
    RC95LDR_RC95_MEMORY_DESCRIPTOR Ranges[2] = {0};
    RC95LDR_RC95_ARCH_STATE Arch = {0};
    RC95LDR_KERNEL_HANDOFF_CONTEXT Handoff = {0};
    RC95LDR_PHYSMEM_ALLOCATION Storage = {0};
    const size_t Bytes = 3u * 1024u * 1024u;
    size_t Used = 4096u;
    uint8_t *Arena = mmap(NULL, Bytes, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    uint64_t *Root, *Pdpt, *Pd, *Pt;
    unsigned Slot = (unsigned)((Va >> 30) & 511u);
    assert(Arena != MAP_FAILED);
    Storage.PhysicalBase = (uintptr_t)Arena;
    Storage.WritableMapping = Arena;
    Storage.MappingLength = Bytes;
    Ranges[0].BasePage = Storage.PhysicalBase >> 12;
    Ranges[0].PageCount = Bytes >> 12;
    Ranges[0].MemoryType = RC95LDR_RC95_MEMORY_DATA;
    Ranges[1].BasePage = First >> 12;
    Ranges[1].PageCount = 3;
    Ranges[1].MemoryType = RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT;
    Block.MemoryRangeCount = 2;
    Block.MemoryDescriptorListHead.Flink = (uintptr_t)&Ranges[0].ListEntry;
    Ranges[0].ListEntry.Flink = (uintptr_t)&Ranges[1].ListEntry;
    Ranges[1].ListEntry.Flink = (uintptr_t)&Block.MemoryDescriptorListHead;
    Handoff.OsFamily = Rc95LdrOsRc95;
    Handoff.Firmware = Rc95LdrFirmwareUefi;
    Handoff.Architecture = Rc95LdrNtArchAmd64;
    Handoff.LoaderBlockAddress = (uintptr_t)&Block;
    Handoff.ArchitectureState = (uintptr_t)&Arch;
    Handoff.PageTableRoot = Arch.PageTableRoot = Storage.PhysicalBase;
    Arch.PagingMode = RC95LDR_CPU_PAGING_AMD64;
    Arch.PhysicalAddressBits = 48;
    Arch.FeatureFlags = RC95LDR_CPU_FEATURE_NX | RC95LDR_CPU_FEATURE_MSR;

    assert(Rc95LdrReserveAmd64EfiRuntimeTables(&Storage, &Used) == Rc95LdrSuccess);
    Root = (uint64_t *)Arena;
    Pdpt = TableAt(&Storage, Root[(Va >> 39) & 511u] & UINT64_C(0x000ffffffffff000));
    Pd = TableAt(&Storage, Pdpt[Slot] & UINT64_C(0x000ffffffffff000));
    Pt = TableAt(&Storage, Pd[(Va >> 21) & 511u] & UINT64_C(0x000ffffffffff000));
    assert(!Pt[0] && !Pt[1] && !Pt[2]);
    PutEfiDescriptor(Map, RC95_EFI_DATA, First + 4096, 1,
                     RC95_EFI_RUNTIME | RC95_EFI_WB);
    PutEfiDescriptor(Map + 48, RC95_EFI_CODE, First, 1,
                     RC95_EFI_RUNTIME | RC95_EFI_WB | RC95_EFI_RO);
    PutEfiDescriptor(Map + 96, RC95_EFI_MMIO, First, 1, RC95_EFI_RUNTIME);
    assert(Rc95LdrMapAmd64EfiRuntime(&Handoff, Map, sizeof(Map), 48) != Rc95LdrSuccess);
    assert(!Pt[0] && !Pt[1] && !Pt[2]);
    PutEfiDescriptor(Map + 96, RC95_EFI_MMIO, First + 8192, 1,
                     RC95_EFI_RUNTIME | RC95_EFI_UC);
    Ranges[1].MemoryType = RC95LDR_RC95_MEMORY_FREE;
    assert(Rc95LdrMapAmd64EfiRuntime(&Handoff, Map, sizeof(Map), 48) != Rc95LdrSuccess);
    Arch.PhysicalAddressBits = 32;
    Ranges[1].MemoryType = RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT;
    assert(Rc95LdrMapAmd64EfiRuntime(&Handoff, Map, sizeof(Map), 48) != Rc95LdrSuccess);
    Arch.PhysicalAddressBits = 48;
    assert(Rc95LdrMapAmd64EfiRuntime(&Handoff, Map, sizeof(Map), 48) == Rc95LdrSuccess);
    Rc95EfiReadDescriptor(Map, &D);
    assert(D.Virtual == Va + 4096u);
    assert(Pt[0] == (First | 1u));
    assert(Pt[1] == ((First + 4096u) | 3u | (UINT64_C(1) << 63)));
    assert(Pt[2] == ((First + 8192u) | 0x1bu | (UINT64_C(1) << 63)));
    Rc95LdrDiscardAmd64EfiRuntimeTables(&Handoff);
    assert(!Pdpt[Slot]);
    assert(munmap(Arena, Bytes) == 0);
}

static void TestI386Baseline(void)
{
    RC95LDR_PHYSMEM_ALLOCATION storage = {0};
    RC95LDR_RC95_CPU_INFO cpu = {0};
    RC95LDR_LOADED_MODULE mod = {0};
    RC95LDR_PE_SECTION_INFO sections[2] = {0};
    RC95LDR_FIRMWARE_MEMORY_RANGE ranges[2] = {0};
    RC95LDR_NATIVE_ALLOCATION retained = {0};
    const size_t bytes = 2u * 1024u * 1024u;
    uint8_t *arena = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    uint32_t *pd, *pt;
    uint64_t root = 0;
    size_t used = 0;
    unsigned i, shared = (0xffdf0000u >> 12) & 1023u;
    assert(arena != MAP_FAILED);
    storage.PhysicalBase = (uintptr_t)arena;
    storage.PageCount = bytes / 4096u;
    storage.AllocationToken = arena;
    storage.WritableMapping = arena;
    storage.MappingLength = bytes;
    storage.MappingFlags = RC95LDR_PHYSMEM_MAP_WRITABLE;
    storage.State = 3;
    cpu.StructureSize = sizeof(cpu);
    cpu.Version = RC95LDR_RC95_CPU_INFO_VERSION;
    cpu.PagingMode = RC95LDR_CPU_PAGING_I386_NONPAE;
    cpu.PhysicalAddressBits = cpu.VirtualAddressBits = 32u;
    mod.Flags = RC95LDR_MODULE_KERNEL;
    mod.PhysicalBase = 0x300000u;
    mod.ImageBase = RC95LDR_RC95_I386_BOOT_BASE + mod.PhysicalBase;
    mod.PhysicalSize = mod.ImageSize = 0x4000u;
    mod.PeSizeOfHeaders = 0x400;
    mod.PeSections = sections;
    mod.PeSectionCount = 2;
    sections[0].VirtualAddress = 0x1000;
    sections[0].VirtualSize = sections[0].MappedSize = 0x1000;
    sections[0].Characteristics = RC95LDR_PE_SCN_MEM_READ | RC95LDR_PE_SCN_MEM_EXECUTE;
    sections[1] = sections[0];
    sections[1].VirtualAddress = 0x2000;
    sections[1].Characteristics = RC95LDR_PE_SCN_MEM_READ | RC95LDR_PE_SCN_MEM_WRITE;
    ranges[0].Base = 0x100000u;
    ranges[0].Length = 0x1000000u;
    ranges[0].Kind = Rc95LdrFirmwareMemoryAvailable;
    ranges[1].Base = 0xc0000000u;
    ranges[1].Length = 0x1000000u;
    ranges[1].Kind = Rc95LdrFirmwareMemoryAvailable;
    retained.Kind = RC95LDR_ALLOC_LOADER_BLOCK;
    retained.PhysicalBase = 0x800000u;
    retained.Length = 0x2000u;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
        &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
        &used, &root) == Rc95LdrSuccess);
    pd = (uint32_t *)arena;
    assert(pd[768] == ((uint32_t)root | 3u));
    pt = (uint32_t *)TableAt(&storage, pd[512] & 0xfffff000u);
    assert(pt[0x301] == 0x301001u && pt[0x302] == 0x302003u);
    assert(pt[0x303] == 0);
    pt = (uint32_t *)TableAt(&storage, pd[514] & 0xfffff000u);
    assert(pt[0] == 0x800003u && pt[1] == 0x801003u && pt[2] == 0);
    pt = (uint32_t *)TableAt(&storage, pd[769] & 0xfffff000u);
    for (i = 0; i < 1024; ++i) assert(pt[i] == 0);
    assert(!pd[770]);
    pt = (uint32_t *)TableAt(&storage, pd[1023] & 0xfffff000u);
    for (i = 0; i < 1024; ++i)
        if (i == shared) assert((pt[i] & 7u) == 3u);
        else assert(pt[i] == 0);
    assert(Rc95LdrValidateI386BootRoot(arena, root, used, root, 0) == Rc95LdrSuccess);
    {
        uint32_t saved = pd[768];
        pd[768] = 0;
        assert(Rc95LdrValidateI386BootRoot(arena, root, used, root, 0) == Rc95LdrInvalidImage);
        pd[768] = saved;
    }
    assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
        0xc0300000u, root, 4096, 1) == Rc95LdrSuccess);
    assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
        0x80800000u, 0x800000u, 8192, 1) == Rc95LdrSuccess);
    assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
        0x80301000u, 0x301000u, 4096, 1) == Rc95LdrInvalidImage);
    assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
        0x80800000u, 0x800000u, 8193, 1) == Rc95LdrInvalidImage);
    {
        uint32_t saved = pd[514];
        pd[514] |= 4u;
        assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
            0x80800000u, 0x800000u, 4096, 1) == Rc95LdrInvalidImage);
        pd[514] = (uint32_t)(root + used) | 3u;
        assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
            0x80800000u, 0x800000u, 4096, 1) == Rc95LdrInvalidImage);
        pd[514] = saved;
    }
    /* Non-PAE shares the kernel's PFN database/system-PTE boundary. */
    retained.PhysicalBase = RC95LDR_RC95_I386_BOOT_LIMIT - 4096u;
    retained.Length = 4096u;
    retained.Kind = RC95LDR_ALLOC_I386_BOOT_TABLES;
    used = 0;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
        &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
        &used, &root) == Rc95LdrSuccess);
    assert(Rc95LdrValidateI386PageSpan(arena, root, used, root,
        RC95LDR_RC95_I386_BOOT_BASE + retained.PhysicalBase,
        retained.PhysicalBase, 4096, 1) == Rc95LdrSuccess);
    retained.Length = 8192u;
    used = 0;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
        &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
        &used, &root) == Rc95LdrOutOfBounds);
    retained.PhysicalBase = 0x800000u;
    retained.Length = 0x2000u;
    mod.PhysicalBase = RC95LDR_RC95_I386_BOOT_LIMIT;
    mod.ImageBase = RC95LDR_RC95_I386_BOOT_BASE + mod.PhysicalBase;
    used = 0;
    assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
        &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
        &used, &root) == Rc95LdrInvalidImage);
    mod.PhysicalBase = 0x300000u;
    mod.ImageBase = RC95LDR_RC95_I386_BOOT_BASE + mod.PhysicalBase;
    /* Build the matching native PAE root in the same low arena. */
    {
        uint64_t *pdpt, *pd3, *pd2, *leaf;
        const uint64_t mask = UINT64_C(0x000ffffffffff000);
        cpu.PagingMode = RC95LDR_CPU_PAGING_I386_PAE;
        retained.Kind = RC95LDR_ALLOC_I386_BOOT_TABLES;
        cpu.PhysicalAddressBits = 36;
        cpu.FeatureFlags = RC95LDR_CPU_FEATURE_PAE | RC95LDR_CPU_FEATURE_CX8 |
            RC95LDR_CPU_FEATURE_NX | RC95LDR_CPU_FEATURE_MSR;
        ranges[1].Base = UINT64_C(0xfffff000);
        ranges[1].Length = UINT64_C(0x40000000);
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
            &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
            &used, &root) == Rc95LdrSuccess);
        pdpt = (uint64_t *)arena;
        assert(Rc95LdrValidateI386BootRoot(arena, root, used, root, 1) == Rc95LdrSuccess);
        pd3 = TableAt(&storage, pdpt[3] & mask);
        /* Even a coherent recursive alias must not share two PDPTE directories. */
        {
            uint64_t savedPdpt = pdpt[0], savedAlias = pd3[0];
            pdpt[0] = pdpt[1];
            pd3[0] = pdpt[1] | 2u;
            assert(Rc95LdrValidateI386BootRoot(arena, root, used, root, 1) == Rc95LdrInvalidImage);
            pdpt[0] = savedPdpt;
            pd3[0] = savedAlias;
        }
        pd2 = TableAt(&storage, pdpt[2] & mask);
        for (i = 0; i < 4; ++i) {
            assert((pdpt[i] & ~mask) == 1);
            assert(pd3[i] == (pdpt[i] | 2));
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0xc0600000u + i * 4096u, pdpt[i] & mask, 4096, 1) == Rc95LdrSuccess);
        }
        assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
            0xc09ff000u, root, 4096, 1) == Rc95LdrSuccess);
        assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
            0x80800000u, 0x800000u, 8192, 1) == Rc95LdrSuccess);
        assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
            0x80301000u, 0x301000u, 4096, 1) == Rc95LdrInvalidImage);
        leaf = TableAt(&storage, pd2[1] & mask);
        assert(leaf[257] == UINT64_C(0x301001));
        assert(leaf[258] == UINT64_C(0x8000000000302003));
        assert(Rc95LdrValidateI386PaeExecutableSpan(arena, root, used, root,
            0x80301000u, 0x301000u, 1) == Rc95LdrSuccess);
        assert(Rc95LdrValidateI386PaeExecutableSpan(arena, root, used, root,
            0x80302000u, 0x302000u, 1) == Rc95LdrInvalidImage);
        /* An instruction stream spanning into an NX page must fail even
           when its first instruction is in an executable page. */
        assert(Rc95LdrValidateI386PaeExecutableSpan(arena, root, used, root,
            0x80301fffu, 0x301fffu, 2) == Rc95LdrInvalidImage);
        pd2[1] |= UINT64_C(1) << 63;
        assert(Rc95LdrValidateI386PaeExecutableSpan(arena, root, used, root,
            0x80301000u, 0x301000u, 1) == Rc95LdrInvalidImage);
        pd2[1] &= ~(UINT64_C(1) << 63);
        leaf = TableAt(&storage, pd3[510] & mask);
        assert((leaf[(0xffdf0000u >> 12) & 511] & 7) == 3);
        assert(pd3[511] & 1);
        assert(!pd3[5] && !pd3[509]);
        /* Reject invalid PDPTE reserved bits and an out-of-arena table. */
        pdpt[2] |= 2;
        assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
            0x80800000u, 0x800000u, 4096, 1) == Rc95LdrInvalidImage);
        pdpt[2] &= ~UINT64_C(2);
        {
            uint64_t original = pd2[4];
            pd2[4] = (root + used) | 3;
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0x80800000u, 0x800000u, 4096, 1) == Rc95LdrInvalidImage);
            pd2[4] = original;
            leaf = TableAt(&storage, original & mask);
            leaf[0] = UINT64_C(0x100000003);
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0x80800000u, UINT64_C(0x100000000), 4096, 1) == Rc95LdrSuccess);
            /* Reject high/reserved bits rather than masking them away. */
            leaf[0] |= UINT64_C(1) << 55;
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0x80800000u, UINT64_C(0x100000000), 4096, 1) == Rc95LdrInvalidImage);
            leaf[0] &= ~(UINT64_C(1) << 55);
            pd2[4] |= UINT64_C(1) << 40;
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0x80800000u, UINT64_C(0x100000000), 4096, 1) == Rc95LdrInvalidImage);
            pd2[4] = original;
            leaf[0] = UINT64_C(0x4000000003);
            assert(Rc95LdrValidateI386PaePageSpan(arena, root, used, root,
                0x80800000u, UINT64_C(0x4000000000), 4096, 1) == Rc95LdrInvalidParameter);
        }
        /* Preserve a system-PTE reserve before the kernel's fixed PFN database. */
        retained.PhysicalBase = RC95LDR_RC95_I386_PAE_BOOT_LIMIT - 4096u;
        retained.Length = 4096u;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
            &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
            &used, &root) == Rc95LdrSuccess);
        retained.Length = 8192u;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
            &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
            &used, &root) == Rc95LdrOutOfBounds);
        retained.PhysicalBase = 0x800000u;
        retained.Length = 0x2000u;
        cpu.FeatureFlags &= ~RC95LDR_CPU_FEATURE_NX;
        used = 0;
        assert(Rc95LdrBuildBaselinePageTables(NULL, Rc95LdrNtArchI386,
            &cpu, NULL, &storage, &mod, 1, &retained, 1, ranges, 2,
            &used, &root) == Rc95LdrUnsupported);
    }
    assert(munmap(arena, bytes) == 0);
}
#endif

static void TestEfiHalPolicy(void)
{
    /* EFI wall-clock fields retain subsecond precision, Gregorian leap days
       and calendar bounds. Reject malformed firmware data before NT math. */
    assert(Rc95EfiClockFieldsValid(1900, 1, 1, 0, 0, 0, 0));
    assert(Rc95EfiClockFieldsValid(2000, 2, 29, 23, 59, 59, 999999999u));
    assert(Rc95EfiClockFieldsValid(9999, 12, 31, 23, 59, 59, 0));
    assert(!Rc95EfiClockFieldsValid(2100, 2, 29, 0, 0, 0, 0));
    assert(!Rc95EfiClockFieldsValid(2026, 4, 31, 0, 0, 0, 0));
    assert(!Rc95EfiClockFieldsValid(2026, 0, 1, 0, 0, 0, 0));
    assert(!Rc95EfiClockFieldsValid(2026, 1, 1, 24, 0, 0, 0));
    assert(!Rc95EfiClockFieldsValid(2026, 1, 1, 0, 0, 60, 0));
    assert(!Rc95EfiClockFieldsValid(2026, 1, 1, 0, 0, 0, 1000000000u));
    assert(!Rc95EfiClockFieldsValid(1899, 12, 31, 0, 0, 0, 0));
    assert(Rc95EfiClockMetadataValid(RC95_EFI_UNSPECIFIED_TIMEZONE, 0));
    assert(Rc95EfiClockMetadataValid(-1440, 3));
    assert(Rc95EfiClockMetadataValid(1440, 1));
    assert(!Rc95EfiClockMetadataValid(1441, 0));
    assert(!Rc95EfiClockMetadataValid(0, 4));

    /* The high-IRQL reset fallback must never accept malformed or
       unsupported FADT generic-address encodings. */
    assert(Rc95EfiResetAddressValid(1, 8, 0, 1, 0xcf9));
    assert(Rc95EfiResetAddressValid(0, 8, 0, 0, 0xfed00000));
    assert(!Rc95EfiResetAddressValid(1, 8, 0, 1, 0x10000));
    assert(!Rc95EfiResetAddressValid(0, 8, 0, 1, 0));
    assert(!Rc95EfiResetAddressValid(0, 16, 0, 2, 0xfed00000));
    assert(!Rc95EfiResetAddressValid(0, 8, 1, 1, 0xfed00000));
    assert(!Rc95EfiResetAddressValid(2, 8, 0, 1, 0xcf9));
}

int main(void)
{
    TestEfiHalPolicy();
    TestI386BootTables();
#if defined(__linux__) && defined(__x86_64__) && defined(MAP_32BIT)
    TestI386Baseline();
    TestI386EfiRuntime();
    TestAmd64EfiRuntime();
#endif
    TestBuildsAmd64Baseline();
    TestRejectsEmptyAndWrongMode();
    return 0;
}




