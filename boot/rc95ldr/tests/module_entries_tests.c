/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    WINLOAD and VENEER module entry tests (firmware-neutral bodies)
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldrwinloadmodule.h"
#include "veneer_module.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "module entry test failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

/* ---- shared fakes ----------------------------------------------------- */
static char Console[1024];
#define ABI RC95LDR_MODULE_ABI

static RC95LDR_STATUS ABI FakeWrite(void *C, const char *T) { (void)C; strncat(Console, T, sizeof(Console) - strlen(Console) - 1u); return Rc95LdrSuccess; }
static RC95LDR_STATUS ABI FakeKey(void *C, uint32_t *K) { (void)C; *K = 0; return Rc95LdrSuccess; }

/* Two block devices: #0 holds a Btrfs superblock at 64 KiB, #1 is blank. */
#define DISK_BLOCKS 2048u
static uint8_t Disk0[DISK_BLOCKS * 512u], Disk1[DISK_BLOCKS * 512u];
static unsigned BlockWrites, ReadCalls;
static RC95LDR_STATUS ABI FakeCount(void *C, uint32_t *N) { (void)C; *N = 2; return Rc95LdrSuccess; }
static RC95LDR_STATUS ABI FakeInfo(void *C, uint32_t I, RC95LDR_APP_BLOCK_DEVICE_INFO *D)
{
    (void)C;
    if (I > 1) return Rc95LdrNotFound;
    memset(D, 0, sizeof(*D));
    D->StructureSize = sizeof(*D); D->Version = RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION;
    D->BlockCount = DISK_BLOCKS; D->BlockSize = 512u; D->DeviceId = I + 1u;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS ABI FakeRead(void *C, uint32_t I, uint64_t Lba, uint32_t N, void *B, size_t L)
{
    const uint8_t *Src = I == 0 ? Disk0 : Disk1;
    (void)C; ++ReadCalls;
    if (I > 1 || Lba > DISK_BLOCKS || N > DISK_BLOCKS - Lba || L != (size_t)N * 512u) return Rc95LdrOutOfBounds;
    memcpy(B, Src + Lba * 512u, L);
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS ABI FakeWriteBlocks(void *C, uint32_t I, uint64_t Lba, uint32_t N, const void *B, size_t L)
{ (void)C; (void)I; (void)Lba; (void)N; (void)B; (void)L; ++BlockWrites; return Rc95LdrIoError; }
static RC95LDR_STATUS ABI FakeFlush(void *C, uint32_t I) { (void)C; (void)I; ++BlockWrites; return Rc95LdrIoError; }

static void P16(uint8_t *P, uint16_t V) { P[0] = (uint8_t)V; P[1] = (uint8_t)(V >> 8); }
static void P32(uint8_t *P, uint32_t V) { P16(P, (uint16_t)V); P16(P + 2, (uint16_t)(V >> 16)); }
static void P64(uint8_t *P, uint64_t V) { P32(P, (uint32_t)V); P32(P + 4, (uint32_t)(V >> 32)); }
static void MakeSuperblock(uint8_t *S, uint64_t Bytenr)
{
    memset(S, 0, 4096);
    P64(S + 48, Bytenr); P64(S + 64, RC95LDR_BTRFS_MAGIC); P64(S + 72, 1);
    P64(S + 80, 0x20000); P64(S + 88, 0x30000); P64(S + 112, 512u * 1024u);
    P64(S + 120, 4096); P64(S + 128, 6); P64(S + 136, 1); P64(S + 0x32bu, 256);
    P64(S + 201, 1); P64(S + 241, 512u * 1024u); P64(S + 249, 4096); P32(S + 265, 4096);
    P32(S + 144, 4096); P32(S + 148, 16384); P32(S + 152, 16384); P32(S + 156, 4096);
    P32(S + 160, 97); S[0x32bu + 8] = 0xe4;
    P64(S + 0x32bu + 9, 4096); P64(S + 0x32bu + 17, 4096); P64(S + 0x32bu + 17 + 16, 4096);
    P64(S + 0x32bu + 17 + 24, 2); P32(S + 0x32bu + 17 + 40, 4096);
    P16(S + 0x32bu + 17 + 44, 1); P64(S + 0x32bu + 17 + 48, 1);
    P16(S + 196, RC95LDR_BTRFS_CSUM_CRC32C);
    P32(S, Rc95LdrVeneerCrc32c(S + 32, 4064));
}

static void FillAppServices(RC95LDR_APP_SERVICES *S, size_t Size, uint32_t Firmware, uint32_t Arch)
{
    memset(S, 0, Size);
    S->Signature = RC95LDR_APP_SERVICES_SIGNATURE; S->StructureSize = (uint32_t)Size;
    S->Version = RC95LDR_APP_SERVICES_VERSION; S->Firmware = Firmware; S->Architecture = Arch;
    S->Capabilities = RC95LDR_APP_CAPABILITIES; /* parent offers writes; the module must never use them */
    S->WriteConsole = FakeWrite; S->ReadKey = FakeKey;
    S->GetBlockDeviceCount = FakeCount; S->GetBlockDeviceInfo = FakeInfo;
    S->ReadBlocks = FakeRead; S->WriteBlocks = FakeWriteBlocks; S->FlushBlocks = FakeFlush;
}

static void FillHandoff(RC95LDR_MODULE_HANDOFF_V2 *H, uint32_t Kind, uint32_t Firmware, uint32_t Arch,
                        const void *App, size_t AppSize)
{
    memset(H, 0, sizeof(*H));
    H->V1.Signature = RC95LDR_MODULE_SIGNATURE; H->V1.StructureSize = sizeof(*H);
    H->V1.Version = RC95LDR_MODULE_HANDOFF_V2_VERSION; H->V1.ModuleKind = Kind;
    H->V1.Firmware = Firmware; H->V1.Architecture = Arch;
    H->V1.ImageBase = 0x100000u; H->V1.ImageSize = 0x1000u; H->V1.EntryPoint = 0x100100u;
    H->ApplicationServices = (uint64_t)(uintptr_t)App;
    H->ApplicationServicesSize = (uint32_t)AppSize;
}

/* ---- WINLOAD ---------------------------------------------------------- */
static const RC95LDR_WINLOAD_STARTUP *SeenStartup;
static RC95LDR_WINLOAD_RESULT *SeenResult;
static unsigned RunCalls;
static RC95LDR_STATUS FakeRun(const RC95LDR_WINLOAD_STARTUP *S, RC95LDR_WINLOAD_RESULT *R)
{ ++RunCalls; SeenStartup = S; SeenResult = R; return (RC95LDR_STATUS)0x777; }

static int WinloadTests(void)
{
    static RC95LDR_WINLOAD_APP_SERVICES Svc;
    static RC95LDR_WINLOAD_STARTUP Startup;
    static RC95LDR_WINLOAD_RESULT Result;
    RC95LDR_MODULE_HANDOFF_V2 H;
    RC95LDR_MODULE_HANDOFF_V2 Bad;

    FillAppServices(&Svc.Base, sizeof(Svc), Rc95LdrModuleBios, Rc95LdrModuleI386);
    Svc.ExtSignature = RC95LDR_WINLOAD_MODULE_EXT_SIGNATURE; Svc.ExtVersion = RC95LDR_WINLOAD_MODULE_EXT_VERSION;
    Svc.Startup = &Startup; Svc.Result = &Result;
    memset(&Startup, 0, sizeof(Startup));
    Startup.StructureSize = sizeof(Startup); Startup.Firmware = Rc95LdrFirmwareBios;
    FillHandoff(&H, Rc95LdrModuleWinload, Rc95LdrModuleBios, Rc95LdrModuleI386, &Svc, sizeof(Svc));

    /* happy path: exact pointers reach Run, its status is returned */
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == (RC95LDR_STATUS)0x777);
    CHECK(RunCalls == 1 && SeenStartup == &Startup && SeenResult == &Result);

    /* every rejection must leave Run uncalled */
    RunCalls = 0;
    CHECK(Rc95LdrWinloadModuleRun(NULL, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, NULL) == Rc95LdrInvalidParameter);
    /* V1 handoff: no payload */
    Bad = H; Bad.V1.Version = RC95LDR_MODULE_HANDOFF_VERSION; Bad.V1.StructureSize = sizeof(RC95LDR_MODULE_HANDOFF);
    CHECK(Rc95LdrWinloadModuleRun(&Bad.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    /* wrong kind (a veneer handoff must never start WINLOAD) */
    Bad = H; Bad.V1.ModuleKind = Rc95LdrModuleVeneer;
    CHECK(Rc95LdrWinloadModuleRun(&Bad.V1, Rc95LdrModuleBios, FakeRun) != Rc95LdrSuccess && RunCalls == 0);
    /* firmware mismatch between handoff and image */
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleUefi, FakeRun) != (RC95LDR_STATUS)0x777 && RunCalls == 0);
    /* unsupported architecture */
    Bad = H; Bad.V1.Architecture = 99;
    CHECK(Rc95LdrWinloadModuleRun(&Bad.V1, Rc95LdrModuleBios, FakeRun) != (RC95LDR_STATUS)0x777 && RunCalls == 0);
    /* app services too small for the extension */
    Bad = H; Bad.ApplicationServicesSize = sizeof(RC95LDR_APP_SERVICES);
    CHECK(Rc95LdrWinloadModuleRun(&Bad.V1, Rc95LdrModuleBios, FakeRun) != (RC95LDR_STATUS)0x777 && RunCalls == 0);
    /* extension signature / version / null pointers */
    Svc.ExtSignature ^= 1u;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    Svc.ExtSignature ^= 1u; Svc.ExtVersion = 2;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    Svc.ExtVersion = RC95LDR_WINLOAD_MODULE_EXT_VERSION; Svc.Startup = NULL;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    Svc.Startup = &Startup; Svc.Result = NULL;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    Svc.Result = &Result;
    /* the startup contract must name the same firmware as the image */
    Startup.Firmware = Rc95LdrFirmwareUefi;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    Startup.Firmware = Rc95LdrFirmwareBios; Startup.StructureSize = 4;
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleBios, FakeRun) == Rc95LdrInvalidParameter);
    CHECK(RunCalls == 0);

    /* UEFI flavour accepts the UEFI pairing */
    Startup.StructureSize = sizeof(Startup); Startup.Firmware = Rc95LdrFirmwareUefi;
    Svc.Base.Firmware = Rc95LdrModuleUefi; Svc.Base.Architecture = Rc95LdrModuleAmd64;
    FillHandoff(&H, Rc95LdrModuleWinload, Rc95LdrModuleUefi, Rc95LdrModuleAmd64, &Svc, sizeof(Svc));
    CHECK(Rc95LdrWinloadModuleRun(&H.V1, Rc95LdrModuleUefi, FakeRun) == (RC95LDR_STATUS)0x777 && RunCalls == 1);
    return 0;
}

/* ---- VENEER ------------------------------------------------------------ */
static int VeneerTests(void)
{
    RC95LDR_APP_SERVICES Svc;
    RC95LDR_MODULE_HANDOFF_V2 H;
    uint32_t Found = 99;

    memset(Disk0, 0, sizeof(Disk0)); memset(Disk1, 0, sizeof(Disk1));
    FillAppServices(&Svc, sizeof(Svc), Rc95LdrModuleBios, Rc95LdrModuleI386);

    /* nothing Btrfs yet */
    Console[0] = 0;
    CHECK(Rc95LdrVeneerModuleRun(&Svc, &Found) == Rc95LdrNotFound && Found == 0 && Console[0] == 0);

    MakeSuperblock(Disk0 + 65536, 65536);
    CHECK(Rc95LdrVeneerModuleRun(&Svc, &Found) == Rc95LdrSuccess && Found == 1);
    CHECK(strstr(Console, "VENEER: device 0: Btrfs, 524288 bytes") != NULL);
    CHECK(strstr(Console, "device 1") == NULL);

    /* through the real entry with a valid handoff */
    Console[0] = 0;
    FillHandoff(&H, Rc95LdrModuleVeneer, Rc95LdrModuleBios, Rc95LdrModuleI386, &Svc, sizeof(Svc));
    CHECK(Rc95VeneerModuleEntry(&H.V1) == Rc95LdrSuccess && strstr(Console, "device 0") != NULL);

    /* the module is strictly read-only */
    CHECK(BlockWrites == 0 && ReadCalls > 0);

    /* rejections */
    CHECK(Rc95VeneerModuleEntry(NULL) == Rc95LdrInvalidParameter);
    { RC95LDR_MODULE_HANDOFF_V2 B = H; B.V1.Version = RC95LDR_MODULE_HANDOFF_VERSION; B.V1.StructureSize = sizeof(RC95LDR_MODULE_HANDOFF);
      CHECK(Rc95VeneerModuleEntry(&B.V1) == Rc95LdrInvalidParameter); }
    { RC95LDR_MODULE_HANDOFF_V2 B = H; B.V1.ModuleKind = Rc95LdrModuleWinload;
      CHECK(Rc95VeneerModuleEntry(&B.V1) != Rc95LdrSuccess); }
    { RC95LDR_MODULE_HANDOFF_V2 B = H; B.ApplicationServices = 0;
      CHECK(Rc95VeneerModuleEntry(&B.V1) != Rc95LdrSuccess); }
    CHECK(Rc95LdrVeneerModuleRun(NULL, &Found) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrVeneerModuleRun(&Svc, NULL) == Rc95LdrInvalidParameter);
    /* a corrupt superblock is not reported as Btrfs */
    Disk0[65536 + 100] ^= 0xff;
    CHECK(Rc95LdrVeneerModuleRun(&Svc, &Found) == Rc95LdrNotFound && Found == 0);
    CHECK(BlockWrites == 0);
    return 0;
}

int main(void)
{
    if (WinloadTests()) return 1;
    if (VeneerTests()) return 1;
    puts("module entry tests passed");
    return 0;
}
