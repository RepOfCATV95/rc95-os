#!/usr/bin/env python3
"""Build the GAS RT64 image and prove everything shipped derives from it.

1. The flat image links/extracts exactly as bios/CMakeLists.txt does.
2. It satisfies the ABI validators (python and the CMake post-link checker).
3. The checked-in MASM twin carries exactly the same bytes.
4. The checked-in MASM twin is what the generator emits (no hand edits).

Exit 77 (CTest skip) when a GNU toolchain is unavailable.
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile


def fail(message):
    raise SystemExit(f"RT64 sync failed: {message}")


def run(cmd, **kw):
    result = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if result.returncode:
        fail(f"{' '.join(map(str, cmd))}\n{result.stdout}{result.stderr}")
    return result


def masm_bytes(path):
    data = bytearray()
    for raw in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        line = raw.split(";", 1)[0].strip()
        if line.upper().startswith("DB "):
            data.extend(int(t.strip()[:-1], 16) for t in line[3:].split(","))
    return bytes(data)


def main():
    if len(sys.argv) != 2:
        fail("usage: amd64_rt64_masm_sync_tests.py BIOS_DIR")
    bios = pathlib.Path(sys.argv[1]).resolve()
    tests = pathlib.Path(__file__).resolve().parent
    cc, ld, objcopy = (os.environ.get(n, d) for n, d in
                       (("CC", "gcc"), ("LD", "ld"), ("OBJCOPY", "objcopy")))
    for tool in (cc, ld, objcopy, "nm", "cmake"):
        if not shutil.which(tool):
            print(f"SKIP: {tool} not found")
            return 77

    with tempfile.TemporaryDirectory(prefix="rt64-sync-") as tmp:
        t = pathlib.Path(tmp)
        # The production GNU-target Clang build uses GNU binutils to
        # assemble this byte-exact island. Match that pipeline for MASM sync.
        assembler_flags = ["-fno-integrated-as"] if "clang" in run([cc, "--version"]).stdout.lower() else []
        run([cc, *assembler_flags, "-m64", "-x", "assembler-with-cpp", "-c",
             str(bios / "arch/amd64/gas/transition_image.S"), "-o", str(t / "rt64.o")])
        run([ld, "-m", "elf_x86_64", "-Ttext", "0", "-e",
             "Rc95LdrBiosAmd64TransitionImageStart", "-o", str(t / "rt64.elf"), str(t / "rt64.o")])
        run([objcopy, "-O", "binary", "-j", ".text", str(t / "rt64.elf"), str(t / "rt64.bin")])
        image = (t / "rt64.bin").read_bytes()

        run([sys.executable, str(tests / "amd64_transition_image_tests.py"), str(t / "rt64.bin")])
        run(["cmake", f"-DFILE={t / 'rt64.bin'}", "-P",
             str(bios / "tools/check_amd64_transition_image.cmake")])

        size = int.from_bytes(image[12:16], "little")
        twin = masm_bytes(bios / "arch/amd64/transition_image.S")
        if twin != image[:size]:
            first = next((i for i, (a, b) in enumerate(zip(twin, image)) if a != b), min(len(twin), size))
            fail(f"MASM twin differs from the GAS image (sizes {len(twin)} vs {size}, first diff at {first:#x}); "
                 "regenerate with bios/tools/gen_rt64_masm.py")

        run([sys.executable, str(bios / "tools/gen_rt64_masm.py"), "--elf", str(t / "rt64.elf"),
             "--bin", str(t / "rt64.bin"), "--out", str(t / "regen.S")])
        if (t / "regen.S").read_text() != (bios / "arch/amd64/transition_image.S").read_text():
            fail("checked-in transition_image.S is not the generator's output")
    print("RT64 GAS image, MASM twin and validators agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
