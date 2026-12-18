#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Builds the BIOS PE modules with MinGW-w64
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Build veneer.exe and winload.exe (BIOS PE modules) for i386 with MinGW-w64.

  build_bios_modules.py --source-root <tree> --out <dir>

The BIOS module loader accepts an executable (not DLL) PE32 for i386 with a
relocation directory and no imports. The C runtime comes from the EFI smoke
build's smoke_runtime.c; a real ReactOS build links libcntpr instead.
"""
import argparse
import os
import struct
import subprocess
import sys

CC = "i686-w64-mingw32-gcc"
HERE = os.path.dirname(os.path.abspath(__file__))
SMOKE = os.path.join(HERE, "..", "efi_smoke")

MODULES = {
    # name: (entry symbol, entry sources, library directories)
    "veneer.exe": ("_Rc95VeneerModuleEntry", ["veneer/module_entry.c"], ["veneer", "core"]),
    "winload.exe": ("_Rc95WinloadModuleEntry", ["bios/winload_module.c", "bios/winload_entry.c"],
                    ["winload", "core", "bcd", "textui"]),
}
EXCLUDE = {"winload/amd64transfer.c", "winload/cmbootadapter.c"}


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(" ".join(cmd[:5]) + " ...\n" + r.stderr[-2500:])
        raise SystemExit(1)
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-root", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    root = os.path.abspath(a.source_root)
    rc = os.path.join(root, "boot/rc95ldr")
    sdk = os.path.join(root, "sdk/include")
    out = os.path.abspath(a.out)
    os.makedirs(os.path.join(out, "obj"), exist_ok=True)

    inc = [os.path.join(rc, d, "include") for d in ("winload", "core", "bios", "veneer", "bcd", "fs", "firmware", "textui")]
    inc = [p for p in inc if os.path.isdir(p)]
    inc += [os.path.join(sdk, "reactos/libs"), sdk]
    cflags = ["-std=gnu99", "-include", "guiddef.h", "-DNTDDI_VERSION=0x06010000", "-D_WIN32_WINNT=0x0601",
              "-ffreestanding", "-fno-stack-protector", "-O1", "-ffunction-sections", "-fdata-sections", "-w",
              "-DRC95LDR_BIOS_NATIVE_I386=1"]

    def compile(src):
        # core/include and winload/include both ship an rc95ldrentry.h: a source
        # must see its own directory's header first (bios/ prefers winload's).
        own = os.path.join(os.path.dirname(src), "include")
        first = [own] if own in inc else []
        if "/bios/" in src:
            first += [p for p in inc if p.endswith("winload/include") and p not in first]
        order = first + [p for p in inc if p not in first]
        o = os.path.join(out, "obj", os.path.relpath(src, root).replace("/", "_") + ".o")
        run([CC] + cflags + ["-I" + p for p in order] + ["-c", src, "-o", o])
        return o

    for name, (entry, units, libdirs) in MODULES.items():
        lib_srcs = []
        for d in libdirs:
            for f in sorted(os.listdir(os.path.join(rc, d))):
                rel = f"{d}/{f}"
                if f.endswith(".c") and rel not in EXCLUDE \
                        and rel not in units and rel != "veneer/module_entry.c":
                    lib_srcs.append(os.path.join(rc, rel))
        lib_srcs.append(os.path.join(SMOKE, "smoke_runtime.c"))
        archive = os.path.join(out, name + ".a")
        if os.path.exists(archive):
            os.remove(archive)
        asm_objs = []
        if "winload" in libdirs:
            # Processor-state transitions, in the <asm.inc> dialect shared by ml and GNU as.
            gen = os.path.join(out, "gen")
            os.makedirs(gen, exist_ok=True)
            # ks386.inc is generated from the NT headers in a real build. The harness
            # only needs the CONTEXT field offsets the (never executed here) resume
            # path names; they are the documented x86 CONTEXT layout (winnt.h).
            ctx = [("SegGs", 0x8C), ("SegFs", 0x90), ("SegEs", 0x94), ("SegDs", 0x98), ("Edi", 0x9C),
                   ("Esi", 0xA0), ("Ebx", 0xA4), ("Edx", 0xA8), ("Ecx", 0xAC), ("Eax", 0xB0),
                   ("Ebp", 0xB4), ("Eip", 0xB8), ("SegCs", 0xBC), ("Eflags", 0xC0), ("Esp", 0xC4),
                   ("SegSs", 0xC8)]
            with open(os.path.join(gen, "ks386.inc"), "w") as f:
                f.write("".join(f".equ Cs{n}, {v:#x}\n" for n, v in ctx))
            for n, srcfile in (("i386_resume", "winload/arch/i386/resume.S"), ("i386_transfer", "winload/arch/i386/gas/transfer.S")):
                o = os.path.join(out, "obj", n + ".o")
                run([CC, "-c", "-x", "assembler-with-cpp", "-D__ASM__", "-D_X86_", "-D_M_IX86", "-I" + gen,
                     "-I" + os.path.join(sdk, "asm"), "-I" + sdk, os.path.join(rc, srcfile), "-o", o])
                asm_objs.append(o)
        run(["i686-w64-mingw32-ar", "rcs", archive] + [compile(s) for s in lib_srcs] + asm_objs)
        entry_objs = [compile(os.path.join(rc, u)) for u in units]
        img = os.path.join(out, name)
        run([CC, "-nostdlib", "-Wl,--subsystem,native", "-Wl,-e," + entry, "-Wl,--dynamicbase",
             "-Wl,--gc-sections", "-Wl,--image-base,0x400000", "-Wl,--file-alignment,0x200",
             "-Wl,--section-alignment,0x1000", "-o", img] + entry_objs + [archive, "-lgcc"])
        run(["i686-w64-mingw32-strip", "--strip-all", img])
        # MinGW emits an empty import directory; the module loader maps without a
        # resolver and rejects any import directory, so drop the empty one.
        b = bytearray(open(img, "rb").read())
        pe = struct.unpack_from("<I", b, 0x3C)[0]
        assert b[pe:pe + 4] == b"PE\0\0" and struct.unpack_from("<H", b, pe + 24)[0] == 0x10B
        struct.pack_into("<II", b, pe + 24 + 96 + 8, 0, 0)
        open(img, "wb").write(b)
        print("built", img, os.path.getsize(img))


if __name__ == "__main__":
    main()
