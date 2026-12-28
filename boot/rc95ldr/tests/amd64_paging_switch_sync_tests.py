#!/usr/bin/env python3
"""Compare the assembled GAS trampoline with the ML64 byte image."""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from amd64_rt64_masm_sync_tests import masm_bytes

def main():
    bios = pathlib.Path(sys.argv[1]).resolve()
    tools = [os.environ.get(k, v) for k, v in
             (("AS", "as"), ("OBJCOPY", "objcopy"), ("READELF", "readelf"))]
    if not all(shutil.which(t) for t in tools):
        print("SKIP: GNU assembler/binutils unavailable")
        return 77
    assembler, objcopy, readelf = tools
    with tempfile.TemporaryDirectory() as tmp:
        obj = pathlib.Path(tmp) / "switch.o"
        binary = obj.with_suffix(".bin")
        subprocess.run([assembler, "--64", "-o", str(obj),
                        str(bios / "arch/amd64/gas/paging_switch.S")], check=True)
        reloc = subprocess.check_output([readelf, "-rW", str(obj)], text=True,
                                        env=dict(os.environ, LC_ALL="C"))
        if "There are no relocations" not in reloc:
            raise SystemExit("Paging switch must be relocation-free")
        subprocess.run([objcopy, "-O", "binary", "-j", ".text",
                        str(obj), str(binary)], check=True)
        gas = binary.read_bytes()
        masm = masm_bytes(bios / "arch/amd64/paging_switch.S")
        if not gas or gas != masm:
            offset = next((i for i, (a, b) in enumerate(zip(gas, masm))
                           if a != b), min(len(gas), len(masm)))
            raise SystemExit(f"Paging switch mismatch at {offset:#x}: GAS={len(gas)}, MASM={len(masm)}")
        # Regression: validate the continuation before stack writes or CR updates.
        source = (bios / "arch/amd64/gas/paging_switch.S").read_text()
        body = source.split(".Lready:", 1)[1].split(".Lstop64:", 1)[0]
        required = ["mov rax, rdx", "shr rax, 32", "jnz .Lstop64",
                    "test edx, edx", "jz .Lstop64", "mov rsp, rcx"]
        positions = [body.find(token) for token in required]
        if -1 in positions or positions != sorted(positions):
            raise SystemExit("Paging switch lacks ordered continuation guard")
        print(f"Paging switch images agree: {len(gas)} bytes, no relocations")
    return 0

if __name__ == "__main__":
    sys.exit(main())
