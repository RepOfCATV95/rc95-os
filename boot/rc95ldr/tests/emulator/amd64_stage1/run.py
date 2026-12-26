#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Boot the real AMD64 Stage 1 (protected mode -> long mode) in QEMU
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Build the long-mode Stage 1, package it with a 64-bit test payload and boot
it under QEMU/SeaBIOS.

SeaBIOS ignores the EDD 3.0 flat 64-bit buffer address Stage 1 uses to read
above 1 MiB, so the EDD loads cannot run there. A tiny test boot sector reads
Stage 1 and the B95I manifest with legacy INT 13h, QEMU's loader device places
the payload at 1 MiB, and execution resumes at Stage 1's AllSegmentsLoaded.
Everything from there - B95H, protected-mode entry, page-table/GDT
construction and the switch to IA-32e mode - is the production code. The
payload verifies CR0/CR3/CR4/EFER, selectors, the SysV/Win64 argument
registers, stack alignment, the empty IDT, the PT0 permission bands, the
identity map, SSE and the GDT, and reports through COM1 and the debug-exit
device (exit status 33 = pass).

Usage: run.py BIOS_DIR [WORK_DIR]. Exit 77 (CTest skip) if qemu or the GNU
toolchain is unavailable.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

PASS_STATUS = 33


def need(tool):
    if not shutil.which(tool):
        print(f"{tool} not found: skipping")
        raise SystemExit(77)


def run(cmd, **kw):
    result = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if result.returncode:
        raise SystemExit(f"{' '.join(map(str, cmd))} failed:\n{result.stdout}{result.stderr}")
    return result


def symbols(elf):
    table = {}
    for line in run(["nm", str(elf)]).stdout.splitlines():
        parts = line.split()
        if len(parts) == 3:
            table[parts[2]] = int(parts[0], 16)
    return table


def main():
    for tool in ("gcc", "ld", "objcopy", "nm", "qemu-system-x86_64"):
        need(tool)
    bios = pathlib.Path(sys.argv[1]).resolve()
    here = pathlib.Path(__file__).resolve().parent
    work = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)

    # Stage 0 (shared real-mode sector) and the long-mode Stage 1.
    run(["gcc", "-m32", "-x", "assembler-with-cpp", "-c", str(bios / "arch/i386/gas/stage0.S"),
         "-o", str(work / "s0.o")])
    run(["ld", "-m", "elf_i386", "-e", "0", "-Ttext", "0x7c00", "-o", str(work / "s0.elf"), str(work / "s0.o")])
    run(["objcopy", "-O", "binary", "-j", ".text", str(work / "s0.elf"), str(work / "s0.bin")])
    run(["gcc", "-m32", "-x", "assembler-with-cpp", f"-I{bios / 'include'}",
         "-DRC95LDR_STAGE1_LONG_MODE=1", "-c", str(bios / "arch/i386/gas/stage1.S"),
         "-o", str(work / "s1.o")])
    run(["ld", "-m", "elf_i386", "-e", "Rc95LdrBiosStage1Entry", "-Ttext", "0x8000",
         "-o", str(work / "s1.elf"), str(work / "s1.o")])
    run(["objcopy", "-O", "binary", "-j", ".text", str(work / "s1.elf"), str(work / "s1.bin")])
    syms = symbols(work / "s1.elf")

    # 64-bit payload, 64 KiB at 1 MiB (entry at its first byte).
    run(["gcc", "-c", str(here / "payload.S"), "-o", str(work / "payload.o")])
    run(["ld", "-Ttext", "0x100000", "-e", "_start", "--no-warn-rwx-segments",
         "-o", str(work / "payload.elf"), str(work / "payload.o")])
    run(["objcopy", "-O", "binary", str(work / "payload.elf"), str(work / "payload.bin"),
         "--pad-to", "0x110000", "--gap-fill", "0"])

    run([sys.executable, str(bios / "tools/mkrc95biosimage.py"),
         "--boot-sector", str(work / "s0.bin"), "--stage1", str(work / "s1.bin"),
         "--output", str(work / "disk.img"), "--entry", "0x100000",
         "--stage1-entry-address", "0x100000", "--stage1-startup-address", "0x101000",
         "--stage1-provider-address", "0x101100", "--stage1-stack-top", "0x108000",
         "--segment", f"0x100000:{work / 'payload.bin'}"])

    # Test boot sector: Stage 1 is LBA 2.., the manifest follows it.
    stage1_sectors = (len((work / "s1.bin").read_bytes()) + 511) // 512
    run(["gcc", "-m32", "-x", "assembler-with-cpp",
         f"-DTARGET={syms['AllSegmentsLoaded']}",
         f"-DBOOTDRIVE_OFF={syms['BootDrive'] - 0x8000}",
         f"-DS1SECT={stage1_sectors}", f"-DMANSECT={3 + stage1_sectors}",
         "-c", str(here / "tboot.S"), "-o", str(work / "tboot.o")])
    run(["ld", "-m", "elf_i386", "-e", "0", "-Ttext", "0x7c00",
         "-o", str(work / "tboot.elf"), str(work / "tboot.o")])
    run(["objcopy", "-O", "binary", "-j", ".text", str(work / "tboot.elf"), str(work / "tboot.bin")])
    image = bytearray((work / "disk.img").read_bytes())
    sector = (work / "tboot.bin").read_bytes()
    image[0:512] = sector.ljust(512, b"\0")
    (work / "disk_t.img").write_bytes(image)

    for cpu in ("max", "qemu64"):
        serial = work / f"serial_{cpu}.log"
        serial.unlink(missing_ok=True)
        result = subprocess.run(
            ["qemu-system-x86_64", "-cpu", cpu, "-m", "128", "-display", "none", "-no-reboot",
             "-serial", f"file:{serial}",
             "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
             "-device", f"loader,file={work / 'payload.bin'},addr=0x100000,force-raw=on",
             "-drive", f"file={work / 'disk_t.img'},format=raw,if=ide"],
            capture_output=True, text=True, timeout=60)
        log = serial.read_text() if serial.exists() else ""
        if result.returncode != PASS_STATUS or "S1LM PASS" not in log:
            raise SystemExit(f"cpu={cpu}: status {result.returncode}\n{log}{result.stderr}")
        print(f"cpu={cpu}: Stage 1 entered the 64-bit payload with the expected state")
    print("amd64 Stage-1 QEMU boot test passed")


if __name__ == "__main__":
    main()
