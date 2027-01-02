/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    UEFI WINLOAD platform: ledger, memory map, physical memory, request
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldruefiwinloadplatform.h"
#include "rc95ldramd64transfer.h"
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include <setjmp.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "uefi platform test failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

/* The real transfer routines are assembly in the final image; this host test
 * never reaches a kernel handoff, so a call into either is a test failure. */
static uint64_t MockCr4;
static unsigned PreflightCalls, AcceptPreflightCalls;
static unsigned CaptureTransfer, ExitCalls, InterruptMasks;
static jmp_buf TransferJump;
uint64_t Rc95LdrAmd64ReadCr4(void) { return MockCr4; }
void Rc95LdrAmd64DisableInterrupts(void) { if (!ExitCalls) abort(); ++InterruptMasks; }
RC95LDR_STATUS Rc95LdrAmd64PreflightTransfer(const RC95LDR_KERNEL_HANDOFF_CONTEXT *H)
{ (void)H; ++PreflightCalls; return PreflightCalls <= AcceptPreflightCalls ? Rc95LdrSuccess : Rc95LdrInvalidImage; }
void Rc95LdrAmd64HaltForever(void) { if (CaptureTransfer) longjmp(TransferJump, 1); fprintf(stderr, "unexpected halt\n"); abort(); }
RC95LDR_STATUS Rc95LdrAmd64TransferKernel(const RC95LDR_KERNEL_HANDOFF_CONTEXT *H)
{ (void)H; if (CaptureTransfer) longjmp(TransferJump, 2); fprintf(stderr, "unexpected kernel transfer\n"); abort(); }

/* ---- fake boot services ------------------------------------------------- */
#define ARENA_PAGES 2048u
static uint8_t *Arena;
static uint32_t PageBusy[ARENA_PAGES];
static unsigned NextPage, FailPages, PoolOutstanding, MapCalls, MapGrowOnce;

static EFI_STATUS EFIAPI FakeAllocPages(EFI_ALLOCATE_TYPE T, EFI_MEMORY_TYPE M, UINTN N, EFI_PHYSICAL_ADDRESS *A)
{
    unsigned I;
    (void)T; (void)M;
    if (FailPages || !N || NextPage + N > ARENA_PAGES) return EFI_OUT_OF_RESOURCES;
    for (I = 0; I < N; ++I) PageBusy[NextPage + I] = 1;
    *A = (EFI_PHYSICAL_ADDRESS)(uintptr_t)(Arena + (size_t)NextPage * 4096u);
    NextPage += (unsigned)N;
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI FakeFreePages(EFI_PHYSICAL_ADDRESS A, UINTN N)
{
    size_t First;
    unsigned I;
    if (A < (uintptr_t)Arena || (A - (uintptr_t)Arena) % 4096u) return EFI_INVALID_PARAMETER;
    First = (size_t)((A - (uintptr_t)Arena) / 4096u);
    if (First + N > ARENA_PAGES) return EFI_INVALID_PARAMETER;
    for (I = 0; I < N; ++I) { if (!PageBusy[First + I]) return EFI_INVALID_PARAMETER; PageBusy[First + I] = 0; }
    return EFI_SUCCESS;
}
static unsigned BusyPages(void) { unsigned I, N = 0; for (I = 0; I < ARENA_PAGES; ++I) N += PageBusy[I]; return N; }
static EFI_STATUS EFIAPI FakeAllocPool(EFI_MEMORY_TYPE T, UINTN S, VOID **B)
{ (void)T; *B = malloc(S); if (!*B) return EFI_OUT_OF_RESOURCES; ++PoolOutstanding; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI FakeFreePool(VOID *B) { if (B) { free(B); --PoolOutstanding; } return EFI_SUCCESS; }

#define STRIDE 48u /* larger than sizeof(EFI_MEMORY_DESCRIPTOR) on purpose */
typedef struct { UINT32 Type; UINT64 Start; UINT64 Pages; UINT64 Attr; } MapEntry;
static MapEntry Script[16]; static unsigned ScriptCount;
static EFI_STATUS EFIAPI FakeGetMap(UINTN *Size, EFI_MEMORY_DESCRIPTOR *Map, UINTN *Key, UINTN *DescSize, UINT32 *Ver)
{
    unsigned I, Count = ScriptCount + (MapGrowOnce ? 1u : 0u);
    ++MapCalls;
    *Key = 7; *DescSize = STRIDE; *Ver = 1;
    if (!Map || *Size < (UINTN)Count * STRIDE) { *Size = (UINTN)Count * STRIDE; return EFI_BUFFER_TOO_SMALL; }
    if (MapGrowOnce == 1u) {
        /* The allocation of the caller's buffer added map entries: the fetch
           with the (slack-padded) buffer must still be refused once. */
        MapGrowOnce = 2u; *Size = (UINTN)(ScriptCount + 64u) * STRIDE;
        return EFI_BUFFER_TOO_SMALL;
    }
    for (I = 0; I < ScriptCount; ++I) {
        EFI_MEMORY_DESCRIPTOR *D = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + (size_t)I * STRIDE);
        memset(D, 0xAA, STRIDE);
        D->Type = Script[I].Type; D->PhysicalStart = Script[I].Start; D->VirtualStart = 0;
        D->NumberOfPages = Script[I].Pages; D->Attribute = Script[I].Attr;
    }
    *Size = (UINTN)ScriptCount * STRIDE;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI FakeExit(EFI_HANDLE Handle, UINTN Key)
{
    if (!Handle || Key != 7u) return EFI_INVALID_PARAMETER;
    ++ExitCalls;
    return EFI_SUCCESS;
}

static EFI_SYSTEM_TABLE St; static EFI_BOOT_SERVICES Bs; static EFI_RUNTIME_SERVICES Rt;
static RC95LDR_UEFI_IMAGE_CONTEXT Image;
static void InitFirmware(void)
{
    memset(&St, 0, sizeof(St)); memset(&Bs, 0, sizeof(Bs)); memset(&Rt, 0, sizeof(Rt)); memset(PageBusy, 0, sizeof(PageBusy));
    NextPage = 0; FailPages = 0; MapCalls = 0; MapGrowOnce = 0;
    St.BootServices = &Bs; St.RuntimeServices = &Rt;
    Bs.AllocatePages = FakeAllocPages; Bs.FreePages = FakeFreePages; Bs.AllocatePool = FakeAllocPool;
    Bs.FreePool = FakeFreePool; Bs.GetMemoryMap = FakeGetMap;
    memset(&Image, 0, sizeof(Image));
    Image.StructureSize = sizeof(Image); Image.Version = RC95LDR_UEFI_ENTRY_VERSION;
    Image.ImageHandle = (EFI_HANDLE)(UINTN)1; Image.SystemTable = &St; Image.BootServices = &Bs;
}

static RC95LDR_UEFI_WINLOAD_PLATFORM_STATE State;
static RC95LDR_WINLOAD_STARTUP Startup;
static RC95LDR_BOOT_CONTEXT Boot;

static void InitStartup(void)
{
    memset(&Startup, 0, sizeof(Startup));
    Startup.StructureSize = sizeof(Startup); Startup.Version = RC95LDR_STARTUP_ABI_VERSION;
    Startup.Firmware = Rc95LdrFirmwareUefi; Startup.BootContext = &Boot;
}

/* Exercise the final-map boundary without executing privileged operations.
 * The mock preflight allows exactly the requested number of checks; the
 * real generic handoff validator and final EFI map/exit code are used. */
static int TestFinalMapHandoff(void)
{
    static RC95LDR_KERNEL_HANDOFF_CONTEXT H;
    static RC95LDR_RC95_NATIVE_LOADER_BLOCK Block;
    static RC95LDR_RC95_CONFIG_NODE Root;
    static union { uint64_t Align; uint8_t Bytes[STRIDE * 2u]; } Map;
    unsigned Pass;

    for (Pass = 0; Pass < 2; ++Pass) {
        int Outcome;
        memset(&H, 0, sizeof(H));
        memset(&Block, 0, sizeof(Block));
        memset(&Root, 0, sizeof(Root));
        Block.Signature = RC95LDR_RC95_LOADER_BLOCK_SIGNATURE;
        Block.AbiVersion = RC95LDR_RC95_LOADER_BLOCK_VERSION;
        Block.Size = sizeof(Block);
        Block.ConfigurationRoot = (uintptr_t)&Root;
        H.Signature = RC95LDR_HANDOFF_SIGNATURE;
        H.StructureSize = sizeof(H);
        H.Version = RC95LDR_HANDOFF_VERSION;
        H.OsFamily = Rc95LdrOsRc95;
        H.Architecture = Rc95LdrNtArchAmd64;
        H.Firmware = Rc95LdrFirmwareUefi;
        H.KernelBase = 0x100000u;
        H.KernelEntry = 0x101000u;
        H.KernelSize = 0x10000u;
        H.HalBase = 0x200000u;
        H.LoaderBlockAddress = (uintptr_t)&Block;
        H.LoaderBlockSize = sizeof(Block);
        H.MemoryRangeCount = 1;
        H.ConfigurationRoot = (uintptr_t)&Root;
        H.NlsData = H.ArcDiskInformation = 0x300000u;
        H.StackBase = 0x400000u;
        H.StackSize = 4096u;
        H.PageTableRoot = 0x500000u;
        H.CpuState = H.ArchitectureState = 0x600000u;
        H.RegisterFrameAddress = 0x700000u;
        H.RegisterFrameSize = sizeof(RC95LDR_AMD64_REGISTER_FRAME);
        H.ProcessorControl.Rc95Amd64.Signature = RC95LDR_RC95_PROCESSOR_STATE_SIGNATURE;
        H.ProcessorControl.Rc95Amd64.PerCpuDataAddress = 0x800000u;
        H.ProcessorControl.Rc95Amd64.PerCpuDataSize = 4096u;
        H.ProcessorControl.Rc95Amd64.SchedulerStateAddress = 0x801000u;
        H.ProcessorControl.Rc95Amd64.SchedulerStateSize = 4096u;
        H.CompletedRequirements = H.RequiredRequirements = RC95LDR_HANDOFF_RC95_REQUIRED;

        St.Hdr.Signature = EFI_SYSTEM_TABLE_SIGNATURE;
        St.Hdr.HeaderSize = sizeof(St);
        Bs.Hdr.Signature = EFI_BOOT_SERVICES_SIGNATURE;
        Bs.Hdr.HeaderSize = sizeof(Bs);
        Bs.ExitBootServices = FakeExit;
        Script[0].Type = EfiConventionalMemory;
        Script[0].Start = 0x100000u;
        Script[0].Pages = 256;
        Script[0].Attr = 0;
        ScriptCount = 1;
        ExitCalls = PreflightCalls = InterruptMasks = 0;
        AcceptPreflightCalls = Pass ? 2u : 1u;
        CaptureTransfer = 1;
        Outcome = setjmp(TransferJump);
        if (!Outcome) {
            (void)Rc95LdrUefiAmd64ExitBootServicesAndTransfer(
                &Image, &H, Map.Bytes, sizeof(Map.Bytes));
            CHECK(0 && "handoff unexpectedly returned");
        }
        CaptureTransfer = 0;
        /* Pass 0 rejects the refreshed mapping; pass 1 has an unavailable
           runtime map and must still attempt the kernel transfer. */
        CHECK(Outcome == (Pass ? 2 : 1));
        CHECK(ExitCalls == 1 && InterruptMasks == 1 && PreflightCalls == 2);
        CHECK(H.FirmwareMemoryMapSize == STRIDE &&
              Block.FirmwareMapSize == STRIDE &&
              Block.FirmwareMapDescriptorSize == STRIDE);
        CHECK(!(Block.Flags & RC95LDR_RC95_LOADER_BLOCK_AMD64_EFI_RUNTIME));
    }
    AcceptPreflightCalls = 0;
    PreflightCalls = 0;
    Bs.ExitBootServices = NULL;
    ScriptCount = 0;
    return 0;
}

int main(void)
{
    const RC95LDR_WINLOAD_PLATFORM *P;
    uint64_t A = 0, B = 0, C = 0;
    RC95LDR_WINLOAD_MEMORY_RANGE Ranges[8];
    size_t Count = 99;
    unsigned I;

    /* Low memory, like identity-mapped firmware memory: the host UEFI compat
     * headers make UINTN 32 bits, which must stay lossless for the handoff code. */
    Arena = (uint8_t *)mmap(NULL, (size_t)ARENA_PAGES * 4096u, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(Arena != (uint8_t *)MAP_FAILED && (uint64_t)(uintptr_t)Arena + (uint64_t)ARENA_PAGES * 4096u <= 0x100000000ull);

    /* ---- kind mapping ------------------------------------------------------ */
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiConventionalMemory) == Rc95LdrFirmwareMemoryAvailable);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiLoaderData) == Rc95LdrFirmwareMemoryLoaderTemporary);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiBootServicesData) == Rc95LdrFirmwareMemoryLoaderTemporary);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiRuntimeServicesCode) == Rc95LdrFirmwareMemoryRuntime);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiACPIReclaimMemory) == Rc95LdrFirmwareMemoryAcpiReclaim);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiACPIMemoryNVS) == Rc95LdrFirmwareMemoryAcpiNvs);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiUnusableMemory) == Rc95LdrFirmwareMemoryUnusable);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(EfiMemoryMappedIO) == Rc95LdrFirmwareMemoryReserved);
    CHECK(Rc95LdrUefiFirmwareMemoryKind(0x7fffffffu) == Rc95LdrFirmwareMemoryReserved);

    /* ---- prepare: wiring and refusals --------------------------------------- */
    InitFirmware(); InitStartup();
    CHECK(Rc95LdrUefiWinloadPlatformPrepare(NULL, &Image, NULL, &Startup) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, NULL, NULL, &Startup) == Rc95LdrInvalidParameter);
    { RC95LDR_WINLOAD_STARTUP Bad = Startup; Bad.Firmware = Rc95LdrFirmwareBios;
      CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, &Image, NULL, &Bad) == Rc95LdrInvalidParameter); }
    { RC95LDR_UEFI_IMAGE_CONTEXT NoRt = Image; EFI_SYSTEM_TABLE T = St; T.RuntimeServices = NULL; NoRt.SystemTable = &T;
      CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, &NoRt, NULL, &Startup) == Rc95LdrInvalidParameter); }
    CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, &Image, NULL, &Startup) == Rc95LdrSuccess);
    P = Startup.Platform;
    CHECK(P == &State.Platform && Startup.Context == &State && Startup.FirmwareHandoffContext == &State.Handoff);
    CHECK(P->StructureSize == sizeof(*P) && P->Version == RC95LDR_WINLOAD_ABI_VERSION && P->Context == &State);
    CHECK(P->AllocatePages && P->FreePages && P->ValidateAllocationExtent && P->GetMemoryMap);
    CHECK(P->BuildNativePreparation && P->ReleaseNativePreparation);
    CHECK(P->NativeAllocationSet == &State.AllocationSet);
    CHECK(P->FirmwareSystemTable == (uint64_t)(uintptr_t)&St);
    CHECK(P->FirmwareRuntimeServices == (uint64_t)(uintptr_t)&Rt);
    CHECK(P->ExitFirmwareAndValidatedHandoff && P->ExitFirmwareContext == &State.Handoff);
    /* WINLOAD's request validation needs these to exist; they grant no ambient access. */
    { RC95LDR_WINLOAD_FILE F; uint8_t Buf[4]; memset(&F, 0xAA, sizeof(F));
      CHECK(P->OpenFile && P->ReadFileAt && P->CloseFile);
      CHECK(P->OpenFile(P->Context, (const uint16_t *)L"x", &F) == Rc95LdrUnsupported && !F.FileContext && !F.FileSize);
      CHECK(P->ReadFileAt(P->Context, &F, 0, Buf, sizeof(Buf)) == Rc95LdrUnsupported);
      P->CloseFile(P->Context, &F); P->CloseFile(P->Context, NULL); }
    CHECK(BusyPages() == RC95LDR_UEFI_AMD64_MEMORY_MAP_CAPACITY / 4096u); /* the handoff's map buffer */

    /* An active PML5 or invalid inactive PML4 must never reach GetMemoryMap
       or ExitBootServices. The firmware remains available for diagnostics. */
    {
        RC95LDR_KERNEL_HANDOFF_CONTEXT H;
        unsigned Calls = MapCalls;
        memset(&H, 0, sizeof(H));
        H.Architecture = Rc95LdrNtArchAmd64;
        H.Firmware = Rc95LdrFirmwareUefi;
        MockCr4 = UINT64_C(1) << 12;
        CHECK(Rc95LdrUefiAmd64ExitBootServicesAndTransfer(&Image, &H,
            State.Handoff.MemoryMapBuffer, State.Handoff.MemoryMapCapacity) == EFI_UNSUPPORTED);
        CHECK(MapCalls == Calls && PreflightCalls == 0);
        MockCr4 = 0;
        CHECK(Rc95LdrUefiAmd64ExitBootServicesAndTransfer(&Image, &H,
            State.Handoff.MemoryMapBuffer, State.Handoff.MemoryMapCapacity) == EFI_INVALID_PARAMETER);
        CHECK(MapCalls == Calls && PreflightCalls == 1);
    }


    CHECK(TestFinalMapHandoff() == 0);

    /* native preparation fails closed and touches nothing */
    CHECK(P->BuildNativePreparation(P->Context, NULL, 0, 0, 0, 0, 0, NULL) == Rc95LdrUnsupported);

    /* ---- allocator + ledger ---------------------------------------------------- */
    {
        unsigned Before = BusyPages();
        CHECK(P->AllocatePages(P->Context, 0, 4096, &A) == Rc95LdrInvalidParameter && A == 0);
        CHECK(P->SetAllocationTransaction && P->AttestAllocationTransaction);
        CHECK(P->SetAllocationTransaction(P->Context, 17) == Rc95LdrSuccess);
        CHECK(P->SetAllocationTransaction(P->Context, 18) != Rc95LdrSuccess);
        CHECK(P->AllocatePages(P->Context, 5000, 4096, &A) == Rc95LdrSuccess);
        CHECK(P->SetAllocationTransaction(P->Context, 0) == Rc95LdrSuccess);
        CHECK(P->AttestAllocationTransaction(P->Context, 17, A, 8192) == Rc95LdrSuccess);
        CHECK(P->AttestAllocationTransaction(P->Context, 18, A, 8192) != Rc95LdrSuccess);
        CHECK(P->AttestAllocationTransaction(P->Context, 17, A + 4096, 4096) != Rc95LdrSuccess);
        CHECK(A && !(A & 4095u));
        CHECK(P->AllocatePages(P->Context, 4096, 0x10000, &B) == Rc95LdrSuccess && !(B & 0xffffu)); /* 64 KiB aligned */
        CHECK(P->AllocatePages(P->Context, 4096, 3000, &C) == Rc95LdrInvalidParameter);   /* not a power of two */
        CHECK(P->AllocatePages(P->Context, 4096, 2048, &C) == Rc95LdrInvalidParameter);   /* below page size */
        CHECK(P->AllocatePages(P->Context, UINT64_MAX - 100, 4096, &C) != Rc95LdrSuccess);
        CHECK(BusyPages() > Before);

        /* extent attestation: only real, identity-mapped, contained extents */
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 5000, 8192) == Rc95LdrSuccess);
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 8192, 8192) == Rc95LdrSuccess);
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 100, 8193) == Rc95LdrNotFound);          /* spills past the allocation */
        CHECK(P->ValidateAllocationExtent(P->Context, A + 4096, A + 4096, 100, 4096) == Rc95LdrSuccess); /* interior page */
        CHECK(P->ValidateAllocationExtent(P->Context, A, A + 4096, 100, 4096) == Rc95LdrInvalidParameter); /* virtual != physical */
        CHECK(P->ValidateAllocationExtent(P->Context, A + 1, A + 1, 100, 4096) == Rc95LdrInvalidParameter); /* unaligned */
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 9000, 8192) == Rc95LdrInvalidParameter);   /* image larger than allocation */
        CHECK(P->ValidateAllocationExtent(P->Context, 0x1000, 0x1000, 100, 4096) == Rc95LdrNotFound);   /* fabricated */
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 0, 4096) == Rc95LdrInvalidParameter);
        CHECK(P->ValidateAllocationExtent(P->Context, UINT64_MAX - 4095u, UINT64_MAX - 4095u, 1, 8192) == Rc95LdrInvalidParameter);

        /* free requires the exact (base, size) pair and removes attestation */
        P->FreePages(P->Context, A, 4096);                     /* wrong size: ignored */
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 100, 4096) == Rc95LdrSuccess);
        P->FreePages(P->Context, A, 5000);
        CHECK(P->AttestAllocationTransaction(P->Context, 17, A, 8192) != Rc95LdrSuccess);
        CHECK(P->ValidateAllocationExtent(P->Context, A, A, 100, 4096) == Rc95LdrNotFound);
        P->FreePages(P->Context, A, 5000);                     /* double free is harmless */

        /* exhaustion maps to OutOfMemory without leaking a ledger slot */
        FailPages = 1;
        CHECK(P->AllocatePages(P->Context, 4096, 4096, &C) == Rc95LdrOutOfMemory && C == 0);
        FailPages = 0;
        for (I = 0; I < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS; ++I) {
            RC95LDR_STATUS S = P->AllocatePages(P->Context, 4096, 4096, &C);
            if (S != Rc95LdrSuccess) { CHECK(S == Rc95LdrOutOfMemory); break; }
        }
        CHECK(I < RC95LDR_UEFI_PLATFORM_MAX_ALLOCATIONS); /* ledger capacity (or arena) is enforced */
    }

    /* ---- memory map conversion ------------------------------------------------------ */
    ScriptCount = 0;
    Script[ScriptCount++] = (MapEntry){ EfiConventionalMemory, 0x100000, 16, 0xf };
    Script[ScriptCount++] = (MapEntry){ EfiConventionalMemory, 0x110000, 16, 0xf };   /* adjacent, same kind+attr: coalesced */
    Script[ScriptCount++] = (MapEntry){ EfiConventionalMemory, 0x120000, 16, 0x3 };   /* adjacent, different attr */
    Script[ScriptCount++] = (MapEntry){ EfiBootServicesData, 0x200000, 4, 0xf };
    Script[ScriptCount++] = (MapEntry){ EfiRuntimeServicesCode, 0x300000, 2, 0x8000000000000000ull | 0xf };
    Script[ScriptCount++] = (MapEntry){ EfiMemoryMappedIO, 0xfee00000, 1, 0 };
    CHECK(P->GetMemoryMap(P->Context, Ranges, 8, &Count) == Rc95LdrSuccess && Count == 5);
    CHECK(Ranges[0].Base == 0x100000 && Ranges[0].Length == 32u * 4096u && Ranges[0].Type == Rc95LdrFirmwareMemoryAvailable);
    CHECK(Ranges[1].Base == 0x120000 && Ranges[1].Length == 16u * 4096u && Ranges[1].Attributes == 3u);
    CHECK(Ranges[2].Type == Rc95LdrFirmwareMemoryLoaderTemporary && Ranges[2].Length == 4u * 4096u);
    CHECK(Ranges[3].Type == Rc95LdrFirmwareMemoryRuntime && Ranges[3].Attributes == 0xfu); /* attributes narrowed to 32 bits */
    CHECK(Ranges[4].Base == 0xfee00000u && Ranges[4].Type == Rc95LdrFirmwareMemoryReserved);
    CHECK(PoolOutstanding == 0);                                  /* scratch pool always freed */
    /* too small: nothing partially trusted, and the needed count is reported */
    CHECK(P->GetMemoryMap(P->Context, Ranges, 2, &Count) == Rc95LdrBufferTooSmall && Count == 5);
    CHECK(PoolOutstanding == 0);
    /* the map grows between sizing and fetching: retried, not truncated */
    MapGrowOnce = 1; MapCalls = 0;
    CHECK(P->GetMemoryMap(P->Context, Ranges, 8, &Count) == Rc95LdrSuccess && Count == 5 && MapCalls >= 3);
    MapGrowOnce = 0;
    /* malformed descriptors are corruption, not silently skipped */
    Script[0].Pages = 0;
    CHECK(P->GetMemoryMap(P->Context, Ranges, 8, &Count) == Rc95LdrCorruptData && PoolOutstanding == 0);
    Script[0].Pages = 16; Script[0].Start = 0x100001;
    CHECK(P->GetMemoryMap(P->Context, Ranges, 8, &Count) == Rc95LdrCorruptData);
    Script[0].Start = 0x100000; Script[1].Pages = ~0ull / 2;
    CHECK(P->GetMemoryMap(P->Context, Ranges, 8, &Count) == Rc95LdrCorruptData && PoolOutstanding == 0);

    /* ---- request construction ------------------------------------------------------ */
    {
        static RC95LDR_WINDOWS_INSTALLATION Inst;
        RC95LDR_UEFI_WINLOAD_FLOW_CONTEXT Flow;
        RC95LDR_WINLOAD_REQUEST Req;
        const char *Root = "\\Windows";
        memset(&Inst, 0, sizeof(Inst)); memset(&Flow, 0, sizeof(Flow));
        for (I = 0; Root[I]; ++I) Inst.SystemRootUtf16[I] = (uint16_t)Root[I];
        Inst.SystemRootCharacters = I;
        Flow.CallerContext = Startup.Context; Flow.SelectedInstallation = &Inst;
        CHECK(Startup.BuildBootRequest == NULL); /* the config binds these, not Prepare */
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrSuccess);
        CHECK(Req.StructureSize == sizeof(Req) && Req.Version == RC95LDR_WINLOAD_ABI_VERSION);
        CHECK(Req.OsFamily == Rc95LdrOsRc95 && Req.Firmware == Rc95LdrFirmwareUefi);
        CHECK(Req.BootEntryKind == Rc95LdrEntryRc95Winload && Req.ResumePolicy == Rc95LdrResumeInspectOnly);
        CHECK(Req.OsMajorVersion == 0 && Req.OsMinorVersion == 0 && Req.OsBuildNumber == 0);
        CHECK(Req.SystemRoot == Inst.SystemRootUtf16);
        { static const char *Want[4] = { "\\Windows\\System32\\ntoskrnl.exe", "\\Windows\\System32\\hal.dll",
              "\\Windows\\System32\\drivers", "\\Windows\\System32\\Config\\SYSTEM" };
          const uint16_t *Got[4] = { Req.KernelPath, Req.HalPath, Req.BootDriverDirectory, Req.SystemHivePath };
          unsigned K;
          for (K = 0; K < 4; ++K) { unsigned J = 0; while (Want[K][J] && Got[K][J] == (uint16_t)Want[K][J]) ++J; CHECK(!Want[K][J] && !Got[K][J]); } }
        Rc95LdrUefiReleaseRc95BootRequest(&Flow, &Req);
        CHECK(Req.StructureSize == 0 && Req.KernelPath == NULL);
        /* refusals */
        Flow.SelectedInstallation = NULL;
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrInvalidParameter);
        Flow.SelectedInstallation = &Inst; Flow.CallerContext = NULL;
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrInvalidParameter);
        Flow.CallerContext = Startup.Context; Inst.SystemRootCharacters = 0;
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrInvalidImage);
        Inst.SystemRootCharacters = 3; /* shorter than the NUL-terminated string: inconsistent */
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrInvalidImage);
        Inst.SystemRootCharacters = RC95LDR_MAX_SYSTEM_ROOT_CHARS;
        CHECK(Rc95LdrUefiBuildRc95BootRequest(&Flow, &Req) == Rc95LdrInvalidImage);
    }

    /* ---- physical memory ops ----------------------------------------------------------- */
    {
        RC95LDR_PHYSMEM_OPS *M = &State.PhysicalMemory;
        void *Token = NULL, *Map = NULL; uint64_t Phys = 0; size_t Len = 0; unsigned Busy;
        CHECK(M->StructureSize == sizeof(*M) && M->AbiVersion == RC95LDR_PHYSMEM_ABI_VERSION && M->Context == &State);
        Busy = BusyPages();
        memset(Arena + (size_t)NextPage * 4096u, 0x5a, 4096u * 2u);
        CHECK(M->AllocatePages(M->Context, 2, 1, RC95LDR_PHYSMEM_ALLOC_ZERO, &Token, &Phys) == Rc95LdrSuccess);
        CHECK(Token && Phys == (uint64_t)(uintptr_t)Token && BusyPages() == Busy + 2u);
        CHECK(M->MapWritable(M->Context, Token, Phys, 2, 0, &Map, &Len) == Rc95LdrSuccess && Map == Token && Len == 8192u);
        for (I = 0; I < 8192u; ++I) CHECK(((uint8_t *)Map)[I] == 0);              /* ZERO honoured */
        CHECK(M->MapWritable(M->Context, Token, Phys + 4096, 2, 0, &Map, &Len) == Rc95LdrInvalidParameter && !Map);
        { void *Bad = (void *)1; uint64_t BadPhys = 5; /* failures must clear the outputs */
          CHECK(M->AllocatePages(M->Context, 1, 16, 0, &Bad, &BadPhys) == Rc95LdrUnsupported && !Bad && !BadPhys);
          CHECK(M->AllocatePages(M->Context, 0, 1, 0, &Bad, &BadPhys) == Rc95LdrInvalidParameter && !Bad); }
        M->Unmap(M->Context, Token, Map, Len);
        { void *T2 = NULL; uint64_t P2 = 0; /* the first allocation is still the one to release */
          CHECK(M->AllocatePages(M->Context, 1, 0, 0, &T2, &P2) == Rc95LdrSuccess);
          M->ReleasePages(M->Context, T2, P2 + 4096, 1);               /* mismatched token/base: ignored */
          CHECK(BusyPages() == Busy + 3u);
          M->ReleasePages(M->Context, T2, P2, 1);
          CHECK(BusyPages() == Busy + 2u); }
        M->ReleasePages(M->Context, Token, Phys, 2);
        CHECK(BusyPages() == Busy);
    }

    {
        RC95LDR_PHYSMEM_ALLOCATION Failed;
        unsigned Busy = BusyPages();
        memset(&Failed, 0, sizeof(Failed));
        FailPages = 1;
        CHECK(Rc95LdrPhysMemAllocate(&State.PhysicalMemory, 1, 1, 0,
            RC95LDR_PHYSMEM_MAP_WRITABLE, &Failed) == Rc95LdrOutOfMemory);
        CHECK(!Failed.AllocationToken && BusyPages() == Busy);
        Rc95LdrPhysMemRelease(&State.PhysicalMemory, &Failed);
        CHECK(BusyPages() == Busy);
        FailPages = 0;
    }

    /* ---- release returns every page and detaches the handoff ----------------------------- */
    /* (a fresh platform: the exhaustion test above deliberately filled the first ledger) */
    Rc95LdrUefiWinloadPlatformRelease(&State, &Startup);
    CHECK(BusyPages() == 0);
    InitFirmware(); InitStartup();
    CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, &Image, NULL, &Startup) == Rc95LdrSuccess);
    P = Startup.Platform;
    CHECK(P->AllocatePages(P->Context, 8192, 4096, &A) == Rc95LdrSuccess);
    CHECK(P->AllocatePages(P->Context, 4096, 0x4000, &B) == Rc95LdrSuccess);
    CHECK(BusyPages() > RC95LDR_UEFI_AMD64_MEMORY_MAP_CAPACITY / 4096u + 2u);
    Rc95LdrUefiWinloadPlatformRelease(&State, &Startup);
    CHECK(Startup.FirmwareHandoffContext == NULL);
    CHECK(P->AllocatePages(P->Context, 4096, 4096, &A) == Rc95LdrInvalidParameter); /* no longer usable */
    /* every page the platform ever took is back (arena fully free apart from nothing) */
    CHECK(BusyPages() == 0);
    Rc95LdrUefiWinloadPlatformRelease(&State, &Startup);   /* idempotent */
    Rc95LdrUefiWinloadPlatformRelease(NULL, NULL);

    /* a failed prepare leaves the state unusable and frees what it took */
    InitFirmware(); InitStartup(); FailPages = 1;
    CHECK(Rc95LdrUefiWinloadPlatformPrepare(&State, &Image, NULL, &Startup) == Rc95LdrOutOfMemory);
    CHECK(Startup.FirmwareHandoffContext == NULL && State.Prepared == 0 && BusyPages() == 0);

    munmap(Arena, (size_t)ARENA_PAGES * 4096u);
    puts("uefi winload platform tests passed");
    return 0;
}
