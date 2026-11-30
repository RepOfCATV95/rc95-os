#!/usr/bin/env python3
"""Source-contract checks for the native i386 BIOS BuildPlatform provider."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
BIOS = ROOT / "bios"
PROVIDER = BIOS / "platform_provider.c"
HEADER = BIOS / "include" / "rc95ldrbiosplatformprovider.h"
CMAKE = BIOS / "CMakeLists.txt"
README = BIOS / "README.md"
GATEWAY = BIOS / "arch" / "i386" / "gateway.c"
STAGE = BIOS / "stage.c"


def source(path):
    value = path.read_text(encoding="utf-8").lower()
    value = re.sub(r"/\*.*?\*/", " ", value, flags=re.S)
    value = re.sub(r"//.*", " ", value)
    return re.sub(r"\s+", " ", value)


class BiosPlatformProviderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.provider = source(PROVIDER)
        cls.header = source(HEADER)
        cls.cmake = source(CMAKE)
        cls.readme = source(README)
        cls.gateway = source(GATEWAY)
        cls.stage = source(STAGE)

    def test_provider_owns_persistent_services_memory_map_and_allocator(self):
        self.assertIn("rc95ldr_bios_memory_allocator allocator;", self.header)
        self.assertIn("rc95ldr_bios_services services;", self.header)
        self.assertIn("rc95ldr_memory_reservation_set reservations;", self.header)
        self.assertIn("firmwarememoryranges", self.header)
        self.assertIn("rc95ldrbiosinitializenativeservices", self.provider)
        self.assertIn("rc95ldrbiosinitializememoryallocator", self.provider)
        self.assertIn("rc95ldrbiosinstallmemorycallbacks", self.provider)

    def test_build_platform_requires_all_non_memory_boot_callbacks(self):
        for name in ("buildbootrequest", "releasebootrequest", "openfile",
                     "readfileat", "closefile", "buildnativepreparation",
                     "releasenativepreparation", "exitfirmwareandhandoff"):
            self.assertIn("startup->" + name, self.provider)
        self.assertIn("context->configure(context->configurecontext, startup)",
                      self.provider)

    def test_typed_startup_binder_wires_filesystem_and_winload_callbacks(self):
        self.assertIn("rc95ldr_bios_configurenativestartup", self.provider)
        self.assertIn("config->ntfsboot", self.provider)
        self.assertIn("config->btrfsboot", self.provider)
        self.assertIn("config->nativeprovider", self.provider)
        self.assertIn("config->buildbootrequest", self.provider)
        self.assertIn("config->platformtemplate.buildnativepreparation", self.provider)
        self.assertIn("config->platformtemplate.exitfirmwareandhandoff", self.provider)
        self.assertIn("(config->ntfsboot && config->btrfsboot)", self.provider)
        self.assertIn("memoryplatform.allocatepages", self.provider)
        self.assertIn("memoryplatform.getmemorymap", self.provider)

    def test_memory_callbacks_keep_the_allocator_first_shared_context(self):
        self.assertIn("platform.context = context", self.provider)
        self.assertIn("startup->platform.context = context", self.provider)
        self.assertIn("platform.allocatepages != rc95ldrbiosallocatepages",
                      self.provider)
        self.assertIn("platform.getmemorymap != rc95ldrbiosgetmemorymap",
                      self.provider)

    def test_i386_provider_does_not_claim_amd64_bios_support(self):
        self.assertIn("#if defined(rc95ldr_bios_native_i386)", self.provider)
        self.assertIn("return rc95ldrunsupported", self.provider.replace(" ", ""))

    def test_bios_scratch_does_not_overlap_stage1_reserved_window(self):
        self.assertIn("services->scratchphysical = 0x10000u", self.gateway)
        self.assertIn("services->scratchlength = 0x10000u", self.gateway)
        self.assertIn("0x8000u, 0x8000u, loadermemorydata", self.stage)

    def test_cmake_registers_provider_and_configurable_disk_image(self):
        self.assertIn("platform_provider.c", self.cmake)
        self.assertIn("add_custom_target(rc95ldr_bios_disk_image", self.cmake)
        self.assertIn("mkrc95biosimage.py", self.cmake)
        for name in ("rc95ldr_bios_image_payload",
                     "rc95ldr_bios_image_entry",
                     "rc95ldr_bios_image_startup_address",
                     "rc95ldr_bios_image_provider_address",
                     "rc95ldr_bios_image_stack_top"):
            self.assertIn(name, self.cmake)

    def test_documentation_states_the_remaining_policy_boundary(self):
        self.assertIn("typed", self.readme)
        self.assertIn("remaining callbacks are intentionally explicit", self.readme)
        self.assertIn("end-to-end firmware boot validation remains outstanding",
                      self.readme)


if __name__ == "__main__":
    unittest.main()
