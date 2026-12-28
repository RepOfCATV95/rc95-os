#!/usr/bin/env python3
"""Source-contract checks for RC95's WINLOAD-backed HAL preparation path."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
WINLOAD = ROOT / "winload"


class Rc95NativeHalContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.provider = (WINLOAD / "rc95nativeprovider.c").read_text(
            encoding="utf-8").lower()
        cls.loader = (WINLOAD / "rc95nativebootdriver.c").read_text(
            encoding="utf-8").lower()
        cls.header = (WINLOAD / "include" /
                      "rc95ldrrc95nativeprovider.h").read_text(
                          encoding="utf-8").lower()

    def test_missing_hal_uses_selected_winload_hal_path(self):
        self.assertIn("winloadrequest->halpath", self.provider)
        self.assertIn("rc95ldrrc95nativeloadhalmodule", self.provider)
        self.assertIn("halcount == 0u", self.provider)
        self.assertIn("rc95ldr_module_hal", self.loader)

    def test_hal_uses_shared_pe_loader_and_attestation(self):
        self.assertIn("rc95ldrwinloadloadpemodule", self.loader)
        self.assertIn("rc95ldrwinloadreleasepemodule", self.loader)
        self.assertIn("validateallocationextent", self.loader)
        self.assertIn("providervalidatemoduleallocation", self.provider)
        self.assertIn("providerinput.validateModuleAllocation".lower(),
                      self.provider)

    def test_hal_path_validation_stops_at_terminator_and_rejects_traversal(self):
        helper_start = self.loader.index("driverbuildstablehalpath(")
        helper_end = self.loader.index(
            "rc95ldrrc95nativeloadhalmodule", helper_start)
        helper = self.loader[helper_start:helper_end]
        self.assertIn("i >= pathlength", helper)
        self.assertIn("component == 0u", helper)
        self.assertIn("component == 1u", helper)
        self.assertIn("component == 2u", helper)
        self.assertIn("pathlength >= capacity", helper)
        self.assertIn("rootmatch", helper)
        self.assertIn("providerpath", helper)

    def test_hal_metadata_and_ownership_survive_provider_transaction(self):
        self.assertIn("halmodulepath", self.header)
        self.assertIn("halmoduleloaded", self.header)
        self.assertIn("halmodule.path = context->result->halmodulepath",
                      self.provider)
        self.assertIn("halmoduleloaded = 0u", self.provider)
        self.assertIn("rc95ldrrc95nativereleasehalmodule(result)", self.loader)

    def test_support_modules_are_transactional(self):
        self.assertIn("rc95ldrrc95nativeloadkernelsupport", self.provider)
        self.assertIn("rc95ldrrc95nativereleasesupportmodules(halloadcontext)",
                      self.provider)
        self.assertIn("rc95ldrrc95nativebindkernelimports", self.provider)
        self.assertIn('"kdcom.dll"', self.loader)
        self.assertIn('"bootvid.dll"', self.loader)

    def test_hal_load_failure_rolls_back_its_pe_allocation(self):
        self.assertIn("if (halloadedhere)", self.provider)
        self.assertIn("rc95ldrrc95nativereleasehalmodule(halloadcontext)",
                      self.provider)


if __name__ == "__main__":
    unittest.main()
