#!/usr/bin/env python3
"""Source-contract checks for the real-mode i386 BIOS Stage-1 loader."""
import pathlib
import re
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
BIOS = ROOT / "bios"
STAGE1 = BIOS / "arch" / "i386" / "gas" / "stage1.S"
STAGE1_MASM = BIOS / "arch" / "i386" / "stage1.S"
STAGE1_C = BIOS / "stage.c"
STAGE1_H = BIOS / "include" / "rc95ldrbiosstage1.h"
PACKER = BIOS / "tools" / "mkrc95biosimage.py"
BIOS_CMAKE = BIOS / "CMakeLists.txt"
OBJ2BIN = ROOT.parents[1] / "sdk" / "tools" / "obj2bin" / "obj2bin.c"
PECOFF = ROOT.parents[1] / "sdk" / "include" / "host" / "pecoff.h"


def source(path):
    value = path.read_text(encoding="utf-8").lower()
    value = re.sub(r"/\*.*?\*/", " ", value, flags=re.S)
    value = re.sub(r"//.*", " ", value)
    return re.sub(r"\s+", " ", value)


class BiosStage1Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.asm = source(STAGE1)
        cls.masm = source(STAGE1_MASM)
        cls.c = source(STAGE1_C)
        cls.header = source(STAGE1_H)
        cls.packer = source(PACKER)
        cls.cmake = source(BIOS_CMAKE)
        cls.obj2bin = source(OBJ2BIN)
        cls.pecoff = source(PECOFF)

    def test_b95c_config_and_b95h_handoff_have_fixed_32_byte_abi(self):
        self.assertIn("rc95ldr_bios_stage1_config_size 32u", self.header)
        self.assertIn("rc95ldr_bios_stage1_handoff_size 32u", self.header)
        self.assertIn("rc95ldr_bios_stage1_handoff_physical 0x6f00u", self.header)
        self.assertIn("address != rc95ldr_bios_stage1_handoff_physical", self.c)
        self.assertIn("uint64_t manifestlba", self.header)
        self.assertIn("uint32_t stage1mainentry", self.header)
        for field, offset in (("startupdescriptor", 8),
                              ("platformprovider", 12),
                              ("protectedstacktop", 16),
                              ("stage1mainentry", 20),
                              ("manifestlba", 24)):
            self.assertIn(
                f"offsetof(rc95ldr_bios_stage1_config, {field}) == {offset}",
                self.header)
        for field, offset in (("bootdrive", 8),
                              ("startupdescriptor", 12),
                              ("platformprovider", 16),
                              ("protectedstacktop", 20),
                              ("manifestlba", 24)):
            self.assertIn(
                f"offsetof(rc95ldr_bios_stage1_handoff, {field}) == {offset}",
                self.header)
        self.assertIn("0x43353942", self.asm)
        self.assertIn("0x48353942", self.asm)
        self.assertIn('struct.struct("<ihhiiq")', self.packer)

    def test_e820_preflight_before_any_payload_copy(self):
        for asm in (self.asm, self.masm):
            with self.subTest(assembler=asm[:40]):
                preflight = asm.split("preflightouter:", 1)[1].split("preflightcomplete:", 1)[0]
                self.assertIn("mov dword ptr [outerend], eax call checkextente820", preflight)
                self.assertLess(asm.index("preflightcomplete:"), asm.index("loadnextsegment:"))
                routine = asm.split("checkextente820:", 1)[1].split("verifyloadedsegment:", 1)[0]
                for token in ("mov dword ptr [e820covered], 0",
                              "mov dword ptr [e820budget], 512",
                              "dec dword ptr [e820budget] jz stage1memoryfailure",
                              "cmp ecx, 20 jb stage1memoryfailure",
                              "cmp ecx, 24 jb e820enabled",
                              "adc edx, 0 jc stage1memoryfailure",
                              "cmp ecx, dword ptr [outerend] jae e820continue",
                              "cmp eax, dword ptr [outerbase] jbe e820continue",
                              "cmp ecx, dword ptr [outerbase] ja e820continue",
                              "cmp eax, dword ptr [outerend] jb e820continue",
                              "test ebx, ebx jnz e820next",
                              "cmp dword ptr [e820covered], 1 jne stage1memoryfailure"):
                    self.assertIn(token, routine)
                self.assertRegex(routine, r"e820intersects: cmp dword ptr \[(?:0x6fb0|hex\(6fb0\))\], 1 jne stage1memoryfailure")
                self.assertRegex(routine, r"test dword ptr \[(?:0x6fb4|hex\(6fb4\))\], 1 jz e820continue")
                self.assertRegex(routine, r"int (?:0x15|hex\(15\))")
                self.assertIn("e820 destination rejected", asm)

    def test_full_crc_readback_before_native_stack(self):
        for asm in (self.asm, self.masm):
            with self.subTest(assembler=asm[:40]):
                self.assertIn("segmentloaded: call verifyloadedsegment", asm)
                self.assertLess(asm.index("segmentloaded:"), asm.index("allsegmentsloaded:"))
                routine = asm.split("verifyloadedsegment:", 1)[1].split("stage1crcfailure:", 1)[0]
                for token in ("mov edi, dword ptr [si + 16]",
                              "mov ecx, dword ptr [si + 8]",
                              "movzx edx, byte ptr es:[edi]",
                              "xor eax, edx", "mov bl, 8",
                              "shr eax, 1", "dec bl jnz verifycrcbit",
                              "inc edi dec ecx jnz verifycrcbyte",
                              "not eax cmp eax, dword ptr [si + 24] jne stage1crcfailure"):
                    self.assertIn(token, routine)
                self.assertRegex(routine, r"xor eax, (?:0xedb88320|hex\(edb88320\))")
                self.assertNotIn("stack", routine)
                self.assertIn("payload crc mismatch", asm)

    def test_crc_reference_detects_corruption_in_initial_stack(self):
        payload = bytearray(0x6000)
        payload[:9] = b"RC95LDR!!"
        expected = zlib.crc32(payload)
        for offset in (0, 0x1fff, 0x2000, 0x4000, 0x5fff):
            with self.subTest(offset=offset):
                payload[offset] ^= 1
                self.assertNotEqual(zlib.crc32(payload), expected)
                payload[offset] ^= 1
                self.assertEqual(zlib.crc32(payload), expected)

    def test_requires_edd_and_16_byte_conventional_dap(self):
        self.assertIn("mov byte ptr [dap_physical], 0x10", self.asm)
        self.assertIn("0xffff", self.asm)
        self.assertNotRegex(self.asm, r"cmp ah, 0x30")
        self.assertRegex(self.asm, r"popf cld jc stage1failure")
        self.assertRegex(self.asm, r"popf cld ret")
        self.assertRegex(self.asm, r"stage1failure: cld mov si")
        self.assertRegex(self.asm, r"stage1print: cld lodsb")
        self.assertRegex(self.asm, r"mov ah, 0x42")
        self.assertRegex(self.asm, r"int 0x13")
        self.assertIn("[dap_physical + 8]", self.asm)
        self.assertIn("[dap_physical + 16]", self.asm)
        self.assertIn(
            "mov eax, dword ptr [stage1config + 24] add eax, "
            "dword ptr [bootimagebaselba] jc stage1failure mov dword ptr "
            "[dap_physical + 8], eax",
            self.asm)
        self.assertRegex(
            self.asm,
            r"mov dword ptr \[dap_physical \+ 16\], manifest_physical")
        self.assertRegex(
            self.asm,
            r"\[currentlba\] mov dword ptr \[dap_physical \+ 8\]")
        self.assertRegex(
            self.asm,
            r"\[currentaddress\] mov dword ptr \[dap_physical \+ 16\]")

    def test_reads_and_preflights_b95i_before_loading_payload(self):
        self.assertIn("manifest_physical, 0x7000", self.asm)
        self.assertIn("b95i_header_size, 536", self.asm)
        self.assertIn("b95i_max_segments, 16", self.asm)
        self.assertIn("preflightouter:", self.asm)
        self.assertIn("preflightinner:", self.asm)
        self.assertIn("preflightcomplete:", self.asm)
        self.assertIn("loadnextsegment:", self.asm)
        self.assertIn("mov edx, 4096", self.asm)
        self.assertIn("cmp edx, 0x00100000", self.asm)

    def test_enables_and_verifies_a20_before_high_memory_payload_reads(self):
        self.assertIn("mov ax, 0x2401", self.asm)
        self.assertIn("out 0x92, al", self.asm)
        self.assertIn("mov byte ptr es:[0x0510], 0xff", self.asm)
        self.assertIn("jne stage1a20failure", self.asm)
        self.assertLess(
            self.asm.index("jne stage1a20failure"),
            self.asm.index("loadnextsegment:"))
        self.assertIn("a20failuretext:", self.asm)

    def test_constructs_b95h_and_enters_protected_mode(self):
        self.assertIn("[b95h_physical]", self.asm)
        for offset in (4, 6, 8, 9, 10, 11, 12, 16, 20, 24, 28):
            self.assertIn(f"[b95h_physical + {offset}]", self.asm)
        self.assertIn("lgdt [stage1gdtr]", self.asm)
        self.assertIn("or eax, 1", self.asm)
        self.assertIn("push b95h_physical", self.asm)
        self.assertIn("call eax", self.asm)

    def test_protected_entry_checks_manifest_crc_and_loaded_ranges(self):
        self.assertIn("rc95ldrbiosstage1validateloadedimage", self.c)
        self.assertIn("rc95ldrbiosstage1crc32", self.c)
        self.assertIn("segment->crc32", self.c)
        self.assertIn("imageentrycovered", self.c)
        self.assertIn("stagemaincovered", self.c)
        self.assertIn("startupcovered", self.c)
        self.assertIn("providercovered", self.c)
        self.assertIn("stackcovered", self.c)
        self.assertIn("rc95ldrbiosstage1rangesoverlap", self.c)
        self.assertIn("stage1handoffactive", self.c)
        self.assertIn("rc95ldrbiosstagemaininternal", self.c)
        self.assertIn("rc95ldrbioscollectmemorymap", self.c)
        self.assertIn("rc95ldrreservememoryrange", self.c)
        self.assertIn("0x8000u, 0x8000u, loadermemorydata", self.c)

    def test_cmake_builds_stage1_with_the_bios_stage_target(self):
        self.assertIn("arch/i386/gas/stage1.s", self.cmake)
        self.assertIn("arch/i386/stage1.s", self.cmake)
        self.assertIn("add_asm16_bin(rc95ldr_bios_stage1_binary", self.cmake)
        self.assertIn("rc95ldr_bios_stage1_size_check", self.cmake)
        self.assertIn("rc95ldr_bios_stage1_binary", self.cmake)
        self.assertIn(
            "add_dependencies(rc95ldr_bios_stage rc95ldr_bios_stage1_size_check)",
            self.cmake)

    def test_masm_stage1_matches_the_gas_disk_contract(self):
        self.assertIn("public rc95ldrbi osstage1entry".replace(" ", ""), 
                      self.masm.replace(" ", ""))
        self.assertIn("b95i_signature equ hex(49353942)", self.masm)
        self.assertIn("b95c_signature equ hex(43353942)", self.masm)
        self.assertNotIn("cmp ah, hex(30)", self.masm)
        self.assertIn("mov ah, hex(42)", self.masm)
        self.assertIn("mov dword ptr [dap_physical + 8]", self.masm)
        self.assertIn("mov dword ptr [dap_physical + 16]", self.masm)
        self.assertIn("out hex(92), al", self.masm)
        self.assertIn("stage1failure: cld", self.masm)
        self.assertIn("stage1print: cld lodsb", self.masm)
        self.assertIn(".endcode16 .code32", self.masm)
        self.assertIn("stage1config: dd b95c_signature", self.masm)
        self.assertIn("stage1gdt: dq 0 dw hex(ffff)", self.masm)
        self.assertIn(".endcode16 end", self.masm)

    def test_cd_path_requires_a_complete_eltorito_status_packet(self):
        self.assertIn("mov eax, 0x4b01", self.asm)
        self.assertIn("cmp byte ptr [0x6f80], 0x13", self.asm)
        self.assertIn("mov eax, hex(4b01)", self.masm)
        self.assertIn("cmp byte ptr [hex(6f80)], hex(13)", self.masm)

    def test_masm_stage1_preserves_preflight_a20_and_handoff_order(self):
        self.assertIn("manifest_physical equ hex(7000)", self.masm)
        self.assertIn("b95h_physical equ hex(6f00)", self.masm)
        self.assertIn("dap_physical equ hex(6f40)", self.masm)
        self.assertIn("preflightouter:", self.masm)
        self.assertIn("preflightinner:", self.masm)
        self.assertIn("loadnextsegment:", self.masm)
        self.assertIn("mov edx, 4096", self.masm)
        self.assertIn("mov ax, hex(2401)", self.masm)
        self.assertIn("out hex(92), al", self.masm)
        self.assertIn("mov byte ptr es:[hex(0510)], hex(ff)", self.masm)
        self.assertLess(self.masm.index("jne stage1a20failure"),
                        self.masm.index("loadnextsegment:"))
        self.assertIn("stage1protectedentry:", self.masm)
        self.assertIn("b95h_signature", self.masm)
        self.assertIn("call eax", self.masm)
        self.assertIn("stage1config:", self.masm)

    def test_obj2bin_resolves_relocations_between_flattened_code_sections(self):
        self.assertIn("psectionoffsets[i + 1] = (unsigned int)noutputaddress",
                      self.obj2bin)
        self.assertIn("nrelocationbase = psectionoffsets[psymbol->sectionnumber]",
                      self.obj2bin)
        self.assertIn("psectionincluded[pSymbol->SectionNumber]".lower(),
                      self.obj2bin)
        self.assertIn("psectionoffsets, psectionincluded",
                      self.obj2bin)
        self.assertIn("image_rel_i386_absolute 0x0000", self.pecoff)
        self.assertIn("image_rel_i386_dir16 0x0001", self.pecoff)
        self.assertIn("image_rel_i386_rel16 0x0002", self.pecoff)
        self.assertIn("image_rel_i386_dir32 0x0006", self.pecoff)
        self.assertIn("image_rel_i386_rel32 0x0014", self.pecoff)
        self.assertIn("nrelocationaddress = noutputsectionaddress + noffset",
                      self.obj2bin)
        self.assertIn("psymbol->value + nrelocationbase -",
                      self.obj2bin)
        self.assertIn("nrelocationaddress", self.obj2bin)
        self.assertIn("getsectionalignment", self.obj2bin)
        self.assertIn("alignoutputaddress", self.obj2bin)
        self.assertIn("zeropadding", self.obj2bin)

    def test_packer_patches_manifest_lba_and_all_runtime_addresses(self):
        for option in ("--stage1-startup-address", "--stage1-provider-address",
                       "--stage1-stack-top", "--stage1-entry-address"):
            self.assertIn(option, self.packer)
        self.assertIn("stage1_config.pack_into", self.packer)
        self.assertIn('struct.unpack_from("<ihh", stage1, offset)', self.packer)
        self.assertIn("manifest_lba", self.packer)
        self.assertIn("zlib.crc32(stage1)", self.packer)


if __name__ == "__main__":
    unittest.main()
