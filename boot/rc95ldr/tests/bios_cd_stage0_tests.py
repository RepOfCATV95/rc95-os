#!/usr/bin/env python3
"""Source-contract tests for the in-memory El Torito Stage-0 bootstrap."""
import pathlib
import re
import unittest

STAGE0 = (pathlib.Path(__file__).resolve().parents[1] /
          "bios" / "arch" / "i386" / "stage0_cd.S")


class BiosCdStage0Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = re.sub(r"hex\(([0-9a-f]+)\)", r"\1h", STAGE0.read_text(encoding="utf-8").lower())

    def test_normalizes_default_eltorito_load_segment(self):
        self.assertIn("normalize el torito's default cs=07c0", self.source)
        self.assertIn(".word 07c06h", self.source)
        self.assertIn(".word 0000h", self.source)

    def test_consumes_embedded_b95s_and_stage1_not_disk_lbas(self):
        for address in ("07e00h", "07e04h", "07e08h",
                        "07e0ch", "07e10h", "07e14h", "07e18h", "07e1ch"):
            self.assertIn(f"[{address}]", self.source)
        self.assertIn("physical 08000h", self.source)
        # The primary path validates the resident image before any reload;
        # a retry may use EDD when buggy firmware did not load all sectors.
        self.assertRegex(self.source, r"jmp\s+cdvalidate\s+cdreload:")
        self.assertRegex(self.source, r"cdreload:[\s\S]*?mov\s+ah,\s*042h")
        self.assertIn("cmp dword ptr [07e04h], 00200001h", self.source)

    def test_checks_stage1_address_size_entry_and_crc(self):
        self.assertIn("053353942h", self.source)
        self.assertIn("08000h", self.source)
        self.assertIn("0edb88320h", self.source)
        self.assertRegex(self.source, r"cmp\s+eax,\s+dword ptr \[07e14h\]")

    def test_far_jumps_to_stage1_with_16_bit_far_pointer(self):
        # A real-mode m16:16 far pointer is exactly four bytes.
        self.assertRegex(self.source, r"db\s+0ffh,\s*02eh\s+dw\s+offset entryfarpointer")
        self.assertNotIn("fword ptr [entryfarpointer]", self.source)

        gas_stage0 = (STAGE0.parent / "gas" / "stage0_cd.S").read_text(
            encoding="utf-8").lower()
        self.assertRegex(gas_stage0, r"\.byte\s+0xff,\s*0x2e\s+\.word\s+entryfarpointer")
        self.assertNotIn("fword ptr [entryfarPointer]", gas_stage0)

    def test_sector_signature_and_size(self):
        self.assertRegex(self.source, r"\.org\s+510")
        self.assertRegex(self.source, r"\.byte\s+055h,\s*0aah")

    def test_gas_boot_sector_is_linked_before_flattening(self):
        cmake = (STAGE0.parents[2] / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("CMAKE_LINKER} -m elf_i386 -e 0 -Ttext 0x7c00", cmake)
        self.assertIn("CMAKE_OBJCOPY} -O binary -j .text", cmake)
        self.assertNotIn(
            "CMAKE_OBJCOPY} -O binary -j .text\n                    $<TARGET_OBJECTS:rc95ldr_bios_cd_stage0_gas>",
            cmake,
        )


if __name__ == "__main__":
    unittest.main()
