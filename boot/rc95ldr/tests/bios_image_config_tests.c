/*
 * PROJECT:    RC95-OS API tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Verify the rc95ldr.sys image configuration (bios/image_config.c)
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "../bios/include/rc95ldrbiosimage.h"
#include "../bios/include/rc95ldrbioswim.h"
#include <stdio.h>
#include <string.h>

static int Failures;
#define CHECK(Expr) \
    do { if (!(Expr)) { ++Failures; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #Expr); } } while (0)

static RC95LDR_STATUS
FakeAllocate(void *C, uint64_t S, uint64_t A, uint64_t *P)
{ (void)C; (void)S; (void)A; (void)P; return Rc95LdrUnsupported; }
static void FakeFree(void *C, uint64_t P, uint64_t S)
{ (void)C; (void)P; (void)S; }
static RC95LDR_STATUS
FakeValidate(void *C, uint64_t A, uint64_t B, uint64_t D, uint64_t E)
{ (void)C; (void)A; (void)B; (void)D; (void)E; return Rc95LdrUnsupported; }
static RC95LDR_STATUS
FakeMap(void *C, RC95LDR_WINLOAD_MEMORY_RANGE *R, size_t N, size_t *Count)
{ (void)C; (void)R; (void)N; (void)Count; return Rc95LdrUnsupported; }

/* What Rc95LdrBiosBuildPlatform leaves in Startup just before it calls the
 * Configure hook (platform_provider.c BiosFinishBuildPlatform). */
static void
PrepareStartup(RC95LDR_BIOS_STARTUP *Startup)
{
    memset(Startup, 0, sizeof(*Startup));
    Startup->StructureSize = sizeof(*Startup);
    Startup->Version = RC95LDR_BIOS_STARTUP_VERSION;
    Startup->Context = &Rc95LdrBiosImageState;
    Startup->Platform.StructureSize = sizeof(Startup->Platform);
    Startup->Platform.Version = RC95LDR_WINLOAD_ABI_VERSION;
    Startup->Platform.Context = &Rc95LdrBiosImageState;
    Startup->Platform.AllocatePages = FakeAllocate;
    Startup->Platform.FreePages = FakeFree;
    Startup->Platform.ValidateAllocationExtent = FakeValidate;
    Startup->Platform.GetMemoryMap = FakeMap;
}

static void
SetRoot(RC95LDR_WINDOWS_INSTALLATION *I, const char *Root)
{
    size_t N = 0;
    memset(I, 0, sizeof(*I));
    while (Root[N]) { I->SystemRootUtf16[N] = (uint8_t)Root[N]; ++N; }
    I->SystemRootCharacters = (uint32_t)N;
}

static int
EqualsAscii(const uint16_t *W, const char *A)
{
    size_t I = 0;
    for (; A[I]; ++I)
        if (W[I] != (uint16_t)(uint8_t)A[I]) return 0;
    return W[I] == 0;
}

static void
TestStaticStorage(void)
{
    const RC95LDR_BIOS_IMAGE_STATE *S = &Rc95LdrBiosImageState;

    CHECK(Rc95LdrBiosImageProvider.StructureSize ==
          sizeof(RC95LDR_BIOS_PLATFORM_PROVIDER));
    CHECK(Rc95LdrBiosImageProvider.Version ==
          RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION);
    CHECK(Rc95LdrBiosImageProvider.Context == &Rc95LdrBiosImageState);
    CHECK(Rc95LdrBiosImageProvider.BuildPlatform == Rc95LdrBiosBuildPlatform);
    CHECK(Rc95LdrBiosImageProvider.ReleasePlatform ==
          Rc95LdrBiosReleasePlatform);

    /* The provider context is first, exactly as BuildPlatform requires. */
    CHECK((const void *)S == (const void *)&S->Provider);
    CHECK(S->Provider.StructureSize ==
          sizeof(RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT));
    CHECK(S->Provider.Version == RC95LDR_BIOS_NATIVE_PROVIDER_VERSION);
    CHECK(S->Provider.FirmwareMemoryRanges == S->FirmwareRanges);
    CHECK(S->Provider.FirmwareMemoryCapacity ==
          RC95LDR_BIOS_IMAGE_FIRMWARE_RANGES);
    CHECK(S->Provider.Configure == Rc95LdrBiosImageConfigure);
    CHECK(S->Provider.ConfigureContext == &S->StartupConfig);
    CHECK(S->Provider.Amd64Bridge == NULL);
    CHECK(S->StructureSize == sizeof(*S));
    CHECK(S->Version == RC95LDR_BIOS_IMAGE_STATE_VERSION);

    /* Stage1Main's disjointness/alignment rules. */
    CHECK(((uintptr_t)&Rc95LdrBiosImageStartup & 3u) == 0);
    CHECK(((uintptr_t)&Rc95LdrBiosImageProvider & 3u) == 0);
    CHECK((((uintptr_t)Rc95LdrBiosImageStack + RC95LDR_BIOS_IMAGE_STACK_SIZE) &
           15u) == 0);
}

static void
TestConfigure(void)
{
    RC95LDR_BIOS_STARTUP Startup;

    PrepareStartup(&Startup);
    CHECK(Rc95LdrBiosImageConfigure(&Rc95LdrBiosImageState.StartupConfig,
                                    &Startup) == Rc95LdrSuccess);
    CHECK(Startup.BuildBootRequest != NULL);
    CHECK(Startup.ReleaseBootRequest != NULL);
    CHECK(Startup.Platform.OpenFile != NULL);
    CHECK(Startup.Platform.ReadFileAt != NULL);
    CHECK(Startup.Platform.CloseFile != NULL);
    CHECK(Startup.Platform.BuildNativePreparation != NULL);
    CHECK(Startup.Platform.ReleaseNativePreparation != NULL);
    CHECK(Startup.Platform.ExitFirmwareAndValidatedHandoff != NULL);
    /* The template cannot redirect allocation. */
    CHECK(Startup.Platform.AllocatePages == FakeAllocate);
    CHECK(Startup.Platform.FreePages == FakeFree);
    CHECK(Startup.Platform.ValidateAllocationExtent == FakeValidate);
    CHECK(Startup.Platform.GetMemoryMap == FakeMap);
    /* Only the boot-from-WIM route is configured; no guessed hard-disk route
     * and no native provider (native preparation is unavailable). */
    CHECK(Startup.NtfsBoot == NULL);
    CHECK(Startup.BtrfsBoot == NULL);
    CHECK(Startup.NativeProvider == NULL);
    CHECK(Startup.FirmwareMenuOps == NULL);

    /* Foreign contexts are rejected. */
    PrepareStartup(&Startup);
    CHECK(Rc95LdrBiosImageConfigure(NULL, &Startup) == Rc95LdrInvalidParameter);
    CHECK(Rc95LdrBiosImageConfigure(&Startup, &Startup) ==
          Rc95LdrInvalidParameter);
    CHECK(Rc95LdrBiosImageConfigure(&Rc95LdrBiosImageState.StartupConfig,
                                    NULL) == Rc95LdrInvalidParameter);
    Startup.Context = &Startup;
    CHECK(Rc95LdrBiosImageConfigure(&Rc95LdrBiosImageState.StartupConfig,
                                    &Startup) == Rc95LdrInvalidParameter);
}

static void
TestNativePreparationFailsClosed(void)
{
    RC95LDR_BIOS_STARTUP Startup;

    PrepareStartup(&Startup);
    CHECK(Rc95LdrBiosImageConfigure(&Rc95LdrBiosImageState.StartupConfig,
                                    &Startup) == Rc95LdrSuccess);
    CHECK(Startup.Platform.BuildNativePreparation(
              Startup.Platform.NativePreparationContext, NULL, 0, 0, 0, 0, 0,
              NULL) == Rc95LdrUnsupported);
    Startup.Platform.ReleaseNativePreparation(
        Startup.Platform.NativePreparationContext, NULL);
    CHECK(Startup.Platform.OpenFile(Startup.Platform.Context, NULL, NULL) ==
          Rc95LdrUnsupported);
}

static void
TestBuildRequest(void)
{
    RC95LDR_BIOS_STARTUP Startup;
    RC95LDR_BIOS_WIM_WINLOAD_CONTEXT Flow;
    RC95LDR_WINDOWS_INSTALLATION Install;
    RC95LDR_WINLOAD_REQUEST Request;
    uint16_t Root[300];
    size_t I;

    PrepareStartup(&Startup);
    CHECK(Rc95LdrBiosImageConfigure(&Rc95LdrBiosImageState.StartupConfig,
                                    &Startup) == Rc95LdrSuccess);

    SetRoot(&Install, "\\Windows");
    memset(&Flow, 0, sizeof(Flow));
    Flow.CallerContext = &Rc95LdrBiosImageState;
    Flow.SelectedInstallation = &Install;

    memset(&Request, 0xa5, sizeof(Request));
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrSuccess);
    CHECK(Request.StructureSize == sizeof(Request));
    CHECK(Request.Version == RC95LDR_WINLOAD_ABI_VERSION);
    CHECK(Request.OsFamily == Rc95LdrOsRc95);
    CHECK(Request.Firmware == Rc95LdrFirmwareBios);
    CHECK(Request.BootEntryKind == Rc95LdrEntryRc95Winload);
    CHECK(Request.ResumePolicy == Rc95LdrResumeInspectOnly);
    CHECK(Request.SystemRoot == Install.SystemRootUtf16);
    CHECK(EqualsAscii(Request.KernelPath, "\\Windows\\System32\\ntoskrnl.exe"));
    CHECK(EqualsAscii(Request.HalPath, "\\Windows\\System32\\hal.dll"));
    CHECK(EqualsAscii(Request.BootDriverDirectory, "\\Windows\\System32\\drivers"));
    CHECK(EqualsAscii(Request.SystemHivePath,
                      "\\Windows\\System32\\Config\\SYSTEM"));
    CHECK(Request.OsMajorVersion == 0 && Request.OsMinorVersion == 0 &&
          Request.OsBuildNumber == 0);

    Startup.ReleaseBootRequest(&Flow, &Request);
    CHECK(Request.KernelPath == NULL);

    /* Invalid inputs. */
    CHECK(Startup.BuildBootRequest(NULL, &Request) == Rc95LdrInvalidParameter);
    CHECK(Startup.BuildBootRequest(&Flow, NULL) == Rc95LdrInvalidParameter);
    Flow.SelectedInstallation = NULL;
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrInvalidParameter);
    Flow.SelectedInstallation = &Install;
    Flow.CallerContext = &Flow;
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrInvalidParameter);
    Flow.CallerContext = &Rc95LdrBiosImageState;

    Install.SystemRootCharacters = 0;
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrInvalidImage);
    SetRoot(&Install, "\\Windows");
    Install.SystemRootUtf16[3] = 0; /* embedded NUL */
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrInvalidImage);

    /* A root that fits the installation record but not the image's path
     * buffers once the suffix is appended is rejected, never truncated. */
    for (I = 0; I < 250; ++I) Root[I] = 'A';
    Root[250] = 0;
    memset(&Install, 0, sizeof(Install));
    for (I = 0; I < 251; ++I) Install.SystemRootUtf16[I] = Root[I];
    Install.SystemRootCharacters = 250;
    CHECK(Startup.BuildBootRequest(&Flow, &Request) == Rc95LdrOutOfBounds);
}

int
main(void)
{
    TestStaticStorage();
    TestConfigure();
    TestNativePreparationFailsClosed();
    TestBuildRequest();
    if (Failures) {
        printf("%d check(s) failed\n", Failures);
        return 1;
    }
    printf("bios image config tests passed\n");
    return 0;
}
