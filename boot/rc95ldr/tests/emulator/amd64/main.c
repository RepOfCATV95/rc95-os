/*
 * Emulator harness for the RC95LDR AMD64 BIOS bridge.
 *
 * Drives the production C staging code (Rc95LdrBiosAmd64PrepareTransition),
 * the production GAS call adapter, the production RT64 image and the
 * production real-mode island against a real BIOS (SeaBIOS under qemu), then
 * proves that the caller's complete long-mode context survives each round
 * trip bit-for-bit. Result is reported through the qemu isa-debug-exit port.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../../winload/include/rc95ldrentry.h"
#include "../../../bios/include/rc95ldrbiosamd64provider.h"

/* ---- freestanding runtime ------------------------------------------- */
void *memcpy(void *D, const void *S, size_t N)
{
    uint8_t *d = D; const uint8_t *s = S;
    while (N--) *d++ = *s++;
    return D;
}
void *memmove(void *D, const void *S, size_t N)
{
    uint8_t *d = D; const uint8_t *s = S;
    if (d < s) { while (N--) *d++ = *s++; }
    else { d += N; s += N; while (N--) *--d = *--s; }
    return D;
}
void *memset(void *D, int C, size_t N)
{
    uint8_t *d = D;
    while (N--) *d++ = (uint8_t)C;
    return D;
}
int memcmp(const void *A, const void *B, size_t N)
{
    const uint8_t *a = A, *b = B;
    while (N--) { if (*a != *b) return *a < *b ? -1 : 1; ++a; ++b; }
    return 0;
}

size_t strlen(const char *S) { size_t N = 0; while (S[N]) ++N; return N; }

/* bios.c reaches the text UI only on disk-error paths this harness never
 * takes; a hard failure here would indicate an unexpected path. */
RC95LDR_STATUS Rc95LdrTextUiShowError(const RC95LDR_TEXTUI *Ui, const char *Title,
    const char *Message, RC95LDR_STATUS Status, uint32_t Detail, const char *Hint)
{ (void)Ui; (void)Title; (void)Message; (void)Status; (void)Detail; (void)Hint; return Rc95LdrUnsupported; }

static inline void outb(uint16_t P, uint8_t V) { __asm__ volatile("outb %0,%1"::"a"(V),"Nd"(P)); }
static inline void outl(uint16_t P, uint32_t V) { __asm__ volatile("outl %0,%1"::"a"(V),"Nd"(P)); }
static inline uint8_t inb(uint16_t P) { uint8_t V; __asm__ volatile("inb %1,%0":"=a"(V):"Nd"(P)); return V; }

static void putc_serial(char C)
{
    while (!(inb(0x3FD) & 0x20)) {}
    outb(0x3F8, (uint8_t)C);
}
static void puts_serial(const char *S) { while (*S) putc_serial(*S++); }
static void puthex(uint64_t V)
{
    int I;
    puts_serial("0x");
    for (I = 60; I >= 0; I -= 4) putc_serial("0123456789abcdef"[(V >> I) & 15]);
}

static unsigned Failures;
#define CHECK(Cond, Msg) do { if (!(Cond)) { ++Failures; puts_serial("FAIL: " Msg "\n"); } } while (0)

/* ---- images and assembly helpers ------------------------------------ */
/* Produced by the production embed script (tools/embed_amd64_images.cmake). */
extern const unsigned char Rc95LdrBiosAmd64EmbeddedTransitionImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedTransitionImageSize;
extern const unsigned char Rc95LdrBiosAmd64EmbeddedIslandImage[];
extern const size_t Rc95LdrBiosAmd64EmbeddedIslandImageSize;
#define harness_rt64_image Rc95LdrBiosAmd64EmbeddedTransitionImage
#define harness_island_image Rc95LdrBiosAmd64EmbeddedIslandImage
extern uint64_t harness_checked_call(uint64_t Image, uint64_t Packet);
extern uint64_t pt[];

struct harness_snap {
    uint64_t Gpr[16];
    uint64_t Xmm[10][2];
    uint64_t Cr0, Cr3, Cr4, Efer, FsBase, GsBase, KgsBase, Rflags;
    uint8_t Gdtr[10]; uint8_t Pad0[6];
    uint8_t Idtr[10]; uint8_t Pad1[6];
    uint16_t Sel[6]; uint8_t Pad2[4];
    uint32_t Mxcsr; uint16_t Fcw; uint8_t Pad3[10];
};
_Static_assert(sizeof(struct harness_snap) == 416, "snapshot layout");
extern struct harness_snap harness_snap_before, harness_snap_after;
extern uint64_t harness_last_rax;

/* ---- workspace and paging ------------------------------------------- */
#define WS_BASE 0x30000ULL

static const uint64_t *MapPtPage(void *C, uint64_t Page, const uint64_t **E)
{ (void)C; *E = (const uint64_t *)(uintptr_t)Page; return *E; }

static RC95LDR_STATUS MapPtPageCb(void *C, uint64_t Page, const uint64_t **E)
{ MapPtPage(C, Page, E); return Rc95LdrSuccess; }
static void UnmapPtPageCb(void *C, const uint64_t *E) { (void)C; (void)E; }

static uint64_t ReadCr(int N)
{
    uint64_t V = 0;
    switch (N) {
    case 0: __asm__ volatile("mov %%cr0,%0":"=r"(V)); break;
    case 3: __asm__ volatile("mov %%cr3,%0":"=r"(V)); break;
    case 4: __asm__ volatile("mov %%cr4,%0":"=r"(V)); break;
    }
    return V;
}
static uint64_t ReadEfer(void)
{
    uint32_t Lo, Hi;
    __asm__ volatile("rdmsr":"=a"(Lo),"=d"(Hi):"c"(0xC0000080u));
    return ((uint64_t)Hi << 32) | Lo;
}

static void SetupWorkspacePages(void)
{
    unsigned I, First = (unsigned)(WS_BASE >> 12);
    /* W^X exactly as the validator demands: RT64 + island pages are
     * executable and READ-ONLY; every other workspace page is writable NX. */
    for (I = 0; I < 2; ++I)
        pt[First + I] &= ~2ULL;
    for (I = 2; I < RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH / 4096; ++I)
        pt[First + I] |= 1ULL << 63;
    __asm__ volatile("mov %%cr3,%%rax; mov %%rax,%%cr3":::"rax","memory");
}

static RC95LDR_BIOS_AMD64_WORKSPACE Workspace;
static RC95LDR_BIOS_AMD64_PAGING_CONTEXT Paging;

static void InitPaging(void)
{
    Workspace.StructureSize = sizeof(Workspace);
    Workspace.Version = RC95LDR_BIOS_AMD64_WORKSPACE_VERSION;
    Workspace.PhysicalBase = WS_BASE;
    Workspace.Length = RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH;
    Workspace.VirtualBase = (void *)(uintptr_t)WS_BASE;

    Paging.Cr0 = ReadCr(0);
    Paging.Cr3 = ReadCr(3);
    Paging.Cr4 = ReadCr(4);
    Paging.Efer = ReadEfer();
    Paging.PhysicalAddressBits = 36;
    Paging.VirtualAddressBits = 48;
    Paging.MapPage = MapPtPageCb;
    Paging.UnmapPage = UnmapPtPageCb;
}

/* ---- one BIOS call --------------------------------------------------- */
#define META(Off) (*(volatile uint32_t *)(uintptr_t)(WS_BASE + RC95LDR_BIOS_AMD64_META_OFFSET + (Off)))

enum { CALL_OK, CALL_PREPARE_FAILED, CALL_NOT_COMPLETED };

static int CompareSnapshots(void)
{
    const struct harness_snap *B = &harness_snap_before, *A = &harness_snap_after;
    unsigned I, Bad = 0;
    for (I = 0; I < 16; ++I) {
        if (B->Gpr[I] != A->Gpr[I]) {
            ++Bad; puts_serial("  GPR index "); puthex(I);
            puts_serial(" before="); puthex(B->Gpr[I]);
            puts_serial(" after="); puthex(A->Gpr[I]); puts_serial("\n");
        }
    }
    for (I = 0; I < 10; ++I)
        if (B->Xmm[I][0] != A->Xmm[I][0] || B->Xmm[I][1] != A->Xmm[I][1]) {
            ++Bad; puts_serial("  XMM"); puthex(6 + I); puts_serial(" differs\n"); }
#define SAME(F) do { if (B->F != A->F) { ++Bad; puts_serial("  " #F " before="); \
    puthex(B->F); puts_serial(" after="); puthex(A->F); puts_serial("\n"); } } while (0)
    SAME(Cr0); SAME(Cr3); SAME(Cr4); SAME(Efer); SAME(FsBase); SAME(GsBase);
    SAME(KgsBase); SAME(Rflags); SAME(Mxcsr); SAME(Fcw);
    if (memcmp(B->Gdtr, A->Gdtr, 10)) { ++Bad; puts_serial("  GDTR differs\n"); }
    if (memcmp(B->Idtr, A->Idtr, 10)) { ++Bad; puts_serial("  IDTR differs\n"); }
    for (I = 0; I < 6; ++I)
        if (B->Sel[I] != A->Sel[I]) { ++Bad; puts_serial("  segment selector differs\n"); }
    return (int)Bad;
}

static RC95LDR_BIOS_AMD64_TRANSITION_PACKET *WsPacket(void)
{
    return (RC95LDR_BIOS_AMD64_TRANSITION_PACKET *)(uintptr_t)
        (WS_BASE + RC95LDR_BIOS_AMD64_PACKET_OFFSET);
}

/* Staging writes the read-only RT64/island pages, so supervisor write
 * protection is dropped for exactly the staging window (what the provider's
 * platform hook does in production) and the caller's CR0 is restored. */
static uint64_t WriteProtectOff(void)
{
    uint64_t Cr0 = ReadCr(0);
    __asm__ volatile("mov %0,%%cr0"::"r"(Cr0 & ~(1ULL << 16)):"memory");
    return Cr0;
}
static void WriteProtectRestore(uint64_t Cr0)
{
    __asm__ volatile("mov %0,%%cr0"::"r"(Cr0):"memory");
}

static int Prepare(uint8_t Int, RC95LDR_BIOS_REGISTERS *Regs)
{
    uint64_t SavedCr0;
    RC95LDR_STATUS S;
    RC95LDR_BIOS_AMD64_TRANSITION_INPUT In;
    RC95LDR_BIOS_AMD64_TRANSITION_PACKET Packet;

    InitPaging();
    memset(&In, 0, sizeof(In));
    In.Workspace = &Workspace;
    In.Paging = &Paging;
    In.TransitionImage = harness_rt64_image;
    In.TransitionImageSize = Rc95LdrBiosAmd64EmbeddedTransitionImageSize;
    In.IslandImage = harness_island_image;
    In.IslandImageSize = Rc95LdrBiosAmd64EmbeddedIslandImageSize;
    In.Interrupt = Int;
    In.Registers = Regs;
    SavedCr0 = WriteProtectOff();
    S = Rc95LdrBiosAmd64PrepareTransition(&In, &Packet);
    WriteProtectRestore(SavedCr0);
    if (S != Rc95LdrSuccess) {
        size_t Sz;
        puts_serial("  PrepareTransition status="); puthex((uint64_t)S); puts_serial("\n");
        /* Attribute the failure to one validator so the cause is obvious. */
        puts_serial("    image validator   status=");
        puthex((uint64_t)Rc95LdrBiosAmd64ValidateTransitionImage(In.TransitionImage,
            In.TransitionImageSize, Workspace.PhysicalBase, &Sz));
        puts_serial("\n    pagetable validator status=");
        puthex((uint64_t)Rc95LdrBiosAmd64ValidatePageTables(&Paging, &Workspace));
        puts_serial("\n");
        return CALL_PREPARE_FAILED;
    }
    return CALL_OK;
}

/* Returns CALL_OK only when the RT64 image proved a complete round trip. */
static int BiosCall(uint8_t Int, RC95LDR_BIOS_REGISTERS *Regs, int CompareState)
{
    int R = Prepare(Int, Regs);
    if (R != CALL_OK)
        return R;
    harness_checked_call(WS_BASE, WS_BASE + RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    if (META(RC95LDR_BIOS_AMD64_META_OFF_PHASE) != RC95LDR_BIOS_AMD64_PHASE_RESTORED ||
        META(RC95LDR_BIOS_AMD64_META_OFF_COMPLETION) != RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN) {
        puts_serial("  not completed: phase="); puthex(META(0));
        puts_serial(" err="); puthex(META(RC95LDR_BIOS_AMD64_META_OFF_ERROR)); puts_serial("\n");
        return CALL_NOT_COMPLETED;
    }
    if (CompareState && CompareSnapshots()) {
        ++Failures; puts_serial("FAIL: caller context not restored\n");
    }
    CHECK(!(WsPacket()->Flags & RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY), "BUSY cleared after success");
    *Regs = WsPacket()->Registers;
    return CALL_OK;
}

/* ---- tests ----------------------------------------------------------- */
static void TestInt12(void)
{
    RC95LDR_BIOS_REGISTERS R;
    memset(&R, 0, sizeof(R));
    R.Eax = 0xFFFF0000u;
    R.Eflags = 0x2;
    CHECK(BiosCall(0x12, &R, 1) == CALL_OK, "INT 12h round trip");
    puts_serial("INT 12h AX="); puthex(R.Eax & 0xFFFF); puts_serial(" KiB\n");
    CHECK((R.Eax & 0xFFFF) >= 500 && (R.Eax & 0xFFFF) <= 640, "INT 12h conventional KiB sane");
    CHECK((R.Eax >> 16) == 0xFFFF, "INT 12h preserved EAX[31:16] as returned by BIOS");
}

static void TestVideoMode(void)
{
    RC95LDR_BIOS_REGISTERS R;
    memset(&R, 0, sizeof(R));
    R.Eax = 0x0F00; R.Eflags = 0x2;
    CHECK(BiosCall(0x10, &R, 1) == CALL_OK, "INT 10h AH=0Fh round trip");
    puts_serial("INT 10h AX="); puthex(R.Eax & 0xFFFF); puts_serial("\n");
    CHECK(((R.Eax >> 8) & 0xFF) == 80, "INT 10h reports 80 columns in text mode");
}

static void TestE820(void)
{
    RC95LDR_BIOS_REGISTERS R;
    uint32_t Next = 0;
    unsigned Count = 0, Usable = 0;
    uint64_t UsableBytes = 0;
    volatile uint8_t *Buf = (volatile uint8_t *)(uintptr_t)0x10000;

    do {
        memset(&R, 0, sizeof(R));
        memset((void *)(uintptr_t)Buf, 0, 24);
        R.Eax = 0xE820; R.Ebx = Next; R.Ecx = 24; R.Edx = 0x534D4150u;
        R.Es = 0x1000; R.Edi = 0; R.Eflags = 0x2;
        if (BiosCall(0x15, &R, 1) != CALL_OK) { CHECK(0, "E820 round trip"); return; }
        if (R.Eflags & 1) break;                       /* CF: end of list */
        CHECK(R.Eax == 0x534D4150u, "E820 signature returned");
        {
            uint64_t Len = *(volatile uint64_t *)(Buf + 8);
            uint32_t Type = *(volatile uint32_t *)(Buf + 16);
            ++Count;
            if (Type == 1) { ++Usable; UsableBytes += Len; }
        }
        Next = R.Ebx;
    } while (Next && Count < 64);
    puts_serial("E820 entries="); puthex(Count);
    puts_serial(" usable="); puthex(Usable);
    puts_serial(" usable_bytes="); puthex(UsableBytes); puts_serial("\n");
    CHECK(Count >= 3 && Usable >= 2 && UsableBytes > 0x1000000, "E820 map plausible");
}

static void TestTicksMonotonic(void)
{
    RC95LDR_BIOS_REGISTERS A, B;
    memset(&A, 0, sizeof(A)); memset(&B, 0, sizeof(B));
    A.Eflags = B.Eflags = 0x202;                     /* IF=1 into the BIOS handler */
    CHECK(BiosCall(0x1A, &A, 1) == CALL_OK, "INT 1Ah #1");
    CHECK(BiosCall(0x1A, &B, 1) == CALL_OK, "INT 1Ah #2");
    {
        uint32_t T1 = ((A.Ecx & 0xFFFF) << 16) | (A.Edx & 0xFFFF);
        uint32_t T2 = ((B.Ecx & 0xFFFF) << 16) | (B.Edx & 0xFFFF);
        puts_serial("ticks "); puthex(T1); puts_serial(" -> "); puthex(T2); puts_serial("\n");
        CHECK(T2 >= T1, "BIOS tick counter monotonic across bridge calls");
    }
}

static void TestRepeatability(void)
{
    unsigned I;
    for (I = 0; I < 50; ++I) {
        RC95LDR_BIOS_REGISTERS R;
        memset(&R, 0, sizeof(R));
        R.Eflags = 0x2;
        if (BiosCall(0x12, &R, 1) != CALL_OK) { CHECK(0, "repeat INT 12h"); return; }
    }
    puts_serial("50 consecutive round trips ok\n");
}

static void TestRejectedPacket(void)
{
    RC95LDR_BIOS_REGISTERS R;
    uint64_t Cr4Before = ReadCr(4);
    memset(&R, 0, sizeof(R)); R.Eflags = 0x2;
    CHECK(Prepare(0x12, &R) == CALL_OK, "prepare for BUSY-cleared negative test");
    WsPacket()->Flags &= ~RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    harness_checked_call(WS_BASE, WS_BASE + RC95LDR_BIOS_AMD64_PACKET_OFFSET);
    CHECK(META(RC95LDR_BIOS_AMD64_META_OFF_COMPLETION) != RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN,
        "packet without BUSY never completes");
    CHECK(META(RC95LDR_BIOS_AMD64_META_OFF_PHASE) != RC95LDR_BIOS_AMD64_PHASE_RESTORED,
        "packet without BUSY is not RESTORED");
    CHECK(ReadCr(4) == Cr4Before, "CPU state untouched after pre-transition rejection");
    puts_serial("BUSY-less packet rejected before any mode change\n");
}

extern uint64_t harness_call_direct(uint64_t Rcx, uint64_t Rdx, uint64_t Entry);

static RC95LDR_BIOS_AMD64_CPU_STATE *WsState(void)
{
    return (RC95LDR_BIOS_AMD64_CPU_STATE *)(uintptr_t)
        (WS_BASE + RC95LDR_BIOS_AMD64_STATE_OFFSET);
}

/* Populate a state image that satisfies every preflight rule. */
static void FillValidState(void)
{
    RC95LDR_BIOS_AMD64_CPU_STATE *St = WsState();
    memset(St, 0, sizeof(*St));
    St->Cr0 = ReadCr(0);
    St->Cr3 = ReadCr(3);
    St->Cr4 = ReadCr(4);
    St->Efer = ReadEfer();
    St->Flags = RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED;
}

enum { MUT_NONE, MUT_FLAGS, MUT_CR0_NOPG, MUT_CR0_TS, MUT_CR0_EM, MUT_CR0_HIGH,
       MUT_CR4_NOPAE, MUT_CR4_PCIDE, MUT_CR4_VMXE, MUT_CR4_CET, MUT_CR4_HIGH,
       MUT_EFER_NOLME, MUT_EFER_NOLMA, MUT_CR3_HIGH, MUT_COUNT };

static const char *MutName[MUT_COUNT] = {
    "none", "capture flags incomplete", "CR0.PG clear", "CR0.TS set", "CR0.EM set",
    "CR0 bits above 31", "CR4.PAE clear", "CR4.PCIDE set", "CR4.VMXE set",
    "CR4.CET set", "CR4 bits above 31", "EFER.LME clear", "EFER.LMA clear",
    "CR3 at or above 4 GiB" };
static const uint32_t MutExpect[MUT_COUNT] = {
    0, RC95LDR_BIOS_AMD64_RT64_ERR_STATE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE,
    RC95LDR_BIOS_AMD64_RT64_ERR_MODE, RC95LDR_BIOS_AMD64_RT64_ERR_MODE };

static void ApplyMutation(int M)
{
    RC95LDR_BIOS_AMD64_CPU_STATE *St = WsState();
    switch (M) {
    case MUT_FLAGS:      St->Flags &= ~1u; break;
    case MUT_CR0_NOPG:   St->Cr0 &= ~RC95LDR_BIOS_AMD64_CR0_PG; break;
    case MUT_CR0_TS:     St->Cr0 |= 8; break;
    case MUT_CR0_EM:     St->Cr0 |= 4; break;
    case MUT_CR0_HIGH:   St->Cr0 |= 1ULL << 40; break;
    case MUT_CR4_NOPAE:  St->Cr4 &= ~(uint64_t)RC95LDR_BIOS_AMD64_CR4_PAE; break;
    case MUT_CR4_PCIDE:  St->Cr4 |= RC95LDR_BIOS_AMD64_CR4_PCIDE; break;
    case MUT_CR4_VMXE:   St->Cr4 |= RC95LDR_BIOS_AMD64_CR4_VMXE; break;
    case MUT_CR4_CET:    St->Cr4 |= RC95LDR_BIOS_AMD64_CR4_CET; break;
    case MUT_CR4_HIGH:   St->Cr4 |= 1ULL << 33; break;
    case MUT_EFER_NOLME: St->Efer &= ~(uint64_t)RC95LDR_BIOS_AMD64_EFER_LME; break;
    case MUT_EFER_NOLMA: St->Efer &= ~(uint64_t)RC95LDR_BIOS_AMD64_EFER_LMA; break;
    case MUT_CR3_HIGH:   St->Cr3 |= 1ULL << 32; break;
    }
}

/*
 * Each hostile environment must be rejected by the RT64 image BEFORE its
 * first mode-changing write: control returns here (so CPU mode, CR4, CR3 and
 * descriptor tables are provably unchanged), the error code is exact, and no
 * completion token or later phase is published.
 */
static void TestPreflightRejections(void)
{
    RC95LDR_BIOS_REGISTERS R;
    uint64_t Cr0 = ReadCr(0), Cr3 = ReadCr(3), Cr4 = ReadCr(4), Efer = ReadEfer();
    uint64_t Entry = WS_BASE + RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET;
    uint64_t Packet = WS_BASE + RC95LDR_BIOS_AMD64_PACKET_OFFSET;
    int M;

    for (M = MUT_FLAGS; M < MUT_COUNT; ++M) {
        uint64_t Rax;
        memset(&R, 0, sizeof(R)); R.Eflags = 0x2;
        if (Prepare(0x12, &R) != CALL_OK) { CHECK(0, "prepare for preflight test"); return; }
        FillValidState();
        ApplyMutation(M);
        Rax = harness_call_direct(WS_BASE, Packet, Entry);
        if (Rax != MutExpect[M] ||
            META(RC95LDR_BIOS_AMD64_META_OFF_ERROR) != MutExpect[M] ||
            META(RC95LDR_BIOS_AMD64_META_OFF_PHASE) != RC95LDR_BIOS_AMD64_PHASE_PREPARED ||
            META(RC95LDR_BIOS_AMD64_META_OFF_COMPLETION) != 0) {
            ++Failures; puts_serial("FAIL: preflight rejection: "); puts_serial(MutName[M]);
            puts_serial(" rax="); puthex(Rax); puts_serial("\n");
        }
    }
    /* Valid-looking state with a wrong packet pointer and a wrong image base. */
    memset(&R, 0, sizeof(R)); R.Eflags = 0x2;
    CHECK(Prepare(0x12, &R) == CALL_OK, "prepare for pointer tests");
    FillValidState();
    CHECK(harness_call_direct(WS_BASE, Packet + 8, Entry) == RC95LDR_BIOS_AMD64_RT64_ERR_PACKET,
        "packet pointer not at the workspace packet slot is rejected");
    {
        /* An untrusted RCX must never be used as a store base: plant a canary
         * exactly where a buggy "store the error at RCX+META" would land. */
        const uint64_t Bogus = 0x50000;
        volatile uint32_t *Canary = (volatile uint32_t *)(uintptr_t)
            (Bogus + RC95LDR_BIOS_AMD64_META_OFFSET + RC95LDR_BIOS_AMD64_META_OFF_ERROR);
        *Canary = 0xC0FFEE42u;
        CHECK(harness_call_direct(Bogus, Packet, Entry) == RC95LDR_BIOS_AMD64_RT64_ERR_BASE,
            "image base differing from its own address is rejected");
        CHECK(*Canary == 0xC0FFEE42u,
            "untrusted-base rejection performs no store through RCX");
    }
    WsPacket()->Flags &= ~RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY;
    CHECK(harness_call_direct(WS_BASE, Packet, Entry) == RC95LDR_BIOS_AMD64_RT64_ERR_PACKET,
        "BUSY-less packet rejected by the image itself");
    CHECK(ReadCr(0) == Cr0 && ReadCr(3) == Cr3 && ReadCr(4) == Cr4 && ReadEfer() == Efer,
        "control registers untouched by every pre-transition rejection");
    puts_serial("13 hostile-environment preflight rejections verified\n");
}

/* ---- the real provider stack, end to end ------------------------------ */
static void DummyFn(void) {}
#define SETFN(F) (*(void (**)(void))&(F) = DummyFn)

static RC95LDR_STATUS ConfigureStub(void *C, RC95LDR_BIOS_STARTUP *S)
{
    (void)C;
    SETFN(S->BuildBootRequest); SETFN(S->ReleaseBootRequest);
    SETFN(S->Platform.OpenFile); SETFN(S->Platform.ReadFileAt); SETFN(S->Platform.CloseFile);
    SETFN(S->Platform.BuildNativePreparation); SETFN(S->Platform.ReleaseNativePreparation);
    SETFN(S->Platform.ExitFirmwareAndValidatedHandoff);
    return Rc95LdrSuccess;
}

static RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT ProvContext;
static RC95LDR_FIRMWARE_MEMORY_RANGE ProvRanges[64];
static RC95LDR_BIOS_AMD64_BRIDGE ProvBridge;
static RC95LDR_BIOS_AMD64_PLATFORM_OPS ProvOps;
static RC95LDR_BIOS_STARTUP ProvStartup;

/* Real BIOS Data Area + real E820 drive the real provider: bootstrap
 * workspace from the BDA, E820 collection through the bridge, final workspace
 * selection, default ops (identity map, CR0.WP write window, real adapter). */
static void TestProviderEndToEnd(void)
{
    const uint64_t ExpectedBase = 0x97000;     /* BDA 639 KiB -> top 0x9F000 */
    uint64_t Cr0Before = ReadCr(0);
    RC95LDR_BIOS_REGISTERS R;
    RC95LDR_STATUS S;
    size_t Count = 0, I;
    uint64_t UsableBytes = 0;
    unsigned Found = 0, Page;

    /* W^X mapping for the window the provider is expected to choose. */
    for (Page = 0; Page < RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH / 4096; ++Page) {
        uint64_t *Pte = &pt[(ExpectedBase >> 12) + Page];
        *Pte = (*Pte & ~(2ULL | (1ULL << 63)));
        *Pte |= (Page < 2) ? 0 : (2ULL | (1ULL << 63));
    }
    __asm__ volatile("mov %%cr3,%%rax; mov %%rax,%%cr3":::"rax","memory");

    S = Rc95LdrBiosAmd64InitializeIdentityPlatformOps(&ProvOps, NULL, 0);
    CHECK(S == Rc95LdrSuccess, "default platform ops");
    CHECK(Rc95LdrBiosAmd64InitializeBridge(&ProvBridge, &ProvOps) == Rc95LdrSuccess, "bridge init");
    CHECK(Rc95LdrBiosInitializeNativeProvider(&ProvContext, ProvRanges, 64, ConfigureStub, NULL) == Rc95LdrSuccess,
        "native provider init");
    CHECK(Rc95LdrBiosAmd64AttachBridge(&ProvContext, &ProvBridge) == Rc95LdrSuccess, "attach bridge");

    memset(&ProvStartup, 0, sizeof(ProvStartup));
    ProvStartup.StructureSize = sizeof(ProvStartup);
    ProvStartup.Version = RC95LDR_BIOS_STARTUP_VERSION;
    S = Rc95LdrBiosAmd64BuildPlatform(0x80, &ProvStartup, &ProvContext);
    puts_serial("BuildPlatform status="); puthex((uint64_t)S);
    puts_serial(" workspace="); puthex(ProvBridge.Workspace.PhysicalBase);
    puts_serial(" bridge-calls="); puthex(ProvBridge.CallCount); puts_serial("\n");
    CHECK(S == Rc95LdrSuccess, "AMD64 BuildPlatform succeeds against real BIOS");
    if (S != Rc95LdrSuccess)
        return;

    CHECK(ProvBridge.Workspace.PhysicalBase == ExpectedBase, "final workspace placed at the top of conventional RAM");
    CHECK(ReadCr(0) == Cr0Before, "CR0.WP restored after staging (W^X window closed)");
    CHECK(ProvBridge.CallCount >= 7, "E820 walked through the bridge during BuildPlatform");
    CHECK(ProvStartup.BiosServices && ProvStartup.BiosServices->Context == &ProvBridge,
        "services bound to the bridge");

    for (I = 0; I < ProvStartup.MemoryReservations->Count; ++I)
        if (ProvStartup.MemoryReservations->Entries[I].Base == ExpectedBase &&
            ProvStartup.MemoryReservations->Entries[I].Length == RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH)
            ++Found;
    CHECK(Found == 1, "workspace reserved exactly once");

    /* The shared transaction's own collector, through the provider services. */
    S = Rc95LdrBiosCollectMemoryMap(ProvStartup.BiosServices, ProvRanges, 64, &Count);
    CHECK(S == Rc95LdrSuccess && Count >= 3, "shared E820 collector works via the bridge");
    for (I = 0; I < Count; ++I)
        if (ProvRanges[I].Kind == Rc95LdrFirmwareMemoryAvailable)
            UsableBytes += ProvRanges[I].Length;
    puts_serial("shared collector ranges="); puthex(Count);
    puts_serial(" usable="); puthex(UsableBytes); puts_serial("\n");
    CHECK(UsableBytes > 0x1000000, "usable RAM reported through the provider");

    CHECK(Rc95LdrBiosAddMemoryReservations(ProvStartup.BiosServices, ProvStartup.MemoryReservations) ==
        Rc95LdrSuccess, "post-build reservations accepted");

    memset(&R, 0, sizeof(R)); R.Eflags = 0x2;
    S = ProvStartup.BiosServices->InvokeInterrupt(ProvStartup.BiosServices->Context, 0x12, &R);
    CHECK(S == Rc95LdrSuccess && (R.Eax & 0xFFFF) == 0x27F, "INT 12h through provider services");

    Rc95LdrBiosReleasePlatform(0x80, &ProvStartup, &ProvContext);
    CHECK(!ProvBridge.WorkspaceReady, "release disarms the bridge");
    S = ProvStartup.BiosServices->InvokeInterrupt(ProvStartup.BiosServices->Context, 0x12, &R);
    CHECK(S == Rc95LdrUnsupported, "no BIOS call after release");
    CHECK(ReadCr(0) == Cr0Before, "CPU state intact after the whole provider lifecycle");
    puts_serial("provider end-to-end lifecycle verified\n");
}

void harness_main(void)
{
    puts_serial("RC95LDR AMD64 bridge emulator harness\n");
    puts_serial("rt64 image bytes="); puthex(Rc95LdrBiosAmd64EmbeddedTransitionImageSize);
    puts_serial(" island bytes="); puthex(Rc95LdrBiosAmd64EmbeddedIslandImageSize);
    puts_serial("\n");

    SetupWorkspacePages();

    TestInt12();
    TestVideoMode();
    TestE820();
    TestTicksMonotonic();
    TestRepeatability();
    TestRejectedPacket();
    TestPreflightRejections();
    TestProviderEndToEnd();

    if (Failures) {
        puts_serial("HARNESS FAIL count="); puthex(Failures); puts_serial("\n");
        outl(0xF4, 0x11);
    } else {
        puts_serial("HARNESS PASS\n");
        outl(0xF4, 0x10);
    }
    for (;;) __asm__ volatile("cli; hlt");
}
