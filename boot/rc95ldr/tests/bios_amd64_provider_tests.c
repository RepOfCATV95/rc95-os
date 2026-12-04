#include "../bios/include/rc95ldrbiosplatformprovider.h"
#include <assert.h>
#include <string.h>

/*
 * The AMD64 interrupt transition is not implemented yet. This test makes
 * that policy executable: BuildPlatform must reject the AMD64 path without
 * reading or mutating caller-owned startup/provider storage.
 */
int
main(void)
{
    RC95LDR_BIOS_STARTUP Startup;
    RC95LDR_BIOS_STARTUP Before;
    unsigned char ProviderStorage[64];

    memset(&Startup, 0xA5, sizeof(Startup));
    memset(ProviderStorage, 0x5A, sizeof(ProviderStorage));
    Before = Startup;

    assert(Rc95LdrBiosBuildPlatform(
        0x80u, &Startup, ProviderStorage) == Rc95LdrUnsupported);
    assert(memcmp(&Startup, &Before, sizeof(Startup)) == 0);

    for (size_t Index = 0; Index < sizeof(ProviderStorage); ++Index)
        assert(ProviderStorage[Index] == 0x5Au);

    return 0;
}
