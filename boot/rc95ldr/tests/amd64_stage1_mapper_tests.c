/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Stage-1 AMD64 workspace mapper: W^X shape, reference counting
 *             and overlap handling against a modelled PT0
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldrbiosamd64provider.h"
#include "rc95ldrbiosamd64stage1.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define P  1ULL
#define RW 2ULL
#define NX (1ULL << 63)
#define PAGES 512u

static uint64_t Pt[PAGES];
static unsigned Flushes;
static int Failures;

#define CHECK(Cond, Msg) \
    do { if (!(Cond)) { printf("FAIL: %s\n", Msg); ++Failures; } } while (0)

static void CountFlush(void *Context) { (void)Context; ++Flushes; }

/* The exact policy Stage 1 builds for [0x10000, 0xA0000). */
static uint64_t DefaultEntry(unsigned Page)
{
    return ((uint64_t)Page << 12) | P | RW | NX;
}

static void ResetPt(void)
{
    unsigned I;
    for (I = 0; I < PAGES; ++I)
        Pt[I] = DefaultEntry(I);
    Flushes = 0;
}

static int IsDefault(unsigned Page) { return Pt[Page] == DefaultEntry(Page); }

static int WorkspaceShapeOk(uint32_t Base)
{
    unsigned I, First = Base >> 12;
    for (I = 0; I < 8; ++I) {
        uint64_t Want = (I < 2) ? (((uint64_t)(First + I) << 12) | P)
                                : DefaultEntry(First + I);
        if (Pt[First + I] != Want)
            return 0;
    }
    return 1;
}

static void Setup(RC95LDR_BIOS_AMD64_STAGE1_MAPPER *M,
                  RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops)
{
    ResetPt();
    CHECK(Rc95LdrBiosAmd64InitializeStage1Mapper(M) == Rc95LdrSuccess, "init mapper");
    M->PageTable = Pt;
    M->FlushTlb = CountFlush;
    CHECK(Rc95LdrBiosAmd64InitializeStage1PlatformOps(Ops, M, NULL, 0) ==
          Rc95LdrSuccess, "init ops");
}

int main(void)
{
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER M;
    RC95LDR_BIOS_AMD64_PLATFORM_OPS Ops;
    void *Map1, *Map2, *Map3;
    unsigned I;

    CHECK(RC95LDR_BIOS_AMD64_S1_PT == RC95LDR_BIOS_AMD64_S1_PD + 4 * 0x1000,
          "PT0 follows the four page directories");
    CHECK(RC95LDR_BIOS_AMD64_S1_DESC == RC95LDR_BIOS_AMD64_S1_PT + 0x1000,
          "descriptor page follows PT0");
    CHECK(RC95LDR_BIOS_AMD64_S1_AREA_BASE + RC95LDR_BIOS_AMD64_S1_AREA_LENGTH ==
          RC95LDR_BIOS_AMD64_S1_DESC + 0x1000, "area ends after descriptor page");

    /* 1. Argument and range validation. */
    Setup(&M, &Ops);
    CHECK(Rc95LdrBiosAmd64InitializeStage1PlatformOps(NULL, &M, NULL, 0) ==
          Rc95LdrInvalidParameter, "ops required");
    CHECK(Rc95LdrBiosAmd64InitializeStage1PlatformOps(&Ops, NULL, NULL, 0) ==
          Rc95LdrInvalidParameter, "mapper required");
    CHECK(Ops.Context == &M, "ops context is the mapper");
    CHECK(Ops.MapWorkspace(&M, 0xA0000u - 0x1000u, 0x8000, &Map1) == Rc95LdrOutOfBounds,
          "workspace crossing the VGA aperture rejected");
    CHECK(Ops.MapWorkspace(&M, 0x20001u, 0x8000, &Map1) == Rc95LdrInvalidParameter,
          "unaligned workspace rejected");
    CHECK(Ops.MapWorkspace(&M, RC95LDR_BIOS_AMD64_S1_AREA_BASE, 0x8000, &Map1) == Rc95LdrInvalidParameter,
          "workspace over the Stage-1 paging area rejected");
    CHECK(Ops.MapWorkspace(&M, 0x20000u, 0, &Map1) == Rc95LdrInvalidParameter,
          "empty mapping rejected");
    CHECK(Ops.MapWorkspace(&M, 0x20000u, 0x8000, NULL) == Rc95LdrInvalidParameter,
          "mapping out-pointer required");
    for (I = 0; I < PAGES; ++I)
        CHECK(IsDefault(I), "rejected maps leave PT0 untouched");

    /* 2. Non-workspace mappings (BDA) are identity and leave PT0 alone. */
    CHECK(Ops.MapLowMemory(&M, 0x400u, 0x100, &Map1) == Rc95LdrSuccess &&
          Map1 == (void *)(uintptr_t)0x400u, "BDA identity map");
    CHECK(Flushes == 0, "BDA map does not flush");
    Ops.UnmapLowMemory(&M, Map1, 0x100);
    CHECK(Flushes == 0, "BDA unmap does not flush");
    /* Disk reads may be exactly the workspace length; the scratch window
       must stay ordinary writable/NX memory and not consume a window. */
    CHECK(Ops.MapLowMemory(&M, 0x10000u, 0x8000, &Map1) == Rc95LdrSuccess &&
          Map1 == (void *)(uintptr_t)0x10000, "32-KiB scratch transfer");
    Ops.UnmapLowMemory(&M, Map1, 0x8000);
    CHECK(Ops.MapLowMemory(&M, 0xE0000u, 0x10000, &Map1) == Rc95LdrSuccess &&
          Map1 == (void *)(uintptr_t)0xE0000, "ROM mapping");
    Ops.UnmapLowMemory(&M, Map1, 0x10000);
    CHECK(Flushes == 0, "ordinary transfers never change PTEs");
    for (I = 0; I < PAGES; ++I)
        CHECK(IsDefault(I), "ordinary maps leave PT0 untouched");

    /* 3. A workspace gets the W^X shape and is restored on unmap. */
    CHECK(Ops.MapWorkspace(&M, 0x97000u, 0x8000, &Map1) == Rc95LdrSuccess &&
          Map1 == (void *)(uintptr_t)0x97000u, "map workspace");
    CHECK(WorkspaceShapeOk(0x97000u), "RT64+island RO X, remaining pages RW NX");
    CHECK(Flushes == 1, "TLB flushed after PTE edit");
    CHECK(IsDefault(0x96) && IsDefault(0x9f), "neighbouring pages untouched");

    /* 4. The provider maps the same base again for the final workspace. */
    CHECK(Ops.MapWorkspace(&M, 0x97000u, 0x8000, &Map2) == Rc95LdrSuccess,
          "second mapping at the same base");
    CHECK(Flushes == 1, "repeat map needs no PTE edit");
    Ops.UnmapWorkspace(&M, Map1, 0x8000);
    CHECK(WorkspaceShapeOk(0x97000u), "bootstrap unmap keeps the final shape");
    Ops.UnmapWorkspace(&M, Map2, 0x8000);
    for (I = 0x97; I < 0x9f; ++I)
        CHECK(IsDefault(I), "last unmap restores RW NX");
    Ops.UnmapWorkspace(&M, Map2, 0x8000);   /* stray unmap is ignored */
    CHECK(IsDefault(0x97), "stray unmap is harmless");

    /* 5. Overlap at a different base: newest policy wins, and unmapping the
     * older window does not clobber pages the newer one still covers. */
    ResetPt();
    CHECK(Ops.MapWorkspace(&M, 0x90000u, 0x8000, &Map1) == Rc95LdrSuccess, "older");
    CHECK(Ops.MapWorkspace(&M, 0x94000u, 0x8000, &Map2) == Rc95LdrSuccess, "newer");
    CHECK(WorkspaceShapeOk(0x94000u), "newer window shape intact");
    Ops.UnmapWorkspace(&M, Map1, 0x8000);
    CHECK(WorkspaceShapeOk(0x94000u), "older unmap leaves overlapped pages alone");
    for (I = 0x90; I < 0x94; ++I)
        CHECK(IsDefault(I), "older-only pages restored");
    Ops.UnmapWorkspace(&M, Map2, 0x8000);
    for (I = 0x90; I < 0xa0; ++I)
        CHECK(IsDefault(I), "everything restored");

    /* 6. Window table exhaustion is reported, not corrupting. */
    ResetPt();
    CHECK(Ops.MapWorkspace(&M, 0x48000u, 0x8000, &Map1) == Rc95LdrSuccess &&
          Ops.MapWorkspace(&M, 0x28000u, 0x8000, &Map1) == Rc95LdrSuccess &&
          Ops.MapWorkspace(&M, 0x30000u, 0x8000, &Map1) == Rc95LdrSuccess &&
          Ops.MapWorkspace(&M, 0x38000u, 0x8000, &Map1) == Rc95LdrSuccess,
          "four windows fit");
    CHECK(Ops.MapWorkspace(&M, 0x40000u, 0x8000, &Map3) == Rc95LdrOutOfMemory,
          "fifth window rejected");
    CHECK(IsDefault(0x40), "rejected window leaves PT0 untouched");

    /* Generation changes only for real mapping edits. */
    Setup(&M, &Ops);
    CHECK(Ops.ReadMappingGeneration && Ops.ReadMappingGeneration(&M) == 1,
          "initial generation");
    CHECK(Ops.MapWorkspace(&M, 0x90000u, 0x8000, &Map1) == Rc95LdrSuccess,
          "generation map");
    CHECK(M.MappingGeneration == 2, "map advances generation");
    CHECK(Ops.MapWorkspace(&M, 0x90000u, 0x8000, &Map2) == Rc95LdrSuccess,
          "generation reference");
    CHECK(M.MappingGeneration == 2, "reference preserves generation");
    Ops.UnmapWorkspace(&M, Map1, 0x8000);
    CHECK(M.MappingGeneration == 2, "nonfinal unmap preserves generation");
    Ops.UnmapWorkspace(&M, Map2, 0x8000);
    CHECK(M.MappingGeneration == 3, "final unmap advances generation");
    M.MappingGeneration = UINT64_MAX;
    Rc95LdrBiosAmd64InvalidateStage1Mappings(&M);
    CHECK(M.MappingGeneration == 0, "overflow disables cache");
    Rc95LdrBiosAmd64InvalidateStage1Mappings(&M);
    CHECK(M.MappingGeneration == 0, "disabled generation remains disabled");

    if (Failures) {
        printf("amd64_stage1_mapper_tests: %d failure(s)\n", Failures);
        return 1;
    }
    printf("amd64_stage1_mapper_tests: all passed\n");
    return 0;
}
