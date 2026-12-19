#ifndef _RC95LDR_BIOS_AMD64_PROVIDER_H_
#define _RC95LDR_BIOS_AMD64_PROVIDER_H_

/* platformprovider first: it pulls in the winload entry types the rest need. */
#include "rc95ldrbiosplatformprovider.h"
#include "rc95ldrbiosamd64bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * AMD64 BIOS bridge provider.
 *
 * Turns the long-mode -> real-mode -> long-mode transition (workspace,
 * RT64 image, BIOS island, call adapter) into the ordinary
 * RC95LDR_BIOS_SERVICES an AMD64 loader hands to the shared BIOS
 * transaction (E820, EDD, video, keyboard, ...).
 *
 * Execution environment required from the caller (all enforced; violations
 * fail before any CPU mode change):
 *  - 64-bit long mode, paging on, CPL 0, interrupts may be on or off.
 *  - 4- or 5-level paging with CR4.PCIDE, CR4.VMXE and CR4.CET clear and
 *    CR3 below 4 GiB (a 32-bit MOV CR3 must be able to reload the root).
 *  - The 32-KiB low workspace is mapped through its long-mode alias and the
 *    identity alias with W^X permissions (see ValidatePageTables).
 *  - The caller owns every exclusion range (loaded images, stacks, tables)
 *    in low memory and lists it in Ops->Exclusions.
 */
#define RC95LDR_BIOS_AMD64_PROVIDER_VERSION 2u

typedef struct _RC95LDR_BIOS_AMD64_LOW_EXCLUSION {
    uint32_t Base;
    uint32_t Length;
} RC95LDR_BIOS_AMD64_LOW_EXCLUSION;

/*
 * Platform operations supplied by the long-mode loader. All callbacks
 * receive Ops->Context. The provider never assumes an identity mapping.
 */
typedef struct _RC95LDR_BIOS_AMD64_PLATFORM_OPS {
    uint32_t StructureSize;
    uint32_t Version;
    void *Context;

    /* Map/unmap a range of low (< 1 MiB) physical memory for the loader. */
    RC95LDR_BIOS_MAP_LOW_MEMORY MapLowMemory;
    RC95LDR_BIOS_UNMAP_LOW_MEMORY UnmapLowMemory;

    /* Read the live CR0/CR3/CR4/EFER, address widths and the page-table
     * accessors into Paging. Called for every BIOS call and for mapping
     * validation, so it always reflects the current address space. */
    RC95LDR_STATUS (*ReadPagingContext)(
        void *Context, RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging);

    /* The RT64 and island pages are mapped read-only (W^X). Staging must
     * write them, so the provider brackets staging with these hooks, which
     * typically clear/restore CR0.WP. The cookie is opaque to the provider. */
    uint64_t (*BeginWorkspaceWrite)(void *Context);
    void (*EndWorkspaceWrite)(void *Context, uint64_t Cookie);

    /* Run the platform call adapter. Production binds this to
     * Rc95LdrBiosAmd64CallTransitionImage; tests substitute a model. */
    uint64_t (*CallTransition)(
        void *Context, uint64_t ImagePhysicalBase, uint64_t PacketPhysical);

    /* Flat RT64 and island images produced by the AMD64 platform build. */
    const void *TransitionImage;
    size_t TransitionImageSize;
    const void *IslandImage;
    size_t IslandImageSize;

    /* Low ranges the loader owns (image segments, stacks, page tables).
     * Reserved before any workspace selection so staging never overwrites
     * them. May be NULL when ExclusionCount is zero. */
    const RC95LDR_BIOS_AMD64_LOW_EXCLUSION *Exclusions;
    size_t ExclusionCount;
    /* Optional: zero or absent means no persistent translation caching. */
    uint64_t (*ReadMappingGeneration)(void *Context);
    /* Optional paired workspace mapping. Unlike ordinary scratch/ROM
     * mappings, this may change page permissions. Generic providers with
     * preconfigured mappings may omit both callbacks. */
    RC95LDR_BIOS_MAP_LOW_MEMORY MapWorkspace;
    RC95LDR_BIOS_UNMAP_LOW_MEMORY UnmapWorkspace;
} RC95LDR_BIOS_AMD64_PLATFORM_OPS;

typedef struct _RC95LDR_BIOS_AMD64_BRIDGE {
    uint32_t StructureSize;
    uint32_t Version;
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops;
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    uint32_t WorkspaceReady;
    uint32_t InCall;            /* non-reentrant: one transition at a time */
    uint32_t CallCount;
    uint32_t LastRt64Error;     /* RT64_ERR_* from the last rejected call */
    uint32_t LastPhase;         /* metadata phase after the last call */
    RC95LDR_BIOS_AMD64_TRANSLATION_CACHE TranslationCache;
} RC95LDR_BIOS_AMD64_BRIDGE;

RC95LDR_STATUS Rc95LdrBiosAmd64InitializeBridge(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops);

/* Hand the provider context its (caller-owned, persistent) bridge. */
RC95LDR_STATUS Rc95LdrBiosAmd64AttachBridge(
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context,
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge);

/* RC95LDR_BIOS_SERVICES entry points; Services->Context is the bridge. */
RC95LDR_STATUS Rc95LdrBiosAmd64InvokeInterrupt(
    void *Context, uint8_t Interrupt, RC95LDR_BIOS_REGISTERS *Registers);
RC95LDR_STATUS Rc95LdrBiosAmd64MapLowMemory(
    void *Context, uint32_t PhysicalAddress, size_t Length, void **Mapping);
void Rc95LdrBiosAmd64UnmapLowMemory(
    void *Context, void *Mapping, size_t Length);

/* Fill Services with the bridge callbacks and the standard scratch window. */
RC95LDR_STATUS Rc95LdrBiosAmd64InitializeServices(
    RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    uint8_t BootDrive);

/*
 * Establish the transition workspace. A bootstrap extent derived from the
 * BIOS Data Area conventional-memory size (never overlapping the scratch
 * window or exclusions) lets the first INT 15h/E820 call run; the final
 * extent is then selected against the real E820 map and reservations, mapped,
 * validated and reserved, and the bootstrap mapping is released.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64EstablishWorkspace(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    const RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareCapacity,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations);

/* Unmap and forget the workspace; the bridge refuses calls afterwards. Safe
 * to call when no workspace is established. */
void Rc95LdrBiosAmd64ReleaseWorkspace(RC95LDR_BIOS_AMD64_BRIDGE *Bridge);

/* AMD64 counterpart of Rc95LdrBiosBuildPlatform (dispatched to when
 * RC95LDR_BIOS_NATIVE_AMD64 is defined; always linkable for host tests). */
RC95LDR_STATUS Rc95LdrBiosAmd64BuildPlatform(
    uint8_t BootDrive, RC95LDR_BIOS_STARTUP *Startup, void *ProviderContext);

/*
 * Default ops for identity-mapped GNU x86-64 loaders: live CR reads, identity
 * low-memory/page-table access, CR0.WP-based W^X write window, the real call
 * adapter and the embedded RT64/island images. Available only where the
 * platform build links amd64platform.c.
 */
RC95LDR_STATUS Rc95LdrBiosAmd64InitializeIdentityPlatformOps(
    RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops,
    const RC95LDR_BIOS_AMD64_LOW_EXCLUSION *Exclusions,
    size_t ExclusionCount);

/*
 * Ops for a payload entered by the AMD64 Stage-1 loader (see
 * rc95ldrbiosamd64stage1.h). They behave like the identity ops, but the
 * dedicated workspace map/unmap callbacks apply the bridge's W^X shape to the
 * 32-KiB workspace in Stage 1's 4-KiB page table (RT64 and island pages
 * RO+X, the rest RW+NX) and restore conventional-memory permissions on
 * unmap. Ops->Context is set to Mapper, which must outlive the bridge.
 */
#define RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS 4u

typedef struct _RC95LDR_BIOS_AMD64_STAGE1_WINDOW {
    uint32_t Base;
    uint32_t References;
} RC95LDR_BIOS_AMD64_STAGE1_WINDOW;

typedef struct _RC95LDR_BIOS_AMD64_STAGE1_MAPPER {
    /* Stage 1's PT0 (512 entries, identity map of [0, 2 MiB)). Defaults to
     * the fixed physical address; tests substitute a model. */
    uint64_t *PageTable;
    /* Zero disables caching permanently after generation exhaustion. */
    uint64_t MappingGeneration;
    /* Invalidate translations after PTE edits. Defaults to a CR3 reload. */
    void (*FlushTlb)(void *Context);
    void *FlushContext;
    RC95LDR_BIOS_AMD64_STAGE1_WINDOW
        Windows[RC95LDR_BIOS_AMD64_STAGE1_MAPPER_WINDOWS];
} RC95LDR_BIOS_AMD64_STAGE1_MAPPER;

/* Call before any serialized edit to the active Stage-1 page tables. */
void Rc95LdrBiosAmd64InvalidateStage1Mappings(
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper);

RC95LDR_STATUS Rc95LdrBiosAmd64InitializeStage1Mapper(
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper);

RC95LDR_STATUS Rc95LdrBiosAmd64InitializeStage1PlatformOps(
    RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops,
    RC95LDR_BIOS_AMD64_STAGE1_MAPPER *Mapper,
    const RC95LDR_BIOS_AMD64_LOW_EXCLUSION *Exclusions,
    size_t ExclusionCount);

/* Diagnostic: last RT64 pre-transition rejection code, 0 if none. */
uint32_t Rc95LdrBiosAmd64BridgeLastError(const RC95LDR_BIOS_AMD64_BRIDGE *Bridge);

#ifdef __cplusplus
}
#endif
#endif
