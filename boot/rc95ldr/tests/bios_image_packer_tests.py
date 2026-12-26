#!/usr/bin/env python3
"""Regression tests for the RC95LDR BIOS image packager."""
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

PACKER = pathlib.Path(__file__).resolve().parents[1] / "bios" / "tools" / "mkrc95biosimage.py"
B95S = struct.Struct("<IHHIIIIII")
B95I = struct.Struct("<IHHIIQ")
B95C = struct.Struct("<IHHIIIIII")
SEGMENT = struct.Struct("<QQQII")
CD_SECTOR_SIZE = 2048
CD_LOAD_SECTORS = 68


class BiosImagePackerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.temp.name)
        self.boot = self.root / "boot.bin"
        self.stage1 = self.root / "stage1.bin"
        self.payload = self.root / "rc95ldr.bin"
        self.output = self.root / "disk.img"
        self.cd_boot_sector = self.root / "cd-stage0.bin"
        self.cd_boot_image = self.root / "rc95ldr-eltorito.img"
        boot = bytearray(512)
        boot[510:512] = bytes((0x55, 0xAA))
        self.boot.write_bytes(boot)
        self.cd_boot_sector.write_bytes(boot)
        stage1 = bytearray(256)
        B95C.pack_into(stage1, 64, 0x43353942, 2, B95C.size,
                       0, 0, 0, 0, 0, 9)
        self.stage1.write_bytes(stage1)
        payload = bytearray(0x82000)
        marker = b"RC95LDR-protected-stage\x00"
        payload[:len(marker)] = marker
        self.payload.write_bytes(payload)

    def tearDown(self):
        self.temp.cleanup()

    def command(self, *extra):
        return [
            sys.executable, str(PACKER),
            "--boot-sector", str(self.boot),
            "--stage1", str(self.stage1),
            "--output", str(self.output),
            "--entry", "0x100200",
            "--stage1-startup-address", "0x100000",
            "--stage1-provider-address", "0x100100",
            "--stage1-stack-top", "0x182000",
            "--stage1-entry-address", "0x100200",
            "--segment", f"0x100000:{self.payload}",
            *extra,
        ]

    def run_packer(self, *extra, expect=0):
        result = subprocess.run(self.command(*extra), capture_output=True, text=True)
        self.assertEqual(result.returncode, expect, result.stdout + result.stderr)
        return result

    def test_architecture_stack_contract(self):
        for arch in ("i386", "amd64"):
            with self.subTest(arch=arch):
                # The old 16-KiB image stack is no longer valid for either
                # native image. Both require a complete 512-KiB extent.
                self.payload.write_bytes(bytes(0x6000))
                result = self.run_packer("--arch", arch, "--stage1-stack-top",
                                         "0x106000", expect=1)
                self.assertIn("protected stack top", result.stderr)
                payload = bytearray(0x82000)
                self.payload.write_bytes(payload)
                self.run_packer("--arch", arch)
                payload[0x2000] = 1
                self.payload.write_bytes(payload)
                result = self.run_packer("--arch", arch, expect=1)
                self.assertIn("zero-filled", result.stderr)

    def test_b95s_header_and_b95i_manifest_are_separate(self):
        self.run_packer()
        image = self.output.read_bytes()
        self.assertEqual(len(image) % 512, 0)
        self.assertEqual(image[:512][510:512], bytes((0x55, 0xAA)))

        signature, version, header_size, load, length, entry, crc, flags, reserved = B95S.unpack_from(image, 512)
        self.assertEqual((signature, version, header_size), (0x53353942, 1, 32))
        self.assertEqual((load, length, entry, flags, reserved),
                         (0x8000, len(self.stage1.read_bytes()), 0, 0, 0))
        stage1_lba = 2
        stage1_sectors = (length + 511) // 512
        stage1_bytes = image[stage1_lba * 512:stage1_lba * 512 + length]
        self.assertEqual(crc, zlib.crc32(stage1_bytes) & 0xFFFFFFFF)
        config = B95C.unpack_from(stage1_bytes, 64)
        self.assertEqual(config, (0x43353942, 2, 32, 0x100000,
                                  0x100100, 0x182000, 0x100200, 3, 9))
        original_stage1 = self.stage1.read_bytes()
        self.assertEqual(stage1_bytes[:64], original_stage1[:64])
        self.assertEqual(stage1_bytes[64 + B95C.size:],
                         original_stage1[64 + B95C.size:])
        manifest_lba = stage1_lba + stage1_sectors
        signature, version, header_size, count, flags, image_entry = B95I.unpack_from(
            image, manifest_lba * 512)
        self.assertEqual((signature, version, header_size, count, flags, image_entry),
                         (0x49353942, 1, 536, 1, 0, 0x100200))
        lba, byte_length, address, payload_crc, segment_flags = SEGMENT.unpack_from(
            image, manifest_lba * 512 + B95I.size)
        self.assertEqual((lba, address, segment_flags), (manifest_lba + 2, 0x100000, 0))
        payload = image[lba * 512:lba * 512 + byte_length]
        self.assertEqual(byte_length % 512, 0)
        self.assertEqual(payload_crc, zlib.crc32(payload) & 0xFFFFFFFF)
        self.assertEqual(payload, self.payload.read_bytes())


    def test_builds_complete_eltorito_image_with_loadable_payload(self):
        self.run_packer("--cd-boot-sector", str(self.cd_boot_sector),
                        "--cd-boot-image", str(self.cd_boot_image))
        image = self.cd_boot_image.read_bytes()
        stage1 = self.stage1.read_bytes()
        padded = ((len(stage1) + 511) // 512) * 512
        self.assertEqual(image[:512], self.cd_boot_sector.read_bytes())
        fields = B95S.unpack_from(image, 512)
        self.assertEqual(fields[0:3], (0x53353942, 1, 32))
        self.assertEqual(fields[3:6], (0x8000, len(stage1), 0))
        stage1_image = image[1024:1024 + len(stage1)]
        self.assertEqual(fields[6], zlib.crc32(stage1_image) & 0xFFFFFFFF)
        self.assertEqual(B95C.unpack_from(stage1_image, 64),
                         (0x43353942, 2, 32, 0x100000,
                          0x100100, 0x182000, 0x100200, 17, 11))
        self.assertEqual(len(image) % CD_SECTOR_SIZE, 0)
        self.assertGreaterEqual(len(image), CD_LOAD_SECTORS * 512)
        signature, version, header_size, count, flags, image_entry = B95I.unpack_from(
            image, 17 * CD_SECTOR_SIZE)
        self.assertEqual((signature, version, header_size, count, flags, image_entry),
                         (0x49353942, 1, 536, 1, 0, 0x100200))
        lba, byte_length, address, payload_crc, segment_flags = SEGMENT.unpack_from(
            image, 17 * CD_SECTOR_SIZE + B95I.size)
        self.assertEqual((lba, address, segment_flags), (18, 0x100000, 0))
        payload = image[lba * CD_SECTOR_SIZE:lba * CD_SECTOR_SIZE + byte_length]
        self.assertEqual(byte_length % CD_SECTOR_SIZE, 0)
        self.assertEqual(payload_crc, zlib.crc32(payload) & 0xFFFFFFFF)
        self.assertEqual(payload, self.payload.read_bytes())

    def test_rejects_nonzero_initial_stack(self):
        for offset in (0x2000, 0x4000, 0x81fff):
            with self.subTest(offset=offset):
                payload = bytearray(0x82000)
                payload[offset] = 1
                self.payload.write_bytes(payload)
                result = self.run_packer(expect=1)
                self.assertIn("protected stack must be zero-filled", result.stderr)
                self.assertFalse(self.output.exists())

    def test_native_crc_ignores_only_live_stack(self):
        # Compile the actual production CRC helper, not a Python replica.
        compiler = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        if not compiler:
            self.skipTest("requires a GCC-compatible host C compiler")
        stage = (PACKER.parents[1] / "stage.c").read_text(encoding="utf-8")
        match = re.search(
            r"static uint32_t\s+Rc95LdrBiosStage1Crc32\([^)]*\)\s*\{.*?\n\}",
            stage, re.S)
        self.assertIsNotNone(match)
        self.run_packer()
        image = self.output.read_bytes()
        lba, length, address, expected, flags = SEGMENT.unpack_from(
            image, 3 * 512 + B95I.size)
        self.assertEqual((address, length, flags), (0x100000, 0x82000, 0))
        payload = image[lba * 512:lba * 512 + length]
        self.assertEqual(expected, zlib.crc32(payload))
        binary = self.root / "payload.bin"
        binary.write_bytes(payload)
        source = self.root / "crc.c"
        executable = self.root / "crc-test.exe"
        source.write_text(
            "#include <stdint.h>\n#include <stddef.h>\n#include <stdio.h>\n"
            + match.group(0) + "\n"
            + r"""
int main(int argc, char **argv)
{
    uint8_t bytes[0x82000];
    uint64_t base = (uintptr_t)bytes;
    uint64_t bottom = base + 0x2000, top = base + 0x82000;
    uint32_t expected = EXPECTED;
    FILE *f;
    if (argc != 2 || !(f = fopen(argv[1], "rb"))) return 1;
    if (fread(bytes, 1, sizeof(bytes), f) != sizeof(bytes)) return 2;
    fclose(f);
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), bottom, top) != expected)
        return 3;
    /* Simulate return address, shadow space and C stack writes. */
    bytes[0x2000] = 0x55;
    bytes[0x81fd8] = 0x42;
    bytes[0x81fff] = 0xa5;
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), 0, 0) == expected)
        return 4;
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), bottom, top) != expected)
        return 5;
    bytes[0x1fff] ^= 1;
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), bottom, top) == expected)
        return 6;
    bytes[0x1fff] ^= 1;
    /* Also exercise an interior stack range: top is exclusive. */
    bytes[0x81fd8] = bytes[0x81fff] = 0;
    top = base + 0x4000;
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), bottom, top) != expected)
        return 7;
    bytes[0x4000] ^= 1;
    if (Rc95LdrBiosStage1Crc32(bytes, sizeof(bytes), bottom, top) == expected)
        return 8;
    return 0;
}
""".replace("EXPECTED", str(expected) + "u"), encoding="utf-8")
        subprocess.run([compiler, "-std=c99", str(source), "-o", str(executable)],
                       check=True, capture_output=True, text=True)
        result = subprocess.run([str(executable), str(binary)], capture_output=True,
                                text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_requires_cd_boot_sector_and_output_together(self):
        result = subprocess.run(
            self.command("--cd-boot-sector", str(self.cd_boot_sector)),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must be supplied together", result.stderr)

    def test_rejects_nonstandard_cd_stage1_load_address(self):
        result = subprocess.run(
            self.command("--stage1-load-address", "0x9000",
                         "--cd-boot-sector", str(self.cd_boot_sector),
                         "--cd-boot-image", str(self.cd_boot_image)),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("linked for physical address 0x8000", result.stderr)

    def test_rejects_non_512_byte_bios_sector_size(self):
        for sector_size in (1024, 2048, 4096):
            with self.subTest(sector_size=sector_size):
                boot = bytearray(sector_size)
                boot[510:512] = bytes((0x55, 0xAA))
                self.boot.write_bytes(boot)
                result = subprocess.run(self.command("--sector-size", str(sector_size)),
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("requires 512-byte sectors", result.stderr)
                self.assertFalse(self.output.exists())

    def test_accepts_maximum_cs_zero_stage1_extent(self):
        stage1 = bytearray(0x8000)
        B95C.pack_into(stage1, 64, 0x43353942, 2, B95C.size,
                       0, 0, 0, 0, 0, 9)
        self.stage1.write_bytes(stage1)
        self.run_packer("--stage1-entry-offset", "0")
        image = self.output.read_bytes()
        fields = B95S.unpack_from(image, 512)
        self.assertEqual(fields[3:6], (0x8000, 0x8000, 0))
        stage1_image = image[2 * 512:2 * 512 + len(stage1)]
        self.assertEqual(fields[6], zlib.crc32(stage1_image) & 0xFFFFFFFF)
        self.assertEqual(B95C.unpack_from(stage1_image, 64),
                         (0x43353942, 2, 32, 0x100000,
                          0x100100, 0x182000, 0x100200, 66, 9))
        self.assertEqual(stage1_image[:64], stage1[:64])
        self.assertEqual(stage1_image[64 + B95C.size:],
                         stage1[64 + B95C.size:])

    def test_rejects_stage1_extent_one_byte_past_cs_zero_limit(self):
        self.stage1.write_bytes(bytes(0x8001))
        result = subprocess.run(self.command(), capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("end at or below 0x10000", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_stage1_entry_above_16_bit_ip(self):
        self.stage1.write_bytes(bytes(0x8000))
        result = subprocess.run(self.command("--stage1-entry-offset", "0x8000"),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("entry offset", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_missing_boot_signature(self):
        self.boot.write_bytes(bytes(512))
        self.run_packer(expect=1)
        self.assertFalse(self.output.exists())

    def test_rejects_stage1_entry_outside_image(self):
        result = subprocess.run(
            self.command("--stage1-entry-offset", str(len(self.stage1.read_bytes()))),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("entry offset", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_stage1_below_reserved_floor(self):
        result = subprocess.run(self.command("--stage1-load-address", "0x7000"),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("linked for physical address 0x8000", result.stderr)

    def test_rejects_stage1_outside_cs_zero_window(self):
        result = subprocess.run(self.command("--stage1-load-address", "0x9fff0"),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("linked for physical address 0x8000", result.stderr)

    def test_rejects_entry_outside_manifest_segments(self):
        command = self.command("--entry", "0x200000")
        command[command.index("--entry") + 1] = "0x200000"
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("entry address", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_overlapping_manifest_load_ranges(self):
        second = self.root / "second.bin"
        second.write_bytes(b"second")
        result = subprocess.run(self.command("--segment", f"0x100000:{second}"),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("overlapping physical", result.stderr)

    def test_rejects_empty_manifest_segment(self):
        empty = self.root / "empty.bin"
        empty.write_bytes(b"")
        result = subprocess.run(self.command("--segment", f"0x100000:{empty}"),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("empty image", result.stderr)

    def test_ignores_b95c_signature_immediate_without_config_header(self):
        stage1 = bytearray(self.stage1.read_bytes())
        struct.pack_into("<I", stage1, 16, 0x43353942)
        self.stage1.write_bytes(stage1)
        self.run_packer()
        self.assertTrue(self.output.exists())

    def test_rejects_missing_b95c_configuration(self):
        self.stage1.write_bytes(bytes(256))
        result = subprocess.run(self.command(), capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("exactly one 32-byte B95C", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_duplicate_b95c_configurations(self):
        stage1 = bytearray(self.stage1.read_bytes())
        stage1[128:128 + B95C.size] = stage1[64:64 + B95C.size]
        self.stage1.write_bytes(stage1)
        result = subprocess.run(self.command(), capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("exactly one 32-byte B95C", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_unaligned_provider_address(self):
        result = subprocess.run(
            self.command("--stage1-provider-address", "0x101001"),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("platform provider", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_protected_stack_outside_loaded_extent(self):
        result = subprocess.run(
            self.command("--stage1-stack-top", "0x108000"),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("protected stack top", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_stage1_entry_that_disagrees_with_b95i_entry(self):
        result = subprocess.run(
            self.command("--stage1-entry-address", "0x100300"),
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must match the B95I image entry", result.stderr)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
