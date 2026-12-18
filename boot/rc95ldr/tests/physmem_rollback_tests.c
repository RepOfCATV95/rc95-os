#include "rc95ldrphysmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { OK, ALLOC_FAIL, PARTIAL_ALLOC, MAP_FAIL, PARTIAL_MAP, SHORT_MAP, BAD_ALIGN };
typedef struct {
    int Mode, Live, Mapped, Frees, Unmaps;
    unsigned char Bytes[4096];
} MOCK;

static RC95LDR_STATUS Allocate(void *Context, uint64_t Pages, uint64_t Alignment,
    uint32_t Flags, void **Token, uint64_t *Base)
{
    MOCK *M = Context;
    (void)Flags;
    CHECK(Pages == 1 && Alignment == 1 && !M->Live);
    if (M->Mode == ALLOC_FAIL) return Rc95LdrOutOfMemory;
    M->Live = 1;
    *Token = M;
    *Base = M->Mode == BAD_ALIGN ? 4097 : 4096;
    return M->Mode == PARTIAL_ALLOC ? Rc95LdrOutOfMemory : Rc95LdrSuccess;
}
static RC95LDR_STATUS Map(void *Context, void *Token, uint64_t Base,
    uint64_t Pages, uint32_t Flags, void **Mapping, size_t *Length)
{
    MOCK *M = Context;
    (void)Flags;
    CHECK(Token == M && M->Live && !M->Mapped && Base == 4096 && Pages == 1);
    if (M->Mode == MAP_FAIL) return Rc95LdrIoError;
    M->Mapped = 1;
    *Mapping = M->Bytes;
    *Length = M->Mode == SHORT_MAP ? 4095 : 4096;
    return M->Mode == PARTIAL_MAP ? Rc95LdrIoError : Rc95LdrSuccess;
}
static void Unmap(void *Context, void *Token, void *Mapping, size_t Length)
{
    MOCK *M = Context;
    CHECK(Token == M && M->Live && M->Mapped && Mapping == M->Bytes);
    CHECK(Length == (M->Mode == SHORT_MAP ? 4095u : 4096u));
    M->Mapped = 0;
    ++M->Unmaps;
}
static void Release(void *Context, void *Token, uint64_t Base, uint64_t Pages)
{
    MOCK *M = Context;
    CHECK(Token == M && M->Live && !M->Mapped && Pages == 1);
    CHECK(Base == (M->Mode == BAD_ALIGN ? 4097u : 4096u));
    M->Live = 0;
    ++M->Frees;
}

/*
 * Problem: malformed requests must be rejected before allocator ownership
 * transfers, and a failed backend may return partial state.
 * Why: validation regressions can leak pages or release the same token twice.
 * How: assert the exact callback counts and retry after every failure.
 */
static void TestInvalidRequests(void)
{
    MOCK M;
    RC95LDR_PHYSMEM_OPS Ops;
    RC95LDR_PHYSMEM_ALLOCATION A;
    memset(&M, 0, sizeof(M));
    memset(&Ops, 0, sizeof(Ops));
    memset(&A, 0, sizeof(A));
    Ops.StructureSize = sizeof(Ops);
    Ops.AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
    Ops.Context = &M;
    Ops.AllocatePages = Allocate;
    Ops.MapWritable = Map;
    Ops.Unmap = Unmap;
    Ops.ReleasePages = Release;
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 0, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 3, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrPhysMemAllocate(&Ops, UINT64_MAX, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0x80000000u,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0,
        0, &A) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE | 0x80000000u,
        &A) == Rc95LdrInvalidParameter);
    Ops.AbiVersion++;
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    Ops.AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
    Ops.StructureSize--;
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrInvalidParameter);
    CHECK(!M.Live && !M.Mapped && !M.Frees && !M.Unmaps);
    CHECK(!A.AllocationToken);
}

static void TestValidationAndDoubleRelease(void)
{
    MOCK M;
    RC95LDR_PHYSMEM_OPS Ops;
    RC95LDR_PHYSMEM_ALLOCATION A, Corrupt;
    memset(&M, 0, sizeof(M));
    memset(&Ops, 0, sizeof(Ops));
    memset(&A, 0, sizeof(A));
    Ops.StructureSize = sizeof(Ops);
    Ops.AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
    Ops.Context = &M;
    Ops.AllocatePages = Allocate;
    Ops.MapWritable = Map;
    Ops.Unmap = Unmap;
    Ops.ReleasePages = Release;
    CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, 0,
        RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrSuccess);
    CHECK(Rc95LdrPhysMemValidate(&A) == Rc95LdrSuccess);
    Corrupt = A;
    Corrupt.State = 0;
    CHECK(Rc95LdrPhysMemValidate(&Corrupt) == Rc95LdrInvalidParameter);
    Corrupt = A;
    Corrupt.MappingLength--;
    CHECK(Rc95LdrPhysMemValidate(&Corrupt) == Rc95LdrOutOfBounds);
    Corrupt = A;
    Corrupt.MappingFlags = 0;
    CHECK(Rc95LdrPhysMemValidate(&Corrupt) == Rc95LdrInvalidParameter);
    Corrupt = A;
    Corrupt.PhysicalBase++;
    CHECK(Rc95LdrPhysMemValidate(&Corrupt) == Rc95LdrInvalidParameter);
    Rc95LdrPhysMemRelease(&Ops, &A);
    Rc95LdrPhysMemRelease(&Ops, &A);
    CHECK(!M.Live && !M.Mapped && M.Frees == 1 && M.Unmaps == 1);
    CHECK(!A.AllocationToken && !A.WritableMapping && !A.State);
}

int main(void)
{
    int Mode;
    for (Mode = OK; Mode <= BAD_ALIGN; ++Mode) {
        MOCK M;
        RC95LDR_PHYSMEM_OPS Ops;
        RC95LDR_PHYSMEM_ALLOCATION A;
        RC95LDR_STATUS Status;
        memset(&M, 0, sizeof(M));
        memset(&Ops, 0, sizeof(Ops));
        memset(&A, 0, sizeof(A));
        M.Mode = Mode;
        Ops.StructureSize = sizeof(Ops);
        Ops.AbiVersion = RC95LDR_PHYSMEM_ABI_VERSION;
        Ops.Context = &M;
        Ops.AllocatePages = Allocate;
        Ops.MapWritable = Map;
        Ops.Unmap = Unmap;
        Ops.ReleasePages = Release;
        Status = Rc95LdrPhysMemAllocate(&Ops, 1, 1, RC95LDR_PHYSMEM_ALLOC_ZERO,
            RC95LDR_PHYSMEM_MAP_WRITABLE, &A);
        CHECK(Status == (Mode == OK ? Rc95LdrSuccess :
            Mode == ALLOC_FAIL || Mode == PARTIAL_ALLOC ? Rc95LdrOutOfMemory :
            Mode == MAP_FAIL || Mode == PARTIAL_MAP ? Rc95LdrIoError : Rc95LdrOutOfBounds));
        if (Mode == OK) CHECK(M.Live && M.Mapped);
        else CHECK(!M.Live && !M.Mapped && !A.AllocationToken);
        Rc95LdrPhysMemRelease(&Ops, &A);
        Rc95LdrPhysMemRelease(&Ops, &A);
        CHECK(!M.Live && !M.Mapped);
        CHECK(M.Frees == (Mode != ALLOC_FAIL));
        CHECK(M.Unmaps == (Mode == OK || Mode == PARTIAL_MAP || Mode == SHORT_MAP));
        M.Mode = OK;
        memset(M.Bytes, 0xaa, sizeof(M.Bytes));
        CHECK(Rc95LdrPhysMemAllocate(&Ops, 1, 1, RC95LDR_PHYSMEM_ALLOC_ZERO,
            RC95LDR_PHYSMEM_MAP_WRITABLE, &A) == Rc95LdrSuccess);
        CHECK(M.Bytes[0] == 0 && M.Bytes[4095] == 0);
        Rc95LdrPhysMemRelease(&Ops, &A);
        CHECK(!M.Live && !M.Mapped);
    }
    TestInvalidRequests();
    TestValidationAndDoubleRelease();
    puts("physical memory rollback tests passed");
    return 0;
}
