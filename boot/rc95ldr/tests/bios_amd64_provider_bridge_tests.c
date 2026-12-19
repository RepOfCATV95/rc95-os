#include "../winload/include/rc95ldrentry.h"
#include "../bios/include/rc95ldrbiosamd64provider.h"
#include "../bios/include/rc95ldrbiosamd64stage1.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * Host model of the AMD64 BIOS bridge provider.
 *
 * Models, without any real CPU mode switch: a 1-MiB low-memory array, a
 * synthetic page-table tree that is rebuilt for whichever 32-KiB workspace
 * window gets mapped (with the W^X permissions the validator demands), and a
 * fake call adapter that plays the RT64 image + BIOS: it verifies the staged
 * images, answers INT 12h / INT 15h E820 from a canned machine, and publishes
 * the metadata-page result protocol. Failure injection proves the provider
 * accepts a call only on a fully proven round trip.
 */

#define PAGE_SIZE 4096u
#define PT_PRESENT 0x001ULL
#define PT_WRITE   0x002ULL
#define PT_NX      (1ULL << 63)
#define NODE_COUNT 96u
#define LOW_SIZE   0x100000u

typedef struct { uint64_t Physical; uint64_t Entries[512]; int Used; } PT_NODE;

static uint8_t Low[LOW_SIZE] __attribute__((aligned(4096)));
static PT_NODE Nodes[NODE_COUNT];
static uint64_t NextTablePhysical;
static PT_NODE *Root;

enum { FAIL_NONE, FAIL_REJECT_MODE, FAIL_REJECT_BASE, FAIL_REJECT_UNKNOWN,
       FAIL_MIDWAY_RETURN, FAIL_NO_TOKEN, FAIL_BUSY_LEFT, FAIL_BAD_SIGNATURE };

static struct {
    unsigned Calls, MapWorkspace, Unmaps, WindowOpens, WindowCloses;
    int WindowOpen;
    int Fail;
    uint64_t Cr0, Cr4, Efer, Cr3Override;
    int OverrideCr3;
    unsigned BdaKib;
    uint64_t E820UsableEnd;     /* end of the first usable range */
    unsigned LastInt;
    uint64_t LastWorkspace;
} M;

static uint8_t FakeRt64[0x108];
static uint8_t FakeIsland[0x800];

static void Le32(uint8_t *B, uint32_t V) { B[0]=(uint8_t)V; B[1]=(uint8_t)(V>>8); B[2]=(uint8_t)(V>>16); B[3]=(uint8_t)(V>>24); }

static void InitImages(void)
{
    memset(FakeRt64, 0x90, sizeof(FakeRt64));
    memcpy(FakeRt64, "RT64", 4);
    Le32(FakeRt64 + 4, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE);
    Le32(FakeRt64 + 8, RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION);
    Le32(FakeRt64 + 12, sizeof(FakeRt64));
    Le32(FakeRt64 + 16, RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET);
    Le32(FakeRt64 + 20, RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET);
    Le32(FakeRt64 + 24, sizeof(FakeRt64));   /* empty relocation table at end */
    Le32(FakeRt64 + 28, 0);
    memset(FakeIsland, 0xF4, sizeof(FakeIsland));
    FakeIsland[0] = 0xFA;
}

/* ---- page-table model ------------------------------------------------ */
static PT_NODE *NewNode(void)
{
    unsigned I;
    for (I = 0; I < NODE_COUNT; ++I)
        if (!Nodes[I].Used) {
            memset(&Nodes[I], 0, sizeof(Nodes[I]));
            Nodes[I].Used = 1;
            Nodes[I].Physical = NextTablePhysical;
            NextTablePhysical += PAGE_SIZE;
            return &Nodes[I];
        }
    return NULL;
}

static PT_NODE *FindNode(uint64_t Physical)
{
    unsigned I;
    for (I = 0; I < NODE_COUNT; ++I)
        if (Nodes[I].Used && Nodes[I].Physical == Physical)
            return &Nodes[I];
    return NULL;
}

static void MapPageTo(uint64_t Virtual, uint64_t Physical, int Exec)
{
    unsigned Level;
    PT_NODE *Node = Root;
    for (Level = 4; Level > 1; --Level) {
        unsigned Shift = 12u + 9u * (Level - 1u);
        unsigned Index = (unsigned)((Virtual >> Shift) & 0x1FFu);
        PT_NODE *Child;
        if (!(Node->Entries[Index] & PT_PRESENT)) {
            Child = NewNode();
            assert(Child);
            Node->Entries[Index] = Child->Physical | PT_PRESENT | PT_WRITE;
        } else {
            Child = FindNode(Node->Entries[Index] & ~0xFFFULL);
            assert(Child);
        }
        Node = Child;
    }
    Node->Entries[(Virtual >> 12) & 0x1FF] = (Physical & ~0xFFFULL) | PT_PRESENT |
        (Exec ? 0 : (PT_WRITE | PT_NX));
}

/* W^X exactly as the validator demands, for the window at Base. */
static void RebuildTables(uint64_t Base)
{
    unsigned I;
    memset(Nodes, 0, sizeof(Nodes));
    NextTablePhysical = 0x40000000ULL;
    Root = NewNode();
    for (I = 0; I < RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH / PAGE_SIZE; ++I) {
        uint64_t Phys = Base + (uint64_t)I * PAGE_SIZE;
        int Exec = I < (RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH +
                        RC95LDR_BIOS_AMD64_ISLAND_LENGTH) / PAGE_SIZE;
        MapPageTo(Phys, Phys, Exec);
        MapPageTo((uint64_t)(uintptr_t)(Low + Phys), Phys, Exec);
    }
}

static RC95LDR_STATUS PtMap(void *C, uint64_t P, const uint64_t **E)
{ (void)C; PT_NODE *N = FindNode(P); if (!N) return Rc95LdrOutOfBounds; *E = N->Entries; return Rc95LdrSuccess; }
static void PtUnmap(void *C, const uint64_t *E) { (void)C; (void)E; }

/* ---- platform ops ----------------------------------------------------- */
static RC95LDR_STATUS OpMapLow(void *C, uint32_t Phys, size_t Len, void **Map)
{
    (void)C;
    if (Phys + Len > LOW_SIZE) return Rc95LdrOutOfBounds;
    if (Len == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH) {
        RebuildTables(Phys);
        ++M.MapWorkspace;
        M.LastWorkspace = Phys;
    }
    *Map = Low + Phys;
    return Rc95LdrSuccess;
}
static void OpUnmapLow(void *C, void *Map, size_t Len) { (void)C; (void)Map; (void)Len; ++M.Unmaps; }

static RC95LDR_STATUS OpReadPaging(void *C, RC95LDR_BIOS_AMD64_PAGING_CONTEXT *P)
{
    (void)C;
    memset(P, 0, sizeof(*P));
    P->Cr0 = M.Cr0; P->Cr4 = M.Cr4; P->Efer = M.Efer;
    P->Cr3 = M.OverrideCr3 ? M.Cr3Override : Root->Physical;
    P->PhysicalAddressBits = 48; P->VirtualAddressBits = 48;
    P->MapPage = PtMap; P->UnmapPage = PtUnmap;
    return Rc95LdrSuccess;
}

static uint64_t OpBegin(void *C) { (void)C; assert(!M.WindowOpen); M.WindowOpen = 1; ++M.WindowOpens; return 0xC0DE; }
static void OpEnd(void *C, uint64_t Cookie) { (void)C; assert(Cookie == 0xC0DE); assert(M.WindowOpen); M.WindowOpen = 0; ++M.WindowCloses; }

typedef struct { uint64_t Base, Length; uint32_t Type, Attr; } E820;
static void E820Entry(unsigned Index, E820 *E)
{
    static const struct { uint64_t B, L; uint32_t T; } Map[] = {
        { 0x0, 0, 1 }, { 0x9FC00, 0x400, 2 }, { 0xF0000, 0x10000, 2 },
        { 0x100000, 0x7EE0000, 1 }, { 0xFFFC0000, 0x40000, 2 } };
    *E = (E820){ Map[Index].B, Map[Index].L, Map[Index].T, 1 };
    if (Index == 0) E->Length = M.E820UsableEnd;
}

static uint64_t OpCall(void *C, uint64_t Image, uint64_t Packet)
{
    uint8_t *Ws = Low + Image;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET *Pk =
        (RC95LDR_BIOS_AMD64_TRANSITION_PACKET *)(Ws + RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    volatile uint32_t *Meta = (volatile uint32_t *)(Ws + RC95LDR_BIOS_AMD64_META_OFFSET);
    (void)C;
    ++M.Calls;
    assert(!M.WindowOpen);                              /* write window closed before the CPU switch */
    assert(Packet == Image + RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    assert(!memcmp(Ws, FakeRt64, sizeof(FakeRt64)));    /* RT64 staged at workspace offset 0 */
    assert(!memcmp(Ws + RC95LDR_BIOS_AMD64_ISLAND_OFFSET, FakeIsland, sizeof(FakeIsland)));
    assert(Pk->Flags & RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY);
    assert(Meta[0] == 0 && Meta[1] == 0 && Meta[2] == 0);   /* metadata cleared by staging */
    M.LastInt = Pk->Interrupt;

    switch (M.Fail) {
    case FAIL_REJECT_MODE:
        Meta[2] = RC95LDR_BIOS_AMD64_RT64_ERR_MODE; return RC95LDR_BIOS_AMD64_RT64_ERR_MODE;
    case FAIL_REJECT_BASE:
        Meta[2] = RC95LDR_BIOS_AMD64_RT64_ERR_BASE; return RC95LDR_BIOS_AMD64_RT64_ERR_BASE;
    case FAIL_REJECT_UNKNOWN:
        return 0;                                       /* adapter pre-flight style: nothing published */
    case FAIL_MIDWAY_RETURN:
        Meta[0] = RC95LDR_BIOS_AMD64_PHASE_REAL_MODE; return 0;   /* impossible: image never returns here */
    default: break;
    }

    /* "BIOS": answer the services the shared transaction uses. */
    if (Pk->Interrupt == 0x12) {
        Pk->Registers.Eax = (Pk->Registers.Eax & 0xFFFF0000u) | M.BdaKib;
    } else if (Pk->Interrupt == 0x15 && Pk->Registers.Eax == 0xE820) {
        uint32_t Cont = Pk->Registers.Ebx;
        uint8_t *Buf = Low + ((uint32_t)Pk->Registers.Es << 4) + (Pk->Registers.Edi & 0xFFFF);
        E820 E;
        E820Entry(Cont, &E);
        memcpy(Buf, &E, 24);
        Pk->Registers.Eax = 0x534D4150u;
        Pk->Registers.Ecx = 24;
        Pk->Registers.Ebx = (Cont + 1 < 5) ? Cont + 1 : 0;
        Pk->Registers.Eflags &= ~1u;
    } else {
        Pk->Registers.Eflags |= 1u;                     /* CF: unsupported function */
    }

    if (M.Fail == FAIL_BAD_SIGNATURE) Pk->Signature = 0xDEADBEEFu;
    if (M.Fail != FAIL_BUSY_LEFT) Pk->Flags &= ~RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    Meta[0] = RC95LDR_BIOS_AMD64_PHASE_RESTORED;
    if (M.Fail != FAIL_NO_TOKEN) Meta[1] = RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN;
    return 0xBADBADBADULL;                              /* RAX is the caller's, never a status */
}

static RC95LDR_BIOS_AMD64_PLATFORM_OPS Ops;
static RC95LDR_BIOS_AMD64_LOW_EXCLUSION Excl[2];

static void ResetMachine(void)
{
    memset(&M, 0, sizeof(M));
    memset(Low, 0, sizeof(Low));
    M.Cr0 = RC95LDR_BIOS_AMD64_CR0_PE | RC95LDR_BIOS_AMD64_CR0_PG;
    M.Cr4 = RC95LDR_BIOS_AMD64_CR4_PAE;
    M.Efer = RC95LDR_BIOS_AMD64_EFER_LME | RC95LDR_BIOS_AMD64_EFER_LMA | (1ULL << 11);
    M.BdaKib = 639;
    M.E820UsableEnd = 0x9FC00;
    Low[0x413] = (uint8_t)(M.BdaKib & 0xFF);
    Low[0x414] = (uint8_t)(M.BdaKib >> 8);
    memset(&Ops, 0, sizeof(Ops));
    Ops.StructureSize = sizeof(Ops);
    Ops.Version = RC95LDR_BIOS_AMD64_PROVIDER_VERSION;
    Ops.MapLowMemory = OpMapLow; Ops.UnmapLowMemory = OpUnmapLow;
    Ops.ReadPagingContext = OpReadPaging;
    Ops.BeginWorkspaceWrite = OpBegin; Ops.EndWorkspaceWrite = OpEnd;
    Ops.CallTransition = OpCall;
    Ops.TransitionImage = FakeRt64; Ops.TransitionImageSize = sizeof(FakeRt64);
    Ops.IslandImage = FakeIsland; Ops.IslandImageSize = sizeof(FakeIsland);
}

/* ---- BuildPlatform plumbing ------------------------------------------- */
static void DummyFn(void) {}
#define SETFN(F) (*(void (**)(void))&(F) = DummyFn)

static RC95LDR_STATUS ConfigureStub(void *C, RC95LDR_BIOS_STARTUP *S)
{
    (void)C;
    SETFN(S->BuildBootRequest);
    SETFN(S->ReleaseBootRequest);
    SETFN(S->Platform.OpenFile);
    SETFN(S->Platform.ReadFileAt);
    SETFN(S->Platform.CloseFile);
    SETFN(S->Platform.BuildNativePreparation);
    SETFN(S->Platform.ReleaseNativePreparation);
    SETFN(S->Platform.ExitFirmwareAndValidatedHandoff);
    return Rc95LdrSuccess;
}

static RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT Provider;
static RC95LDR_FIRMWARE_MEMORY_RANGE Ranges[32];
static RC95LDR_BIOS_AMD64_BRIDGE Bridge;
static RC95LDR_BIOS_STARTUP Startup;

static RC95LDR_STATUS Build(void)
{
    memset(&Startup, 0, sizeof(Startup));
    Startup.StructureSize = sizeof(Startup);
    Startup.Version = RC95LDR_BIOS_STARTUP_VERSION;
    assert(Rc95LdrBiosInitializeNativeProvider(&Provider, Ranges, 32, ConfigureStub, NULL) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrSuccess);
    assert(Rc95LdrBiosAmd64AttachBridge(&Provider, &Bridge) == Rc95LdrSuccess);
    return Rc95LdrBiosAmd64BuildPlatform(0x80, &Startup, &Provider);
}

static RC95LDR_STATUS Int(uint8_t N, RC95LDR_BIOS_REGISTERS *R)
{
    return Rc95LdrBiosAmd64InvokeInterrupt(&Bridge, N, R);
}

int main(void)
{
    RC95LDR_BIOS_REGISTERS R;

    InitImages();

    /* --- bridge/ops validation ------------------------------------------ */
    ResetMachine();
    assert(Rc95LdrBiosAmd64InitializeBridge(NULL, &Ops) == Rc95LdrInvalidParameter);
    {   RC95LDR_BIOS_AMD64_PLATFORM_OPS Bad = Ops; Bad.CallTransition = NULL;
        assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Bad) == Rc95LdrInvalidParameter); }
    {   RC95LDR_BIOS_AMD64_PLATFORM_OPS Bad = Ops; Bad.Version = 99;
        assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Bad) == Rc95LdrInvalidParameter); }
    {   RC95LDR_BIOS_AMD64_PLATFORM_OPS Bad = Ops; Bad.TransitionImageSize = 0;
        assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Bad) == Rc95LdrInvalidParameter); }
    /* An exclusion may not cover the BIOS scratch window or leave low memory. */
    Excl[0].Base = 0x18000; Excl[0].Length = 0x1000; Ops.Exclusions = Excl; Ops.ExclusionCount = 1;
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrInvalidParameter);
    Excl[0].Base = 0xFF000; Excl[0].Length = 0x2000;
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrInvalidParameter);
    Excl[0].Base = 0x50000; Excl[0].Length = 0;
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrInvalidParameter);
    Ops.Exclusions = NULL;
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrInvalidParameter);
    Ops.ExclusionCount = 0;
    assert(Rc95LdrBiosAmd64InitializeBridge(&Bridge, &Ops) == Rc95LdrSuccess);

    /* A bridge with no workspace refuses BIOS calls. */
    memset(&R, 0, sizeof(R));
    assert(Int(0x12, &R) == Rc95LdrUnsupported);
    assert(M.Calls == 0);

    /* The actual stage-1 paging exclusion must not overlap scratch. */
    ResetMachine();
    Excl[0].Base = RC95LDR_BIOS_AMD64_S1_AREA_BASE;
    Excl[0].Length = RC95LDR_BIOS_AMD64_S1_AREA_LENGTH;
    Ops.Exclusions = Excl; Ops.ExclusionCount = 1;
    assert(Build() == Rc95LdrSuccess);
    assert(Provider.Services.ScratchPhysical + Provider.Services.ScratchLength
        <= Excl[0].Base);
    assert(Bridge.Workspace.PhysicalBase >= Excl[0].Base + Excl[0].Length);
    Rc95LdrBiosReleasePlatform(0x80, &Startup, &Provider);

    /* --- happy path: bootstrap == final workspace ------------------------ */
    ResetMachine();
    assert(Build() == Rc95LdrSuccess);
    assert(Bridge.WorkspaceReady && Bridge.Workspace.PhysicalBase == 0x97000);
    assert(Startup.BiosServices == &Provider.Services);
    assert(Startup.BiosServices->Context == &Bridge);
    assert(Startup.BiosServices->InvokeInterrupt == Rc95LdrBiosAmd64InvokeInterrupt);
    assert(Startup.FirmwareMemoryCount == 0);              /* startup collects its own map */
    assert(M.Calls == 5);                                  /* the five canned E820 entries, each a real bridge call */
    assert(M.WindowOpens == M.Calls && M.WindowCloses == M.Calls);
    assert(Bridge.LastRt64Error == 0);
    {   unsigned CallsAfterBuild = M.Calls;
        memset(&R, 0, sizeof(R)); R.Eax = 0xABCD0000u;
        assert(Int(0x12, &R) == Rc95LdrSuccess);
        assert((R.Eax & 0xFFFF) == 639 && (R.Eax >> 16) == 0xABCD);
        assert(M.Calls == CallsAfterBuild + 1 && M.LastInt == 0x12);
        assert(M.WindowOpens == M.Calls && M.WindowCloses == M.Calls); }

    /* An unsupported BIOS function surfaces as CF in the returned registers. */
    memset(&R, 0, sizeof(R));
    assert(Int(0x99, &R) == Rc95LdrSuccess && (R.Eflags & 1u));

    /* The reservation set holds the final workspace and nothing leaked. */
    {   unsigned Found = 0, I;
        for (I = 0; I < Provider.Reservations.Count; ++I)
            if (Provider.Reservations.Entries[I].Base == 0x97000 &&
                Provider.Reservations.Entries[I].Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH) ++Found;
        assert(Found == 1); }

    /* --- policy rejections: no call reaches the adapter ------------------ */
    {   struct { uint64_t Cr0, Cr4, Efer; int Cr3High; const char *Name; } Cases[] = {
            { M.Cr0, M.Cr4 | RC95LDR_BIOS_AMD64_CR4_PCIDE, M.Efer, 0, "PCIDE" },
            { M.Cr0, M.Cr4 | RC95LDR_BIOS_AMD64_CR4_VMXE,  M.Efer, 0, "VMXE" },
            { M.Cr0, M.Cr4 | RC95LDR_BIOS_AMD64_CR4_CET,   M.Efer, 0, "CET" },
            { M.Cr0, M.Cr4 | (1ULL << 40),                 M.Efer, 0, "CR4 high" },
            { M.Cr0 | 8, M.Cr4, M.Efer, 0, "TS" },
            { M.Cr0 | 4, M.Cr4, M.Efer, 0, "EM" },
            { M.Cr0, M.Cr4, M.Efer & ~(uint64_t)RC95LDR_BIOS_AMD64_EFER_LME, 0, "no LME" },
            { M.Cr0, M.Cr4, M.Efer, 1, "CR3 >= 4GiB" },
        };
        unsigned I, Before = M.Calls;
        uint64_t C0 = M.Cr0, C4 = M.Cr4, E = M.Efer;
        for (I = 0; I < sizeof(Cases)/sizeof(Cases[0]); ++I) {
            M.Cr0 = Cases[I].Cr0; M.Cr4 = Cases[I].Cr4; M.Efer = Cases[I].Efer;
            M.OverrideCr3 = Cases[I].Cr3High; M.Cr3Override = Root->Physical | (1ULL << 32);
            memset(&R, 0, sizeof(R));
            if (Int(0x12, &R) != Rc95LdrUnsupported) { fprintf(stderr, "policy case not rejected: %s\n", Cases[I].Name); return 1; }
        }
        assert(M.Calls == Before);
        M.Cr0 = C0; M.Cr4 = C4; M.Efer = E; M.OverrideCr3 = 0; }

    /* --- result protocol: only a proven round trip is a success ---------- */
    {   struct { int Fail; RC95LDR_STATUS Expect; } Cases[] = {
            { FAIL_REJECT_MODE, Rc95LdrUnsupported },
            { FAIL_REJECT_BASE, Rc95LdrInvalidParameter },
            { FAIL_REJECT_UNKNOWN, Rc95LdrIoError },
            { FAIL_NO_TOKEN, Rc95LdrCorruptData },
            { FAIL_BUSY_LEFT, Rc95LdrCorruptData },
            { FAIL_BAD_SIGNATURE, Rc95LdrCorruptData },
        };
        unsigned I;
        for (I = 0; I < sizeof(Cases)/sizeof(Cases[0]); ++I) {
            ResetMachine();
            assert(Build() == Rc95LdrSuccess);
            M.Fail = Cases[I].Fail;
            memset(&R, 0, sizeof(R)); R.Eax = 0x1234;
            RC95LDR_STATUS S = Int(0x12, &R);
            if (S != Cases[I].Expect) { fprintf(stderr, "fail case %d returned %d expected %d\n", Cases[I].Fail, S, Cases[I].Expect); return 1; }
            assert(R.Eax == 0x1234);                         /* outputs untouched on failure */
            assert(!Bridge.InCall);
            /* Rejections before any mode change leave the bridge usable; a
             * broken invariant retires it. */
            if (Cases[I].Expect == Rc95LdrCorruptData) {
                assert(!Bridge.WorkspaceReady);
                M.Fail = FAIL_NONE;
                assert(Int(0x12, &R) == Rc95LdrUnsupported);
            } else {
                M.Fail = FAIL_NONE;
                assert(Int(0x12, &R) == Rc95LdrSuccess);
            }
            assert(M.WindowOpens == M.WindowCloses);
        } }
    ResetMachine(); assert(Build() == Rc95LdrSuccess);
    M.Fail = FAIL_REJECT_MODE; memset(&R, 0, sizeof(R));
    assert(Int(0x12, &R) == Rc95LdrUnsupported);
    assert(Rc95LdrBiosAmd64BridgeLastError(&Bridge) == RC95LDR_BIOS_AMD64_RT64_ERR_MODE);
    M.Fail = FAIL_MIDWAY_RETURN;
    assert(Int(0x12, &R) == Rc95LdrCorruptData);             /* returned from past the point of no return */
    assert(!Bridge.WorkspaceReady);

    /* --- reentrancy and argument checks ---------------------------------- */
    ResetMachine(); assert(Build() == Rc95LdrSuccess);
    Bridge.InCall = 1;
    assert(Int(0x12, &R) == Rc95LdrAlreadyExists);
    Bridge.InCall = 0;
    assert(Rc95LdrBiosAmd64InvokeInterrupt(&Bridge, 0x12, NULL) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64InvokeInterrupt(NULL, 0x12, &R) == Rc95LdrInvalidParameter);
    {   void *Mp = (void *)1;
        assert(Rc95LdrBiosAmd64MapLowMemory(&Bridge, 0xFFFF0, 0x20, &Mp) == Rc95LdrOutOfBounds && !Mp);
        assert(Rc95LdrBiosAmd64MapLowMemory(&Bridge, 0x1000, 0, &Mp) == Rc95LdrOutOfBounds);
        assert(Rc95LdrBiosAmd64MapLowMemory(&Bridge, 0x100000, 1, &Mp) == Rc95LdrOutOfBounds);
        assert(Rc95LdrBiosAmd64MapLowMemory(&Bridge, 0x1000, 0x100, &Mp) == Rc95LdrSuccess && Mp);
        assert(Rc95LdrBiosAmd64MapLowMemory(&Bridge, 0x1000, 0x100, NULL) == Rc95LdrInvalidParameter); }

    /* --- release is idempotent and disarms the bridge -------------------- */
    Rc95LdrBiosReleasePlatform(0x80, &Startup, &Provider);
    assert(!Bridge.WorkspaceReady);
    memset(&R, 0, sizeof(R));
    assert(Int(0x12, &R) == Rc95LdrUnsupported);
    Rc95LdrBiosReleasePlatform(0x80, &Startup, &Provider);

    /* --- bootstrap != final: E820 says less RAM than the BDA claims ------ */
    ResetMachine();
    M.E820UsableEnd = 0x9A000;          /* usable ends below the BDA top (0x9F000) */
    assert(Build() == Rc95LdrSuccess);
    assert(Bridge.Workspace.PhysicalBase == 0x92000);       /* highest extent inside real E820 usable RAM */
    assert(M.MapWorkspace == 2);                            /* bootstrap + final */
    assert(M.Unmaps >= 1);                                  /* bootstrap mapping released */
    memset(&R, 0, sizeof(R));
    assert(Int(0x12, &R) == Rc95LdrSuccess);
    assert(M.LastWorkspace == 0x92000);

    /* --- exclusions steer both bootstrap and final selection ------------- */
    ResetMachine();
    Excl[0].Base = 0x97000; Excl[0].Length = 0x8000;
    Ops.Exclusions = Excl; Ops.ExclusionCount = 1;
    assert(Build() == Rc95LdrSuccess);
    assert(Bridge.Workspace.PhysicalBase + RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH <= 0x97000);
    assert(Bridge.Workspace.PhysicalBase == 0x8F000);
    {   unsigned Found = 0, I;
        for (I = 0; I < Provider.Reservations.Count; ++I)
            if (Provider.Reservations.Entries[I].Base == 0x97000) ++Found;
        assert(Found == 1); }

    /* --- no usable window: failure leaves no workspace behind ------------ */
    ResetMachine();
    M.BdaKib = 0x80;                    /* 128 KiB: below the 0x28000 minimum top */
    Low[0x413] = 0x80; Low[0x414] = 0;
    assert(Build() == Rc95LdrOutOfMemory);
    assert(!Bridge.WorkspaceReady && M.Calls == 0);

    /* --- an E820 failure mid-bootstrap tears the workspace down ---------- */
    ResetMachine();
    M.Fail = FAIL_REJECT_MODE;
    assert(Build() != Rc95LdrSuccess);
    assert(!Bridge.WorkspaceReady && !Bridge.Workspace.VirtualBase);

    /* --- BuildPlatform argument validation -------------------------------- */
    ResetMachine();
    assert(Rc95LdrBiosInitializeNativeProvider(&Provider, Ranges, 32, ConfigureStub, NULL) == Rc95LdrSuccess);
    memset(&Startup, 0, sizeof(Startup));
    Startup.StructureSize = sizeof(Startup); Startup.Version = RC95LDR_BIOS_STARTUP_VERSION;
    assert(Rc95LdrBiosAmd64BuildPlatform(0x80, &Startup, &Provider) == Rc95LdrInvalidParameter); /* no bridge */
    assert(Rc95LdrBiosAmd64BuildPlatform(0x80, NULL, &Provider) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64BuildPlatform(0x80, &Startup, NULL) == Rc95LdrInvalidParameter);
    assert(Rc95LdrBiosAmd64AttachBridge(&Provider, NULL) == Rc95LdrInvalidParameter);

    printf("amd64 provider bridge host model: ok\n");
    return 0;
}
