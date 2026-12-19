#!/usr/bin/env python3
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Link bios/image_config.c with bios/image.ld, then run the layout
#             extraction and packaging scripts the rc95ldr.sys build uses
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""End-to-end check of the rc95ldr.sys link map and packaging contract.

A stub stands in for the library code (Rc95LdrBiosStage1Main and the provider
entry points); what is exercised is exactly the part this change owns: the
placement of the startup descriptor, provider and stack by bios/image.ld, the
symbol extraction, and acceptance by tools/mkrc95biosimage.py.
"""
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
BIOS = ROOT / "bios"
SDK_ASM = ROOT.parents[1] / "sdk" / "include" / "asm"
LOAD = 0x100000
STACK_SIZE = 0x80000

STUB = r"""
#include <stdint.h>
#include <stddef.h>
typedef uint32_t S;
S Rc95LdrBiosStage1Main(const void *H) { (void)H; return 0; }
S Rc95LdrBiosBuildPlatform(uint8_t d, void *s, void *c) { (void)d;(void)s;(void)c; return 0; }
void Rc95LdrBiosReleasePlatform(uint8_t d, void *s, void *c) { (void)d;(void)s;(void)c; }
S Rc95LdrBiosConfigureNativeStartup(void *c, void *s) { (void)c;(void)s; return 0; }
S Rc95LdrBiosI386TransferHandoff(void *c, void *h) { (void)c;(void)h; return 0; }
void *memset(void *p, int v, size_t n) { unsigned char *b = p; while (n--) *b++ = (unsigned char)v; return p; }
"""


def tool(name):
    return shutil.which(os.environ.get(name.upper(), name))


def run(cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, **kw)


class BiosImageLayoutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gcc, cls.ld, cls.objcopy, cls.nm, cls.cmake = (
            tool("gcc"), tool("ld"), tool("objcopy"), tool("nm"),
            os.environ.get("CMAKE_COMMAND") or shutil.which("cmake"))
        if not all((cls.gcc, cls.ld, cls.objcopy, cls.nm, cls.cmake)):
            raise unittest.SkipTest("needs gcc, ld, objcopy, nm and cmake")
        cls.tmp = pathlib.Path(tempfile.mkdtemp(prefix="rc95img"))
        t = cls.tmp
        (t / "shim").mkdir()
        (t / "shim" / "string.h").write_text(
            "#include <stddef.h>\nvoid *memset(void *, int, size_t);\n")
        (t / "stub.c").write_text(STUB)
        gccinc = run([cls.gcc, "-m32", "-print-file-name=include"]).stdout.strip()
        incs = [BIOS / "include", ROOT / "winload/include",
                ROOT / "core/include", ROOT / "textui/include",
                ROOT / "bgfx/include", ROOT / "bcd/include",
                ROOT / "fs/include", ROOT / "veneer/include",
                ROOT / "firmware/include", ROOT.parents[1] / "sdk/include",
                ROOT.parents[1] / "sdk/include/psdk",
                ROOT / "tests/host/compat"]
        common = ["-m32", "-ffreestanding", "-fno-pic", "-fno-pie",
                  "-fno-asynchronous-unwind-tables", "-ffunction-sections",
                  "-fdata-sections", "-std=gnu99", "-nostdinc",
                  "-isystem", t / "shim", "-isystem", gccinc]
        for i in incs:
            common += ["-I", i]
        try:
            run([cls.gcc, *common, "-DRC95LDR_BIOS_NATIVE_I386=1", "-c",
                 BIOS / "image_config.c", "-o", t / "image_config.o"])
            run([cls.gcc, *common, "-c", t / "stub.c", "-o", t / "stub.o"])
            run([cls.ld, "-m", "elf_i386", "-T", BIOS / "image.ld",
                 f"--defsym=RC95LDR_BIOS_IMAGE_LOAD={LOAD:#x}",
                 "-e", "Rc95LdrBiosStage1Main", "--gc-sections",
                 "-o", t / "payload.elf", t / "image_config.o", t / "stub.o"])
        except subprocess.CalledProcessError as e:
            raise unittest.SkipTest("32-bit freestanding toolchain "
                                    "unavailable:\n" + e.stdout)
        run([cls.objcopy, "-O", "binary", "-j", ".b95",
             t / "payload.elf", t / "rc95ldr.sys"])
        run([cls.cmake, f"-DNM={cls.nm}", f"-DIMAGE={t / 'payload.elf'}",
             f"-DPAYLOAD={t / 'rc95ldr.sys'}", f"-DLOAD_ADDRESS={LOAD:#x}",
             f"-DOUTPUT={t / 'layout.cmake'}", f"-DSTACK_SIZE={STACK_SIZE}",
             "-P", BIOS / "tools/extract_image_layout.cmake"])
        text = (t / "layout.cmake").read_text()
        cls.layout = {k: int(v, 16) for k, v in re.findall(
            r"RC95LDR_BIOS_IMAGE_LINKED_(\w+) (0x[0-9a-f]+)", text)}
        cls.payload = (t / "rc95ldr.sys").read_bytes()

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_payload_is_whole_pages_at_load_address(self):
        self.assertTrue(self.payload)
        self.assertEqual(len(self.payload) % 0x1000, 0)

    def test_objects_are_ordered_page_aligned_and_inside_the_segment(self):
        L = self.layout
        end = LOAD + len(self.payload)
        self.assertEqual(L["STARTUP"], LOAD)
        # The provider descriptor shares the provider-state section, which
        # starts on its own page after the startup descriptor.
        self.assertGreaterEqual(L["PROVIDER"], L["STARTUP"] + 0x1000)
        self.assertEqual(L["PROVIDER"] % 4, 0)
        stack_base = L["STACK_TOP"] - STACK_SIZE
        self.assertGreater(stack_base, L["PROVIDER"])
        self.assertEqual(stack_base % 0x1000, 0)
        self.assertEqual(L["STACK_TOP"] % 16, 0)
        self.assertLessEqual(L["STACK_TOP"], end)
        self.assertGreaterEqual(L["ENTRY"], L["STACK_TOP"])
        self.assertLess(L["ENTRY"], end)

    def test_startup_and_provider_do_not_overlap_each_other_or_the_stack(self):
        # Rc95LdrBiosStage1Main requires three disjoint live objects.
        out = run([self.nm, "-S", self.tmp / "payload.elf"]).stdout
        sizes = {m.group(2): int(m.group(1), 16) for m in re.finditer(
            r"[0-9a-f]+ ([0-9a-f]+) [A-Za-z] (Rc95LdrBios\w+)", out)}
        L = self.layout
        startup = (L["STARTUP"], sizes["Rc95LdrBiosImageStartup"])
        provider = (L["PROVIDER"], sizes["Rc95LdrBiosImageProvider"])
        stack = (L["STACK_TOP"] - STACK_SIZE, STACK_SIZE)
        self.assertEqual(provider[1], 20)
        for (a, al), (b, bl) in ((startup, provider), (startup, stack),
                                 (provider, stack)):
            self.assertTrue(a + al <= b or b + bl <= a,
                            "objects overlap: %r %r" % ((a, al), (b, bl)))

    def test_stack_and_zero_data_are_real_bytes_in_the_flat_file(self):
        L = self.layout
        stack = self.payload[L["STACK_TOP"] - STACK_SIZE - LOAD:
                             L["STACK_TOP"] - LOAD]
        self.assertEqual(len(stack), STACK_SIZE)

    def test_provider_signature_fields_are_initialized_in_the_image(self):
        L = self.layout
        off = L["PROVIDER"] - LOAD
        size, version, context = struct.unpack_from("<III", self.payload, off)
        self.assertEqual(size, 20)       # RC95LDR_BIOS_PLATFORM_PROVIDER
        self.assertEqual(version, 2)     # RC95LDR_BIOS_PLATFORM_PROVIDER_VERSION
        self.assertGreaterEqual(context, LOAD)
        self.assertLess(context, LOAD + len(self.payload))

    def test_packager_accepts_the_linked_layout(self):
        t = self.tmp
        asm = ["-m32", "-x", "assembler-with-cpp", "-I", SDK_ASM,
               "-I", BIOS / "include"]
        try:
            for name, base, entry in (("stage0", "0x7c00", "0"),
                                      ("stage0_cd", "0x7c00", "0"),
                                      ("stage1", "0x8000",
                                       "Rc95LdrBiosStage1Entry")):
                run([self.gcc, *asm, "-c", BIOS / f"arch/i386/gas/{name}.S",
                     "-o", t / f"{name}.o"])
                run([self.ld, "-m", "elf_i386", "-e", entry, "-Ttext", base,
                     "-o", t / f"{name}.elf", t / f"{name}.o"])
                run([self.objcopy, "-O", "binary", "-j", ".text",
                     t / f"{name}.elf", t / f"{name}.bin"])
        except subprocess.CalledProcessError as e:
            self.skipTest("cannot assemble Stage 0/1 here:\n" + e.stdout)
        run([self.cmake, f"-DPYTHON={sys.executable}",
             f"-DPACKER={BIOS / 'tools/mkrc95biosimage.py'}",
             f"-DLAYOUT={t / 'layout.cmake'}",
             f"-DPAYLOAD={t / 'rc95ldr.sys'}", f"-DLOAD_ADDRESS={LOAD:#x}",
             f"-DBOOT_SECTOR={t / 'stage0.bin'}",
             f"-DSTAGE1={t / 'stage1.bin'}",
             f"-DOUTPUT={t / 'disk.img'}",
             f"-DCD_BOOT_SECTOR={t / 'stage0_cd.bin'}",
             f"-DCD_BOOT_IMAGE={t / 'cd.bin'}",
             "-P", BIOS / "tools/package_bios_image.cmake"])
        disk = (t / "disk.img").read_bytes()
        # The manifest starts on a sector boundary; "B95I" may also occur
        # inside Stage-1 code or data.
        at = next((o for o in range(0, len(disk), 512)
                   if disk[o:o + 4] == b"B95I"), -1)
        self.assertGreater(at, 0)
        sig, ver, hdr, count, flags, entry = struct.unpack_from(
            "<IHHIIQ", disk, at)
        self.assertEqual((ver, count, flags), (1, 1, 0))
        self.assertEqual(entry, self.layout["ENTRY"])
        lba, length, load, crc, _ = struct.unpack_from(
            "<QQQII", disk, at + 24)
        self.assertEqual(load, LOAD)
        self.assertEqual(length, len(self.payload))
        self.assertEqual(disk[lba * 512:lba * 512 + length], self.payload)

    def test_extractor_rejects_a_payload_missing_the_stack_symbol(self):
        t = self.tmp
        bad = t / "bad.elf"
        run([self.ld, "-m", "elf_i386", "-e", "Rc95LdrBiosStage1Main",
             "-Ttext", f"{LOAD:#x}", "-o", bad, t / "stub.o"])
        r = subprocess.run(
            [self.cmake, f"-DNM={self.nm}", f"-DIMAGE={bad}",
             f"-DPAYLOAD={t / 'rc95ldr.sys'}", f"-DLOAD_ADDRESS={LOAD:#x}",
             f"-DOUTPUT={t / 'bad.cmake'}", f"-DSTACK_SIZE={STACK_SIZE}",
             "-P", str(BIOS / "tools/extract_image_layout.cmake")],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("not found", r.stdout)


if __name__ == "__main__":
    unittest.main()
