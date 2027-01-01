#ifndef _RC95LDR_BIOS_MEMORY_H_
#define _RC95LDR_BIOS_MEMORY_H_

#include "rc95ldrbiosstartup.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC95LDR_BIOS_MEMORY_ALLOCATIONS 128u
#define RC95LDR_BIOS_PAGE_SIZE 4096u

typedef struct _RC95LDR_BIOS_MEMORY_ALLOCATION {
    uint64_t Base;
    uint64_t Length;
    uint8_t InUse;
    uint8_t Reserved[7];
    uint64_t TransactionId;
    uint64_t Generation;
} RC95LDR_BIOS_MEMORY_ALLOCATION;

/*
 * First-fit physical allocator for the no-paging i386 BIOS environment.
 * It allocates only E820 type-1 memory above 1 MiB, returns identity-mapped
 * physical addresses, and excludes firmware reservations and live extents.
 * The object must remain alive until all platform allocations are released.
 */
typedef struct _RC95LDR_BIOS_MEMORY_ALLOCATOR {
    uint32_t StructureSize;
    uint32_t Version;
    RC95LDR_BIOS_STARTUP *Startup;
    RC95LDR_STATUS (*ValidateIdentityExtent)(void *, uint64_t, uint64_t);
    void *IdentityContext;
    uint64_t ActiveTransactionId;
    uint64_t LastAllocationGeneration;
    RC95LDR_BIOS_MEMORY_ALLOCATION Allocations[RC95LDR_BIOS_MEMORY_ALLOCATIONS];
} RC95LDR_BIOS_MEMORY_ALLOCATOR;

#define RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION 4u

RC95LDR_STATUS Rc95LdrBiosInitializeMemoryAllocator(
    RC95LDR_BIOS_MEMORY_ALLOCATOR *Allocator,
    RC95LDR_BIOS_STARTUP *Startup);
RC95LDR_STATUS Rc95LdrBiosAllocatePages(
    void *Context, uint64_t Size, uint64_t Alignment, uint64_t *PhysicalAddress);
RC95LDR_STATUS Rc95LdrBiosAllocateHiberArenaAt(
    void *Context,uint64_t Base,uint64_t Size);
void Rc95LdrBiosFreePages(void *Context, uint64_t PhysicalAddress, uint64_t Size);
RC95LDR_STATUS Rc95LdrBiosValidateAllocationExtent(
    void *Context, uint64_t VirtualBase, uint64_t PhysicalBase,
    uint64_t ImageSize, uint64_t AllocationSize);
RC95LDR_STATUS Rc95LdrBiosGetMemoryMap(
    void *Context, RC95LDR_WINLOAD_MEMORY_RANGE *Ranges,
    size_t Capacity, size_t *Count);
RC95LDR_STATUS Rc95LdrBiosInstallMemoryCallbacks(
    RC95LDR_BIOS_MEMORY_ALLOCATOR *Allocator,
    RC95LDR_WINLOAD_PLATFORM *Platform);

/* WIM library objects are much smaller than a physical allocation. Back
 * them with coalescing 256 KiB pools; keep large buffers page-owned. */
typedef struct _RC95LDR_BIOS_WIM_ALLOCATION {
    uint64_t Base;
    uint64_t Length;
    uint32_t IsPool;
    uint32_t LiveBlocks;
} RC95LDR_BIOS_WIM_ALLOCATION;
typedef struct _RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT {
    const RC95LDR_WINLOAD_PLATFORM *Platform;
    RC95LDR_BIOS_WIM_ALLOCATION Allocations[RC95LDR_BIOS_MEMORY_ALLOCATIONS];
    RC95LDR_STATUS CallbackStatus;
} RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT;

void *Rc95LdrBiosWimAllocate(void *Context, size_t Size);
void Rc95LdrBiosWimFree(void *Context, void *Allocation);
void Rc95LdrBiosWimReleaseAll(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *Context);

#ifdef __cplusplus
}
#endif
#endif
