#include "include/rc95ldrbiosmemory.h"
#include <string.h>
#include <reactos/rc95ldr/loaderblock.h>

static int
AddU64(uint64_t A, uint64_t B, uint64_t *Result)
{
    if (B > UINT64_MAX - A) return 0;
    *Result = A + B;
    return 1;
}

static int
AlignUp(uint64_t Value, uint64_t Alignment, uint64_t *Result)
{
    uint64_t Mask = Alignment - 1u;
    if (Value > UINT64_MAX - Mask) return 0;
    *Result = (Value + Mask) & ~Mask;
    return 1;
}

static int
Overlaps(uint64_t A, uint64_t ALength, uint64_t B, uint64_t BLength)
{
    uint64_t AEnd, BEnd;
    if (!ALength || !BLength || !AddU64(A, ALength, &AEnd) ||
        !AddU64(B, BLength, &BEnd))
        return 1;
    return A < BEnd && B < AEnd;
}

RC95LDR_STATUS
Rc95LdrBiosInitializeMemoryAllocator(RC95LDR_BIOS_MEMORY_ALLOCATOR *Allocator,
                                     RC95LDR_BIOS_STARTUP *Startup)
{
    if (!Allocator || !Startup ||
        Startup->StructureSize < sizeof(*Startup) ||
        Startup->Version != RC95LDR_BIOS_STARTUP_VERSION ||
        !Startup->MemoryReservations || !Startup->FirmwareMemoryRanges ||
        !Startup->FirmwareMemoryCapacity)
        return Rc95LdrInvalidParameter;
    memset(Allocator, 0, sizeof(*Allocator));
    Allocator->StructureSize = sizeof(*Allocator);
    Allocator->Version = RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION;
    Allocator->Startup = Startup;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosAllocatePagesInternal(void *Context,uint64_t Size,uint64_t Alignment,
                          uint64_t FixedBase,uint64_t *PhysicalAddress)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    uint64_t Rounded, Candidate, End;
    size_t i, j, Slot = RC95LDR_BIOS_MEMORY_ALLOCATIONS;

    if (!A || A->StructureSize < sizeof(*A) ||
        A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION ||
        !A->Startup || !A->Startup->MemoryReservations ||
        !A->Startup->FirmwareMemoryRanges ||
        A->Startup->FirmwareMemoryCount > A->Startup->FirmwareMemoryCapacity ||
        !PhysicalAddress || !Size ||
        (Alignment & (Alignment - 1u)) ||
        Alignment > 0x40000000u ||
        Size > UINT64_MAX - (RC95LDR_BIOS_PAGE_SIZE - 1u))
        return Rc95LdrInvalidParameter;

    if (Alignment < RC95LDR_BIOS_PAGE_SIZE)
        Alignment = RC95LDR_BIOS_PAGE_SIZE;
    if (A->Startup->MemoryReservations->Count >
        RC95LDR_MEMORYMAP_MAX_RESERVATIONS)
        return Rc95LdrCorruptData;

    *PhysicalAddress = 0;
    if (A->LastAllocationGeneration == UINT64_MAX)
        return Rc95LdrIntegerOverflow;
    Rounded = (Size + RC95LDR_BIOS_PAGE_SIZE - 1u) &
              ~(uint64_t)(RC95LDR_BIOS_PAGE_SIZE - 1u);
    if(FixedBase && ((FixedBase&(Alignment-1u)) ||
        FixedBase<0x100000u || FixedBase>UINT64_MAX-Rounded))
        return Rc95LdrInvalidParameter;
    for (i = 0; i < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++i)
        if (!A->Allocations[i].InUse) { Slot = i; break; }
    if (Slot == RC95LDR_BIOS_MEMORY_ALLOCATIONS)
        return Rc95LdrOutOfMemory;

    for (i = 0; i < A->Startup->FirmwareMemoryCount; ++i) {
        const RC95LDR_FIRMWARE_MEMORY_RANGE *R =
            &A->Startup->FirmwareMemoryRanges[i];
        uint64_t RangeEnd;
        if (R->Kind != Rc95LdrFirmwareMemoryAvailable ||
            !R->Length || !AddU64(R->Base, R->Length, &RangeEnd))
            continue;
        if(FixedBase) {
            if(FixedBase<R->Base||FixedBase>RangeEnd||Rounded>RangeEnd-FixedBase)
                continue;
            Candidate=FixedBase;
            RangeEnd=FixedBase+Rounded;
        } else Candidate = R->Base < 0x100000u ? 0x100000u : R->Base;
        if (!AlignUp(Candidate, Alignment, &Candidate)) continue;

        for (;;) {
            int Conflict = 0;
            if (!AddU64(Candidate, Rounded, &End) ||
                End > RangeEnd || End > 0x100000000ull ||
#if defined(RC95LDR_BIOS_NATIVE_I386)
                End > RC95LDR_RC95_I386_BOOT_LIMIT ||
#endif
                Candidate > UINTPTR_MAX)
                break;

            /* E820 entries are not required to be disjoint. A reserved,
               ACPI, or unusable extent takes precedence over available RAM.
               Never let a contradictory available entry authorize an
               allocation across a firmware-owned hole. */
            for (j = 0; j < A->Startup->FirmwareMemoryCount; ++j) {
                const RC95LDR_FIRMWARE_MEMORY_RANGE *Other =
                    &A->Startup->FirmwareMemoryRanges[j];
                if (Other->Kind == Rc95LdrFirmwareMemoryAvailable ||
                    !Other->Length)
                    continue;
                if (Overlaps(Candidate, Rounded, Other->Base, Other->Length)) {
                    uint64_t Next;
                    if (!AddU64(Other->Base, Other->Length, &Next) ||
                        !AlignUp(Next, Alignment, &Candidate))
                        return Rc95LdrIntegerOverflow;
                    Conflict = 1;
                    break;
                }
            }
            if (Conflict) continue;

            for (j = 0; j < A->Startup->MemoryReservations->Count; ++j) {
                const RC95LDR_MEMORY_RESERVATION *Reserved =
                    &A->Startup->MemoryReservations->Entries[j];
                if (Overlaps(Candidate, Rounded, Reserved->Base, Reserved->Length)) {
                    uint64_t Next;
                    if (!AddU64(Reserved->Base, Reserved->Length, &Next) ||
                        !AlignUp(Next, Alignment, &Candidate))
                        return Rc95LdrIntegerOverflow;
                    Conflict = 1;
                    break;
                }
            }
            if (Conflict) continue;

            for (j = 0; j < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++j) {
                const RC95LDR_BIOS_MEMORY_ALLOCATION *Live = &A->Allocations[j];
                if (Live->InUse &&
                    Overlaps(Candidate, Rounded, Live->Base, Live->Length)) {
                    uint64_t Next;
                    if (!AddU64(Live->Base, Live->Length, &Next) ||
                        !AlignUp(Next, Alignment, &Candidate))
                        return Rc95LdrIntegerOverflow;
                    Conflict = 1;
                    break;
                }
            }
            if (Conflict) continue;

            if (A->ValidateIdentityExtent) {
                RC95LDR_STATUS Status = A->ValidateIdentityExtent(
                    A->IdentityContext, Candidate, Rounded);
                if (Status != Rc95LdrSuccess) {
                    if (Status != Rc95LdrInvalidImage &&
                        Status != Rc95LdrOutOfBounds)
                        return Status;
                    /* A failed extent may contain many valid pages before
                       the first missing/readonly page. Any candidate starting
                       within that valid prefix would still include the failed
                       page, so find the prefix by bisection rather than
                       rewalking a large WIM extent at every 4-KiB step. */
                    uint64_t Low = 0, High = Rounded / RC95LDR_BIOS_PAGE_SIZE;
                    uint64_t Next;
                    while (High - Low > 1u) {
                        uint64_t Mid = Low + (High - Low) / 2u;
                        Status = A->ValidateIdentityExtent(A->IdentityContext,
                            Candidate, Mid * RC95LDR_BIOS_PAGE_SIZE);
                        if (Status == Rc95LdrSuccess)
                            Low = Mid;
                        else if (Status == Rc95LdrInvalidImage ||
                                 Status == Rc95LdrOutOfBounds)
                            High = Mid;
                        else
                            return Status;
                    }
                    if (!AddU64(Candidate, High * RC95LDR_BIOS_PAGE_SIZE, &Next) ||
                        !AlignUp(Next, Alignment, &Candidate))
                        break;
                    continue;
                }
            }
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
            else return Rc95LdrUnsupported;
#endif
            A->Allocations[Slot].Base = Candidate;
            A->Allocations[Slot].Length = Rounded;
            A->Allocations[Slot].TransactionId = A->ActiveTransactionId;
            A->Allocations[Slot].Generation = ++A->LastAllocationGeneration;
            A->Allocations[Slot].InUse = 1;
            *PhysicalAddress = Candidate;
            return Rc95LdrSuccess;
        }
    }
    return Rc95LdrOutOfMemory;
}

RC95LDR_STATUS
Rc95LdrBiosAllocatePages(void *Context,uint64_t Size,uint64_t Alignment,
                        uint64_t *PhysicalAddress)
{
    return BiosAllocatePagesInternal(Context,Size,Alignment,0,PhysicalAddress);
}

RC95LDR_STATUS
Rc95LdrBiosAllocateHiberArenaAt(void *Context,uint64_t Base,uint64_t Size)
{
    uint64_t actual=0;
    if(!Base||!Size||((Base|Size)&(RC95LDR_BIOS_PAGE_SIZE-1u)))
        return Rc95LdrInvalidParameter;
    return BiosAllocatePagesInternal(Context,Size,RC95LDR_BIOS_PAGE_SIZE,Base,&actual);
}

void
Rc95LdrBiosFreePages(void *Context, uint64_t PhysicalAddress, uint64_t Size)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    size_t i;
    uint64_t Rounded;
    if (!A || A->StructureSize < sizeof(*A) ||
        A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION ||
        !Size || Size > UINT64_MAX - (RC95LDR_BIOS_PAGE_SIZE - 1u))
        return;
    Rounded = (Size + RC95LDR_BIOS_PAGE_SIZE - 1u) &
              ~(uint64_t)(RC95LDR_BIOS_PAGE_SIZE - 1u);
    for (i = 0; i < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++i) {
        RC95LDR_BIOS_MEMORY_ALLOCATION *Live = &A->Allocations[i];
        if (Live->InUse && Live->Base == PhysicalAddress &&
            Live->Length == Rounded) {
            memset(Live, 0, sizeof(*Live));
            return;
        }
    }
}

RC95LDR_STATUS
Rc95LdrBiosValidateAllocationExtent(void *Context, uint64_t VirtualBase,
                                    uint64_t PhysicalBase, uint64_t ImageSize,
                                    uint64_t AllocationSize)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    size_t i;
    uint64_t Rounded;
    if (!A || A->StructureSize < sizeof(*A) ||
        A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION ||
        !ImageSize || !AllocationSize || ImageSize > AllocationSize ||
        (VirtualBase != PhysicalBase
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
         && !(PhysicalBase < RC95LDR_RC95_AMD64_BOOT_LIMIT &&
              VirtualBase == RC95LDR_RC95_AMD64_BOOT_BASE + PhysicalBase &&
              AllocationSize <= RC95LDR_RC95_AMD64_BOOT_LIMIT - PhysicalBase)
#elif defined(RC95LDR_BIOS_NATIVE_I386)
         && !(PhysicalBase < RC95LDR_RC95_I386_BOOT_LIMIT &&
              VirtualBase == RC95LDR_RC95_I386_BOOT_BASE + PhysicalBase &&
              AllocationSize <= RC95LDR_RC95_I386_BOOT_LIMIT - PhysicalBase)
#endif
        ) ||
        AllocationSize > UINT64_MAX - (RC95LDR_BIOS_PAGE_SIZE - 1u))
        return Rc95LdrInvalidParameter;
    Rounded = (AllocationSize + RC95LDR_BIOS_PAGE_SIZE - 1u) &
              ~(uint64_t)(RC95LDR_BIOS_PAGE_SIZE - 1u);
    for (i = 0; i < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++i) {
        const RC95LDR_BIOS_MEMORY_ALLOCATION *Live = &A->Allocations[i];
        if (Live->InUse && Live->Base == PhysicalBase &&
            Live->Length == Rounded) {
            if (A->ValidateIdentityExtent)
                return A->ValidateIdentityExtent(A->IdentityContext, PhysicalBase, Rounded);
#if defined(RC95LDR_BIOS_NATIVE_AMD64)
            return Rc95LdrUnsupported;
#else
            return Rc95LdrSuccess;
#endif
        }
    }
    return Rc95LdrOutOfBounds;
}

RC95LDR_STATUS
Rc95LdrBiosGetMemoryMap(void *Context, RC95LDR_WINLOAD_MEMORY_RANGE *Ranges,
                       size_t Capacity, size_t *Count)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    size_t i, N;
    if (!A || A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION ||
        !A->Startup || !A->Startup->FirmwareMemoryRanges ||
        A->Startup->FirmwareMemoryCount > A->Startup->FirmwareMemoryCapacity ||
        !Ranges || !Count)
        return Rc95LdrInvalidParameter;
    N = A->Startup->FirmwareMemoryCount;
    *Count = 0;
    if (N > Capacity) return Rc95LdrBufferTooSmall;
    for (i = 0; i < N; ++i) {
        Ranges[i].Base = A->Startup->FirmwareMemoryRanges[i].Base;
        Ranges[i].Length = A->Startup->FirmwareMemoryRanges[i].Length;
        Ranges[i].Type = A->Startup->FirmwareMemoryRanges[i].Kind;
        Ranges[i].Attributes = A->Startup->FirmwareMemoryRanges[i].Attributes;
    }
    *Count = N;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosSetAllocationTransaction(void *Context, uint64_t Id)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    if (!A || A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION || A->StructureSize < sizeof(*A)) return Rc95LdrInvalidParameter;
    if (Id && A->ActiveTransactionId) return Rc95LdrInvalidParameter;
    A->ActiveTransactionId = Id;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
BiosAttestAllocationTransaction(void *Context, uint64_t Id,
    uint64_t Base, uint64_t Size)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    size_t Index;
    if (!A || A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION || A->StructureSize < sizeof(*A) || !Id || !Size) return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++Index)
        if (A->Allocations[Index].InUse &&
            A->Allocations[Index].TransactionId == Id &&
            A->Allocations[Index].Base == Base &&
            A->Allocations[Index].Length == Size)
            return Rc95LdrSuccess;
    return Rc95LdrNotFound;
}

static RC95LDR_STATUS
BiosQueryAllocationGeneration(void *Context, uint64_t Id,
    uint64_t Base, uint64_t Size, uint64_t *Generation)
{
    RC95LDR_BIOS_MEMORY_ALLOCATOR *A = Context;
    size_t Index;
    if (!Generation) return Rc95LdrInvalidParameter;
    *Generation = 0;
    if (!A || A->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION || A->StructureSize < sizeof(*A) || !Id || !Size) return Rc95LdrInvalidParameter;
    for (Index = 0; Index < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++Index)
        if (A->Allocations[Index].InUse &&
            A->Allocations[Index].TransactionId == Id &&
            A->Allocations[Index].Base == Base &&
            A->Allocations[Index].Length == Size)
        {
            *Generation = A->Allocations[Index].Generation;
            return *Generation ? Rc95LdrSuccess : Rc95LdrInvalidParameter;
        }
    return Rc95LdrNotFound;
}

static RC95LDR_STATUS
BiosReleaseAllocationGeneration(void *Context, uint64_t Id, uint64_t Base,
    uint64_t Size, uint64_t Generation)
{
    uint64_t Current = 0;
    RC95LDR_STATUS Status = BiosQueryAllocationGeneration(Context, Id, Base, Size, &Current);
    if (Status != Rc95LdrSuccess) return Status;
    if (!Generation || Current != Generation) return Rc95LdrInvalidParameter;
    Rc95LdrBiosFreePages(Context, Base, Size);
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosInstallMemoryCallbacks(RC95LDR_BIOS_MEMORY_ALLOCATOR *Allocator,
                                  RC95LDR_WINLOAD_PLATFORM *Platform)
{
    if (!Allocator || !Platform ||
        Allocator->StructureSize < sizeof(*Allocator) ||
        Allocator->Version != RC95LDR_BIOS_MEMORY_ALLOCATOR_VERSION ||
        !Allocator->Startup)
        return Rc95LdrInvalidParameter;
    /* A provider may set Context to a wrapper whose first member is this
       allocator, allowing its file callbacks and these memory callbacks to
       share one context. Otherwise use the allocator directly. */
    if (!Platform->Context) Platform->Context = Allocator;
    Platform->SetAllocationTransaction = BiosSetAllocationTransaction;
    Platform->AttestAllocationTransaction = BiosAttestAllocationTransaction;
    Platform->QueryAllocationGeneration = BiosQueryAllocationGeneration;
    Platform->ReleaseAllocationGeneration = BiosReleaseAllocationGeneration;
    Platform->AllocatePages = Rc95LdrBiosAllocatePages;
    Platform->AllocateHiberArenaAt = Rc95LdrBiosAllocateHiberArenaAt;
    Platform->FreePages = Rc95LdrBiosFreePages;
    Platform->ValidateAllocationExtent = Rc95LdrBiosValidateAllocationExtent;
    Platform->GetMemoryMap = Rc95LdrBiosGetMemoryMap;
    return Rc95LdrSuccess;
}

/*
 * Page-backed WIM heap. The reader allocates a node, names, lookup tables
 * and scratch buffers separately; a page ledger entry for every object
 * exhausts the firmware allocator before even reaching WINLOAD. Suballocate
 * small objects from bounded pools and retain exact page-backed ownership
 * for the whole WIM and large decompression buffers.
 */
#define BIOS_WIM_POOL_BYTES (256u * 1024u)
#define BIOS_WIM_SMALL_MAX  (32u * 1024u)
#define BIOS_WIM_ALIGNMENT 16u
typedef struct _BIOS_WIM_POOL_BLOCK {
    uint64_t Length; /* includes this header, always a multiple of 16 */
    uint32_t InUse;
    uint32_t Reserved;
} BIOS_WIM_POOL_BLOCK;
typedef char BiosWimPoolHeaderSize[sizeof(BIOS_WIM_POOL_BLOCK) == BIOS_WIM_ALIGNMENT ? 1 : -1];

static void
BiosWimError(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C, RC95LDR_STATUS Status)
{
    if (C && C->CallbackStatus == Rc95LdrSuccess)
        C->CallbackStatus = Status;
}

static void
BiosWimReleaseExtent(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C,
    RC95LDR_BIOS_WIM_ALLOCATION *Entry)
{
    C->Platform->FreePages(C->Platform->Context, Entry->Base, Entry->Length);
    memset(Entry, 0, sizeof(*Entry));
}

static RC95LDR_BIOS_WIM_ALLOCATION *
BiosWimNewExtent(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C,
    uint64_t Length, int IsPool)
{
    uint64_t Base = 0;
    size_t I;
    RC95LDR_STATUS Status;
    RC95LDR_BIOS_WIM_ALLOCATION *Entry;
    for (I = 0; I < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++I)
        if (!C->Allocations[I].Base) break;
    if (I == RC95LDR_BIOS_MEMORY_ALLOCATIONS) {
        BiosWimError(C, Rc95LdrOutOfMemory);
        return NULL;
    }
    Status = C->Platform->AllocatePages(C->Platform->Context,
        Length, RC95LDR_BIOS_PAGE_SIZE, &Base);
    if (Status != Rc95LdrSuccess) {
        BiosWimError(C, Status);
        return NULL;
    }
    if (!Base || (Base & (RC95LDR_BIOS_PAGE_SIZE - 1u)) ||
        Base > UINTPTR_MAX || Length > SIZE_MAX ||
        Length - 1u > (uint64_t)UINTPTR_MAX - Base)
        Status = Rc95LdrOutOfBounds;
    else
        /* The final argument is the allocated LENGTH, not its alignment. */
        Status = C->Platform->ValidateAllocationExtent(C->Platform->Context,
            Base, Base, Length, Length);
    if (Status != Rc95LdrSuccess) {
        C->Platform->FreePages(C->Platform->Context, Base, Length);
        BiosWimError(C, Status);
        return NULL;
    }
    Entry = &C->Allocations[I];
    Entry->Base = Base;
    Entry->Length = Length;
    Entry->IsPool = (uint32_t)IsPool;
    Entry->LiveBlocks = 0;
    memset((void *)(uintptr_t)Base, 0, (size_t)Length);
    if (IsPool)
        ((BIOS_WIM_POOL_BLOCK *)(uintptr_t)Base)->Length = Length;
    return Entry;
}

static int
BiosWimBlockValid(const BIOS_WIM_POOL_BLOCK *Block, uint64_t Remaining)
{
    return Remaining >= sizeof(*Block) && !Block->Reserved &&
        Block->InUse <= 1u && Block->Length >= 2u * BIOS_WIM_ALIGNMENT &&
        !(Block->Length & (BIOS_WIM_ALIGNMENT - 1u)) &&
        Block->Length <= Remaining;
}

static void *
BiosWimPoolTake(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C,
    RC95LDR_BIOS_WIM_ALLOCATION *Entry, uint64_t Need)
{
    uint64_t Offset = 0;
    while (Offset < Entry->Length) {
        BIOS_WIM_POOL_BLOCK *Block = (BIOS_WIM_POOL_BLOCK *)
            (uintptr_t)(Entry->Base + Offset);
        if (!BiosWimBlockValid(Block, Entry->Length - Offset)) {
            BiosWimError(C, Rc95LdrCorruptData);
            return NULL;
        }
        if (!Block->InUse && Block->Length >= Need) {
            uint64_t Remainder = Block->Length - Need;
            if (Remainder >= 2u * BIOS_WIM_ALIGNMENT) {
                BIOS_WIM_POOL_BLOCK *Next = (BIOS_WIM_POOL_BLOCK *)
                    (uintptr_t)(Entry->Base + Offset + Need);
                memset(Next, 0, sizeof(*Next));
                Next->Length = Remainder;
                Block->Length = Need;
            }
            Block->InUse = 1;
            ++Entry->LiveBlocks;
            memset(Block + 1, 0, (size_t)(Block->Length - sizeof(*Block)));
            return Block + 1;
        }
        Offset += Block->Length;
    }
    return NULL;
}

void *
Rc95LdrBiosWimAllocate(void *Opaque, size_t Size)
{
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C = Opaque;
    RC95LDR_BIOS_WIM_ALLOCATION *Entry;
    uint64_t Rounded;
    size_t I;
    void *Result;
    if (!C || !C->Platform || !C->Platform->AllocatePages ||
        !C->Platform->FreePages || !C->Platform->ValidateAllocationExtent ||
        !Size || Size > SIZE_MAX - (RC95LDR_BIOS_PAGE_SIZE - 1u)) {
        BiosWimError(C, Rc95LdrInvalidParameter);
        return NULL;
    }
    if (C->CallbackStatus != Rc95LdrSuccess)
        return NULL;
    if (Size <= BIOS_WIM_SMALL_MAX) {
        Rounded = ((uint64_t)Size + BIOS_WIM_ALIGNMENT - 1u) &
            ~(uint64_t)(BIOS_WIM_ALIGNMENT - 1u);
        Rounded += sizeof(BIOS_WIM_POOL_BLOCK);
        for (I = 0; I < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++I) {
            Entry = &C->Allocations[I];
            if (!Entry->Base || !Entry->IsPool) continue;
            Result = BiosWimPoolTake(C, Entry, Rounded);
            if (Result || C->CallbackStatus != Rc95LdrSuccess)
                return Result;
        }
        Entry = BiosWimNewExtent(C, BIOS_WIM_POOL_BYTES, 1);
        return Entry ? BiosWimPoolTake(C, Entry, Rounded) : NULL;
    }
    Rounded = ((uint64_t)Size + RC95LDR_BIOS_PAGE_SIZE - 1u) &
        ~(uint64_t)(RC95LDR_BIOS_PAGE_SIZE - 1u);
    Entry = BiosWimNewExtent(C, Rounded, 0);
    return Entry ? (void *)(uintptr_t)Entry->Base : NULL;
}

void
Rc95LdrBiosWimFree(void *Opaque, void *Allocation)
{
    RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C = Opaque;
    uint64_t Address = (uint64_t)(uintptr_t)Allocation;
    size_t I;
    if (!Allocation) return;
    if (!C || !C->Platform || !C->Platform->FreePages) {
        BiosWimError(C, Rc95LdrInvalidParameter);
        return;
    }
    for (I = 0; I < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++I) {
        RC95LDR_BIOS_WIM_ALLOCATION *Entry = &C->Allocations[I];
        BIOS_WIM_POOL_BLOCK *Previous = NULL;
        uint64_t Offset = 0;
        if (!Entry->Base || Address < Entry->Base ||
            Address - Entry->Base >= Entry->Length)
            continue;
        if (!Entry->IsPool) {
            if (Address == Entry->Base) {
                BiosWimReleaseExtent(C, Entry);
                return;
            }
            break;
        }
        while (Offset < Entry->Length) {
            BIOS_WIM_POOL_BLOCK *Block = (BIOS_WIM_POOL_BLOCK *)
                (uintptr_t)(Entry->Base + Offset);
            BIOS_WIM_POOL_BLOCK *Next = NULL;
            if (!BiosWimBlockValid(Block, Entry->Length - Offset)) {
                BiosWimError(C, Rc95LdrCorruptData);
                return;
            }
            if (Address == Entry->Base + Offset + sizeof(*Block)) {
                uint64_t NextOffset = Offset + Block->Length;
                if (!Block->InUse || !Entry->LiveBlocks) break;
                if (NextOffset < Entry->Length) {
                    Next = (BIOS_WIM_POOL_BLOCK *)(uintptr_t)
                        (Entry->Base + NextOffset);
                    if (!BiosWimBlockValid(Next, Entry->Length - NextOffset)) {
                        BiosWimError(C, Rc95LdrCorruptData);
                        return;
                    }
                }
                Block->InUse = 0;
                --Entry->LiveBlocks;
                if (Next && !Next->InUse)
                    Block->Length += Next->Length;
                if (Previous && !Previous->InUse)
                    Previous->Length += Block->Length;
                if (!Entry->LiveBlocks)
                    BiosWimReleaseExtent(C, Entry);
                return;
            }
            Previous = Block;
            Offset += Block->Length;
        }
        break;
    }
    BiosWimError(C, Rc95LdrInvalidParameter);
}

void
Rc95LdrBiosWimReleaseAll(RC95LDR_BIOS_WIM_ALLOCATOR_CONTEXT *C)
{
    size_t I;
    if (!C || !C->Platform || !C->Platform->FreePages) return;
    for (I = 0; I < RC95LDR_BIOS_MEMORY_ALLOCATIONS; ++I) {
        if (C->Allocations[I].Base) {
            /* A successful reader teardown must leave no live allocations.
             * Still free every extent on a failed or partial transaction. */
            BiosWimError(C, Rc95LdrCorruptData);
            BiosWimReleaseExtent(C, &C->Allocations[I]);
        }
    }
}


