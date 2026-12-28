#include "include/rc95ldrrc95nativeprovider.h"
#include "include/rc95ldrphysmem.h"
#include <reactos/rc95ldr/efiruntime.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define PT_PAGE 4096ULL
#define PT_PRESENT 0x001ULL
#define PT_WRITE 0x002ULL
#define PT_LARGE 0x080ULL
#define PT_ADDR 0x000ffffffffff000ULL
#define PT_LARGE_ADDR 0x000fffffffe00000ULL
#define PT_2M 0x200000ULL
#define PT_NX (1ULL << 63)
#define PT_SECTION_WRITE 0x80000000u
/* NT AMD64 PTE_BASE is 0xfffff68000000000; the corresponding PML4
   entry is recursive. KUSER_SHARED_DATA must be writable by the kernel
   before its memory manager starts (and must not be user-accessible here). */
#define PT_I386_SELF_INDEX 768u /* PTE_BASE = 0xc0000000 */
#define PT_I386_HYPER_INDEX 769u /* HYPER_SPACE = 0xc0400000 */
#define PT_I386_HAL_INDEX 1023u /* 0xffc00000..0xffffffff */
#define PT_I386_SHARED_DATA UINT64_C(0xffdf0000)
#define PT_AMD64_SELF_INDEX 0x1edu
#define PT_AMD64_SHARED_DATA UINT64_C(0xfffff78000000000)

typedef struct _PT_BUILD {
    RC95LDR_PHYSMEM_ALLOCATION *Storage;
    size_t Used;
    uint32_t Mode;
    uint32_t PhysicalBits;
    uint32_t NxEnabled;
    uint32_t HigherHalf;
    uint64_t BootBias, BootLimit;
    uint64_t PhysicalLimit;
    uint64_t VirtualLimit;
} PT_BUILD;

static int PtAdd(uint64_t a, uint64_t b, uint64_t *v)
{
    if (b > UINT64_MAX - a) return 0;
    *v = a + b;
    return 1;
}

static int PtCanonical(uint64_t v, uint32_t bits)
{
    uint64_t top;
    if (bits < 32 || bits > 63) return 0;
    top = v >> bits;
    return (v & (UINT64_C(1) << (bits - 1u))) ?
        top == ((UINT64_C(1) << (64u - bits)) - 1u) : top == 0;
}

static RC95LDR_STATUS PtAllocate(PT_BUILD *b, uint64_t **table, uint64_t *pa)
{
    size_t off;
    if (!b || !table || !pa || (b->Used & (PT_PAGE - 1u)) ||
        b->Used > b->Storage->MappingLength ||
        PT_PAGE > b->Storage->MappingLength - b->Used)
        return Rc95LdrBufferTooSmall;
    off = b->Used;
    b->Used += (size_t)PT_PAGE;
    *table = (uint64_t *)((uint8_t *)b->Storage->WritableMapping + off);
    *pa = b->Storage->PhysicalBase + off;
    if ((*pa & (PT_PAGE - 1u)) || *pa >= b->PhysicalLimit ||
        PT_PAGE > b->PhysicalLimit - *pa)
        return Rc95LdrOutOfBounds;
    memset(*table, 0, (size_t)PT_PAGE);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS PtChild(PT_BUILD *b, uint64_t *parent,
                              uint64_t **child)
{
    uint64_t pa;
    RC95LDR_STATUS st;
    size_t off;
    if (!(*parent & PT_PRESENT)) {
        st = PtAllocate(b, child, &pa);
        if (st != Rc95LdrSuccess) return st;
        *parent = (pa & PT_ADDR) | PT_PRESENT | PT_WRITE;
        return Rc95LdrSuccess;
    }
    if (*parent & PT_LARGE) return Rc95LdrInvalidImage;
    pa = *parent & PT_ADDR;
    if (pa < b->Storage->PhysicalBase) return Rc95LdrInvalidImage;
    pa -= b->Storage->PhysicalBase;
    if ((pa & (PT_PAGE - 1u)) || pa > b->Storage->MappingLength ||
        PT_PAGE > b->Storage->MappingLength - (size_t)pa)
        return Rc95LdrInvalidImage;
    off = (size_t)pa;
    *child = (uint64_t *)((uint8_t *)b->Storage->WritableMapping + off);
    *parent |= PT_WRITE;
    return Rc95LdrSuccess;
}

/* The AMD64 HAL edits PTEs through the recursive mapping before MmInit.
   Reserve the entire 4 MiB HAL aperture, but do not map arbitrary RAM or
   MMIO into it: the HAL owns the leaf PTEs. */
static RC95LDR_STATUS PtPrepareAmd64HalWindow(PT_BUILD *b, uint64_t *root)
{
    uint64_t *pdpt, *pd, *pt;
    unsigned i, j;
    RC95LDR_STATUS st;
    st = PtChild(b, &root[511], &pdpt);
    if (st != Rc95LdrSuccess) return st;
    st = PtChild(b, &pdpt[511], &pd);
    if (st != Rc95LdrSuccess) return st;
    /* 0xffffffffffc00000 through 0xffffffffffffffff. */
    for (i = 510; i < 512; ++i) {
        st = PtChild(b, &pd[i], &pt);
        if (st != Rc95LdrSuccess) return st;
        for (j = 0; j < 512; ++j)
            if (pt[j] != 0) return Rc95LdrInvalidImage;
    }
    return Rc95LdrSuccess;
}

/* Install a non-PAE page table without populating any leaf. */
static RC95LDR_STATUS PtReserveI386Table(PT_BUILD *b, uint32_t *pd, unsigned index)
{
    uint64_t *table, pa;
    RC95LDR_STATUS st;
    if (pd[index]) return Rc95LdrInvalidImage;
    st = PtAllocate(b, &table, &pa);
    if (st != Rc95LdrSuccess) return st;
    if (pa > UINT32_MAX) return Rc95LdrOutOfBounds;
    pd[index] = (uint32_t)pa | 3u;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS PtMap4K(PT_BUILD *b, uint64_t va, uint64_t pa, int writable, int executable)
{
    uint64_t *l4 = NULL, *l3 = NULL, *l2 = NULL, *l1 = NULL;
    uint64_t *entry;
    RC95LDR_STATUS st;
    if ((va | pa) & (PT_PAGE - 1u) || pa >= b->PhysicalLimit)
        return Rc95LdrInvalidParameter;
    if (b->Mode == RC95LDR_CPU_PAGING_I386_NONPAE) {
        uint32_t *pd = (uint32_t *)b->Storage->WritableMapping;
        uint32_t *pt;
        uint64_t *allocatedTable;
        uint32_t pde = pd[(va >> 22) & 0x3ffu];
        if (!(pde & 1u)) {
            uint64_t tablePa;
            st = PtAllocate(b, &allocatedTable, &tablePa);
            if (st != Rc95LdrSuccess) return st;
            if (tablePa > 0xfffff000ULL) return Rc95LdrOutOfBounds;
            pt = (uint32_t *)allocatedTable;
            pd[(va >> 22) & 0x3ffu] = (uint32_t)tablePa | 3u;
        } else {
            uint64_t off = pde & 0xfffff000u;
            if (off < b->Storage->PhysicalBase) return Rc95LdrInvalidImage;
            off -= b->Storage->PhysicalBase;
            if (off > b->Storage->MappingLength ||
                PT_PAGE > b->Storage->MappingLength - (size_t)off)
                return Rc95LdrInvalidImage;
            pt = (uint32_t *)((uint8_t *)b->Storage->WritableMapping + (size_t)off);
        }
        if (pt[(va >> 12) & 0x3ffu] & 1u)
            return ((pt[(va >> 12) & 0x3ffu] & 0xfffff000u) == pa &&
                    (((pt[(va >> 12) & 0x3ffu] & 2u) != 0) == (writable != 0))) ?
                Rc95LdrSuccess : Rc95LdrInvalidImage;
        pt[(va >> 12) & 0x3ffu] = (uint32_t)pa | 1u | (writable ? 2u : 0u);
        return Rc95LdrSuccess;
    }

    l4 = (uint64_t *)b->Storage->WritableMapping;
    if (b->Mode == RC95LDR_CPU_PAGING_I386_PAE) {
        st = PtChild(b, &l4[(va >> 30) & 3u], &l3);
        if (st != Rc95LdrSuccess) return st;
        /* In legacy PAE mode PDPTE.RW is reserved; keep only Present. */
        l4[(va >> 30) & 3u] &= ~PT_WRITE;
        if (l3[(va >> 21) & 0x1ffu] & PT_LARGE) {
            uint64_t large = l3[(va >> 21) & 0x1ffu];
            return ((large & PT_LARGE_ADDR) == (pa & PT_LARGE_ADDR) &&
                    (va & (PT_2M - 1u)) == (pa & (PT_2M - 1u)) &&
                    ((large & PT_WRITE) != 0) == (writable != 0) &&
                    ((large & PT_NX) != 0) == ((b->NxEnabled && !executable) != 0)) ?
                Rc95LdrSuccess : Rc95LdrInvalidImage;
        }
        st = PtChild(b, &l3[(va >> 21) & 0x1ffu], &l2);
        if (st != Rc95LdrSuccess) return st;
        entry = &l2[(va >> 12) & 0x1ffu];
    } else {
        st = PtChild(b, &l4[(va >> 39) & 0x1ffu], &l3);
        if (st != Rc95LdrSuccess) return st;
        st = PtChild(b, &l3[(va >> 30) & 0x1ffu], &l2);
        if (st != Rc95LdrSuccess) return st;
        if (l2[(va >> 21) & 0x1ffu] & PT_LARGE) {
            uint64_t large = l2[(va >> 21) & 0x1ffu];
            return ((large & PT_LARGE_ADDR) == (pa & PT_LARGE_ADDR) &&
                    (va & (PT_2M - 1u)) == (pa & (PT_2M - 1u)) &&
                    ((large & PT_WRITE) != 0) == (writable != 0) &&
                    ((large & PT_NX) != 0) == ((b->NxEnabled && !executable) != 0)) ?
                Rc95LdrSuccess : Rc95LdrInvalidImage;
        }
        st = PtChild(b, &l2[(va >> 21) & 0x1ffu], &l1);
        if (st != Rc95LdrSuccess) return st;
        entry = &l1[(va >> 12) & 0x1ffu];
    }
    if (*entry & PT_PRESENT)
        return ((*entry & PT_ADDR) == pa && (((*entry & PT_WRITE) != 0) == (writable != 0)) &&
            (((*entry & PT_NX) != 0) == ((b->NxEnabled && !executable) != 0))) ?
            Rc95LdrSuccess : Rc95LdrInvalidImage;
    /* x86 has no read-disable PTE bit. Preserve PE write intent exactly.
       AMD64 NX is emitted only when the transfer stub is instructed to set
       EFER.NXE before loading this CR3. */
    *entry = (pa & PT_ADDR) | PT_PRESENT | (writable ? PT_WRITE : 0u) |
        ((b->NxEnabled && !executable) ? PT_NX : 0u);
    return Rc95LdrSuccess;
}

/* Only the native higher-half boot path needs this VGA page. It is not
   part of available RAM and must not be mapped through a large RAM leaf.
   PAT index 3 (PCD | PWT) selects UC on both the reset and kernel PAT. */
static RC95LDR_STATUS PtMapAmd64BootVga(PT_BUILD *b, uint64_t *root)
{
    const uint64_t va = RC95LDR_RC95_AMD64_BOOT_VGA_VIRTUAL;
    uint64_t *pdpt, *pd, *pt;
    RC95LDR_STATUS st;
    st = PtMap4K(b, va, RC95LDR_RC95_AMD64_BOOT_VGA_PHYSICAL, 1, 0);
    if (st != Rc95LdrSuccess) return st;
    st = PtChild(b, &root[(va >> 39) & 511u], &pdpt);
    if (st != Rc95LdrSuccess) return st;
    st = PtChild(b, &pdpt[(va >> 30) & 511u], &pd);
    if (st != Rc95LdrSuccess) return st;
    st = PtChild(b, &pd[(va >> 21) & 511u], &pt);
    if (st != Rc95LdrSuccess) return st;
    pt[(va >> 12) & 511u] |= UINT64_C(0x18);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS PtMap2M(PT_BUILD *b, uint64_t va, uint64_t pa)
{
    uint64_t *root, *pdpt, *pd;
    RC95LDR_STATUS st;
    if (b->Mode == RC95LDR_CPU_PAGING_I386_NONPAE ||
        ((va | pa) & (PT_2M - 1u)))
        return Rc95LdrUnsupported;
    root = (uint64_t *)b->Storage->WritableMapping;
    if (b->Mode == RC95LDR_CPU_PAGING_I386_PAE) {
        st = PtChild(b, &root[(va >> 30) & 3u], &pd);
        if (st != Rc95LdrSuccess) return st;
        /* In legacy PAE mode PDPTE.RW is reserved; keep only Present. */
        root[(va >> 30) & 3u] &= ~PT_WRITE;
    } else {
        st = PtChild(b, &root[(va >> 39) & 0x1ffu], &pdpt);
        if (st != Rc95LdrSuccess) return st;
        st = PtChild(b, &pdpt[(va >> 30) & 0x1ffu], &pd);
        if (st != Rc95LdrSuccess) return st;
    }
    if (pd[(va >> 21) & 0x1ffu] & PT_PRESENT) {
        uint64_t old = pd[(va >> 21) & 0x1ffu];
        if (old & PT_LARGE)
            return ((old & PT_LARGE_ADDR) == (pa & PT_LARGE_ADDR)) ?
                Rc95LdrSuccess : Rc95LdrInvalidImage;
        return Rc95LdrUnsupported; /* caller fills an existing PT page-by-page */
    }
    pd[(va >> 21) & 0x1ffu] = (pa & PT_LARGE_ADDR) |
        PT_PRESENT | PT_WRITE | PT_LARGE;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS PtMapRange(PT_BUILD *b, uint64_t va, uint64_t pa,
                                 uint64_t length, int writable, int executable)
{
    uint64_t offset;
    if (!length || ((va | pa | length) & (PT_PAGE - 1u)))
        return Rc95LdrInvalidParameter;
    for (offset = 0; offset < length; offset += PT_PAGE) {
        RC95LDR_STATUS st = PtMap4K(b, va + offset, pa + offset, writable, executable);
        if (st != Rc95LdrSuccess) return st;
    }
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
PtValidateModuleSections(const RC95LDR_LOADED_MODULE *m)
{
    uint64_t headerBytes, headerEnd;
    uint32_t i, j;
    if (!m || !m->PeSections || !m->PeSectionCount ||
        m->PeSectionCount > RC95LDR_PE_MAX_SECTIONS || !m->PeSizeOfHeaders ||
        m->PeSizeOfHeaders > m->ImageSize ||
        !PtAdd(m->PeSizeOfHeaders, PT_PAGE - 1u, &headerBytes))
        return Rc95LdrInvalidImage;
    headerBytes &= ~(PT_PAGE - 1u);
    if (!headerBytes || headerBytes > m->ImageSize)
        return Rc95LdrInvalidImage;
    headerEnd = headerBytes;
    for (i = 0; i < m->PeSectionCount; ++i) {
        const RC95LDR_PE_SECTION_INFO *a = &m->PeSections[i];
        uint64_t end, first, last;
        if (!a->MappedSize)
            continue;
        if (a->MappedSize < a->VirtualSize ||
            !PtAdd(a->VirtualAddress, a->MappedSize, &end) ||
            end > m->ImageSize ||
            !PtAdd(end, PT_PAGE - 1u, &last))
            return Rc95LdrInvalidImage;
        first = a->VirtualAddress & ~(PT_PAGE - 1u);
        last &= ~(PT_PAGE - 1u);
        if (first < headerEnd || last <= first ||
            last > ((m->ImageSize + PT_PAGE - 1u) & ~(PT_PAGE - 1u)))
            return Rc95LdrInvalidImage;
        for (j = 0; j < i; ++j) {
            const RC95LDR_PE_SECTION_INFO *b = &m->PeSections[j];
            uint64_t bEnd, bLast, bFirst;
            if (!b->MappedSize) continue;
            if (!PtAdd(b->VirtualAddress, b->MappedSize, &bEnd) ||
                !PtAdd(bEnd, PT_PAGE - 1u, &bLast))
                return Rc95LdrInvalidImage;
            bFirst = b->VirtualAddress & ~(PT_PAGE - 1u);
            bLast &= ~(PT_PAGE - 1u);
            if (first < bLast && bFirst < last)
                return Rc95LdrInvalidImage;
        }
    }
    return Rc95LdrSuccess;
}

static int PtModuleCovers(const RC95LDR_LOADED_MODULE *modules,
                          uint32_t count, uint64_t address)
{
    uint32_t i;
    for (i = 0; i < count; ++i) {
        uint64_t end;
        if (modules[i].ImageSize &&
            PtAdd(modules[i].ImageBase, modules[i].ImageSize, &end) &&
            address >= modules[i].ImageBase && address < end)
            return 1;
    }
    return 0;
}

static int PtModulePhysicalCovers(const RC95LDR_LOADED_MODULE *modules,
                                uint32_t count, uint64_t address)
{
    uint32_t i;
    for (i = 0; i < count; ++i) {
        uint64_t end;
        if (modules[i].PhysicalSize &&
            PtAdd(modules[i].PhysicalBase, modules[i].PhysicalSize, &end) &&
            address >= modules[i].PhysicalBase && address < end)
            return 1;
    }
    return 0;
}

static int PtModulePhysicalOverlaps(const RC95LDR_LOADED_MODULE *modules,
                                    uint32_t count, uint64_t base,
                                    uint64_t length)
{
    uint32_t i;
    uint64_t end;
    if (!PtAdd(base, length, &end)) return 1;
    for (i = 0; i < count; ++i) {
        uint64_t moduleEnd;
        if (modules[i].PhysicalSize &&
            PtAdd(modules[i].PhysicalBase, modules[i].PhysicalSize, &moduleEnd) &&
            base < moduleEnd && modules[i].PhysicalBase < end)
            return 1;
    }
    return 0;
}

static int PtModuleOverlaps(const RC95LDR_LOADED_MODULE *modules,
                            uint32_t count, uint64_t base, uint64_t length)
{
    uint32_t i;
    uint64_t end;
    if (!PtAdd(base, length, &end)) return 1;
    for (i = 0; i < count; ++i) {
        uint64_t moduleEnd;
        if (PtAdd(modules[i].ImageBase, modules[i].ImageSize, &moduleEnd) &&
            base < moduleEnd && modules[i].ImageBase < end)
            return 1;
    }
    return 0;
}

static int PtAllocationCovers(const RC95LDR_NATIVE_ALLOCATION *allocations,
                              size_t count, uint64_t base, uint64_t length)
{
    size_t i;
    uint64_t end;
    if (!PtAdd(base, length, &end)) return 1;
    for (i = 0; i < count; ++i) {
        uint64_t allocationEnd;
        if (PtAdd(allocations[i].PhysicalBase, allocations[i].Length,
                &allocationEnd) &&
            base < allocationEnd && allocations[i].PhysicalBase < end)
            return 1;
    }
    return 0;
}

static RC95LDR_STATUS PtMapAvailableRange(PT_BUILD *b, uint64_t base,
                                          uint64_t length,
                                          const RC95LDR_LOADED_MODULE *modules,
                                          uint32_t moduleCount,
                                          const RC95LDR_NATIVE_ALLOCATION *allocations,
                                          size_t allocationCount,
                                          const RC95LDR_PAE_VIRTUAL_WINDOW *window)
{
    uint64_t end, cursor, limit = b->PhysicalLimit;
    if (b->VirtualLimit && limit > b->VirtualLimit) limit = b->VirtualLimit;
    /* Do not identity-map RAM over the IA-32 system VA range. It is used
       for the boot image aliases, recursive PTEs, hyperspace and HAL. */
    if ((b->Mode == RC95LDR_CPU_PAGING_I386_NONPAE ||
         (b->Mode == RC95LDR_CPU_PAGING_I386_PAE && !window)) &&
        limit > RC95LDR_RC95_I386_BOOT_BASE)
        limit = RC95LDR_RC95_I386_BOOT_BASE;
    if (!length || !PtAdd(base, length, &end)) return Rc95LdrCorruptData;
    if (base >= limit) return Rc95LdrSuccess;
    if (end > limit) end = limit;
    if (!PtAdd(base, PT_PAGE - 1u, &cursor)) return Rc95LdrIntegerOverflow;
    cursor &= ~(PT_PAGE - 1u);
    end &= ~(PT_PAGE - 1u);
    while (cursor < end) {
        RC95LDR_STATUS st;
        if (b->Mode != RC95LDR_CPU_PAGING_I386_NONPAE &&
            (b->Mode != RC95LDR_CPU_PAGING_I386_PAE || window) &&
            !(cursor & (PT_2M - 1u)) && end - cursor >= PT_2M &&
            !PtModuleOverlaps(modules, moduleCount, cursor, PT_2M) &&
            !PtModulePhysicalOverlaps(modules, moduleCount, cursor, PT_2M) &&
            !PtAllocationCovers(allocations, allocationCount, cursor, PT_2M) &&
            (!window || cursor + PT_2M <= window->VirtualBase ||
             cursor >= window->VirtualBase + window->Length)) {
            st = PtMap2M(b, cursor, cursor);
            if (st == Rc95LdrSuccess) {
                cursor += PT_2M;
                continue;
            }
            if (st != Rc95LdrUnsupported) return st;
        }
        if (!PtModuleCovers(modules, moduleCount, cursor) &&
            !PtModulePhysicalCovers(modules, moduleCount, cursor) &&
            !PtAllocationCovers(allocations, allocationCount, cursor, PT_PAGE) &&
            (!window || cursor < window->VirtualBase ||
             cursor >= window->VirtualBase + window->Length)) {
            st = PtMap4K(b, cursor, cursor, 1, 1);
            if (st != Rc95LdrSuccess) return st;
        }
        cursor += PT_PAGE;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBuildBaselinePageTables(
    void *Context, RC95LDR_NT_TARGET_ARCH Architecture,
    const RC95LDR_RC95_CPU_INFO *Cpu,
    const RC95LDR_PAE_VIRTUAL_WINDOW *PaeWindow,
    const RC95LDR_PHYSMEM_ALLOCATION *PageTableStorage,
    const RC95LDR_LOADED_MODULE *Modules, uint32_t ModuleCount,
    const RC95LDR_NATIVE_ALLOCATION *Allocations, size_t AllocationCount,
    const RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges, size_t RangeCount,
    size_t *PageTableStorageUsed, uint64_t *RootPhysicalAddress)
{
    PT_BUILD b;
    uint64_t rootPa, storageEnd;
    uint64_t *root;
    size_t i;
    RC95LDR_STATUS st;
    (void)Context;

    if (!Cpu || !PageTableStorage || !Modules || !ModuleCount ||
        (AllocationCount && !Allocations) ||
        AllocationCount > RC95LDR_MEMORYMAP_MAX_RESERVATIONS ||
        ModuleCount > RC95LDR_MODULE_MAX ||
        !FirmwareRanges || !RangeCount ||
        !PageTableStorageUsed || !RootPhysicalAddress ||
        (Architecture != Rc95LdrNtArchI386 && Architecture != Rc95LdrNtArchAmd64) ||
        Cpu->StructureSize < sizeof(*Cpu) ||
        Cpu->Version != RC95LDR_RC95_CPU_INFO_VERSION ||
        !PageTableStorage->WritableMapping ||
        Rc95LdrPhysMemValidate(PageTableStorage) != Rc95LdrSuccess ||
        (PageTableStorage->PhysicalBase & (PT_PAGE - 1u)) ||
        PageTableStorage->MappingLength < PT_PAGE ||
        (uint64_t)(uintptr_t)PageTableStorage->WritableMapping !=
            PageTableStorage->PhysicalBase ||
        *PageTableStorageUsed != 0)
        return Rc95LdrInvalidParameter;

    memset(&b, 0, sizeof(b));
    b.Storage = (RC95LDR_PHYSMEM_ALLOCATION *)(uintptr_t)PageTableStorage;
    b.Mode = Cpu->PagingMode;
    b.PhysicalBits = Cpu->PhysicalAddressBits;
    b.NxEnabled = (b.Mode != RC95LDR_CPU_PAGING_I386_NONPAE &&
        (Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_NX) &&
        (Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_MSR)) ? 1u : 0u;
    if (b.Mode == RC95LDR_CPU_PAGING_I386_NONPAE) {
        if (Architecture != Rc95LdrNtArchI386 || b.PhysicalBits != 32u ||
            PageTableStorage->PhysicalBase >= 0x100000000ULL ||
            PageTableStorage->MappingLength >
                0x100000000ULL - PageTableStorage->PhysicalBase)
            return Rc95LdrUnsupported;
        b.PhysicalLimit = 0x100000000ULL;
    } else if (b.Mode == RC95LDR_CPU_PAGING_I386_PAE) {
        if (Architecture != Rc95LdrNtArchI386 ||
            !(Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_PAE) ||
            !(Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_CX8) ||
            b.PhysicalBits < 32u || b.PhysicalBits > 52u ||
            PageTableStorage->PhysicalBase >= 0x100000000ULL ||
            PageTableStorage->MappingLength >
                0x100000000ULL - PageTableStorage->PhysicalBase)
            return Rc95LdrUnsupported;
        b.PhysicalLimit = 1ULL << b.PhysicalBits;
        b.VirtualLimit = 0x100000000ULL;
        if (PaeWindow && (!PaeWindow->VirtualBase || !PaeWindow->Length ||
            (PaeWindow->VirtualBase & (PT_PAGE - 1u)) ||
            (PaeWindow->Length & (PT_PAGE - 1u)) ||
            PaeWindow->VirtualBase >= b.VirtualLimit ||
            PaeWindow->Length > b.VirtualLimit - PaeWindow->VirtualBase))
            return Rc95LdrInvalidParameter;
        if (!PaeWindow && !b.NxEnabled) return Rc95LdrUnsupported;
    } else if (b.Mode == RC95LDR_CPU_PAGING_AMD64) {
        if (Architecture != Rc95LdrNtArchAmd64 ||
            !(Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_LONG_MODE) ||
            !(Cpu->FeatureFlags & RC95LDR_CPU_FEATURE_PAE) ||
            b.PhysicalBits < 32u || b.PhysicalBits > 52u ||
            Cpu->VirtualAddressBits != 48u)
            return Rc95LdrUnsupported;
        b.PhysicalLimit = 1ULL << b.PhysicalBits;
        b.VirtualLimit = 1ULL << (Cpu->VirtualAddressBits - 1u);
        if (PaeWindow) return Rc95LdrInvalidParameter;
    } else return Rc95LdrUnsupported;

    if (!PtAdd(PageTableStorage->PhysicalBase,
        PageTableStorage->MappingLength, &storageEnd) ||
        storageEnd > b.PhysicalLimit ||
        (b.VirtualLimit && storageEnd > b.VirtualLimit))
        return Rc95LdrOutOfBounds;

    if (b.Mode == RC95LDR_CPU_PAGING_AMD64 ||
        b.Mode == RC95LDR_CPU_PAGING_I386_NONPAE ||
        (b.Mode == RC95LDR_CPU_PAGING_I386_PAE && !PaeWindow)) {
        b.BootBias = b.Mode == RC95LDR_CPU_PAGING_AMD64 ?
            RC95LDR_RC95_AMD64_BOOT_BASE : RC95LDR_RC95_I386_BOOT_BASE;
        b.BootLimit = b.Mode == RC95LDR_CPU_PAGING_AMD64 ?
            RC95LDR_RC95_AMD64_BOOT_LIMIT :
            RC95LDR_RC95_I386_BOOT_LIMIT;
        for (i = 0; i < ModuleCount; ++i) {
            if ((Modules[i].Flags & RC95LDR_MODULE_KERNEL) &&
                (Modules[i].PhysicalBase < b.BootLimit ||
                 (Architecture == Rc95LdrNtArchI386 &&
                  Modules[i].PhysicalBase <= UINT32_MAX - b.BootBias)) &&
                Modules[i].ImageBase == b.BootBias + Modules[i].PhysicalBase)
                b.HigherHalf = 1;
        }
        if (b.HigherHalf) {
            for (i = 0; i < ModuleCount; ++i) {
                if (Modules[i].PhysicalBase >= b.BootLimit ||
                    Modules[i].PhysicalSize > b.BootLimit - Modules[i].PhysicalBase ||
                    Modules[i].ImageBase != b.BootBias + Modules[i].PhysicalBase)
                    return Rc95LdrInvalidImage;
            }
        }
    }
    if (b.Mode == RC95LDR_CPU_PAGING_I386_PAE && !PaeWindow && !b.HigherHalf)
        return Rc95LdrInvalidImage;
    b.Used = (size_t)PT_PAGE;
    root = (uint64_t *)PageTableStorage->WritableMapping;
    memset(root, 0, (size_t)PT_PAGE);
    rootPa = PageTableStorage->PhysicalBase;

    /* First map explicit virtual module images. This lets their page-table
       pages take precedence over the low-RAM identity map. */
    for (i = 0; i < ModuleCount; ++i) {
        uint64_t bytes, mapped;
        if (!Modules[i].ImageBase || !Modules[i].PhysicalBase ||
            !Modules[i].ImageSize || Modules[i].PhysicalSize < Modules[i].ImageSize ||
            (Modules[i].ImageBase & (PT_PAGE - 1u)) ||
            (Modules[i].PhysicalBase & (PT_PAGE - 1u)) ||
            !PtAdd(Modules[i].ImageSize, PT_PAGE - 1u, &bytes))
            { st = Rc95LdrInvalidImage; goto Rollback; }
        mapped = bytes & ~(PT_PAGE - 1u);
        if (Modules[i].PhysicalSize < mapped ||
            !PtAdd(Modules[i].ImageBase, mapped, &bytes) ||
            !PtAdd(Modules[i].PhysicalBase, mapped, &storageEnd) ||
            storageEnd > b.PhysicalLimit ||
            !PtAdd(Modules[i].PhysicalBase, Modules[i].PhysicalSize, &storageEnd) ||
            storageEnd > b.PhysicalLimit)
            { st = Rc95LdrOutOfBounds; goto Rollback; }
        if (b.Mode != RC95LDR_CPU_PAGING_AMD64 &&
            bytes > 0x100000000ULL)
            { st = Rc95LdrOutOfBounds; goto Rollback; }
        if (b.Mode == RC95LDR_CPU_PAGING_AMD64 &&
            (!PtCanonical(Modules[i].ImageBase, Cpu->VirtualAddressBits) ||
             !PtCanonical(bytes - 1u, Cpu->VirtualAddressBits) ||
             ((Modules[i].ImageBase ^ (bytes - 1u)) >> 63)))
            { st = Rc95LdrOutOfBounds; goto Rollback; }
        {
            uint32_t previousModule;
            for (previousModule = 0; previousModule < i; ++previousModule) {
                uint64_t previousVirtualBytes, previousVirtualEnd;
                uint64_t previousPhysicalEnd, currentPhysicalEnd;
                if (!PtAdd(Modules[previousModule].ImageSize,
                        PT_PAGE - 1u, &previousVirtualBytes))
                    { st = Rc95LdrIntegerOverflow; goto Rollback; }
                previousVirtualBytes &= ~(PT_PAGE - 1u);
                if (!PtAdd(Modules[previousModule].ImageBase,
                        previousVirtualBytes, &previousVirtualEnd) ||
                    !PtAdd(Modules[previousModule].PhysicalBase,
                        Modules[previousModule].PhysicalSize, &previousPhysicalEnd) ||
                    !PtAdd(Modules[i].PhysicalBase,
                        Modules[i].PhysicalSize, &currentPhysicalEnd))
                    { st = Rc95LdrIntegerOverflow; goto Rollback; }
                if ((Modules[i].ImageBase < previousVirtualEnd &&
                     Modules[previousModule].ImageBase < bytes) ||
                    (Modules[i].PhysicalBase < previousPhysicalEnd &&
                     Modules[previousModule].PhysicalBase < currentPhysicalEnd))
                    { st = Rc95LdrInvalidImage; goto Rollback; }
            }
        }
        st = PtValidateModuleSections(&Modules[i]);
        if (st != Rc95LdrSuccess) { st = st; goto Rollback; }
        {
            uint64_t headerBytes = ((uint64_t)Modules[i].PeSizeOfHeaders +
                PT_PAGE - 1u) & ~(PT_PAGE - 1u);
            st = PtMapRange(&b, Modules[i].ImageBase,
                Modules[i].PhysicalBase, headerBytes, 0, 0);
            if (st != Rc95LdrSuccess) { st = st; goto Rollback; }
            for (uint32_t sectionIndex = 0;
                 sectionIndex < Modules[i].PeSectionCount; ++sectionIndex) {
                const RC95LDR_PE_SECTION_INFO *section =
                    &Modules[i].PeSections[sectionIndex];
                uint64_t first, end, last;
                if (!section->MappedSize) continue;
                first = section->VirtualAddress & ~(PT_PAGE - 1u);
                if (!PtAdd(section->VirtualAddress, section->MappedSize, &end) ||
                    !PtAdd(end, PT_PAGE - 1u, &last))
                    { st = Rc95LdrInvalidImage; goto Rollback; }
                last &= ~(PT_PAGE - 1u);
                /* A writable, non-executable PE section requires NX. If the
                   active paging mode cannot safely enforce NX, fail closed
                   rather than publish an accidental RWX data mapping.
                   Non-PAE is an explicit IA-32 OS policy: hardware has no
                   execute-disable bit, but read-only sections stay RO. */
                if (!b.NxEnabled && b.Mode != RC95LDR_CPU_PAGING_I386_NONPAE &&
                    (section->Characteristics & PT_SECTION_WRITE) &&
                    !(section->Characteristics & RC95LDR_PE_SCN_MEM_EXECUTE))
                    { st = Rc95LdrUnsupported; goto Rollback; }
                st = PtMapRange(&b, Modules[i].ImageBase + first,
                    Modules[i].PhysicalBase + first, last - first,
                    (section->Characteristics & PT_SECTION_WRITE) != 0,
                    (section->Characteristics & RC95LDR_PE_SCN_MEM_EXECUTE) != 0);
                if (st != Rc95LdrSuccess) { st = st; goto Rollback; }
            }
        }
    }

    /* Every provider allocation remains identity mapped across the transition,
       including the page-table arena, stack, heap, loader block and metadata. */
    for (i = 0; i < AllocationCount; ++i) {
        uint64_t end;
        /* The IA-32 bootstrap descriptor workspace is not an AMD64
           allocation class. Reject a mixed architecture ledger. */
        if (Architecture == Rc95LdrNtArchAmd64 &&
            Allocations[i].Kind == RC95LDR_ALLOC_I386_BOOT_TABLES)
            { st = Rc95LdrInvalidImage; goto Rollback; }
        if (!Allocations[i].PhysicalBase || !Allocations[i].Length ||
            (Allocations[i].Length & (PT_PAGE - 1u)) ||
            !PtAdd(Allocations[i].PhysicalBase, Allocations[i].Length, &end) ||
            end > b.PhysicalLimit ||
            ((b.Mode == RC95LDR_CPU_PAGING_I386_NONPAE ||
              (b.Mode == RC95LDR_CPU_PAGING_I386_PAE && !PaeWindow)) &&
             end > RC95LDR_RC95_I386_BOOT_BASE) ||
            (b.VirtualLimit && end > b.VirtualLimit))
            { st = Rc95LdrOutOfBounds; goto Rollback; }
        st = PtMapRange(&b, Allocations[i].PhysicalBase,
                        Allocations[i].PhysicalBase,
                        Allocations[i].Length, 1,
                        !(b.Mode == RC95LDR_CPU_PAGING_AMD64 &&
                          Allocations[i].Kind == RC95LDR_ALLOC_RAMDISK));
        if (st != Rc95LdrSuccess) { st = st; goto Rollback; }
        /* Map only retained objects above the user half. Leave free RAM,
           page-table storage (recursively mapped), and the physical WIM
           archive out of this aperture. Do not create large leaves here:
           NT's initial PFN walk expects ordinary 4-KiB PTEs. */
        if (b.HigherHalf && Allocations[i].Kind != RC95LDR_ALLOC_PAGE_TABLES &&
            Allocations[i].Kind != RC95LDR_ALLOC_RAMDISK) {
            if (end > b.BootLimit) {
                st = Rc95LdrOutOfBounds; goto Rollback;
            }
            st = PtMapRange(&b, b.BootBias +
                Allocations[i].PhysicalBase, Allocations[i].PhysicalBase,
                Allocations[i].Length, 1, 0);
            if (st != Rc95LdrSuccess) goto Rollback;
        }
    }
    st = PtMapRange(&b, PageTableStorage->PhysicalBase,
                    PageTableStorage->PhysicalBase,
                    (PageTableStorage->MappingLength + PT_PAGE - 1u) & ~(PT_PAGE - 1u), 1, 1);
    if (st != Rc95LdrSuccess) { st = st; goto Rollback; }

    /* AMD64 also retains executable firmware loader ranges for the CR3
       transition; runtime firmware addresses remain physical/identity. I386 PAE
       maps the low 4-GiB aperture here; high RAM is installed in its explicit
       bounded virtual window by the provider after this callback returns. */
    for (i = 0; i < RangeCount; ++i) {
        if (FirmwareRanges[i].Kind != Rc95LdrFirmwareMemoryAvailable &&
            !(b.Mode == RC95LDR_CPU_PAGING_AMD64 &&
              (FirmwareRanges[i].Kind == Rc95LdrFirmwareMemoryLoaderTemporary ||
               FirmwareRanges[i].Kind == Rc95LdrFirmwareMemoryRuntime)))
            continue;
        st = PtMapAvailableRange(&b, FirmwareRanges[i].Base,
                                 FirmwareRanges[i].Length, Modules, ModuleCount,
                                 Allocations, AllocationCount, PaeWindow);
        if (st != Rc95LdrSuccess) { st = st; goto Rollback; }
    }

    if (b.Mode == RC95LDR_CPU_PAGING_I386_NONPAE) {
        uint32_t *pd = (uint32_t *)root;
        uint64_t *sharedPage, sharedPa;
        if (pd[PT_I386_SELF_INDEX] != 0) {
            st = Rc95LdrInvalidImage;
            goto Rollback;
        }
        st = PtReserveI386Table(&b, pd, PT_I386_HYPER_INDEX);
        if (st != Rc95LdrSuccess) goto Rollback;
        st = PtReserveI386Table(&b, pd, PT_I386_HAL_INDEX);
        if (st != Rc95LdrSuccess) goto Rollback;
        st = PtAllocate(&b, &sharedPage, &sharedPa);
        if (st != Rc95LdrSuccess) goto Rollback;
        st = PtMap4K(&b, PT_I386_SHARED_DATA, sharedPa, 1, 0);
        if (st != Rc95LdrSuccess) goto Rollback;
        pd[PT_I386_SELF_INDEX] = (uint32_t)rootPa | 3u;
    }

    if (b.Mode == RC95LDR_CPU_PAGING_I386_PAE && !PaeWindow) {
        uint64_t *pd[4], *table, *sharedPage, sharedPa;
        unsigned j;
        /* All four directories are permanently resident. The four recursive
           slots in PD3 expose 8 MiB of PTEs and a 16 KiB PDE array. */
        for (j = 0; j < 4; ++j) {
            st = PtChild(&b, &root[j], &pd[j]);
            if (st != Rc95LdrSuccess) goto Rollback;
            root[j] &= ~PT_WRITE;
        }
        for (j = 0; j < 5; ++j)
            if (pd[3][j]) { st = Rc95LdrInvalidImage; goto Rollback; }
        for (j = 510; j < 512; ++j) {
            if (pd[3][j]) { st = Rc95LdrInvalidImage; goto Rollback; }
            st = PtChild(&b, &pd[3][j], &table);
            if (st != Rc95LdrSuccess) goto Rollback;
        }
        st = PtAllocate(&b, &sharedPage, &sharedPa);
        if (st != Rc95LdrSuccess) goto Rollback;
        st = PtMap4K(&b, PT_I386_SHARED_DATA, sharedPa, 1, 0);
        if (st != Rc95LdrSuccess) goto Rollback;
        /* A private hyperspace alias permits the kernel to inspect CR3
           without assuming that a PDPT is itself a page directory. */
        st = PtMap4K(&b, UINT64_C(0xc09ff000), rootPa, 1, 0);
        if (st != Rc95LdrSuccess) goto Rollback;
        for (j = 0; j < 4; ++j)
            pd[3][j] = root[j] | PT_WRITE;
    }

    if (b.Mode == RC95LDR_CPU_PAGING_AMD64) {
        uint64_t *sharedPage, sharedPa;
        /* Do not overwrite an image or table occupying the recursive slot.
           The zeroed shared-data page is part of the reserved table arena,
           so it cannot alias a free page or firmware-owned memory. */
        if (root[PT_AMD64_SELF_INDEX] != 0) {
            st = Rc95LdrInvalidImage;
            goto Rollback;
        }
        st = PtAllocate(&b, &sharedPage, &sharedPa);
        if (st != Rc95LdrSuccess) goto Rollback;
        st = PtMap4K(&b, PT_AMD64_SHARED_DATA, sharedPa, 1, 0);
        if (st != Rc95LdrSuccess) goto Rollback;
        if (b.HigherHalf) {
            st = PtMapAmd64BootVga(&b, root);
            if (st != Rc95LdrSuccess) goto Rollback;
            st = PtPrepareAmd64HalWindow(&b, root);
            if (st != Rc95LdrSuccess) goto Rollback;
        }
        root[PT_AMD64_SELF_INDEX] = rootPa | PT_PRESENT | PT_WRITE;
    }

    if (b.Used > PageTableStorage->MappingLength ||
        (b.Used & (PT_PAGE - 1u)) || !rootPa)
        { st = Rc95LdrBufferTooSmall; goto Rollback; }
    *PageTableStorageUsed = b.Used;
    *RootPhysicalAddress = rootPa;
    return Rc95LdrSuccess;

Rollback:
    /* The arena is private scratch until a root is published. */
    memset(PageTableStorage->WritableMapping, 0, b.Used);
    *PageTableStorageUsed = 0;
    *RootPhysicalAddress = 0;
    return st;
}

/* Reserve the PDEs up front. No allocation or firmware call is needed to
 * populate them from the last successful GetMemoryMap after exit. */
RC95LDR_STATUS
Rc95LdrReserveI386EfiRuntimeTables(RC95LDR_PHYSMEM_ALLOCATION *Storage,
                                  size_t *Used, uint32_t PagingMode)
{
    PT_BUILD B;
    uint64_t Va, Step;
    RC95LDR_STATUS Status = Rc95LdrSuccess;
    if (!Storage || !Used || !*Used || *Used > Storage->MappingLength ||
        (PagingMode != RC95LDR_CPU_PAGING_I386_PAE &&
         PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE))
        return Rc95LdrInvalidParameter;
    memset(&B, 0, sizeof(B));
    B.Storage = Storage;
    B.Used = *Used;
    B.PhysicalLimit = UINT64_C(0x100000000);
    B.Mode = PagingMode;
    Step = PagingMode == RC95LDR_CPU_PAGING_I386_PAE ? PT_2M : 0x400000u;
    for (Va = RC95LDR_I386_EFI_RUNTIME_BASE;
         Va < RC95LDR_I386_EFI_RUNTIME_END; Va += Step) {
        if (PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
            uint64_t *Root = Storage->WritableMapping, *Pd, *Table;
            Status = PtChild(&B, &Root[Va >> 30], &Pd);
            Root[Va >> 30] &= ~PT_WRITE;
            if (Status != Rc95LdrSuccess) break;
            if (Pd[(Va >> 21) & 511u]) { Status = Rc95LdrInvalidImage; break; }
            Status = PtChild(&B, &Pd[(Va >> 21) & 511u], &Table);
        } else {
            Status = PtReserveI386Table(&B, Storage->WritableMapping,
                                        (unsigned)(Va >> 22));
        }
        if (Status != Rc95LdrSuccess) break;
    }
    *Used = B.Used;
    return Status;
}

static void *
EfiRuntimeTable(const RC95LDR_RC95_ARCH_STATE *Arch, uint64_t Pa)
{
    if (Pa < Arch->I386PageTableBase ||
        Pa - Arch->I386PageTableBase > Arch->I386PageTableBytes ||
        Arch->I386PageTableBytes - (Pa - Arch->I386PageTableBase) < PT_PAGE ||
        (Pa & 4095u))
        return NULL;
    return (void *)(uintptr_t)Pa;
}

static void *
EfiRuntimeLeaf(const RC95LDR_RC95_ARCH_STATE *Arch, uint64_t Va)
{
    if (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
        uint64_t *Root = EfiRuntimeTable(Arch, Arch->PageTableRoot), *Pd, *Pt;
        uint64_t Entry;
        if (!Root || !(Root[Va >> 30] & 1u)) return NULL;
        Pd = EfiRuntimeTable(Arch, Root[Va >> 30] & PT_ADDR);
        if (!Pd) return NULL;
        Entry = Pd[(Va >> 21) & 511u];
        if (!(Entry & 1u) || (Entry & PT_LARGE)) return NULL;
        Pt = EfiRuntimeTable(Arch, Entry & PT_ADDR);
        return Pt ? &Pt[(Va >> 12) & 511u] : NULL;
    } else {
        uint32_t *Pd = EfiRuntimeTable(Arch, Arch->PageTableRoot), *Pt;
        uint32_t Entry;
        if (!Pd) return NULL;
        Entry = Pd[Va >> 22];
        if (!(Entry & 1u) || (Entry & PT_LARGE)) return NULL;
        Pt = EfiRuntimeTable(Arch, Entry & 0xfffff000u);
        return Pt ? &Pt[(Va >> 12) & 1023u] : NULL;
    }
}

/* If runtime activation is unavailable, the kernel will allocate ordinary
 * system PTEs in this gap. Remove the reserved PDEs before its MM writes
 * them; the original page-table arena remains loader-owned. */
void
Rc95LdrDiscardI386EfiRuntimeTables(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    const RC95LDR_RC95_ARCH_STATE *Arch;
    uint64_t Va;
    if (!Handoff || !Handoff->ArchitectureState ||
        Handoff->Architecture != Rc95LdrNtArchI386 ||
        Handoff->Firmware != Rc95LdrFirmwareUefi)
        return;
    Arch = (const void *)(uintptr_t)Handoff->ArchitectureState;
    if (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE) {
        uint64_t *Root = EfiRuntimeTable(Arch, Arch->PageTableRoot);
        for (Va = RC95LDR_I386_EFI_RUNTIME_BASE;
             Root && Va < RC95LDR_I386_EFI_RUNTIME_END; Va += PT_2M) {
            uint64_t *Pd;
            if (!(Root[Va >> 30] & 1u)) continue;
            Pd = EfiRuntimeTable(Arch, Root[Va >> 30] & PT_ADDR);
            if (Pd) Pd[(Va >> 21) & 511u] = 0;
        }
    } else if (Arch->PagingMode == RC95LDR_CPU_PAGING_I386_NONPAE) {
        uint32_t *Pd = EfiRuntimeTable(Arch, Arch->PageTableRoot);
        for (Va = RC95LDR_I386_EFI_RUNTIME_BASE;
             Pd && Va < RC95LDR_I386_EFI_RUNTIME_END; Va += 0x400000u)
            Pd[Va >> 22] = 0;
    }
}

RC95LDR_STATUS
Rc95LdrMapI386EfiRuntime(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
                        void *Map, size_t Size, size_t Stride)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block;
    const RC95LDR_RC95_ARCH_STATE *Arch;
    uint64_t Va = RC95LDR_I386_EFI_RUNTIME_BASE, Bytes, At, Bits;
    size_t Off, Previous;
    int Pae;
    if (!Handoff || !Map || !Handoff->LoaderBlockAddress ||
        !Handoff->ArchitectureState || !Rc95EfiMapSizeValid(Size, Stride) ||
        Handoff->Firmware != Rc95LdrFirmwareUefi ||
        Handoff->Architecture != Rc95LdrNtArchI386)
        return Rc95LdrInvalidParameter;
    Block = (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
    Arch = (const void *)(uintptr_t)Handoff->ArchitectureState;
    if (Arch->PagingMode != RC95LDR_CPU_PAGING_I386_PAE &&
        Arch->PagingMode != RC95LDR_CPU_PAGING_I386_NONPAE)
        return Rc95LdrInvalidParameter;
    Pae = Arch->PagingMode == RC95LDR_CPU_PAGING_I386_PAE;
    /* First validate every descriptor, ownership, physical overlap, exact
       runtime aperture size and the inactive leaf slots. */
    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR D;
        Rc95EfiReadDescriptor((uint8_t *)Map + Off, &D);
        if (!(D.Attribute & RC95_EFI_RUNTIME)) continue;
        if (!Rc95EfiRuntimeExtent(&D, &Bytes) ||
            Bytes > RC95LDR_I386_EFI_RUNTIME_END - Va ||
            !Rc95EfiRuntimeAddress(Map, Size, Stride, &D) ||
            !Rc95LdrRc95OwnedPhysicalRange(Block, D.Physical, Bytes,
                RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT))
            return Rc95LdrUnsupported;
        for (Previous = 0; Previous < Off; Previous += Stride) {
            RC95_EFI_DESCRIPTOR P;
            uint64_t PBytes;
            Rc95EfiReadDescriptor((uint8_t *)Map + Previous, &P);
            if (Rc95EfiRuntimeExtent(&P, &PBytes) &&
                D.Physical < P.Physical + PBytes &&
                P.Physical < D.Physical + Bytes)
                return Rc95LdrInvalidImage;
        }
        for (At = Va; At < Va + Bytes; At += PT_PAGE) {
            void *Leaf = EfiRuntimeLeaf(Arch, At);
            if (!Leaf || (Pae ? *(uint64_t *)Leaf : *(uint32_t *)Leaf))
                return Rc95LdrInvalidImage;
        }
        Va += Bytes;
    }
    if (Va == RC95LDR_I386_EFI_RUNTIME_BASE) return Rc95LdrUnsupported;

    Va = RC95LDR_I386_EFI_RUNTIME_BASE;
    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR D;
        uint64_t Assigned = 0;
        Rc95EfiReadDescriptor((uint8_t *)Map + Off, &D);
        if (D.Attribute & RC95_EFI_RUNTIME) {
            Bytes = D.Pages * PT_PAGE;
            Assigned = Rc95EfiRuntimeAddress(Map, Size, Stride, &D);
            Va = Assigned;
            Bits = PT_PRESENT;
            /* Older firmware may put writable data in a runtime code
             * descriptor. Honor explicit RO/WP; absent a firmware memory
             * attributes table the descriptor is the protection contract. */
            if (!(D.Attribute & (RC95_EFI_RO | RC95_EFI_WP)))
                Bits |= PT_WRITE;
            if (Pae && D.Type != RC95_EFI_CODE) Bits |= PT_NX;
            /* PAT index 3 = UC; index 1 = WT. Never cache MMIO as WB. */
            if (D.Type == RC95_EFI_MMIO || D.Type == RC95_EFI_IO_PORT ||
                !(D.Attribute & (RC95_EFI_WB | RC95_EFI_WT)))
                Bits |= 0x18u;
            else if (!(D.Attribute & RC95_EFI_WB))
                Bits |= 0x08u;
            for (At = 0; At < Bytes; At += PT_PAGE) {
                void *Leaf = EfiRuntimeLeaf(Arch, Va + At);
                uint64_t Entry = (D.Physical + At) | Bits;
                if (Pae) *(uint64_t *)Leaf = Entry;
                else *(uint32_t *)Leaf = (uint32_t)Entry;
            }
            Va += Bytes;
        }
        memcpy((uint8_t *)Map + Off + 16, &Assigned, 8);
    }
    return Rc95LdrSuccess;
}

/* Reserve the complete final KSEG0 PDPT slot while allocations are still
 * legal. The final EFI memory map cannot be known before ExitBootServices. */
RC95LDR_STATUS
Rc95LdrReserveAmd64EfiRuntimeTables(RC95LDR_PHYSMEM_ALLOCATION *Storage,
                                   size_t *Used)
{
    PT_BUILD B;
    uint64_t *Root, *Pdpt, *Pd, *Pt;
    uint64_t Va;
    unsigned Slot = (unsigned)((RC95LDR_AMD64_EFI_RUNTIME_BASE >> 30) & 511u);
    RC95LDR_STATUS Status;
    if (!Storage || !Storage->WritableMapping || !Used || !*Used ||
        *Used > Storage->MappingLength)
        return Rc95LdrInvalidParameter;
    memset(&B, 0, sizeof(B));
    B.Storage = Storage;
    B.Used = *Used;
    B.PhysicalLimit = RC95LDR_RC95_AMD64_BOOT_LIMIT;
    B.Mode = RC95LDR_CPU_PAGING_AMD64;
    Root = Storage->WritableMapping;
    Status = PtChild(&B, &Root[(RC95LDR_AMD64_EFI_RUNTIME_BASE >> 39) & 511u], &Pdpt);
    if (Status != Rc95LdrSuccess) return Status;
    if (Pdpt[Slot]) return Rc95LdrInvalidImage;
    Status = PtChild(&B, &Pdpt[Slot], &Pd);
    if (Status == Rc95LdrSuccess) {
        for (Va = RC95LDR_AMD64_EFI_RUNTIME_BASE;
             Va < RC95LDR_AMD64_EFI_RUNTIME_END; Va += PT_2M) {
            Status = PtChild(&B, &Pd[(Va >> 21) & 511u], &Pt);
            if (Status != Rc95LdrSuccess) break;
        }
    }
    if (Status != Rc95LdrSuccess) Pdpt[Slot] = 0;
    *Used = B.Used;
    return Status;
}

/* The native AMD64 architecture ABI has no IA-32 arena fields. Discover
 * the actual owned range covering CR3, as transfer preflight does. */
static int
Amd64RuntimeArena(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
                   uint64_t *Base, uint64_t *End)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block;
    uintptr_t Link;
    uint32_t i;
    if (!Handoff || Handoff->Architecture != Rc95LdrNtArchAmd64 ||
        Handoff->Firmware != Rc95LdrFirmwareUefi ||
        Handoff->OsFamily != Rc95LdrOsRc95 || !Handoff->LoaderBlockAddress)
        return 0;
    Block = (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
    if (Block->MemoryRangeCount > RC95LDR_RC95_MEMORY_MAX_RANGES ||
        !Handoff->PageTableRoot || (Handoff->PageTableRoot & 4095u))
        return 0;
    Link = Block->MemoryDescriptorListHead.Flink;
    for (i = 0; i < Block->MemoryRangeCount; ++i) {
        const RC95LDR_RC95_MEMORY_DESCRIPTOR *Range =
            (const void *)(Link - offsetof(RC95LDR_RC95_MEMORY_DESCRIPTOR, ListEntry));
        uint64_t RootPage = Handoff->PageTableRoot / PT_PAGE;
        if (Range->MemoryType == RC95LDR_RC95_MEMORY_DATA &&
            Range->BasePage <= RootPage &&
            RootPage - Range->BasePage < Range->PageCount &&
            Range->BasePage < RC95LDR_RC95_AMD64_BOOT_LIMIT / PT_PAGE &&
            Range->PageCount <= RC95LDR_RC95_AMD64_BOOT_LIMIT / PT_PAGE - Range->BasePage) {
            *Base = (uint64_t)Range->BasePage * PT_PAGE;
            *End = *Base + (uint64_t)Range->PageCount * PT_PAGE;
            return 1;
        }
        Link = Range->ListEntry.Flink;
    }
    return 0;
}

static uint64_t *
Amd64RuntimeTable(uint64_t Pa, uint64_t Base, uint64_t End)
{
    if (Pa < Base || Pa >= End || End - Pa < PT_PAGE || (Pa & 4095u))
        return NULL;
    return (uint64_t *)(uintptr_t)Pa;
}

/* Return only a supervisor, writable, non-large paging-table slot. */
static uint64_t *
Amd64RuntimeSlot(uint64_t Root, uint64_t Base, uint64_t End,
                  uint64_t Va, unsigned TargetShift)
{
    unsigned Shift;
    uint64_t *Table = Amd64RuntimeTable(Root, Base, End);
    for (Shift = 39; Table; Shift -= 9) {
        uint64_t *Slot = &Table[(Va >> Shift) & 511u];
        if (Shift == TargetShift) return Slot;
        if ((*Slot & (PT_PRESENT | PT_WRITE | PT_LARGE | 4u)) !=
            (PT_PRESENT | PT_WRITE)) return NULL;
        Table = Amd64RuntimeTable(*Slot & PT_ADDR, Base, End);
    }
    return NULL;
}

void
Rc95LdrDiscardAmd64EfiRuntimeTables(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff)
{
    uint64_t Base, End, *Slot;
    if (!Amd64RuntimeArena(Handoff, &Base, &End)) return;
    Slot = Amd64RuntimeSlot(Handoff->PageTableRoot, Base, End,
                           RC95LDR_AMD64_EFI_RUNTIME_BASE, 30);
    if (Slot) *Slot = 0;
}

RC95LDR_STATUS
Rc95LdrMapAmd64EfiRuntime(const RC95LDR_KERNEL_HANDOFF_CONTEXT *Handoff,
                         void *Map, size_t Size, size_t Stride)
{
    const RC95LDR_RC95_NATIVE_LOADER_BLOCK *Block;
    const RC95LDR_RC95_ARCH_STATE *Arch;
    uint64_t Base, End, PhysLimit, Va, Bytes, At, Assigned, Bits;
    size_t Off;
    int Found = 0;
    if (!Map || !Rc95EfiMapSizeValid(Size, Stride) ||
        !Amd64RuntimeArena(Handoff, &Base, &End) || !Handoff->ArchitectureState)
        return Rc95LdrInvalidParameter;
    Block = (const void *)(uintptr_t)Handoff->LoaderBlockAddress;
    Arch = (const void *)(uintptr_t)Handoff->ArchitectureState;
    if (Arch->PagingMode != RC95LDR_CPU_PAGING_AMD64 ||
        Arch->PhysicalAddressBits < 32 || Arch->PhysicalAddressBits > 52 ||
        !(Arch->FeatureFlags & RC95LDR_CPU_FEATURE_NX) ||
        !(Arch->FeatureFlags & RC95LDR_CPU_FEATURE_MSR))
        return Rc95LdrUnsupported;
    PhysLimit = UINT64_C(1) << Arch->PhysicalAddressBits;

    /* The complete PDPT slot must be the unused reservation, not some
     * custom page-table provider's unrelated mapping. This also makes
     * dropping the slot safe after a failed firmware transition. */
    for (Va = RC95LDR_AMD64_EFI_RUNTIME_BASE;
         Va < RC95LDR_AMD64_EFI_RUNTIME_END; Va += PT_2M) {
        uint64_t *Table = Amd64RuntimeSlot(Handoff->PageTableRoot,
                                          Base, End, Va, 12);
        unsigned Index;
        if (!Table) return Rc95LdrInvalidImage;
        for (Index = 0; Index < 512u; ++Index)
            if (Table[Index]) return Rc95LdrInvalidImage;
    }

    /* Check every final descriptor and every reserved leaf before writing
     * anything. Address assignment independently detects physical overlap. */
    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR D;
        Rc95EfiReadDescriptor((uint8_t *)Map + Off, &D);
        if (!(D.Attribute & RC95_EFI_RUNTIME)) continue;
        Found = 1;
        if (!Rc95EfiRuntimeExtentEx(&D, &Bytes, 1) ||
            D.Physical >= PhysLimit || Bytes > PhysLimit - D.Physical ||
            !(Va = Rc95EfiRuntimeAddressEx(Map, Size, Stride, &D, 1)) ||
            !Rc95LdrRc95OwnedPhysicalRange(Block, D.Physical, Bytes,
                RC95LDR_RC95_MEMORY_FIRMWARE_PERMANENT))
            return Rc95LdrUnsupported;
        for (At = 0; At < Bytes; At += PT_PAGE) {
            uint64_t *Slot = Amd64RuntimeSlot(Handoff->PageTableRoot,
                                             Base, End, Va + At, 12);
            if (!Slot || *Slot) return Rc95LdrInvalidImage;
        }
    }
    if (!Found) return Rc95LdrUnsupported;

    for (Off = 0; Off < Size; Off += Stride) {
        RC95_EFI_DESCRIPTOR D;
        Assigned = 0;
        Rc95EfiReadDescriptor((uint8_t *)Map + Off, &D);
        if (D.Attribute & RC95_EFI_RUNTIME) {
            Bytes = D.Pages * PT_PAGE;
            Assigned = Rc95EfiRuntimeAddressEx(Map, Size, Stride, &D, 1);
            Bits = PT_PRESENT;
            if (!(D.Attribute & (RC95_EFI_RO | RC95_EFI_WP))) Bits |= PT_WRITE;
            if (D.Type != RC95_EFI_CODE) Bits |= PT_NX;
            if (D.Type == RC95_EFI_MMIO || D.Type == RC95_EFI_IO_PORT ||
                !(D.Attribute & (RC95_EFI_WB | RC95_EFI_WT)))
                Bits |= 0x18u; /* Uncached (reset and kernel PAT). */
            else if (!(D.Attribute & RC95_EFI_WB))
                Bits |= 0x08u; /* Write-through. */
            for (At = 0; At < Bytes; At += PT_PAGE) {
                uint64_t *Slot = Amd64RuntimeSlot(Handoff->PageTableRoot,
                                                 Base, End, Assigned + At, 12);
                *Slot = (D.Physical + At) | Bits;
            }
        }
        memcpy((uint8_t *)Map + Off + 16, &Assigned, 8);
    }
    return Rc95LdrSuccess;
}
