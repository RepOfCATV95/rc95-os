/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    winload.efi / veneer.efi image wrappers, end to end through a fake firmware
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95ldruefientry.h"
#include "rc95ldruefiservices.h"
#include "rc95ldrwinloadmodule.h"
#include "veneer_module.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "uefi module image test failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define ABI RC95LDR_MODULE_ABI

EFI_STATUS EFIAPI Rc95LdrUefiWinloadImageEntry(EFI_HANDLE, EFI_SYSTEM_TABLE *);
EFI_STATUS EFIAPI Rc95LdrUefiVeneerImageEntry(EFI_HANDLE, EFI_SYSTEM_TABLE *);

/* ---- test double for the policy layer (the real one is exercised by the
 * winload tests); records exactly what the module handed it. ------------ */
static const RC95LDR_WINLOAD_STARTUP *DoubleStartup;
static RC95LDR_WINLOAD_RESULT *DoubleResult;
static unsigned DoubleCalls;
RC95LDR_STATUS Rc95LdrUefiWinloadEntry(const RC95LDR_WINLOAD_STARTUP *S, RC95LDR_WINLOAD_RESULT *R)
{ ++DoubleCalls; DoubleStartup = S; DoubleResult = R; return Rc95LdrNotFound; }

/* ---- fake firmware ------------------------------------------------------ */
static EFI_SYSTEM_TABLE SystemTable;
static EFI_BOOT_SERVICES BootServices;
static EFI_LOADED_IMAGE_PROTOCOL ParentImage, ChildImage;
static RC95LDR_EFI_SIMPLE_FILE_SYSTEM_PROTOCOL FileSystem;
static RC95LDR_EFI_FILE_PROTOCOL RootFile;
static EFI_STATUS (EFIAPI *ChildEntry)(EFI_HANDLE, EFI_SYSTEM_TABLE *);
static unsigned StartCalls, UnloadCalls;

static EFI_STATUS EFIAPI FClose(RC95LDR_EFI_FILE_PROTOCOL *F) { (void)F; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI FOpen(RC95LDR_EFI_FILE_PROTOCOL *R, RC95LDR_EFI_FILE_HANDLE *N, CHAR16 *P, UINT64 M, UINT64 A)
{ (void)R; (void)N; (void)P; (void)M; (void)A; return EFI_UNSUPPORTED; }
static EFI_STATUS EFIAPI FInfo(RC95LDR_EFI_FILE_PROTOCOL *F, EFI_GUID *G, UINTN *S, VOID *B)
{ (void)F; (void)G; (void)S; (void)B; return EFI_UNSUPPORTED; }
static EFI_STATUS EFIAPI OpenVolume(RC95LDR_EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *F, RC95LDR_EFI_FILE_HANDLE *R)
{ (void)F; *R = &RootFile; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI OpenProtocol(EFI_HANDLE H, EFI_GUID *P, VOID **I, EFI_HANDLE A, EFI_HANDLE C, UINT32 At)
{ (void)H; (void)P; (void)A; (void)C; (void)At; *I = &FileSystem; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI CloseProtocol(EFI_HANDLE H, EFI_GUID *P, EFI_HANDLE A, EFI_HANDLE C)
{ (void)H; (void)P; (void)A; (void)C; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI AllocPages(EFI_ALLOCATE_TYPE T, EFI_MEMORY_TYPE M, UINTN N, EFI_PHYSICAL_ADDRESS *A)
{ (void)T; (void)M; (void)N; (void)A; return EFI_OUT_OF_RESOURCES; }
static EFI_STATUS EFIAPI FreePagesF(EFI_PHYSICAL_ADDRESS A, UINTN N) { (void)A; (void)N; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI HandleProtocol(EFI_HANDLE H, EFI_GUID *P, VOID **I)
{
    (void)P;
    if (H == (EFI_HANDLE)(UINTN)1) *I = &ParentImage;
    else if (H == (EFI_HANDLE)(UINTN)2) *I = &ChildImage;
    else return EFI_NOT_FOUND;
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI LoadImage(BOOLEAN B, EFI_HANDLE P, EFI_DEVICE_PATH_PROTOCOL *D, VOID *S, UINTN Z, EFI_HANDLE *H)
{ (void)B; (void)P; (void)D; (void)S; (void)Z; *H = (EFI_HANDLE)(UINTN)2; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI StartImage(EFI_HANDLE H, UINTN *Size, CHAR16 **Data)
{
    EFI_STATUS S;
    ++StartCalls;
    S = ChildEntry(H, &SystemTable);   /* firmware transfers control to the image */
    *Size = 0; *Data = NULL;
    return S;
}
static EFI_STATUS EFIAPI UnloadImage(EFI_HANDLE H) { (void)H; ++UnloadCalls; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI FreePoolF(VOID *B) { (void)B; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI LocateBuffer(EFI_LOCATE_SEARCH_TYPE T, EFI_GUID *P, VOID *K, UINTN *C, EFI_HANDLE **B)
{ (void)T; (void)P; (void)K; *C = 0; *B = NULL; return EFI_NOT_FOUND; }

static void InitFirmware(void)
{
    memset(&SystemTable, 0, sizeof(SystemTable)); memset(&BootServices, 0, sizeof(BootServices));
    memset(&ParentImage, 0, sizeof(ParentImage)); memset(&ChildImage, 0, sizeof(ChildImage));
    memset(&FileSystem, 0, sizeof(FileSystem)); memset(&RootFile, 0, sizeof(RootFile));
    SystemTable.Hdr.Signature = EFI_SYSTEM_TABLE_SIGNATURE; SystemTable.Hdr.Revision = EFI_2_31_SYSTEM_TABLE_REVISION;
    SystemTable.Hdr.HeaderSize = sizeof(SystemTable); SystemTable.BootServices = &BootServices;
    BootServices.Hdr.Signature = EFI_BOOT_SERVICES_SIGNATURE; BootServices.Hdr.Revision = EFI_2_31_SYSTEM_TABLE_REVISION;
    BootServices.Hdr.HeaderSize = sizeof(BootServices);
    BootServices.HandleProtocol = HandleProtocol; BootServices.OpenProtocol = OpenProtocol;
    BootServices.CloseProtocol = CloseProtocol; BootServices.AllocatePages = AllocPages;
    BootServices.FreePages = FreePagesF; BootServices.LoadImage = LoadImage;
    BootServices.StartImage = StartImage; BootServices.UnloadImage = UnloadImage;
    BootServices.FreePool = FreePoolF; BootServices.LocateHandleBuffer = LocateBuffer;
    FileSystem.OpenVolume = OpenVolume; RootFile.Open = FOpen; RootFile.Close = FClose; RootFile.GetInfo = FInfo;
    ParentImage.SystemTable = &SystemTable; ParentImage.DeviceHandle = (EFI_HANDLE)(UINTN)3;
    ParentImage.ImageBase = (VOID *)(UINTN)0x100000; ParentImage.ImageSize = 0x20000;
    ChildImage.SystemTable = &SystemTable; ChildImage.DeviceHandle = (EFI_HANDLE)(UINTN)4;
    ChildImage.ImageBase = (VOID *)(UINTN)0x200000; ChildImage.ImageSize = 0x30000;
    StartCalls = UnloadCalls = 0; DoubleCalls = 0;
}

/* ---- parent-side application services ------------------------------------ */
static char Console[512];
#define DISK_BLOCKS 2048u
static uint8_t Disk0[DISK_BLOCKS * 512u];
static unsigned BlockWrites;
static RC95LDR_STATUS ABI AWrite(void *C, const char *T) { (void)C; strncat(Console, T, sizeof(Console) - strlen(Console) - 1u); return Rc95LdrSuccess; }
static RC95LDR_STATUS ABI AKey(void *C, uint32_t *K) { (void)C; *K = 0; return Rc95LdrSuccess; }
static RC95LDR_STATUS ABI ACount(void *C, uint32_t *N) { (void)C; *N = 1; return Rc95LdrSuccess; }
static RC95LDR_STATUS ABI AInfo(void *C, uint32_t I, RC95LDR_APP_BLOCK_DEVICE_INFO *D)
{
    (void)C; if (I) return Rc95LdrNotFound;
    memset(D, 0, sizeof(*D)); D->StructureSize = sizeof(*D); D->Version = RC95LDR_APP_BLOCK_DEVICE_INFO_VERSION;
    D->BlockCount = DISK_BLOCKS; D->BlockSize = 512u; D->DeviceId = 1; return Rc95LdrSuccess;
}
static RC95LDR_STATUS ABI ARead(void *C, uint32_t I, uint64_t Lba, uint32_t N, void *B, size_t L)
{
    (void)C;
    if (I || Lba > DISK_BLOCKS || N > DISK_BLOCKS - Lba || L != (size_t)N * 512u) return Rc95LdrOutOfBounds;
    memcpy(B, Disk0 + Lba * 512u, L); return Rc95LdrSuccess;
}
static RC95LDR_STATUS ABI AWriteBlocks(void *C, uint32_t I, uint64_t Lba, uint32_t N, const void *B, size_t L)
{ (void)C; (void)I; (void)Lba; (void)N; (void)B; (void)L; ++BlockWrites; return Rc95LdrIoError; }
static RC95LDR_STATUS ABI AFlush(void *C, uint32_t I) { (void)C; (void)I; ++BlockWrites; return Rc95LdrIoError; }

static void FillApp(RC95LDR_APP_SERVICES *S, size_t Size, uint32_t Arch)
{
    memset(S, 0, Size);
    S->Signature = RC95LDR_APP_SERVICES_SIGNATURE; S->StructureSize = (uint32_t)Size; S->Version = RC95LDR_APP_SERVICES_VERSION;
    S->Firmware = Rc95LdrModuleUefi; S->Architecture = Arch; S->Capabilities = RC95LDR_APP_CAPABILITIES;
    S->WriteConsole = AWrite; S->ReadKey = AKey; S->GetBlockDeviceCount = ACount; S->GetBlockDeviceInfo = AInfo;
    S->ReadBlocks = ARead; S->WriteBlocks = AWriteBlocks; S->FlushBlocks = AFlush;
}
static void P16(uint8_t *P, uint16_t V) { P[0] = (uint8_t)V; P[1] = (uint8_t)(V >> 8); }
static void P32(uint8_t *P, uint32_t V) { P16(P, (uint16_t)V); P16(P + 2, (uint16_t)(V >> 16)); }
static void P64(uint8_t *P, uint64_t V) { P32(P, (uint32_t)V); P32(P + 4, (uint32_t)(V >> 32)); }
static void MakeSuperblock(uint8_t *S, uint64_t Bytenr)
{
    memset(S, 0, 4096);
    P64(S + 48, Bytenr); P64(S + 64, RC95LDR_BTRFS_MAGIC); P64(S + 72, 1); P64(S + 80, 0x20000); P64(S + 88, 0x30000);
    P64(S + 112, 512u * 1024u); P64(S + 120, 4096); P64(S + 128, 6); P64(S + 136, 1); P64(S + 0x32bu, 256);
    P64(S + 201, 1); P64(S + 209, 512u * 1024u); P64(S + 217, 4096); P32(S + 233, 4096);
    P32(S + 144, 4096); P32(S + 148, 16384); P32(S + 152, 16384); P32(S + 156, 4096); P32(S + 160, 97);
    S[0x32bu + 8] = 0xe4; P64(S + 0x32bu + 9, 4096); P64(S + 0x32bu + 17, 4096); P64(S + 0x32bu + 17 + 16, 4096);
    P64(S + 0x32bu + 17 + 24, 2); P32(S + 0x32bu + 17 + 40, 4096); P16(S + 0x32bu + 17 + 44, 1); P64(S + 0x32bu + 17 + 48, 1);
    P16(S + 196, RC95LDR_BTRFS_CSUM_CRC32C); P32(S, Rc95LdrVeneerCrc32c(S + 32, 4064));
}

int main(void)
{
    RC95LDR_UEFI_IMAGE_CONTEXT Parent;
    EFI_DEVICE_PATH_PROTOCOL End;
    EFI_HANDLE Child = NULL;
    RC95LDR_APP_SERVICES App;
    static RC95LDR_WINLOAD_APP_SERVICES Wl;
    static RC95LDR_WINLOAD_STARTUP Startup;
    static RC95LDR_WINLOAD_RESULT Result;
    UINT32 HostArch;

#if defined(__i386__) || defined(_M_IX86)
    HostArch = Rc95LdrModuleI386;
#else
    HostArch = Rc95LdrModuleAmd64;
#endif
    memset(&End, 0, sizeof(End)); End.Type = 0x7f; End.SubType = 0xff; End.Length[0] = 4;

    /* ---- veneer.efi finds Btrfs and never writes ------------------------- */
    InitFirmware(); MakeSuperblock(Disk0 + 65536, 65536); Console[0] = 0;
    CHECK(Rc95LdrUefiInitializeImage((EFI_HANDLE)(UINTN)1, &SystemTable, &Parent) == Rc95LdrSuccess);
    FillApp(&App, sizeof(App), HostArch);
    ChildEntry = Rc95LdrUefiVeneerImageEntry;
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
        NULL, 0, &App, &Child) == EFI_SUCCESS);
    CHECK(StartCalls == 1 && UnloadCalls == 1 && Child == NULL);
    CHECK(strstr(Console, "VENEER: device 0: Btrfs, 524288 bytes") != NULL);
    CHECK(BlockWrites == 0);

    /* ---- blank disk: NotFound maps to EFI_NOT_FOUND ---------------------- */
    memset(Disk0, 0, sizeof(Disk0)); Console[0] = 0;
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
        NULL, 0, &App, &Child) == EFI_NOT_FOUND);
    CHECK(Console[0] == 0 && BlockWrites == 0);

    /* ---- winload.efi hands the parent's startup to the policy layer ------ */
    FillApp(&Wl.Base, sizeof(Wl), HostArch);
    Wl.ExtSignature = RC95LDR_WINLOAD_MODULE_EXT_SIGNATURE; Wl.ExtVersion = RC95LDR_WINLOAD_MODULE_EXT_VERSION;
    Wl.Startup = &Startup; Wl.Result = &Result;
    Startup.StructureSize = sizeof(Startup); Startup.Firmware = Rc95LdrFirmwareUefi;
    ChildEntry = Rc95LdrUefiWinloadImageEntry;
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleWinload, HostArch,
        NULL, 0, &Wl.Base, &Child) == EFI_NOT_FOUND); /* the double's status, mapped */
    CHECK(DoubleCalls == 1 && DoubleStartup == &Startup && DoubleResult == &Result);

    /* a startup naming BIOS must never reach the UEFI policy */
    DoubleCalls = 0; Startup.Firmware = Rc95LdrFirmwareBios;
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleWinload, HostArch,
        NULL, 0, &Wl.Base, &Child) == EFI_INVALID_PARAMETER && DoubleCalls == 0);
    Startup.Firmware = Rc95LdrFirmwareUefi;

    /* A default launch supplies native, read-only application services.
       WINLOAD still requires its startup extension; VENEER can discover devices. */
    CHECK(Rc95LdrUefiLoadAndStartModule(&Parent, &End, sizeof(End), Rc95LdrModuleWinload, HostArch,
        NULL, 0, &Child) == EFI_INVALID_PARAMETER && DoubleCalls == 0);
    ChildEntry = Rc95LdrUefiVeneerImageEntry;
    CHECK(Rc95LdrUefiLoadAndStartModule(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
        NULL, 0, &Child) == EFI_NOT_FOUND);
    CHECK(Child == NULL && BlockWrites == 0);

    /* ---- the wrong module kind is refused by the image -------------------- */
    ChildEntry = Rc95LdrUefiWinloadImageEntry;
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
        NULL, 0, &App, &Child) != EFI_SUCCESS && DoubleCalls == 0);

    /* ---- parent-side validation ------------------------------------------- */
    CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
        NULL, 0, NULL, &Child) == EFI_INVALID_PARAMETER);
    { RC95LDR_APP_SERVICES Bad; unsigned Before = StartCalls;
      FillApp(&Bad, sizeof(Bad), HostArch == Rc95LdrModuleAmd64 ? Rc95LdrModuleI386 : Rc95LdrModuleAmd64);
      CHECK(Rc95LdrUefiLoadAndStartModuleWithAppServices(&Parent, &End, sizeof(End), Rc95LdrModuleVeneer, HostArch,
          NULL, 0, &Bad, &Child) == EFI_INVALID_PARAMETER && StartCalls == Before); }

    /* ---- status mapping ---------------------------------------------------- */
    CHECK(Rc95LdrUefiStatusToEfi(Rc95LdrSuccess) == EFI_SUCCESS);
    CHECK(Rc95LdrUefiStatusToEfi(Rc95LdrUnsupported) == EFI_UNSUPPORTED);
    CHECK(Rc95LdrUefiStatusToEfi(Rc95LdrCorruptData) == EFI_LOAD_ERROR);
    puts("uefi module image tests passed");
    return 0;
}
