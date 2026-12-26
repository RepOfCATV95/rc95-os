#include "rc95ldrentry.h"

#include <stdio.h>
#include <string.h>

typedef struct _TEST_PLATFORM
{
    unsigned InitializeCalls;
    unsigned BootCalls;
    unsigned ShutdownCalls;
    RC95LDR_STATUS InitializeStatus;
    RC95LDR_STATUS BootStatus;
    RC95LDR_STATUS ShutdownStatus;
} TEST_PLATFORM;

static RC95LDR_STATUS
TestInitialize(void *Opaque, RC95LDR_BOOT_CONTEXT *Context)
{
    TEST_PLATFORM *Platform = (TEST_PLATFORM *)Opaque;
    (void)Context;
    ++Platform->InitializeCalls;
    return Platform->InitializeStatus;
}

static RC95LDR_STATUS
TestBoot(void *Opaque, RC95LDR_BOOT_CONTEXT *Context)
{
    TEST_PLATFORM *Platform = (TEST_PLATFORM *)Opaque;
    ++Platform->BootCalls;
    Rc95LdrSetStage(Context, Rc95LdrStageBlockIo);
    return Platform->BootStatus;
}

static RC95LDR_STATUS
TestShutdown(void *Opaque, RC95LDR_BOOT_CONTEXT *Context)
{
    TEST_PLATFORM *Platform = (TEST_PLATFORM *)Opaque;
    (void)Context;
    ++Platform->ShutdownCalls;
    return Platform->ShutdownStatus;
}

static void
InitializeDispatch(
    RC95LDR_PLATFORM_DISPATCH *Dispatch,
    TEST_PLATFORM *Platform)
{
    memset(Dispatch, 0, sizeof(*Dispatch));
    Dispatch->StructureSize = sizeof(*Dispatch);
    Dispatch->Version = RC95LDR_PLATFORM_DISPATCH_VERSION;
    Dispatch->Platform = Rc95LdrPlatformBios;
    Dispatch->ArchitectureMask = RC95LDR_PLATFORM_ARCH_I386 |
                                 RC95LDR_PLATFORM_ARCH_AMD64;
    Dispatch->PlatformContext = Platform;
    Dispatch->Initialize = TestInitialize;
    Dispatch->Boot = TestBoot;
    Dispatch->Shutdown = TestShutdown;
}

static int
TestSuccessfulDispatch(void)
{
    RC95LDR_BOOT_CONTEXT Context;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    InitializeDispatch(&Dispatch, &Platform);
    Rc95LdrInitializeContext(&Context, NULL);

    if (Rc95LdrDispatchPlatform(
            &Context, &Dispatch, Rc95LdrArchitectureAmd64) != Rc95LdrSuccess)
        return 0;
    return Platform.InitializeCalls == 1 &&
           Platform.BootCalls == 1 &&
           Platform.ShutdownCalls == 1 &&
           Context.PlatformContext == &Platform &&
           Context.CurrentStage == Rc95LdrStageBlockIo;
}

static int
TestArchitectureRejectedBeforeCallbacks(void)
{
    RC95LDR_BOOT_CONTEXT Context;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    InitializeDispatch(&Dispatch, &Platform);
    Dispatch.ArchitectureMask = RC95LDR_PLATFORM_ARCH_I386;
    Rc95LdrInitializeContext(&Context, NULL);

    if (Rc95LdrDispatchPlatform(
            &Context, &Dispatch, Rc95LdrArchitectureAmd64) != Rc95LdrUnsupported)
        return 0;
    return Platform.InitializeCalls == 0 &&
           Platform.BootCalls == 0 &&
           Platform.ShutdownCalls == 0 &&
           Context.LastError.Stage == Rc95LdrStageStartup;
}

static int
TestInitializeFailureDoesNotBoot(void)
{
    RC95LDR_BOOT_CONTEXT Context;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    Platform.InitializeStatus = Rc95LdrIoError;
    InitializeDispatch(&Dispatch, &Platform);
    Rc95LdrInitializeContext(&Context, NULL);

    if (Rc95LdrDispatchPlatform(
            &Context, &Dispatch, Rc95LdrArchitectureI386) != Rc95LdrIoError)
        return 0;
    return Platform.InitializeCalls == 1 &&
           Platform.BootCalls == 0 &&
           Platform.ShutdownCalls == 0 &&
           Context.LastError.Stage == Rc95LdrStagePlatform;
}

static int
TestShutdownFailurePropagates(void)
{
    RC95LDR_BOOT_CONTEXT Context;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    Platform.ShutdownStatus = Rc95LdrIoError;
    InitializeDispatch(&Dispatch, &Platform);
    Rc95LdrInitializeContext(&Context, NULL);

    if (Rc95LdrDispatchPlatform(
            &Context, &Dispatch, Rc95LdrArchitectureI386) != Rc95LdrIoError)
        return 0;
    return Platform.InitializeCalls == 1 &&
           Platform.BootCalls == 1 &&
           Platform.ShutdownCalls == 1 &&
           Context.LastError.Status == Rc95LdrIoError;
}

static int
TestMalformedAdapterRejected(void)
{
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    InitializeDispatch(&Dispatch, &Platform);
    Dispatch.StructureSize = (uint32_t)offsetof(RC95LDR_PLATFORM_DISPATCH, Boot);
    return Rc95LdrValidatePlatformDispatch(&Dispatch) ==
               Rc95LdrInvalidParameter &&
           Platform.InitializeCalls == 0;
}


static int
TestOlderAdapterWithoutShutdownField(void)
{
    RC95LDR_BOOT_CONTEXT Context;
    RC95LDR_PLATFORM_DISPATCH Dispatch;
    TEST_PLATFORM Platform;

    memset(&Platform, 0, sizeof(Platform));
    InitializeDispatch(&Dispatch, &Platform);
    Dispatch.StructureSize =
        (uint32_t)offsetof(RC95LDR_PLATFORM_DISPATCH, Shutdown);
    Rc95LdrInitializeContext(&Context, NULL);

    if (Rc95LdrDispatchPlatform(
            &Context, &Dispatch, Rc95LdrArchitectureI386) != Rc95LdrSuccess)
        return 0;
    return Platform.InitializeCalls == 1 &&
           Platform.BootCalls == 1 &&
           Platform.ShutdownCalls == 0;
}

int
main(void)
{
    if (!TestSuccessfulDispatch() ||
        !TestArchitectureRejectedBeforeCallbacks() ||
        !TestInitializeFailureDoesNotBoot() ||
        !TestShutdownFailurePropagates() ||
        !TestOlderAdapterWithoutShutdownField() ||
        !TestMalformedAdapterRejected())
    {
        fputs("RC95LDR platform dispatch tests failed\n", stderr);
        return 1;
    }

    puts("RC95LDR platform dispatch tests passed");
    return 0;
}
