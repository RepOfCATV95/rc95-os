#!/usr/bin/env python3
# PROJECT:    RC95-OS RC95LDR
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Regress GNU BIOS assembly, PE section capture and LTO linking
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Host-only build tests; no firmware or privileged instruction execution."""
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def run(*args):
    return subprocess.check_output([str(arg) for arg in args], text=True)


def main():
    if platform.system() != "Linux" or platform.machine() not in ("x86_64", "amd64"):
        return 77
    tools = ("gcc", "ld", "objcopy", "nm", "objdump")
    if not all(shutil.which(tool) for tool in tools):
        return 77
    # The PE test uses relocation-free synthetic COFF objects, not a MinGW
    # compiler. It specifically checks the production GNU linker script.
    if "i386pep" not in run("ld", "-V") or "i386pe" not in run("ld", "-V"):
        return 77
    with tempfile.TemporaryDirectory() as tmp:
        out = pathlib.Path(tmp)
        script = ROOT / "bios/image.ld"
        adapter = ROOT / "bios/arch/amd64/gas/transition.S"
        for windows in (False, True):
            obj = out / ("adapter-win.o" if windows else "adapter-sysv.o")
            defines = ["-D_WIN32"] if windows else []
            run("gcc", "-m64", *defines, "-c", adapter, "-o", obj)
            asm = run("objdump", "-d", "-Mintel", obj)
            packet = "0x60" if windows else "0x48"
            image = "0x68" if windows else "0x40"
            reserve = "0x28" if windows else "0x8"
            assert f"rbx,QWORD PTR [rsp+{packet}]" in asm
            assert f"rdx,QWORD PTR [rsp+{image}]" in asm
            assert f"sub    rsp,{reserve}" in asm
            assert f"add    rsp,{reserve}" in asm

        # Raw bootstrap code must assemble in both native paging variants.
        for source in sorted((ROOT / "bios/arch/i386/gas").glob("*.S")):
            run("gcc", "-m32", "-I" + str(ROOT / "bios/include"),
                "-c", source, "-o", out / (source.stem + ".o"))
        run("gcc", "-m32", "-DRC95LDR_STAGE1_LONG_MODE=1",
            "-I" + str(ROOT / "bios/include"), "-c",
            ROOT / "bios/arch/i386/gas/stage1.S", "-o", out / "stage1-long.o")

        for bits, emulation, fmt in ((32, "i386pe", "pe-i386"),
                                      (64, "i386pep", "pe-x86-64")):
            source = out / "fixture.S"
            source.write_text('''
.section .b95st,"aw"
.byte 1
.section .b95pv,"aw"
.byte 2
.section .b95sk,"aw"
.space 0x80000
.section .text$entry,"ax"
.globl Rc95LdrBiosStage1Main
Rc95LdrBiosStage1Main: ret
.section .rdata$test,"a"
.globl ReadMarker
ReadMarker: .ascii "RC95-read-marker"
.section .data$test,"aw"
.globl DataMarker
DataMarker: .ascii "RC95-data-marker"
.section .bss$test,"aw",@nobits
.globl ZeroMarker
ZeroMarker: .space 1234
''', encoding="ascii")
            elf, coff, pe, raw = (out / x for x in
                                  ("fixture.o", "fixture.coff", "fixture.pe", "fixture.bin"))
            run("gcc", f"-m{bits}", "-c", source, "-o", elf)
            run("objcopy", "-O", fmt, elf, coff)
            run("ld", "-m", emulation, "--image-base=0xff000",
                "-T", script, "--defsym=RC95LDR_BIOS_IMAGE_LOAD=0x100000",
                "-e", "Rc95LdrBiosStage1Main", "-o", pe, coff)
            run("objcopy", "-O", "binary", "-j", ".b95", pe, raw)
            data = raw.read_bytes()
            symbols = {}
            for line in run("nm", pe).splitlines():
                fields = line.split()
                if len(fields) == 3:
                    symbols[fields[2]] = int(fields[0], 16)
            for name, marker in (("ReadMarker", b"RC95-read-marker"),
                                 ("DataMarker", b"RC95-data-marker"),
                                 ("ZeroMarker", bytes(1234))):
                start = symbols[name] - 0x100000
                assert 0 <= start <= len(data) - len(marker)
                assert data[start:start + len(marker)] == marker
            assert 0 <= symbols["Rc95LdrBiosStage1Main"] - 0x100000 < len(data)
            assert len(data) % 4096 == 0

        # The GCC driver must load the LTO plugin and resolve compiler
        # arithmetic helpers without linking a hosted runtime.
        c = out / "lto.c"
        c.write_text('''
__attribute__((section(".b95st"),used)) char startup=1;
__attribute__((section(".b95pv"),used)) char provider=2;
__attribute__((section(".b95sk"),used)) char stack[0x80000];
volatile unsigned __int128 lhs=1, rhs=2, result;
void Rc95LdrBiosStage1Main(void) { result=lhs/rhs; for (;;) {} }
''', encoding="ascii")
        obj, linked = out / "lto.o", out / "lto.elf"
        run("gcc", "-m64", "-ffreestanding", "-fno-pie", "-fno-stack-protector",
            "-flto", "-fno-fat-lto-objects", "-c", c, "-o", obj)
        run("gcc", "-m64", "-nostdlib", "-static-libgcc", "-no-pie",
            "-Wl,--build-id=none", "-Wl,-T," + str(script),
            "-Wl,--defsym=RC95LDR_BIOS_IMAGE_LOAD=0x100000",
            "-Wl,-e,Rc95LdrBiosStage1Main", "-Wl,--gc-sections",
            "-o", linked, obj, "-Wl,--start-group", "-lgcc", "-Wl,--end-group")
        assert "__udivti3" in run("nm", linked)
        assert not run("nm", "-u", linked).strip()
    return 0


if __name__ == "__main__":
    sys.exit(main())
