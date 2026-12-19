#!/usr/bin/env python3
"""Regression tests for the i386 BIOS real-mode-to-protected-mode call bridge."""
import pathlib
import re
import unittest

BIOS = pathlib.Path(__file__).resolve().parents[1] / "bios"
GAS_STAGE = BIOS / "arch" / "i386" / "gas" / "stage.S"
MASM_STAGE = BIOS / "arch" / "i386" / "stage.S"


def normalize(path):
    source = path.read_text(encoding="utf-8").lower()
    source = re.sub(r"/\*.*?\*/", " ", source, flags=re.S)
    source = re.sub(r"//.*", " ", source)
    return re.sub(r"\s+", " ", source)


class BiosStageTransitionTests(unittest.TestCase):
    def assert_cdecl_order(self, source, boot_drive_symbol):
        # Handoff offsets are StartupDescriptor=+4 and PlatformProvider=+8.
        # i386 cdecl pushes the third, second, then first argument.
        pattern = (
            r"mov ebx, (?:dword ptr )?\[esi \+ 8\] "
            r"mov eax, (?:dword ptr )?\[esi \+ 4\] "
            r"push ebx push eax "
            r"movzx eax, byte ptr (?:ds:)?\[" + re.escape(boot_drive_symbol) + r"\] "
            r"push eax call "
        )
        self.assertRegex(source, pattern)

    def test_gas_stage_passes_provider_startup_drive_in_cdecl_order(self):
        self.assert_cdecl_order(normalize(GAS_STAGE), "stagebootdrive")

    def test_masm_stage_passes_provider_startup_drive_in_cdecl_order(self):
        self.assert_cdecl_order(normalize(MASM_STAGE), "rc95ldrstagebootdrive")


if __name__ == "__main__":
    unittest.main()
