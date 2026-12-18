#include "rc95ldrentry.h"

#include <stddef.h>

RC95LDR_ARCHITECTURE
Rc95LdrGetBuildArchitecture(void)
{
#if defined(RC95LDR_ARCH_I386)
    return Rc95LdrArchitectureI386;
#elif defined(RC95LDR_ARCH_AMD64)
    return Rc95LdrArchitectureAmd64;
#else
    return Rc95LdrArchitectureUnknown;
#endif
}

RC95LDR_STATUS
Rc95LdrValidatePlatformDispatch(
    const RC95LDR_PLATFORM_DISPATCH *Dispatch)
{
    const size_t RequiredSize =
        offsetof(RC95LDR_PLATFORM_DISPATCH, Boot) +
        sizeof(Dispatch->Boot);

    if (Dispatch == NULL ||
        Dispatch->StructureSize < RequiredSize ||
        Dispatch->Version != RC95LDR_PLATFORM_DISPATCH_VERSION ||
        (Dispatch->Platform != Rc95LdrPlatformBios &&
         Dispatch->Platform != Rc95LdrPlatformUefi) ||
        Dispatch->ArchitectureMask == 0 ||
        (Dispatch->ArchitectureMask &
            ~(RC95LDR_PLATFORM_ARCH_I386 | RC95LDR_PLATFORM_ARCH_AMD64)) != 0 ||
        Dispatch->Initialize == NULL ||
        Dispatch->Boot == NULL)
        return Rc95LdrInvalidParameter;

    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrDispatchPlatform(
    RC95LDR_BOOT_CONTEXT *Context,
    const RC95LDR_PLATFORM_DISPATCH *Dispatch,
    RC95LDR_ARCHITECTURE Architecture)
{
    RC95LDR_STATUS Status;
    RC95LDR_STATUS ShutdownStatus;
    uint32_t ArchitectureFlag;
    int Initialized = 0;

    if (Context == NULL)
        return Rc95LdrInvalidParameter;

    Status = Rc95LdrValidatePlatformDispatch(Dispatch);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrFail(Context, Status, 0);

    if (Architecture == Rc95LdrArchitectureI386)
        ArchitectureFlag = RC95LDR_PLATFORM_ARCH_I386;
    else if (Architecture == Rc95LdrArchitectureAmd64)
        ArchitectureFlag = RC95LDR_PLATFORM_ARCH_AMD64;
    else
        return Rc95LdrFail(Context, Rc95LdrUnsupported,
                           (uint32_t)Architecture);

    if ((Dispatch->ArchitectureMask & ArchitectureFlag) == 0)
        return Rc95LdrFail(Context, Rc95LdrUnsupported,
                           ((uint32_t)Dispatch->Platform << 16) |
                           (uint32_t)Architecture);

    Context->PlatformContext = Dispatch->PlatformContext;
    Rc95LdrSetStage(Context, Rc95LdrStagePlatform);

    Status = Dispatch->Initialize(
        Dispatch->PlatformContext, Context);
    if (Status != Rc95LdrSuccess)
        return Rc95LdrFail(Context, Status, (uint32_t)Dispatch->Platform);

    Initialized = 1;
    Status = Dispatch->Boot(Dispatch->PlatformContext, Context);

    if (Initialized &&
        Dispatch->StructureSize >=
            offsetof(RC95LDR_PLATFORM_DISPATCH, Shutdown) +
            sizeof(Dispatch->Shutdown) &&
        Dispatch->Shutdown != NULL)
    {
        ShutdownStatus = Dispatch->Shutdown(
            Dispatch->PlatformContext, Context);
        if (Status == Rc95LdrSuccess && ShutdownStatus != Rc95LdrSuccess)
            Status = ShutdownStatus;
    }

    if (Status != Rc95LdrSuccess)
    {
        /* Preserve a more precise error recorded by a platform/WINLOAD stage. */
        if (Context->LastError.Status == Rc95LdrSuccess)
            return Rc95LdrFail(Context, Status, (uint32_t)Dispatch->Platform);
        return Status;
    }

    return Rc95LdrSuccess;
}

RC95LDR_STATUS
Rc95LdrNormalBootEntry(
    RC95LDR_BOOT_CONTEXT *Context,
    void *PlatformContext)
{
    RC95LDR_ARCHITECTURE Architecture;

    if (Context == NULL)
        return Rc95LdrInvalidParameter;

    Rc95LdrInitializeContext(Context, NULL);
    Architecture = Rc95LdrGetBuildArchitecture();
    if (Architecture != Rc95LdrArchitectureI386 &&
        Architecture != Rc95LdrArchitectureAmd64)
        return Rc95LdrFail(Context, Rc95LdrUnsupported,
                           (uint32_t)Architecture);

    if (PlatformContext == NULL)
        return Rc95LdrFail(Context, Rc95LdrInvalidParameter, 0);

    return Rc95LdrDispatchPlatform(
        Context,
        (const RC95LDR_PLATFORM_DISPATCH *)PlatformContext,
        Architecture);
}
