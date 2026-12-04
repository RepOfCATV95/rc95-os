#!/usr/bin/env python3
"""Guard the AMD64 real-mode island's BIOS input-register load ordering."""
import pathlib
import re
import sys


def fail(message: str) -> None:
    raise SystemExit(f"AMD64 BIOS island source contract failed: {message}")


def check(path: pathlib.Path) -> None:
    source = path.read_text(encoding="utf-8")
    # Restrict the check to the service entry, before the fixed BIOS return
    # continuation. Both assembler dialects share these Intel-syntax ops.
    lower = source.lower()
    match = re.search(r"(?im)^\s*(?:\.org\s+0x400|org\s+hex\(0400\))", lower)
    if not match:
        fail(f"{path}: fixed 0x400 return boundary missing")
    entry = lower[:match.start()]

    required = (
        r"pop\s+ax",
        r"and\s+ax,\s*(?:0xfcff|hex\(0fcff\))",
        r"push\s+ax",
        r"popf",
        r"mov\s+eax,\s*dword ptr cs:\[islandinputeax\]",
        r"mov\s+ebx,\s*dword ptr cs:\[islandinputebx\]",
        r"mov\s+ecx,\s*dword ptr cs:\[islandinputecx\]",
        r"mov\s+edx,\s*dword ptr cs:\[islandinputedx\]",
        r"mov\s+esi,\s*dword ptr cs:\[islandinputesi\]",
        r"mov\s+edi,\s*dword ptr cs:\[islandinputedi\]",
        r"mov\s+ebp,\s*dword ptr cs:\[islandinputebp\]",
        r"push\s+word ptr cs:\[islandvectorsegment\]",
        r"push\s+word ptr cs:\[islandvectoroffset\]",
        r"(?m)^\s*retf\s*$",
    )
    positions = []
    for pattern in required:
        found = re.search(pattern, entry)
        if not found:
            fail(f"{path}: missing required entry operation {pattern}")
        positions.append(found.start())
    if positions != sorted(positions):
        fail(f"{path}: BIOS GPRs must be loaded after AX prepares IF/TF")

    # No instruction may write AX/EAX after the requested EAX is restored and
    # before the far transfer to the IVT handler.
    tail = entry[re.search(required[4], entry).end():positions[-1]]
    for line in tail.splitlines():
        code = line.split("/*", 1)[0].strip()
        if re.match(r"(?i)^(?:mov|xor|and|or|add|sub|inc|dec|pop|lea)\s+(?:e?ax)\b", code):
            fail(f"{path}: AX/EAX clobber after BIOS EAX load: {code}")


def main() -> None:
    if len(sys.argv) != 3:
        fail("usage: amd64_bios_island_source_tests.py GAS_ISLAND MASM_ISLAND")
    paths = [pathlib.Path(arg) for arg in sys.argv[1:]]
    if not all(path.is_file() for path in paths):
        fail("both GAS and MASM island sources must exist")
    for path in paths:
        check(path)


if __name__ == "__main__":
    main()
