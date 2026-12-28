#include "../bios/include/rc95ldrbiosamd64provider.h"
#include <assert.h>
#include <string.h>

/*
 * The AMD64 provider is live when RC95LDR_BIOS_NATIVE_AMD64 is defined, but
 * it must still fail closed on unusable input. BuildPlatform has to reject
 * garbage storage, a provider with no bridge, and a bridge that is not
 * usable, each without reading beyond the validated headers or mutating
 * caller-owned startup/provider storage.
 */
static RC95LDR_STATUS ConfigureNever(void *C, RC95LDR_BIOS_STARTUP *S)
{
    (void)C; (void)S;
    assert(!"Configure must not run when the bridge is unusable");
    return Rc95LdrUnsupported;
}

int
main(void)
{
    RC95LDR_BIOS_STARTUP Startup, StartupBefore;
    unsigned char Garbage[64];
    RC95LDR_BIOS_NATIVE_PROVIDER_CONTEXT Provider, ProviderBefore;
    RC95LDR_FIRMWARE_MEMORY_RANGE Ranges[8];
    RC95LDR_BIOS_AMD64_BRIDGE Bridge;

    /* 1. Uninitialized caller storage. */
    memset(&Startup, 0xA5, sizeof(Startup));
    memset(Garbage, 0x5A, sizeof(Garbage));
    StartupBefore = Startup;
    assert(Rc95LdrBiosBuildPlatform(0x80u, &Startup, Garbage) == Rc95LdrInvalidParameter);
    assert(memcmp(&Startup, &StartupBefore, sizeof(Startup)) == 0);
    for (size_t Index = 0; Index < sizeof(Garbage); ++Index)
        assert(Garbage[Index] == 0x5Au);

    /* 2. Valid provider/startup but no bridge attached. */
    memset(&Startup, 0, sizeof(Startup));
    Startup.StructureSize = sizeof(Startup);
    Startup.Version = RC95LDR_BIOS_STARTUP_VERSION;
    memset(Ranges, 0xC3, sizeof(Ranges));
    assert(Rc95LdrBiosInitializeNativeProvider(&Provider, Ranges, 8,
        ConfigureNever, NULL) == Rc95LdrSuccess);
    StartupBefore = Startup;
    ProviderBefore = Provider;
    assert(Rc95LdrBiosBuildPlatform(0x80u, &Startup, &Provider) == Rc95LdrInvalidParameter);
    assert(memcmp(&Startup, &StartupBefore, sizeof(Startup)) == 0);
    assert(memcmp(&Provider, &ProviderBefore, sizeof(Provider)) == 0);
    for (size_t Index = 0; Index < sizeof(Ranges); ++Index)
        assert(((unsigned char *)Ranges)[Index] == 0xC3u);   /* ranges not cleared */

    /* 3. A bridge that was never initialized (no ops, wrong version). */
    memset(&Bridge, 0, sizeof(Bridge));
    Bridge.StructureSize = sizeof(Bridge);
    Provider.Amd64Bridge = &Bridge;
    ProviderBefore = Provider;
    assert(Rc95LdrBiosBuildPlatform(0x80u, &Startup, &Provider) == Rc95LdrInvalidParameter);
    assert(memcmp(&Startup, &StartupBefore, sizeof(Startup)) == 0);
    assert(memcmp(&Provider, &ProviderBefore, sizeof(Provider)) == 0);
    for (size_t Index = 0; Index < sizeof(Ranges); ++Index)
        assert(((unsigned char *)Ranges)[Index] == 0xC3u);

    return 0;
}
