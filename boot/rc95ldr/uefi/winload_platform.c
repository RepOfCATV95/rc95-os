/*
 * PROJECT:    RC95-OS UEFI Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    UEFI WINLOAD platform: allocator, memory map, physical memory,
 *             kernel handoff binding and RC95-OS request construction
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "include/rc95ldruefiwinloadplatform.h"
#include "rc95ldrmemorymap.h"
#include <string.h>
#include <BlockIo.h>
#include "include/rc95ldruefiservices.h"

#include "rc95ldrx86intrin.h"

#define UEFI_PAGE_SIZE 4096u
#define UEFI_MAP_RETRIES 4u
#if defined(_M_IX86) || defined(__i386__)
#define UEFI_NATIVE_BOOT_LIMIT RC95LDR_RC95_I386_BOOT_LIMIT
#define UEFI_NATIVE_BOOT_BASE RC95LDR_RC95_I386_BOOT_BASE
#else
#define UEFI_NATIVE_BOOT_LIMIT RC95LDR_RC95_AMD64_BOOT_LIMIT
#define UEFI_NATIVE_BOOT_BASE RC95LDR_RC95_AMD64_BOOT_BASE
#endif

static RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *
PlatformState(void *Opaque)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S =
        (RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *)Opaque;
    if (!S || S->StructureSize < sizeof(*S) ||
        S->Version != RC95LDR_UEFI_WINLOAD_PLATFORM_VERSION ||
        !S->Prepared || !S->Image)
        return NULL;
    return S;
}

/* Calibrate an invariant x86 TSC once, before firmware exit. No events
 * or asynchronous callbacks are installed. Unsupported CPUs fail closed. */
static RC95LDR_STATUS PlatformQueryMonotonicMilliseconds(void *Opaque,uint64_t *Ms)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S=PlatformState(Opaque);
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    uint64_t A,B,Elapsed;
    uint32_t X, Y, Z, Features;
    if(!S||!Ms)return Rc95LdrInvalidParameter;
    if(!S->ClockTicksPerMillisecond){
        if (!Rc95LdrCpuidQuery(0x80000007u, 0, &X, &Y, &Z, &Features))
            return Rc95LdrUnsupported;
        if(!(Features&(1u<<8))||!S->Image->BootServices||
           !S->Image->BootServices->Stall)return Rc95LdrUnsupported;
        A=Rc95LdrReadTsc();
        if(EFI_ERROR(S->Image->BootServices->Stall(10000)))return Rc95LdrUnsupported;
        B=Rc95LdrReadTsc();
        if(B<=A||B-A<10)return Rc95LdrUnsupported;
        S->ClockTicksPerMillisecond=(B-A)/10;
        S->ClockStartTsc=B;
    }
    B=Rc95LdrReadTsc();
    Elapsed=B>=S->ClockStartTsc?(B-S->ClockStartTsc)/S->ClockTicksPerMillisecond:0;
    if(Elapsed<S->ClockLastMilliseconds)Elapsed=S->ClockLastMilliseconds;
    S->ClockLastMilliseconds=Elapsed; *Ms=Elapsed;
    return Rc95LdrSuccess;
#else
    (void)S;(void)Ms;return Rc95LdrUnsupported;
#endif
}

/* Observe the current GOP mode without SetMode or console output. */
static RC95LDR_STATUS
PlatformAcquireBootFramebuffer(void *Opaque, RC95LDR_BGFX_FRAMEBUFFER *Framebuffer)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    if (!Framebuffer) return Rc95LdrInvalidParameter;
    memset(Framebuffer, 0, sizeof(*Framebuffer));
    if (!S) return Rc95LdrUnsupported;
    return Rc95LdrUefiQueryFramebuffer(S->Image, Framebuffer);
}

static RC95LDR_STATUS PlatformPrepareBootDisplay(void *Opaque, uint32_t Disabled)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    if (!S) return Rc95LdrUnsupported;
    return Rc95LdrUefiPrepareBootDisplay(S->Image, Disabled);
}

/* ------------------------------------------------------------------ */
/* Page allocator and its ledger.                                       */
/*                                                                      */
/* Deliberately independent of the boot-volume module services: the WIM */
/* source release quiesces and destroys those mid-flow, long before     */
/* WINLOAD allocates the kernel.                                        */
/* ------------------------------------------------------------------ */

/* File access: WINLOAD reads through the scoped file provider the UEFI flow
 * installs, but its request validation still requires the platform's own
 * file operations to exist. They deliberately provide no ambient access: a
 * read outside the provider scope fails closed instead of touching a
 * firmware handle that the WIM source release has already destroyed. */
static RC95LDR_STATUS
PlatformOpenFile(void *Opaque, const uint16_t *Path, RC95LDR_WINLOAD_FILE *File)
{
    (void)Opaque; (void)Path;
    if (File) memset(File, 0, sizeof(*File));
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS
PlatformReadFileAt(void *Opaque, const RC95LDR_WINLOAD_FILE *File,
                   uint64_t Offset, void *Buffer, size_t Length)
{
    (void)Opaque; (void)File; (void)Offset; (void)Buffer; (void)Length;
    return Rc95LdrUnsupported;
}

static void
PlatformCloseFile(void *Opaque, RC95LDR_WINLOAD_FILE *File)
{
    (void)Opaque;
    if (File) memset(File, 0, sizeof(*File));
}

static int
IsPowerOfTwo(uint64_t V) { return V && !(V & (V - 1u)); }

static RC95LDR_STATUS
PlatformAllocatePagesInternal(void *Opaque, uint64_t Size, uint64_t Alignment,
                       uint64_t FixedBase, uint64_t *Physical)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    EFI_BOOT_SERVICES *BS;
    uint64_t Rounded, Pages, ExtraPages, RawPages, RawBytes, RawEnd, Aligned;
    EFI_PHYSICAL_ADDRESS Raw = 0;
    EFI_STATUS Efi;
    size_t Index;

    if (Physical) *Physical = 0;
    if (!S || !Physical || !Size)
        return Rc95LdrInvalidParameter;
    if (S->LastAllocationGeneration == UINT64_MAX)
        return Rc95LdrIntegerOverflow;
    BS = S->Image->BootServices;
    if (!BS || !BS->AllocatePages || !BS->FreePages)
        return Rc95LdrInvalidParameter;
    if (!Alignment) Alignment = UEFI_PAGE_SIZE;
    if (Alignment < UEFI_PAGE_SIZE || !IsPowerOfTwo(Alignment) ||
        Alignment > 0x10000000ull)
        return Rc95LdrInvalidParameter;
    if (Size > UINT64_MAX - (UEFI_PAGE_SIZE - 1u))
        return Rc95LdrIntegerOverflow;
    Rounded = (Size + UEFI_PAGE_SIZE - 1u) & ~(uint64_t)(UEFI_PAGE_SIZE - 1u);
    Pages = Rounded / UEFI_PAGE_SIZE;
    ExtraPages = Alignment / UEFI_PAGE_SIZE - 1u;
    if (Pages > (uint64_t)(~(UINTN)0) - ExtraPages)
        return Rc95LdrOutOfBounds;
    RawPages = Pages + ExtraPages;
    if (RawPages > UINT64_MAX / UEFI_PAGE_SIZE)
        return Rc95LdrIntegerOverflow;
    RawBytes = RawPages * UEFI_PAGE_SIZE;

    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index)
        if (!S->Allocations[Index].InUse) break;
    if (Index == RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS)
        return Rc95LdrOutOfMemory;

    if(FixedBase) {
        if(Alignment!=UEFI_PAGE_SIZE||FixedBase&(UEFI_PAGE_SIZE-1u)||
           FixedBase>UINT64_MAX-RawBytes)return Rc95LdrInvalidParameter;
        Raw=FixedBase;
    } else if (S->Platform.KernelVirtualBias)
        Raw = UEFI_NATIVE_BOOT_LIMIT - 1u;
    Efi = BS->AllocatePages(FixedBase?AllocateAddress:(S->Platform.KernelVirtualBias ?
        AllocateMaxAddress : AllocateAnyPages), EfiLoaderData, (UINTN)RawPages, &Raw);
    if (EFI_ERROR(Efi))
        return Efi == EFI_OUT_OF_RESOURCES ? Rc95LdrOutOfMemory : Rc95LdrIoError;
    if (!Raw || (FixedBase&&Raw!=FixedBase) || (Raw & (UEFI_PAGE_SIZE - 1u)) || Raw > UINT64_MAX - RawBytes ||
        Raw > UINT64_MAX - (Alignment - 1u)) {
        (void)BS->FreePages(Raw, (UINTN)RawPages);
        return Rc95LdrOutOfBounds;
    }
    RawEnd = Raw + RawBytes;
    Aligned = (Raw + Alignment - 1u) & ~(Alignment - 1u);
    if ((S->Platform.KernelVirtualBias &&
         RawEnd > UEFI_NATIVE_BOOT_LIMIT) ||
        Aligned > RawEnd || Rounded > RawEnd - Aligned ||
        Aligned > (uint64_t)UINTPTR_MAX) {
        (void)BS->FreePages(Raw, (UINTN)RawPages);
        return Rc95LdrOutOfBounds;
    }
    /* Keep the whole firmware allocation: trimming head/tail pages can fail
       independently and would leak untracked pages. */
    S->Allocations[Index].Base = Aligned;
    S->Allocations[Index].Size = Rounded;
    S->Allocations[Index].RequestedSize = Size;
    S->Allocations[Index].RawBase = Raw;
    S->Allocations[Index].RawPages = RawPages;
    S->Allocations[Index].TransactionId = S->ActiveTransactionId;
    S->Allocations[Index].Generation = ++S->LastAllocationGeneration;
    S->Allocations[Index].InUse = 1u;
    *Physical = Aligned;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
PlatformAllocatePages(void *Opaque,uint64_t Size,uint64_t Alignment,uint64_t *Physical)
{
    return PlatformAllocatePagesInternal(Opaque,Size,Alignment,0,Physical);
}

static RC95LDR_STATUS
PlatformAllocateHiberArenaAt(void *Opaque,uint64_t Base,uint64_t Size)
{
    uint64_t actual=0;
    if(!Base||!Size||((Base|Size)&(UEFI_PAGE_SIZE-1u)))
        return Rc95LdrInvalidParameter;
    return PlatformAllocatePagesInternal(Opaque,Size,UEFI_PAGE_SIZE,Base,&actual);
}

static void
PlatformFreePages(void *Opaque, uint64_t Physical, uint64_t Size)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    size_t Index;
    if (!S || !Physical || !Size || !S->Image->BootServices ||
        !S->Image->BootServices->FreePages)
        return;
    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index) {
        RC95LDR_UEFI_PLATFORM_ALLOCATION *A = &S->Allocations[Index];
        if (A->InUse && A->Base == Physical && A->RequestedSize == Size) {
            if (!EFI_ERROR(S->Image->BootServices->FreePages(
                    A->RawBase, (UINTN)A->RawPages)))
                memset(A, 0, sizeof(*A));
            return;
        }
    }
}

/* WINLOAD's attestation is (virtual, physical, image size, allocation size).
 * RC95 images use a higher-half alias; other images use identity addresses. The
 * image must fit its allocation, and the whole allocation must lie inside one
 * live ledger entry (a pointer cast or fabricated extent is rejected). */
static RC95LDR_STATUS
PlatformValidateAllocationExtent(void *Opaque, uint64_t Virtual,
                                 uint64_t Physical, uint64_t ImageSize,
                                 uint64_t AllocationSize)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    size_t Index;
    if (!S)
        return Rc95LdrInvalidParameter;
    if (!ImageSize || !AllocationSize || ImageSize > AllocationSize ||
        (Virtual != Physical &&
         (!S->Platform.KernelVirtualBias ||
          Physical >= UEFI_NATIVE_BOOT_LIMIT ||
          Virtual != S->Platform.KernelVirtualBias + Physical)) ||
        (Physical & (UEFI_PAGE_SIZE - 1u)) ||
        AllocationSize > UINT64_MAX - Physical)
        return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index) {
        const RC95LDR_UEFI_PLATFORM_ALLOCATION *A = &S->Allocations[Index];
        if (A->InUse && Physical >= A->Base &&
            Physical - A->Base <= A->Size &&
            AllocationSize <= A->Size - (Physical - A->Base))
            return Rc95LdrSuccess;
    }
    return Rc95LdrNotFound;
}

static RC95LDR_STATUS
UefiSetAllocationTransaction(void *Context, uint64_t Id)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Context);
    if (!S) return Rc95LdrInvalidParameter;
    if (Id && S->ActiveTransactionId) return Rc95LdrInvalidParameter;
    S->ActiveTransactionId = Id;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
UefiAttestAllocationTransaction(void *Context, uint64_t Id,
    uint64_t Base, uint64_t Size)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Context);
    size_t Index;
    if (!S || !Id || !Size) return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index)
        if (S->Allocations[Index].InUse &&
            S->Allocations[Index].TransactionId == Id &&
            S->Allocations[Index].Base == Base &&
            S->Allocations[Index].Size == Size)
            return Rc95LdrSuccess;
    return Rc95LdrNotFound;
}

static RC95LDR_STATUS
UefiQueryAllocationGeneration(void *Context, uint64_t Id,
    uint64_t Base, uint64_t Size, uint64_t *Generation)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Context);
    size_t Index;
    if (!Generation) return Rc95LdrInvalidParameter;
    *Generation = 0;
    if (!S || !Id || !Size) return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index)
        if (S->Allocations[Index].InUse &&
            S->Allocations[Index].TransactionId == Id &&
            S->Allocations[Index].Base == Base &&
            S->Allocations[Index].Size == Size)
        {
            *Generation = S->Allocations[Index].Generation;
            return *Generation ? Rc95LdrSuccess : Rc95LdrInvalidParameter;
        }
    return Rc95LdrNotFound;
}

/* ------------------------------------------------------------------ */
/* Firmware memory map                                                  */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
UefiReleaseAllocationGeneration(void *Context, uint64_t Id, uint64_t Base,
    uint64_t Size, uint64_t Generation)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Context);
    size_t Index;
    if (!S || !Id || !Generation || !Size || !S->Image->BootServices ||
        !S->Image->BootServices->FreePages) return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index) {
        RC95LDR_UEFI_PLATFORM_ALLOCATION *A = &S->Allocations[Index];
        if (A->InUse && A->TransactionId == Id && A->Base == Base &&
            A->Size == Size && A->Generation == Generation) {
            if (EFI_ERROR(S->Image->BootServices->FreePages(A->RawBase, (UINTN)A->RawPages)))
                return Rc95LdrUnsupported;
            memset(A, 0, sizeof(*A));
            return Rc95LdrSuccess;
        }
    }
    return Rc95LdrNotFound;
}

uint32_t
Rc95LdrUefiFirmwareMemoryKind(uint32_t EfiMemoryType)
{
    switch (EfiMemoryType) {
    case EfiConventionalMemory:
        return Rc95LdrFirmwareMemoryAvailable;
    case EfiLoaderCode:
    case EfiLoaderData:
    case EfiBootServicesCode:
    case EfiBootServicesData:
        /* In use until firmware exits; reclaimable only afterwards. */
        return Rc95LdrFirmwareMemoryLoaderTemporary;
    case EfiRuntimeServicesCode:
    case EfiRuntimeServicesData:
        return Rc95LdrFirmwareMemoryRuntime;
    case EfiACPIReclaimMemory:
        return Rc95LdrFirmwareMemoryAcpiReclaim;
    case EfiACPIMemoryNVS:
        return Rc95LdrFirmwareMemoryAcpiNvs;
    case EfiUnusableMemory:
        return Rc95LdrFirmwareMemoryUnusable;
    default: /* MMIO, port space, PAL code, persistent, reserved, unknown */
        return Rc95LdrFirmwareMemoryReserved;
    }
}

static RC95LDR_STATUS
PlatformGetMemoryMap(void *Opaque, RC95LDR_WINLOAD_MEMORY_RANGE *Ranges,
                     size_t Capacity, size_t *Count)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    EFI_BOOT_SERVICES *BS;
    EFI_MEMORY_DESCRIPTOR *Map = NULL;
    UINTN MapSize = 0, Key = 0, DescriptorSize = 0, Offset, Attempt, MapCapacity = 0;
    UINT32 DescriptorVersion = 0;
    size_t Out = 0;
    EFI_STATUS Efi = EFI_SUCCESS;
    RC95LDR_STATUS Status = Rc95LdrSuccess;

    if (Count) *Count = 0;
    if (!S || !Ranges || !Count)
        return Rc95LdrInvalidParameter;
    BS = S->Image->BootServices;
    if (!BS || !BS->GetMemoryMap || !BS->AllocatePool || !BS->FreePool)
        return Rc95LdrInvalidParameter;

    /* Allocating the buffer can itself add map entries, so size, allocate
       with slack, then fetch; retry if the map grew in between. */
    for (Attempt = 0; Attempt < UEFI_MAP_RETRIES; ++Attempt) {
        MapSize = 0;
        Efi = BS->GetMemoryMap(&MapSize, NULL, &Key, &DescriptorSize,
                               &DescriptorVersion);
        if (Efi != EFI_BUFFER_TOO_SMALL || !DescriptorSize ||
            DescriptorSize < sizeof(EFI_MEMORY_DESCRIPTOR))
            return Rc95LdrIoError;
        if (DescriptorSize > (UINTN)-1 / 8u ||
            MapSize > (UINTN)-1 - 8u * DescriptorSize)
            return Rc95LdrIntegerOverflow;
        MapSize += 8u * DescriptorSize;
        MapCapacity = MapSize;
        Efi = BS->AllocatePool(EfiLoaderData, MapSize, (VOID **)&Map);
        if (EFI_ERROR(Efi) || !Map)
            return Rc95LdrOutOfMemory;
        Efi = BS->GetMemoryMap(&MapSize, Map, &Key, &DescriptorSize,
                               &DescriptorVersion);
        if (!EFI_ERROR(Efi))
            break;
        (void)BS->FreePool(Map);
        Map = NULL;
        if (Efi != EFI_BUFFER_TOO_SMALL)
            return Rc95LdrIoError;
    }
    if (!Map)
        return Rc95LdrIoError;

    if (!MapSize || MapSize > MapCapacity ||
        DescriptorSize < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        (DescriptorSize & 7u) || MapSize % DescriptorSize ||
        DescriptorVersion != EFI_MEMORY_DESCRIPTOR_VERSION) {
        (void)BS->FreePool(Map);
        return Rc95LdrCorruptData;
    }

    for (Offset = 0; Offset < MapSize; Offset += DescriptorSize) {
        const EFI_MEMORY_DESCRIPTOR *D =
            (const EFI_MEMORY_DESCRIPTOR *)((const UINT8 *)Map + Offset);
        uint64_t Length;
        uint32_t Kind;
        if (!D->NumberOfPages || (D->PhysicalStart & (UEFI_PAGE_SIZE - 1u)) ||
            D->NumberOfPages > UINT64_MAX / UEFI_PAGE_SIZE ||
            D->NumberOfPages * UEFI_PAGE_SIZE > UINT64_MAX - D->PhysicalStart) {
            Status = Rc95LdrCorruptData;
            break;
        }
        Length = D->NumberOfPages * UEFI_PAGE_SIZE;
        Kind = (D->Attribute & EFI_MEMORY_RUNTIME) ?
            Rc95LdrFirmwareMemoryRuntime : Rc95LdrUefiFirmwareMemoryKind(D->Type);
        /* Coalesce exactly-adjacent descriptors of the same kind/attributes. */
        if (Out && Ranges[Out - 1u].Type == Kind &&
            Ranges[Out - 1u].Attributes == (uint32_t)D->Attribute &&
            Ranges[Out - 1u].Base + Ranges[Out - 1u].Length == D->PhysicalStart) {
            Ranges[Out - 1u].Length += Length;
            continue;
        }
        if (Out >= Capacity) {
            /* Report the size needed so the caller can retry. */
            size_t Needed = Out + 1u;
            Offset += DescriptorSize;
            for (; Offset < MapSize; Offset += DescriptorSize)
                ++Needed;
            *Count = Needed;
            Status = Rc95LdrBufferTooSmall;
            break;
        }
        Ranges[Out].Base = D->PhysicalStart;
        Ranges[Out].Length = Length;
        Ranges[Out].Type = Kind;
        Ranges[Out].Attributes = (uint32_t)D->Attribute;
        ++Out;
    }
    (void)BS->FreePool(Map);
    if (Status == Rc95LdrSuccess)
        *Count = Out;
    return Status;
}

/* ------------------------------------------------------------------ */
/* Physical memory operations for the native provider (UEFI identity    */
/* mapping: physical == virtual until ExitBootServices).                */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
PhysAllocatePages(void *Opaque, uint64_t PageCount, uint64_t AlignmentPages,
                  uint32_t Flags, void **Token, uint64_t *PhysicalBase)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    EFI_BOOT_SERVICES *BS;
    EFI_PHYSICAL_ADDRESS Address = 0xFFFFFFFFull;
    EFI_STATUS Efi;
    if (Token) *Token = NULL;
    if (PhysicalBase) *PhysicalBase = 0;
    if (!S || !Token || !PhysicalBase || !PageCount ||
        PageCount > ((uint64_t)(UINTN)-1) / UEFI_PAGE_SIZE)
        return Rc95LdrInvalidParameter;
    /* UEFI page allocations are page aligned; a larger alignment would need
       an over-allocate-and-trim path that this layer does not implement. */
    if (AlignmentPages > 1u)
        return Rc95LdrUnsupported;
    BS = S->Image->BootServices;
    if (!BS || !BS->AllocatePages || !BS->FreePages)
        return Rc95LdrInvalidParameter;
    if (S->Platform.KernelVirtualBias)
        Address = UEFI_NATIVE_BOOT_LIMIT - 1u;
    Efi = BS->AllocatePages(((Flags & RC95LDR_PHYSMEM_ALLOC_BELOW_4GB) ||
        S->Platform.KernelVirtualBias) ?
        AllocateMaxAddress : AllocateAnyPages, EfiLoaderData,
        (UINTN)PageCount, &Address);
    if (EFI_ERROR(Efi))
        return Efi == EFI_OUT_OF_RESOURCES ? Rc95LdrOutOfMemory : Rc95LdrIoError;
    if (!Address || (Address & (UEFI_PAGE_SIZE - 1u)) ||
        Address > UINTPTR_MAX - PageCount * UEFI_PAGE_SIZE ||
        (S->Platform.KernelVirtualBias &&
         (Address >= UEFI_NATIVE_BOOT_LIMIT ||
          PageCount * UEFI_PAGE_SIZE > UEFI_NATIVE_BOOT_LIMIT - Address))) {
        (void)BS->FreePages(Address, (UINTN)PageCount);
        return Rc95LdrOutOfBounds;
    }
    if (Flags & RC95LDR_PHYSMEM_ALLOC_ZERO)
        memset((void *)(uintptr_t)Address, 0, (size_t)(PageCount * UEFI_PAGE_SIZE));
    *Token = (void *)(uintptr_t)Address;
    *PhysicalBase = Address;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
PhysMapWritable(void *Opaque, void *Token, uint64_t PhysicalBase,
                uint64_t PageCount, uint32_t Flags, void **Mapping,
                size_t *Length)
{
    (void)Opaque; (void)Flags;
    if (Mapping) *Mapping = NULL;
    if (Length) *Length = 0;
    if (!Token || !Mapping || !Length || !PageCount ||
        (uint64_t)(uintptr_t)Token != PhysicalBase ||
        PageCount > ((uint64_t)(UINTN)-1) / UEFI_PAGE_SIZE)
        return Rc95LdrInvalidParameter;
    *Mapping = (void *)(uintptr_t)PhysicalBase; /* identity mapped by firmware */
    *Length = (size_t)(PageCount * UEFI_PAGE_SIZE);
    return Rc95LdrSuccess;
}

static void
PhysUnmap(void *Opaque, void *Token, void *Mapping, size_t Length)
{
    (void)Opaque; (void)Token; (void)Mapping; (void)Length; /* nothing to undo */
}

static void
PhysReleasePages(void *Opaque, void *Token, uint64_t PhysicalBase,
                 uint64_t PageCount)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    if (!S || !Token || (uint64_t)(uintptr_t)Token != PhysicalBase || !PageCount ||
        !S->Image->BootServices || !S->Image->BootServices->FreePages)
        return;
    (void)S->Image->BootServices->FreePages(PhysicalBase, (UINTN)PageCount);
}

/* ------------------------------------------------------------------ */
/* Native preparation: deliberately unavailable.                        */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
PlatformBuildNativePreparation(void *Context,
    const struct _RC95LDR_WINLOAD_REQUEST *Request, uint64_t KernelVirtual,
    uint64_t KernelPhysical, uint64_t KernelImageSize,
    uint64_t KernelAllocationSize, uint64_t KernelEntry,
    struct _RC95LDR_NATIVE_PREPARE_REQUEST *Prepare)
{
    (void)Context; (void)Request; (void)KernelVirtual; (void)KernelPhysical;
    (void)KernelImageSize; (void)KernelAllocationSize; (void)KernelEntry;
    (void)Prepare;
    /* Fail closed: nothing has left the loader's control and ExitBootServices
       has not been called. */
    return Rc95LdrUnsupported;
}

static RC95LDR_STATUS
PlatformReleaseNativePreparation(void *Context,
    struct _RC95LDR_NATIVE_PREPARE_REQUEST *Prepare)
{
    (void)Context; (void)Prepare; /* BuildNativePreparation allocates nothing */
    return Rc95LdrSuccess;
}

/* Only map ranges attested by the firmware memory map. Never treat an
 * arbitrary ACPI pointer as an accessible physical address. */
static const void *
PlatformInventoryMap(void *Opaque, uint64_t Base, size_t Length)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    size_t I;
    if (!S || !Base || !Length || Base > UINTPTR_MAX ||
        Length - 1u > UINTPTR_MAX - Base) return NULL;
#if defined(_M_AMD64) || defined(__x86_64__)
    if (Base >= (1ULL << 47) || Length > (1ULL << 47) - Base) return NULL;
#endif
    for (I = 0; I < S->NativeInput.FirmwareRangeCount; ++I) {
        const RC95LDR_FIRMWARE_MEMORY_RANGE *R = &S->NativeRanges[I];
        if (R->Kind != Rc95LdrFirmwareMemoryAcpiReclaim &&
            R->Kind != Rc95LdrFirmwareMemoryAcpiNvs &&
            R->Kind != Rc95LdrFirmwareMemoryRuntime &&
            R->Kind != Rc95LdrFirmwareMemoryLoaderTemporary &&
            R->Kind != Rc95LdrFirmwareMemoryAvailable) continue;
        if (Base >= R->Base && Base - R->Base < R->Length &&
            Length <= R->Length - (Base - R->Base))
            return (const void *)(uintptr_t)Base;
    }
    return NULL;
}

/* UEFI 2.x PCI Root Bridge I/O protocol ABI. The checked-in EDK2
 * subset does not include PciRootBridgeIo.h. Keep the complete layout,
 * including unused method slots, so SegmentNumber has its ABI offset. */
typedef struct _RC95_PCI_ROOT RC95_PCI_ROOT;
typedef EFI_STATUS (EFIAPI *RC95_PCI_ACCESS)(RC95_PCI_ROOT *,
    UINT32, UINT64, UINTN, VOID *);
typedef struct { RC95_PCI_ACCESS Read, Write; } RC95_PCI_ACCESS_PAIR;
typedef EFI_STATUS (EFIAPI *RC95_PCI_UNUSED)(VOID);
struct _RC95_PCI_ROOT {
    EFI_HANDLE ParentHandle;
    RC95_PCI_UNUSED PollMem, PollIo;
    RC95_PCI_ACCESS_PAIR Mem, Io, Pci;
    RC95_PCI_UNUSED CopyMem, Map, Unmap, AllocateBuffer, FreeBuffer;
    RC95_PCI_UNUSED Flush, GetAttributes, SetAttributes, Configuration;
    UINT32 SegmentNumber;
};

static RC95LDR_STATUS
PlatformInventoryReadPci(void *Opaque, uint16_t Segment, uint8_t Bus,
    uint8_t Device, uint8_t Function, uint16_t Offset, uint32_t *Value)
{
    static EFI_GUID Guid = {0x2f707ebb,0x4a1a,0x11d4,
        {0x9a,0x38,0x00,0x90,0x27,0x3f,0xc1,0x4d}};
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    EFI_BOOT_SERVICES *BS;
    EFI_HANDLE *Handles = NULL;
    UINTN Count = 0, I;
    UINT64 Address;
    EFI_STATUS Efi;
    RC95LDR_STATUS Status = Rc95LdrUnsupported;
    int ReadSucceeded = 0;
    if (!S || !Value || Device > 31u || Function > 7u ||
        Offset > 4092u || (Offset & 3u)) return Rc95LdrInvalidParameter;
    *Value = 0xffffffffu;
    BS = S->Image->BootServices;
    if (!BS || !BS->LocateHandleBuffer || !BS->HandleProtocol || !BS->FreePool)
        return Rc95LdrUnsupported;
    Efi = BS->LocateHandleBuffer(ByProtocol, &Guid, NULL, &Count, &Handles);
    if (EFI_ERROR(Efi)) return Efi == EFI_NOT_FOUND ?
        Rc95LdrUnsupported : Rc95LdrIoError;
    if (!Handles) return Rc95LdrIoError;
    Address = ((UINT64)Bus << 24) | ((UINT64)Device << 16) |
        ((UINT64)Function << 8);
    if (Offset < 256u) Address |= Offset;
    else Address |= (UINT64)Offset << 32;
    for (I = 0; I < Count; ++I) {
        RC95_PCI_ROOT *Root = NULL;
        UINT32 Data = 0xffffffffu;
        Efi = BS->HandleProtocol(Handles[I], &Guid, (VOID **)&Root);
        if (EFI_ERROR(Efi) || !Root || Root->SegmentNumber != Segment ||
            !Root->Pci.Read) continue;
        /* EfiPciWidthUint32 == 2. No configuration writes are issued. */
        Efi = Root->Pci.Read(Root, 2u, Address, 1u, &Data);
        if (EFI_ERROR(Efi)) {
            if (!ReadSucceeded) Status = Rc95LdrIoError;
            continue;
        }
        ReadSucceeded = 1;
        Status = Rc95LdrSuccess;
        if (Data != 0xffffffffu) {
            *Value = Data;
            break;
        }
    }
    (void)BS->FreePool(Handles);
    return Status;
}

/* Select a unique responding root before writing. Never broadcast writes
 * across root bridges, and use a 16-bit command write to preserve W1C status. */
static RC95LDR_STATUS
PlatformInventoryWritePci(void *Opaque, uint16_t Segment, uint8_t Bus,
    uint8_t Device, uint8_t Function, uint16_t Offset, uint8_t Width,
    uint32_t Value)
{
    static EFI_GUID Guid = {0x2f707ebb,0x4a1a,0x11d4,
        {0x9a,0x38,0x00,0x90,0x27,0x3f,0xc1,0x4d}};
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S = PlatformState(Opaque);
    EFI_BOOT_SERVICES *BS;
    EFI_HANDLE *Handles = NULL;
    RC95_PCI_ROOT *Selected = NULL;
    UINTN Count = 0, I;
    UINT64 Address;
    EFI_STATUS Efi;
    RC95LDR_STATUS Status = Rc95LdrNotFound;
    UINT16 Word = (UINT16)Value;
    UINT32 Dword = Value;
    if (!S || Device > 31u || Function > 7u ||
        (Width != 2u && Width != 4u) || Offset > 4096u - Width ||
        (Offset & (Width - 1u)) || (Width == 2u && Value > 0xffffu))
        return Rc95LdrInvalidParameter;
    BS = S->Image->BootServices;
    if (!BS || !BS->LocateHandleBuffer || !BS->HandleProtocol || !BS->FreePool)
        return Rc95LdrUnsupported;
    Efi = BS->LocateHandleBuffer(ByProtocol, &Guid, NULL, &Count, &Handles);
    if (EFI_ERROR(Efi)) return Rc95LdrIoError;
    if (!Handles) return Rc95LdrIoError;
    Address = ((UINT64)Bus << 24) | ((UINT64)Device << 16) |
        ((UINT64)Function << 8);
    for (I = 0; I < Count; ++I) {
        RC95_PCI_ROOT *Root = NULL;
        UINT32 Id = 0xffffffffu;
        Efi = BS->HandleProtocol(Handles[I], &Guid, (VOID **)&Root);
        if (EFI_ERROR(Efi) || !Root || Root->SegmentNumber != Segment ||
            !Root->Pci.Read || !Root->Pci.Write) continue;
        Efi = Root->Pci.Read(Root, 2u, Address, 1u, &Id);
        if (EFI_ERROR(Efi) || (Id & 0xffffu) == 0xffffu) continue;
        if (Selected && Selected != Root) {
            Status = Rc95LdrInvalidParameter;
            goto Done;
        }
        Selected = Root;
    }
    if (Selected) {
        if (Offset < 256u) Address |= Offset;
        else Address |= (UINT64)Offset << 32;
        Efi = Selected->Pci.Write(Selected, Width == 2u ? 1u : 2u,
            Address, 1u, Width == 2u ? (VOID *)&Word : (VOID *)&Dword);
        Status = EFI_ERROR(Efi) ? Rc95LdrIoError : Rc95LdrSuccess;
    }
Done:
    (void)BS->FreePool(Handles);
    return Status;
}

typedef struct {
    EFI_BLOCK_IO_PROTOCOL *Io;
    UINT32 MediaId;
} RC95_UEFI_ARC_BLOCK;

static RC95LDR_STATUS
PlatformArcRead(void *Opaque, uint64_t Lba, uint32_t Count,
    void *Buffer, size_t Bytes)
{
    RC95_UEFI_ARC_BLOCK *B = Opaque;
    EFI_BLOCK_IO_MEDIA *M = B->Io->Media;
    if (!M || !M->MediaPresent || M->MediaId != B->MediaId ||
        !M->BlockSize || !Count || Count > SIZE_MAX / M->BlockSize ||
        Bytes < (size_t)Count * M->BlockSize ||
        Lba > M->LastBlock || Count - 1u > M->LastBlock - Lba)
        return Rc95LdrInvalidParameter;
    return EFI_ERROR(B->Io->ReadBlocks(B->Io, B->MediaId, Lba,
        (UINTN)Count * M->BlockSize, Buffer)) ? Rc95LdrIoError : Rc95LdrSuccess;
}

static RC95LDR_STATUS
PlatformEnumerateArcDisks(RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S)
{
    static EFI_GUID Guid = EFI_BLOCK_IO_PROTOCOL_GUID;
    EFI_BOOT_SERVICES *BS = S->Image->BootServices;
    EFI_HANDLE *Handles = NULL;
    UINTN Count = 0, I;
    uint32_t Found = 0;
    RC95LDR_STATUS Status = Rc95LdrSuccess;
    EFI_STATUS Efi;
    S->ArcDiskCount = 0;
    if (!BS || !BS->LocateHandleBuffer || !BS->HandleProtocol ||
        !BS->AllocatePool || !BS->FreePool) return Rc95LdrUnsupported;
    Efi = BS->LocateHandleBuffer(ByProtocol, &Guid, NULL, &Count, &Handles);
    if (Efi == EFI_NOT_FOUND) return Rc95LdrNotFound;
    if (EFI_ERROR(Efi) || !Handles) return Rc95LdrIoError;
    for (I = 0; I < Count; ++I) {
        EFI_BLOCK_IO_PROTOCOL *Io = NULL;
        EFI_BLOCK_IO_MEDIA *M;
        RC95_UEFI_ARC_BLOCK Context;
        RC95LDR_BLOCK_DEVICE Disk;
        VOID *Raw = NULL;
        void *Scratch;
        size_t Align;
        char *P;
        static const char Prefix[] = "multi(0)disk(0)rdisk(";
        Efi = BS->HandleProtocol(Handles[I], &Guid, (VOID **)&Io);
        if (EFI_ERROR(Efi) || !Io || !Io->Media || !Io->ReadBlocks) continue;
        M = Io->Media;
        if (!M->MediaPresent || M->LogicalPartition || M->BlockSize < 512u ||
            M->LastBlock == UINT64_MAX) continue;
        if (Found == RC95LDR_ARC_DISK_MAX) {
            Status = Rc95LdrBufferTooSmall; break;
        }
        Align = M->IoAlign > 1u ? M->IoAlign : 1u;
        if ((Align & (Align - 1u)) || Align > 1048576u ||
            M->BlockSize > 1048576u) {
            Status = Rc95LdrUnsupported; break;
        }
        Efi = BS->AllocatePool(EfiLoaderData, M->BlockSize + Align - 1u, &Raw);
        if (EFI_ERROR(Efi) || !Raw) { Status = Rc95LdrOutOfMemory; break; }
        Scratch = (void *)(((uintptr_t)Raw + Align - 1u) & ~(uintptr_t)(Align - 1u));
        Context.Io = Io;
        Context.MediaId = M->MediaId;
        memset(&Disk, 0, sizeof(Disk));
        Disk.DeviceContext = &Context;
        Disk.BlockCount = M->LastBlock + 1u;
        Disk.BlockSize = M->BlockSize;
        Disk.Read = PlatformArcRead;
        memcpy(S->ArcDiskNames[Found], Prefix, sizeof(Prefix));
        P = S->ArcDiskNames[Found] + sizeof(Prefix) - 1u;
        if (Found >= 10u) *P++ = (char)('0' + Found / 10u);
        *P++ = (char)('0' + Found % 10u);
        *P++ = ')'; *P = 0;
        Status = Rc95LdrAcquireArcDiskIdentity(&Disk, S->ArcDiskNames[Found],
            0, Scratch, Disk.BlockSize, &S->ArcDisks[Found]);
        (void)BS->FreePool(Raw);
        if (Status != Rc95LdrSuccess) break;
        ++Found;
    }
    (void)BS->FreePool(Handles);
    if (Status == Rc95LdrSuccess) {
        S->ArcDiskCount = Found;
        if (!Found) Status = Rc95LdrNotFound;
    }
    return Status;
}

/* Configuration table GUIDs are compared as EFI_GUID objects, not strings. */
static RC95LDR_STATUS
PlatformBindConfigurationTables(const EFI_SYSTEM_TABLE *Table,
    RC95LDR_PLATFORM_INVENTORY_INPUT *Inventory)
{
    static const EFI_GUID Acpi20 = {0x8868e871,0xe4f1,0x11d3,
        {0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}};
    static const EFI_GUID Acpi10 = {0xeb9d2d30,0x2d88,0x11d3,
        {0x9a,0x16,0x00,0x90,0x27,0x3f,0xc1,0x4d}};
    static const EFI_GUID Smbios3 = {0xf2fd1544,0x9794,0x4a2c,
        {0x99,0x2e,0xe5,0xbb,0xcf,0x20,0xe3,0x94}};
    static const EFI_GUID Smbios2 = {0xeb9d2d31,0x2d88,0x11d3,
        {0x9a,0x16,0x00,0x90,0x27,0x3f,0xc1,0x4d}};
    uint64_t A1 = 0, A2 = 0, S2 = 0, S3 = 0;
    UINTN I;
    if (!Table || !Inventory || Table->NumberOfTableEntries > 4096u ||
        (Table->NumberOfTableEntries && !Table->ConfigurationTable))
        return Rc95LdrInvalidParameter;
    for (I = 0; I < Table->NumberOfTableEntries; ++I) {
        const EFI_CONFIGURATION_TABLE *Entry = &Table->ConfigurationTable[I];
        uint64_t Address = (uint64_t)(uintptr_t)Entry->VendorTable;
        if (!Address) continue;
        if (!memcmp(&Entry->VendorGuid, &Acpi20, sizeof(EFI_GUID))) A2 = Address;
        else if (!memcmp(&Entry->VendorGuid, &Acpi10, sizeof(EFI_GUID))) A1 = Address;
        else if (!memcmp(&Entry->VendorGuid, &Smbios3, sizeof(EFI_GUID))) S3 = Address;
        else if (!memcmp(&Entry->VendorGuid, &Smbios2, sizeof(EFI_GUID))) S2 = Address;
    }
    Inventory->StructureSize = sizeof(*Inventory);
    Inventory->Version = RC95LDR_PLATFORM_INVENTORY_VERSION;
    Inventory->RsdpPhysicalAddress = A2 ? A2 : A1;
    Inventory->SmbiosEntryPointAddress = S3 ? S3 : S2;
    Inventory->ScanLegacyFirmwareTables = 0;
    return Rc95LdrSuccess;
}

/* Bind the shared native provider to real firmware state. The caller owns
 * the boot-volume metadata; no synthetic disk or NLS records are accepted. */
static RC95LDR_STATUS
PlatformInspectHiberRange(void *Opaque,uint64_t Base,uint64_t Length)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S=PlatformState(Opaque);
    if(!S||!S->NativeResult)return Rc95LdrInvalidParameter;
    return Rc95LdrInspectHiberRamRange(S->NativeRanges,
        S->NativeInput.FirmwareRangeCount,Base,Length);
}
static RC95LDR_STATUS
PlatformInspectHiberTopology(void *Opaque,const uint32_t *Ids,uint32_t Count,uint64_t Base)
{
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S=PlatformState(Opaque);
#if RC95LDR_BUILD_X86
    RC95LDR_FIRMWARE_TOPOLOGY Topology;
    uint32_t A,B,C,D;
    RC95LDR_STATUS Status;
    if(!S||!S->NativeResult)return Rc95LdrInvalidParameter;
    if(!Rc95LdrCpuidQuery(1,0,&A,&B,&C,&D)||!(D&(1u<<9)))
        return Rc95LdrUnsupported;
    Status=Rc95LdrReadHiberTopology(&S->NativeInput.PlatformInventory,&Topology);
    if(Status!=Rc95LdrSuccess)return Status;
    return Rc95LdrValidateHiberProcessorTopology(&Topology,Ids,Count,B>>24,Base);
#else
    (void)S;(void)Ids;(void)Count;(void)Base;
    return Rc95LdrUnsupported;
#endif
}

RC95LDR_STATUS
Rc95LdrUefiBindNativePreparation(
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
    const RC95LDR_RC95_NATIVE_PROVIDER_INPUT *Input,
    RC95LDR_RC95_NATIVE_PROVIDER_RESULT *Result)
{
    RC95LDR_WINLOAD_MEMORY_RANGE Ranges[RC95LDR_MEMORYMAP_MAX_RAW];
    EFI_BOOT_SERVICES *BS;
    UINTN Size, Key, DescriptorSize = 0;
    UINT32 DescriptorVersion = 0;
    size_t Count = 0, I;
    RC95LDR_STATUS Status;
    EFI_STATUS Efi;

    if (!PlatformState(State) || !Input || !Result || State->NativeResult ||
        Input->StructureSize < sizeof(*Input) ||
        Input->Version != RC95LDR_RC95_PROVIDER_VERSION ||
        !Input->Profile || Input->Profile->Firmware != Rc95LdrFirmwareUefi ||
        Input->Profile->OsFamily != Rc95LdrOsRc95 ||
        !State->HandoffAttached || !State->Handoff.MemoryMapBuffer)
        return Rc95LdrInvalidParameter;

    Status = PlatformGetMemoryMap(State, Ranges,
        RC95LDR_MEMORYMAP_MAX_RAW, &Count);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (!Count)
        return Rc95LdrCorruptData;
    for (I = 0; I < Count; ++I) {
        State->NativeRanges[I].Base = Ranges[I].Base;
        State->NativeRanges[I].Length = Ranges[I].Length;
        State->NativeRanges[I].Kind = Ranges[I].Type;
        State->NativeRanges[I].Attributes = Ranges[I].Attributes;
    }

    BS = State->Image->BootServices;
    if (!BS || !BS->GetMemoryMap)
        return Rc95LdrInvalidParameter;
    Size = State->Handoff.MemoryMapCapacity;
    Efi = BS->GetMemoryMap(&Size, State->Handoff.MemoryMapBuffer,
        &Key, &DescriptorSize, &DescriptorVersion);
    if (EFI_ERROR(Efi))
        return Efi == EFI_BUFFER_TOO_SMALL ?
            Rc95LdrBufferTooSmall : Rc95LdrIoError;
    if (!Size || DescriptorSize < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        (DescriptorSize & 7u) || DescriptorVersion != EFI_MEMORY_DESCRIPTOR_VERSION || Size > UINT32_MAX ||
        DescriptorSize > UINT32_MAX || Size % DescriptorSize ||
        Size > State->Handoff.MemoryMapCapacity)
        return Rc95LdrCorruptData;

    if ((uint64_t)(uintptr_t)State->Handoff.MemoryMapBuffer >=
            UEFI_NATIVE_BOOT_LIMIT ||
        State->Handoff.MemoryMapCapacity > UEFI_NATIVE_BOOT_LIMIT -
            (uint64_t)(uintptr_t)State->Handoff.MemoryMapBuffer)
        return Rc95LdrOutOfBounds;

    State->NativeInput = *Input;
    if (!Input->Metadata.DiskCount) {
        Status = PlatformEnumerateArcDisks(State);
        if (Status != Rc95LdrSuccess) return Status;
        State->NativeInput.Metadata.Disks = State->ArcDisks;
        State->NativeInput.Metadata.DiskCount = State->ArcDiskCount;
    }
    Status = PlatformBindConfigurationTables(State->Image->SystemTable,
        &State->NativeInput.PlatformInventory);
    if (Status != Rc95LdrSuccess) return Status;
    State->NativeInput.WinloadPlatform = &State->Platform;
    State->NativeInput.PhysicalMemory = &State->PhysicalMemory;
    State->NativeInput.SharedNativeAllocationSet = &State->AllocationSet;
    State->NativeInput.FirmwareRanges = State->NativeRanges;
    State->NativeInput.FirmwareRangeCount = Count;
    if (!State->NativeInput.PlatformInventory.MapPhysical &&
        !State->NativeInput.PlatformInventory.ReadPciConfig) {
        State->NativeInput.PlatformInventory.MapPhysical = PlatformInventoryMap;
        State->NativeInput.PlatformInventory.ReadPciConfig = PlatformInventoryReadPci;
        State->NativeInput.PlatformInventory.WritePciConfig = PlatformInventoryWritePci;
        State->NativeInput.PlatformInventory.FirmwareContext = State;
    }
    State->NativeInput.FirmwareSystemTable = State->Platform.FirmwareSystemTable;
    State->NativeInput.FirmwareRuntimeServices = State->Platform.FirmwareRuntimeServices;
    State->NativeInput.FirmwareMapAddress =
        (uint64_t)(uintptr_t)State->Handoff.MemoryMapBuffer;
    State->NativeInput.FirmwareMapSize = (uint32_t)Size;
    State->NativeInput.FirmwareMapDescriptorSize = (uint32_t)DescriptorSize;
    State->NativeInput.UefiMapPhysicalBase = State->NativeInput.FirmwareMapAddress;
    State->NativeInput.UefiMapAllocationSize = State->Handoff.MemoryMapCapacity;
    State->NativeContext.Input = &State->NativeInput;
    State->NativeContext.Result = Result;
    Status = Rc95LdrAttachRc95NativeProvider(&State->Platform,
        &State->NativeContext);
    if (Status != Rc95LdrSuccess) {
        memset(&State->NativeContext, 0, sizeof(State->NativeContext));
        memset(&State->NativeInput, 0, sizeof(State->NativeInput));
        return Status;
    }
    State->Platform.KernelVirtualBias = UEFI_NATIVE_BOOT_BASE;
    State->NativeResult = Result;
    State->Platform.InspectHiberRange = PlatformInspectHiberRange;
    State->Platform.InspectHiberTopology = PlatformInspectHiberTopology;
    State->Platform.HiberInspectionContext = State;
    return Rc95LdrSuccess;
}

/* ------------------------------------------------------------------ */
/* Binding                                                              */
/* ------------------------------------------------------------------ */

RC95LDR_STATUS
Rc95LdrUefiWinloadPlatformPrepare(RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
                                  const RC95LDR_UEFI_IMAGE_CONTEXT *Image,
                                  RC95LDR_MODULE_SERVICES *Services,
                                  RC95LDR_WINLOAD_STARTUP *Startup)
{
    RC95LDR_STATUS Status;

    (void)Services; /* boot-volume services die mid-flow; deliberately unused */
    if (!State || !Image || !Startup ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_STARTUP_ABI_VERSION ||
        Startup->Firmware != Rc95LdrFirmwareUefi ||
        !Image->BootServices || !Image->SystemTable ||
        !Image->SystemTable->RuntimeServices)
        return Rc95LdrInvalidParameter;

    if (State->Prepared)
        Rc95LdrUefiWinloadPlatformRelease(State, Startup);
    memset(State, 0, sizeof(*State));
    State->StructureSize = sizeof(*State);
    State->Version = RC95LDR_UEFI_WINLOAD_PLATFORM_VERSION;
    State->Image = Image;
    Startup->Platform = &State->Platform;
    Startup->Context = State;

    State->Platform.StructureSize = sizeof(State->Platform);
    State->Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;
    State->Platform.Context = State;
    State->Platform.AcquireBootFramebuffer = PlatformAcquireBootFramebuffer;
    State->Platform.BootFramebufferContext = State;
    State->Platform.PrepareBootDisplay = PlatformPrepareBootDisplay;
    if (Rc95LdrUefiInitializeTextConsole(Image, &State->TextUi,
            &State->TextUiExtension) == Rc95LdrSuccess) {
        State->Platform.TextUi = &State->TextUi;
        if (State->TextUiExtension.ReadKey)
            State->Platform.TextUiExtension = &State->TextUiExtension;
    }
    State->Platform.QueryMonotonicMilliseconds = PlatformQueryMonotonicMilliseconds;
    State->Platform.MonotonicClockContext = State;
    State->Platform.OpenFile = PlatformOpenFile;
    State->Platform.ReadFileAt = PlatformReadFileAt;
    State->Platform.CloseFile = PlatformCloseFile;
    State->Platform.SetAllocationTransaction = UefiSetAllocationTransaction;
    State->Platform.AttestAllocationTransaction = UefiAttestAllocationTransaction;
    State->Platform.QueryAllocationGeneration = UefiQueryAllocationGeneration;
    State->Platform.ReleaseAllocationGeneration = UefiReleaseAllocationGeneration;
    State->Platform.AllocatePages = PlatformAllocatePages;
    State->Platform.AllocateHiberArenaAt = PlatformAllocateHiberArenaAt;
    State->Platform.FreePages = PlatformFreePages;
    State->Platform.ValidateAllocationExtent = PlatformValidateAllocationExtent;
    State->Platform.GetMemoryMap = PlatformGetMemoryMap;
    State->Platform.BuildNativePreparation = PlatformBuildNativePreparation;
    State->Platform.ReleaseNativePreparation = PlatformReleaseNativePreparation;

    State->PhysicalMemory.StructureSize = sizeof(State->PhysicalMemory);
    State->PhysicalMemory.AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
    State->PhysicalMemory.Context = State;
    State->PhysicalMemory.AllocatePages = PhysAllocatePages;
    State->PhysicalMemory.MapWritable = PhysMapWritable;
    State->PhysicalMemory.Unmap = PhysUnmap;
    State->PhysicalMemory.ReleasePages = PhysReleasePages;

    /* Kernel handoff: ledger-tracked final-map pages, ExitBootServices retry
       loop and the validated native x86 transfer. */
    Status = Rc95LdrUefiAttachAmd64HandoffContext(Image, &State->AllocationSet,
        Startup, &State->Handoff);
    if (Status != Rc95LdrSuccess)
        return Status;
    State->HandoffAttached = 1u;
    /* Native preparation is bound by image_config before WINLOAD entry.
       Publish the firmware tables and shared allocation ledger now. */
    Status = Rc95LdrUefiBindAmd64Handoff(&State->Platform, &State->Handoff);
    if (Status != Rc95LdrSuccess) {
        Rc95LdrUefiWinloadPlatformRelease(State, Startup);
        return Status;
    }
    State->Prepared = 1u;
    return Rc95LdrSuccess;
}

void
Rc95LdrUefiWinloadPlatformRelease(RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *State,
                                  RC95LDR_WINLOAD_STARTUP *Startup)
{
    if (!State || State->StructureSize < sizeof(*State))
        return;
    if (State->NativeResult) {
        Rc95LdrRc95NativeReleasePreparation(&State->NativeContext, NULL);
        State->NativeResult = NULL;
    }
    if (State->HandoffAttached) {
        Rc95LdrUefiReleaseAmd64HandoffContext(&State->Handoff);
        if (Startup && Startup->FirmwareHandoffContext == &State->Handoff)
            Startup->FirmwareHandoffContext = NULL;
        State->HandoffAttached = 0;
    }
    /* WINLOAD returned, so no kernel will run: give every page back. */
    if (State->Prepared && State->Image && State->Image->BootServices &&
        State->Image->BootServices->FreePages) {
        size_t Index;
        for (Index = 0; Index < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++Index)
            if (State->Allocations[Index].InUse &&
                !EFI_ERROR(State->Image->BootServices->FreePages(
                    State->Allocations[Index].RawBase,
                    (UINTN)State->Allocations[Index].RawPages)))
                memset(&State->Allocations[Index], 0,
                       sizeof(State->Allocations[Index]));
    }
    State->Prepared = 0;
}

/* ------------------------------------------------------------------ */
/* RC95-OS request                                                      */
/* ------------------------------------------------------------------ */

static RC95LDR_STATUS
JoinPath(uint16_t *Out, const uint16_t *Root, uint32_t RootChars,
         const char *Suffix)
{
    size_t I = 0, K = 0;
    if (!RootChars || RootChars >= RC95LDR_MAX_SYSTEM_ROOT_CHARS)
        return Rc95LdrInvalidImage;
    for (; I < RootChars; ++I) {
        if (!Root[I]) return Rc95LdrInvalidImage;
        Out[I] = Root[I];
    }
    if (Root[RootChars])
        return Rc95LdrInvalidImage; /* must be NUL terminated at the stated length */
    while (Suffix[K]) {
        if ((unsigned char)Suffix[K] > 0x7fu)
            return Rc95LdrInvalidParameter;
        Out[I + K] = (uint16_t)(unsigned char)Suffix[K];
        ++K;
    }
    Out[I + K] = 0;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrUefiBuildRc95BootRequest(void *FlowContext,
                                RC95LDR_WINLOAD_REQUEST *Request)
{
    const RC95LDR_UEFI_WINLOAD_FLOW_CONTEXT *Flow =
        (const RC95LDR_UEFI_WINLOAD_FLOW_CONTEXT *)FlowContext;
    RC95LDR_UEFI_WINLOAD_PLATFORM_STATE *S;
    const RC95LDR_WINDOWS_INSTALLATION *I;
    RC95LDR_STATUS Status;

    if (!Flow || !Request || !Flow->SelectedInstallation)
        return Rc95LdrInvalidParameter;
    S = PlatformState(Flow->CallerContext);
    if (!S)
        return Rc95LdrInvalidParameter;
    I = Flow->SelectedInstallation;

    Status = JoinPath(S->KernelPath, I->SystemRootUtf16, I->SystemRootCharacters,
                      "\\System32\\ntoskrnl.exe");
    if (Status == Rc95LdrSuccess)
        Status = JoinPath(S->HalPath, I->SystemRootUtf16,
                          I->SystemRootCharacters, "\\System32\\hal.dll");
    if (Status == Rc95LdrSuccess)
        Status = JoinPath(S->BootDriverDirectory, I->SystemRootUtf16,
                          I->SystemRootCharacters, "\\System32\\drivers");
    if (Status == Rc95LdrSuccess)
        Status = JoinPath(S->SystemHivePath, I->SystemRootUtf16,
                          I->SystemRootCharacters, "\\System32\\Config\\SYSTEM");
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(Request, 0, sizeof(*Request));
    Request->StructureSize = sizeof(*Request);
    Request->Version = RC95LDR_WINLOAD_ABI_VERSION;
    /* Identity per winload/profile.c: RC95-OS, RC95-owned loader chain, and
       NT version fields that must stay zero. */
    Request->OsFamily = Rc95LdrOsRc95;
    Request->Firmware = Rc95LdrFirmwareUefi;
    Request->BootEntryKind = Rc95LdrEntryRc95Winload;
    /* Common WINLOAD entry promotes this to inspection-only when native
       firmware inspection callbacks are bound. No destructive resume yet. */
    Request->ResumePolicy = Rc95LdrResumeDisabled;
    Request->SystemRoot = I->SystemRootUtf16;
    Request->KernelPath = S->KernelPath;
    Request->HalPath = S->HalPath;
    Request->BootDriverDirectory = S->BootDriverDirectory;
    Request->SystemHivePath = S->SystemHivePath;
    return Rc95LdrSuccess;
}

void
Rc95LdrUefiReleaseRc95BootRequest(void *FlowContext,
                                  RC95LDR_WINLOAD_REQUEST *Request)
{
    (void)FlowContext;
    if (Request)
        memset(Request, 0, sizeof(*Request)); /* storage lives in the state */
}

