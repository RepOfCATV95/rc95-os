#!/usr/bin/env python3
"""Execute production Stage-1 routines under QEMU with synthetic BIOS E820."""
import pathlib
import os
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
import sys
import zlib

SOURCE = pathlib.Path(__file__).resolve().parents[1] / "bios/arch/i386/gas/stage1.S"
TOOLS = ("as", "ld", "qemu-system-i386")
BOOT = """
.intel_syntax noprefix
.code16
.global _start
_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x6e00
    sti
    mov bx, 0x8000
    mov ax, 0x0208
    mov cx, 2
    xor dh, dh
    int 0x13
    jc bad
    ljmp 0, 0x8000
bad:
    mov al, 0x13
    out 0xf4, al
    hlt
.org 510
.word 0xaa55
"""

class Stage1ExecutionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        missing = [name for name in TOOLS if not shutil.which(name)]
        if missing:
            raise unittest.SkipTest("missing tools: " + ", ".join(missing))
        source = SOURCE.read_text(encoding="utf-8")
        cls.routines = source[source.index("CheckExtentE820:"):source.index("ReadExtended:")]
        cls.gdt = source[source.index("Stage1Gdt:"):source.index("Stage1Gdtr:")] + """
Stage1Gdtr:
    .word Stage1GdtEnd - Stage1Gdt - 1
    .long Stage1Gdt
"""

    def assemble_masm(self, root, name, source, address):
        # Translate only the test scaffold directives. Production MASM
        # instructions are taken directly from stage1.S.
        source = re.sub(r"(?m)^\s*\.(intel_syntax|code16|global)\b.*$", "", source)
        source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
        source = re.sub(r"HEX\(([0-9a-fA-F]+)\)", r"0\1h", source)
        source = re.sub(r"\b0x([0-9a-fA-F]+)\b", r"0\1h", source)
        source = re.sub(r"(?m)^\s*\.org 510$", "    DB (510 - ($ - _start)) DUP (0)", source)
        source = re.sub(r"(?m)^\s*\.balign (\d+)", r"ALIGN \1", source)
        for directive, masm in (("byte", "DB"), ("word", "DW"),
                                ("long", "DD"), ("quad", "DQ")):
            source = re.sub(r"\." + directive + r"\b", masm, source)
        source = source.replace("ljmp 0, 08000h", "DB 0eah\nDW 08000h, 0")
        source = ".386p\n_TEXT SEGMENT USE16 PUBLIC 'CODE'\nASSUME CS:_TEXT, DS:NOTHING, ES:NOTHING, SS:NOTHING\n" + source + "\n_TEXT ENDS\nEND\n"
        src = root / (name + ".asm")
        obj = root / (name + ".obj")
        binary = root / (name + ".bin")
        src.write_text(source, encoding="ascii")
        subprocess.run([self.ml, "/nologo", "/Cp", "/c", "/Ta", str(src),
                        "/Fo" + str(obj)], check=True, capture_output=True)
        subprocess.run([self.obj2bin, str(obj), str(binary), format(address, "x")],
                       check=True, capture_output=True)
        return binary.read_bytes()

    def execute(self, body, expected, data=""):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            def assemble(name, source, address):
                if getattr(self, "ml", None):
                    return self.assemble_masm(root, name, source, address)
                src = root / (name + ".s")
                obj = root / (name + ".o")
                binary = root / (name + ".bin")
                src.write_text(source, encoding="utf-8")
                subprocess.run(["as", "--32", "-o", str(obj), str(src)], check=True,
                               capture_output=True)
                subprocess.run(["ld", "-m", "elf_i386", "-Ttext", hex(address),
                                "--oformat", "binary", "-o", str(binary), str(obj)],
                               check=True, capture_output=True)
                return binary.read_bytes()
            boot = assemble("boot", BOOT, 0x7c00)
            stage = assemble("stage", """
.intel_syntax noprefix
.code16
.global _start
_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x6e00
    cld
""" + body + """
    mov al, 0x10
    jmp finish
Stage1Print:
    mov al, 0x12
    cmp si, OFFSET MemoryFailureText
    jne finish
    mov al, 0x11
finish:
    out 0xf4, al
    cli
    hlt
""" + self.routines + self.gdt + """
OuterBase: .long 0x100000
OuterEnd: .long 0x106000
E820Covered: .long 0
E820Budget: .long 0
MemoryFailureText: .byte 0
CrcFailureText: .byte 0
""" + data, 0x8000)
            self.assertEqual(len(boot), 512)
            self.assertLessEqual(len(stage), 4096)
            image = root / "test.img"
            image.write_bytes((boot + stage).ljust(1474560, b"\0"))
            result = subprocess.run([
                "qemu-system-i386", "-machine", "pc", "-m", "32",
                "-drive", f"file={image},format=raw,if=floppy",
                "-boot", "a", "-display", "none", "-serial", "none",
                "-monitor", "none", "-no-reboot", "-no-shutdown",
                "-device", "isa-debug-exit,iobase=0xf4,iosize=4",
            ], timeout=15, capture_output=True)
            self.assertEqual(result.returncode, (expected << 1) | 1,
                             result.stderr.decode(errors="replace"))

    def e820(self, entries, expected, mode=0, size=24):
        # Install a real-mode IVT handler. EBX is the continuation index.
        records = b"".join(struct.pack("<QQII", *entry) for entry in entries)
        data = ".balign 4\nMap: .byte " + ",".join(map(str, records)) + "\n"
        body = """
    mov word ptr [0x54], OFFSET FakeE820
    mov word ptr [0x56], 0
    call CheckExtentE820
    jmp E820Done
FakeE820:
    push bp
    mov bp, sp
    push si
    push di
    push ds
    push ax
    xor ax, ax
    mov ds, ax
    pop ax
    mov esi, ebx
    imul esi, esi, 24
    add si, OFFSET Map
    mov cx, 12
    cld
    rep movsw
    inc ebx
    cmp ebx, COUNT
    jb More
    xor ebx, ebx
More:
    mov eax, 0x534d4150
    mov ecx, SIZE
    and word ptr [bp+6], 0xfffe
    MODE
    pop ds
    pop di
    pop si
    pop bp
    iret
E820Done:
"""
        modes = {0: "", 1: "or word ptr [bp+6], 1",
                 2: "xor eax, eax", 3: "xor ebx, ebx\ninc ebx"}
        body = body.replace("COUNT", str(len(entries))).replace("SIZE", str(size))
        body = body.replace("MODE", modes[mode])
        self.execute(body, expected, data)

    def test_e820_firmware_responses(self):
        ram = (0x100000, 0x6000, 1, 1)
        reserved = (0x102000, 0x1000, 2, 1)
        for name, entries, expected, mode, size in [
            ("usable", [ram], 0x10, 0, 24),
            ("legacy", [ram], 0x10, 0, 20),
            ("reserved-after-usable", [ram, reserved], 0x11, 0, 24),
            ("reserved-before-usable", [reserved, ram], 0x11, 0, 24),
            ("disabled-reserved", [ram, (*reserved[:3], 0)], 0x10, 0, 24),
            ("short-range", [(0x100000, 0x5000, 1, 1)], 0x11, 0, 24),
            ("carry", [ram], 0x11, 1, 24),
            ("bad-signature", [ram], 0x11, 2, 24),
            ("short-descriptor", [ram], 0x11, 0, 19),
            ("repeated-continuation", [ram, ram], 0x11, 3, 24),
        ]:
            with self.subTest(name=name):
                self.e820(entries, expected, mode, size)

    def test_crc_actual_high_memory_readback(self):
        # Initialize 24 KiB at 1 MiB using real-mode HMA addressing.
        # Port 92 enables A20; FFFF:0010 is physical 0x100000.
        expected = zlib.crc32(bytes(0x6000))
        for offset in (None, 0, 0x1fff, 0x2000, 0x4000, 0x5fff):
            with self.subTest(offset=offset):
                body = """
    in al, 0x92
    or al, 2
    and al, 0xfe
    out 0x92, al
    mov ax, 0xffff
    mov es, ax
    mov di, 0x10
    xor ax, ax
    mov cx, 0x3000
    rep stosw
"""
                if offset is not None:
                    body += f"    mov byte ptr es:[{offset + 16}], 1\n"
                body += """
    xor ax, ax
    mov es, ax
    mov si, OFFSET Record
    call VerifyLoadedSegment
"""
                data = f"Record: .quad 0, 0x6000, 0x100000\n.long {expected}, 0\n"
                self.execute(body, 0x10 if offset is None else 0x12, data)

class MasmStage1ExecutionTests(Stage1ExecutionTests):
    """Run the same fault matrix with ML and the production COFF converter."""
    @classmethod
    def setUpClass(cls):
        cls.ml = os.environ.get("RC95LDR_ML") or shutil.which("ml.exe") or shutil.which("ml")
        cls.obj2bin = (os.environ.get("RC95LDR_OBJ2BIN") or
                       shutil.which("obj2bin.exe") or shutil.which("obj2bin"))
        if not cls.ml or not cls.obj2bin or not shutil.which("qemu-system-i386"):
            raise unittest.SkipTest("requires ML, obj2bin and qemu-system-i386")
        source = SOURCE.parent.parent / "stage1.S"
        source = source.read_text(encoding="utf-8")
        cls.routines = source[source.index("CheckExtentE820:"):source.index("ReadExtended:")]
        cls.gdt = source[source.index("Stage1Gdt:"):source.index("ALIGN 4", source.index("Stage1Gdtr:"))]


if __name__ == "__main__":
    program = unittest.main(exit=False)
    result = program.result
    if not result.wasSuccessful():
        sys.exit(1)
    if result.testsRun == 0 and result.skipped:
        sys.exit(77)
    sys.exit(0)
