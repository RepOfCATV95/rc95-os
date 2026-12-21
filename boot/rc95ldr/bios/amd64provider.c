#include "include/rc95ldrbiosamd64provider.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * AMD64 BIOS bridge provider: the policy layer between the loader's shared
 * BIOS transaction and the long-mode -> real-mode -> long-mode transition.
 *
 * Result protocol (see rc95ldrbiosamd64abi.h): a call succeeds only when the
 * metadata page reads PHASE_RESTORED and the completion token, the packet's
 * BUSY flag is clear and the packet identity is intact. The adapter hands the
 * caller's original RAX back, so no return value is ever trusted as status.
 */

#define AMD64_LOW_LIMIT          0x100000u
#define AMD64_SCRATCH_PHYSICAL   0x10000u
#define AMD64_SCRATCH_LENGTH     0x10000u
#define AMD64_CONVENTIONAL_LIMIT 0xA0000u
#define AMD64_BDA_PHYSICAL       0x400u
#define AMD64_BDA_LENGTH         0x100u
#define AMD64_BDA_MEMORY_KIB     0x13u

static int
Amd64BridgeUsable(const RC95LDR_BIOS_AMD64_BRIDGE *Bridge)
{
    return Bridge &&
        Bridge->StructureSize >= sizeof(*Bridge) &&
        Bridge->Version == RC95LDR_BIOS_AMD64_PROVIDER_VERSION &&
        Bridge->Ops;
}

static RC95LDR_STATUS
Amd64ValidateOps(const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops)
{
    size_t Index;

    if (!Ops ||
        Ops->StructureSize < sizeof(*Ops) ||
        Ops->Version != RC95LDR_BIOS_AMD64_PROVIDER_VERSION ||
        !Ops->MapLowMemory || !Ops->UnmapLowMemory ||
        !Ops->ReadPagingContext ||
        !Ops->BeginWorkspaceWrite || !Ops->EndWorkspaceWrite ||
        !Ops->CallTransition ||
        !Ops->TransitionImage || !Ops->TransitionImageSize ||
        !Ops->IslandImage || !Ops->IslandImageSize ||
        (!!Ops->MapWorkspace != !!Ops->UnmapWorkspace) ||
        (Ops->ExclusionCount && !Ops->Exclusions))
        return Rc95LdrInvalidParameter;

    for (Index = 0; Index < Ops->ExclusionCount; ++Index) {
        uint64_t Base = Ops->Exclusions[Index].Base;
        uint64_t Length = Ops->Exclusions[Index].Length;
        /* An exclusion may not swallow the BIOS scratch window the shared
         * transaction depends on, and must lie in low memory. */
        if (!Length || Base + Length > AMD64_LOW_LIMIT)
            return Rc95LdrInvalidParameter;
        if (Base < AMD64_SCRATCH_PHYSICAL + AMD64_SCRATCH_LENGTH &&
            AMD64_SCRATCH_PHYSICAL < Base + Length)
            return Rc95LdrInvalidParameter;
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InitializeBridge(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops)
{
    RC95LDR_STATUS Status;

    if (!Bridge)
        return Rc95LdrInvalidParameter;
    Status = Amd64ValidateOps(Ops);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(Bridge, 0, sizeof(*Bridge));
    Bridge->StructureSize = sizeof(*Bridge);
    Bridge->Version = RC95LDR_BIOS_AMD64_PROVIDER_VERSION;
    Bridge->Ops = Ops;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64AttachBridge(
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT *Context,
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge)
{
    if (!Context || Context->StructureSize < sizeof(*Context) ||
        !Amd64BridgeUsable(Bridge))
        return Rc95LdrInvalidParameter;
    Context->Amd64Bridge = Bridge;
    return Rc95LdrSuccess;
}

uint32_t
Rc95LdrBiosAmd64BridgeLastError(const RC95LDR_BIOS_AMD64_BRIDGE *Bridge)
{
    return Bridge ? Bridge->LastRt64Error : 0;
}

/*
 * The environment rules the RT64 image enforces again from the captured CPU
 * state. Rejecting here costs nothing and keeps the failure a normal error
 * instead of depending on the image's own pre-transition return path.
 */
static RC95LDR_STATUS
Amd64CheckTransitionPolicy(const RC95LDR_BIOS_AMD64_PAGING_CONTEXT *Paging)
{
    if (!(Paging->Cr0 & RC95LDR_BIOS_AMD64_CR0_PE) ||
        !(Paging->Cr0 & RC95LDR_BIOS_AMD64_CR0_PG) ||
        (Paging->Cr0 & 0x0Cu) ||                       /* EM, TS */
        (Paging->Cr0 >> 32) ||
        (Paging->Cr4 >> 32) ||
        !(Paging->Cr4 & RC95LDR_BIOS_AMD64_CR4_PAE) ||
        (Paging->Cr4 & (RC95LDR_BIOS_AMD64_CR4_PCIDE |
                        RC95LDR_BIOS_AMD64_CR4_VMXE |
                        RC95LDR_BIOS_AMD64_CR4_CET)) ||
        (Paging->Efer & (RC95LDR_BIOS_AMD64_EFER_LME |
                         RC95LDR_BIOS_AMD64_EFER_LMA)) !=
            (RC95LDR_BIOS_AMD64_EFER_LME | RC95LDR_BIOS_AMD64_EFER_LMA) ||
        (Paging->Cr3 >> 32))
        return Rc95LdrUnsupported;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Amd64MapRt64Failure(uint32_t Phase, uint32_t Error)
{
    if (Phase != RC95LDR_BIOS_AMD64_PHASE_PREPARED)
        return Rc95LdrCorruptData;
    switch (Error) {
    case RC95LDR_BIOS_AMD64_RT64_ERR_MODE:
        return Rc95LdrUnsupported;
    case RC95LDR_BIOS_AMD64_RT64_ERR_BASE:
    case RC95LDR_BIOS_AMD64_RT64_ERR_PACKET:
    case RC95LDR_BIOS_AMD64_RT64_ERR_STATE:
        return Rc95LdrInvalidParameter;
    default:
        /* Adapter pre-flight rejection or unknown: no mode change occurred. */
        return Rc95LdrIoError;
    }
}

static RC95LDR_STATUS
Amd64PerformCall(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    uint8_t Interrupt,
    RC95LDR_BIOS_REGISTERS *Registers)
{
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops = Bridge->Ops;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    RC95LDR_BIOS_AMD64_TRANSITION_INPUT Input;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet;
    volatile const uint8_t *Meta;
    const volatile RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Live;
    uint32_t Phase, Completion, Error;
    uint64_t Cookie, Rax;
    RC95LDR_STATUS Status;

    memset(&Paging, 0, sizeof(Paging));
    Status = Ops->ReadPagingContext(Ops->Context, &Paging);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Amd64CheckTransitionPolicy(&Paging);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(&Input, 0, sizeof(Input));
    Input.Workspace = &Bridge->Workspace;
    Input.Paging = &Paging;
    Input.TransitionImage = Ops->TransitionImage;
    Input.TransitionImageSize = Ops->TransitionImageSize;
    Input.IslandImage = Ops->IslandImage;
    Input.IslandImageSize = Ops->IslandImageSize;
    Input.Interrupt = Interrupt;
    Input.Registers = Registers;

    /* The RT64/island pages are read-only under W^X; open the write window
     * for staging only and always close it, whatever staging returns. */
    Cookie = Ops->BeginWorkspaceWrite(Ops->Context);
    Status = Rc95LdrBiosAmd64PrepareTransition(&Input, &Packet);
    Ops->EndWorkspaceWrite(Ops->Context, Cookie);
    if (Status != Rc95LdrSuccess)
        return Status;

    Rax = Ops->CallTransition(Ops->Context, Bridge->Workspace.PhysicalBase,
        Bridge->Workspace.PhysicalBase + RC95LDR_BIOS_AMD64_PACKET_OFFSET);

    Meta = (volatile const uint8_t *)Bridge->Workspace.VirtualBase +
        RC95LDR_BIOS_AMD64_META_OFFSET;
    Live = (const volatile RC95LDR_BIOS_AMD64_TRANSITION_PACKET *)
        ((const uint8_t *)Bridge->Workspace.VirtualBase +
         RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    Phase = *(volatile const uint32_t *)(Meta + RC95LDR_BIOS_AMD64_META_OFF_PHASE);
    Completion = *(volatile const uint32_t *)(Meta + RC95LDR_BIOS_AMD64_META_OFF_COMPLETION);
    Error = *(volatile const uint32_t *)(Meta + RC95LDR_BIOS_AMD64_META_OFF_ERROR);
    Bridge->LastPhase = Phase;

    if (Phase == RC95LDR_BIOS_AMD64_PHASE_RESTORED &&
        Completion == RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN &&
        Live->Signature == RC95LDR_BIOS_AMD64_PACKET_SIGNATURE &&
        !(Live->Flags & RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY)) {
        /* BIOS output registers are data, copied only after the whole
         * round trip has been proven. */
        Registers->Eax = Live->Registers.Eax;
        Registers->Ebx = Live->Registers.Ebx;
        Registers->Ecx = Live->Registers.Ecx;
        Registers->Edx = Live->Registers.Edx;
        Registers->Esi = Live->Registers.Esi;
        Registers->Edi = Live->Registers.Edi;
        Registers->Ebp = Live->Registers.Ebp;
        Registers->Eflags = Live->Registers.Eflags;
        Registers->Ds = Live->Registers.Ds;
        Registers->Es = Live->Registers.Es;
        Registers->Fs = Live->Registers.Fs;
        Registers->Gs = Live->Registers.Gs;
        Bridge->LastRt64Error = 0;
        ++Bridge->CallCount;
        return Rc95LdrSuccess;
    }

    /* The call returned normally without publishing success. The image
     * only returns before its first mode-changing write, so the CPU context
     * is unchanged; anything else means the invariant itself is broken and
     * the bridge refuses all further use rather than guess. */
    Bridge->LastRt64Error = Error ? Error : (uint32_t)Rax;
    Status = Amd64MapRt64Failure(Phase, Error);
    if (Status == Rc95LdrCorruptData)
        Bridge->WorkspaceReady = 0;
    return Status;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InvokeInterrupt(
    void *Context, uint8_t Interrupt, RC95LDR_BIOS_REGISTERS *Registers)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = (RC95LDR_BIOS_AMD64_BRIDGE *)Context;
    RC95LDR_STATUS Status;

    if (!Amd64BridgeUsable(Bridge) || !Registers)
        return Rc95LdrInvalidParameter;
    if (!Bridge->WorkspaceReady)
        return Rc95LdrUnsupported;
    if (Bridge->InCall)
        return Rc95LdrAlreadyExists;

    Bridge->InCall = 1;
    Status = Amd64PerformCall(Bridge, Interrupt, Registers);
    Bridge->InCall = 0;
    return Status;
}

RC95LDR_STATUS
Rc95LdrBiosAmd64MapLowMemory(
    void *Context, uint32_t PhysicalAddress, size_t Length, void **Mapping)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = (RC95LDR_BIOS_AMD64_BRIDGE *)Context;

    if (!Amd64BridgeUsable(Bridge) || !Mapping)
        return Rc95LdrInvalidParameter;
    *Mapping = NULL;
    if (!Length || Length > AMD64_LOW_LIMIT ||
        PhysicalAddress >= AMD64_LOW_LIMIT ||
        Length > AMD64_LOW_LIMIT - PhysicalAddress)
        return Rc95LdrOutOfBounds;
    return Bridge->Ops->MapLowMemory(Bridge->Ops->Context,
        PhysicalAddress, Length, Mapping);
}

void
Rc95LdrBiosAmd64UnmapLowMemory(void *Context, void *Mapping, size_t Length)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = (RC95LDR_BIOS_AMD64_BRIDGE *)Context;

    if (!Amd64BridgeUsable(Bridge) || !Mapping)
        return;
    Bridge->Ops->UnmapLowMemory(Bridge->Ops->Context, Mapping, Length);
}

RC95LDR_STATUS
Rc95LdrBiosAmd64InitializeServices(
    RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    uint8_t BootDrive)
{
    if (!Services || !Amd64BridgeUsable(Bridge))
        return Rc95LdrInvalidParameter;

    memset(Services, 0, sizeof(*Services));
    Services->StructureSize = sizeof(*Services);
    Services->Version = RC95LDR_BIOS_ABI_VERSION;
    Services->Context = Bridge;
    Services->InvokeInterrupt = Rc95LdrBiosAmd64InvokeInterrupt;
    Services->MapLowMemory = Rc95LdrBiosAmd64MapLowMemory;
    Services->UnmapLowMemory = Rc95LdrBiosAmd64UnmapLowMemory;
    Services->ScratchPhysical = AMD64_SCRATCH_PHYSICAL;
    Services->ScratchLength = AMD64_SCRATCH_LENGTH;
    Services->BootDrive = BootDrive;
    return Rc95LdrBiosValidateServices(Services);
}

/* ---- workspace establishment -------------------------------------------- */

static RC95LDR_STATUS
Amd64ValidateMappingCallback(
    void *Context, uint64_t PhysicalBase, const void *VirtualBase,
    size_t Length)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = (RC95LDR_BIOS_AMD64_BRIDGE *)Context;
    RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;
    RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
    RC95LDR_STATUS Status;

    if (!Amd64BridgeUsable(Bridge) || !VirtualBase ||
        Length != RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return Rc95LdrInvalidParameter;

    memset(&Paging, 0, sizeof(Paging));
    Status = Bridge->Ops->ReadPagingContext(Bridge->Ops->Context, &Paging);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Amd64CheckTransitionPolicy(&Paging);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(&Workspace, 0, sizeof(Workspace));
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = PhysicalBase;
    Workspace.Length = Length;
    Workspace.VirtualBase = (void *)VirtualBase;
    return Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace);
}

static int
Amd64OverlapsExclusion(
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops, uint64_t Base, uint64_t Length)
{
    size_t Index;
    for (Index = 0; Index < Ops->ExclusionCount; ++Index) {
        uint64_t ExBase = Ops->Exclusions[Index].Base;
        uint64_t ExEnd = ExBase + Ops->Exclusions[Index].Length;
        if (Base < ExEnd && ExBase < Base + Length)
            return 1;
    }
    return 0;
}

/* Conventional-memory top from the BIOS Data Area (INT 12h's source). */
static RC95LDR_STATUS
Amd64ReadConventionalTop(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge, uint64_t *Top)
{
    void *Mapping = NULL;
    uint16_t Kib;
    RC95LDR_STATUS Status = Bridge->Ops->MapLowMemory(Bridge->Ops->Context,
        AMD64_BDA_PHYSICAL, AMD64_BDA_LENGTH, &Mapping);

    if (Status != Rc95LdrSuccess)
        return Status;
    if (!Mapping)
        return Rc95LdrInvalidParameter;
    Kib = (uint16_t)(((const volatile uint8_t *)Mapping)[AMD64_BDA_MEMORY_KIB] |
        ((uint16_t)((const volatile uint8_t *)Mapping)[AMD64_BDA_MEMORY_KIB + 1] << 8));
    Bridge->Ops->UnmapLowMemory(Bridge->Ops->Context, Mapping, AMD64_BDA_LENGTH);

    *Top = (uint64_t)Kib * 1024u;
    if (*Top > AMD64_CONVENTIONAL_LIMIT)
        *Top = AMD64_CONVENTIONAL_LIMIT;
    *Top &= ~0xFFFULL;
    return Rc95LdrSuccess;
}

/* Workspace mapping is distinct from ordinary BIOS buffers. A 32-KiB
 * disk transfer is not a workspace and must not change page permissions. */
static RC95LDR_STATUS
Amd64MapWorkspaceMemory(void *Context, uint32_t Base, size_t Length,
    void **Mapping)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = Context;
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops = Bridge->Ops;
    return Ops->MapWorkspace ?
        Ops->MapWorkspace(Ops->Context, Base, Length, Mapping) :
        Ops->MapLowMemory(Ops->Context, Base, Length, Mapping);
}

static void
Amd64UnmapWorkspaceMemory(void *Context, void *Mapping, size_t Length)
{
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge = Context;
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops = Bridge->Ops;
    if (Ops->UnmapWorkspace)
        Ops->UnmapWorkspace(Ops->Context, Mapping, Length);
    else
        Ops->UnmapLowMemory(Ops->Context, Mapping, Length);
}

static void
Amd64DropWorkspace(RC95LDR_BIOS_AMD64_BRIDGE *Bridge)
{
    if (Bridge->Workspace.VirtualBase)
        Amd64UnmapWorkspaceMemory(Bridge, Bridge->Workspace.VirtualBase,
            RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    memset(&Bridge->Workspace, 0, sizeof(Bridge->Workspace));
    Bridge->WorkspaceReady = 0;
}

void
Rc95LdrBiosAmd64ReleaseWorkspace(RC95LDR_BIOS_AMD64_BRIDGE *Bridge)
{
    if (!Amd64BridgeUsable(Bridge))
        return;
    if (Bridge->WorkspaceReady || Bridge->Workspace.VirtualBase)
        Amd64DropWorkspace(Bridge);
    Bridge->InCall = 0;
    memset(&Bridge->TranslationCache, 0, sizeof(Bridge->TranslationCache));
}

RC95LDR_STATUS
Rc95LdrBiosAmd64EstablishWorkspace(
    RC95LDR_BIOS_AMD64_BRIDGE *Bridge,
    const RC95LDR_BIOS_SERVICES *Services,
    RC95LDR_FIRMWARE_MEMORY_RANGE *FirmwareRanges,
    size_t FirmwareCapacity,
    RC95LDR_MEMORY_RESERVATION_SET *Reservations)
{
    const RC95LDR_BIOS_AMD64_PLATFORM_OPS *Ops;
    RC95LDR_BIOS_AMD64_WORKSPACE Final;
    uint64_t Top, Base;
    size_t Count = 0, Index;
    void *Mapping = NULL;
    RC95LDR_STATUS Status;

    if (!Amd64BridgeUsable(Bridge) || !Services || !FirmwareRanges ||
        !FirmwareCapacity || !Reservations)
        return Rc95LdrInvalidParameter;
    Ops = Bridge->Ops;
    if (Bridge->WorkspaceReady)
        return Rc95LdrAlreadyExists;

    /* Loader-owned low ranges are committed before anything can be staged. */
    Status = Rc95LdrReserveMemoryRange(Reservations, AMD64_SCRATCH_PHYSICAL,
        AMD64_SCRATCH_LENGTH, LoaderMemoryData);
    if (Status != Rc95LdrSuccess) return Status;
    for (Index = 0; Index < Ops->ExclusionCount; ++Index) {
        Status = Rc95LdrReserveMemoryRange(Reservations,
            Ops->Exclusions[Index].Base, Ops->Exclusions[Index].Length,
            LoaderMemoryData);
        if (Status != Rc95LdrSuccess)
            return Status;
    }

    /* Bootstrap extent: highest legal 32-KiB window under the BDA top. */
    Status = Amd64ReadConventionalTop(Bridge, &Top);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (Top < 0x20000u + RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
        return Rc95LdrOutOfMemory;
    for (Base = Top - RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH; ; Base -= 0x1000u) {
        if (Base < 0x20000u)
            return Rc95LdrOutOfMemory;
        if (!Amd64OverlapsExclusion(Ops, Base,
                RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH))
            break;
    }

    Status = Amd64MapWorkspaceMemory(Bridge, (uint32_t)Base,
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH, &Mapping);
    if (Status != Rc95LdrSuccess)
        return Status;
    if (!Mapping)
        return Rc95LdrInvalidParameter;
    Bridge->Workspace.StructureSize = sizeof(Bridge->Workspace);
    Bridge->Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Bridge->Workspace.PhysicalBase = Base;
    Bridge->Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Bridge->Workspace.VirtualBase = Mapping;
    Status = Amd64ValidateMappingCallback(Bridge, Base, Mapping,
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    if (Status != Rc95LdrSuccess) {
        Amd64DropWorkspace(Bridge);
        return Status;
    }
    Bridge->WorkspaceReady = 1;

    /* The bridge can now run the first BIOS call: obtain the real E820. */
    Status = Rc95LdrBiosCollectMemoryMap(Services, FirmwareRanges,
        FirmwareCapacity, &Count);
    if (Status != Rc95LdrSuccess) {
        Amd64DropWorkspace(Bridge);
        return Status;
    }

    /* Final extent against E820 + reservations. The bootstrap mapping stays
     * live until the final one is validated and reserved. */
    memset(&Final, 0, sizeof(Final));
    Status = Rc95LdrBiosAmd64MapWorkspace(FirmwareRanges, Count, Reservations,
        Bridge, Amd64MapWorkspaceMemory, Amd64UnmapWorkspaceMemory,
        Amd64ValidateMappingCallback, &Final);
    if (Status != Rc95LdrSuccess) {
        Amd64DropWorkspace(Bridge);
        return Status;
    }

    Amd64UnmapWorkspaceMemory(Bridge, Bridge->Workspace.VirtualBase,
        RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH);
    Bridge->Workspace = Final;
    Bridge->WorkspaceReady = 1;
    return Rc95LdrSuccess;
}
