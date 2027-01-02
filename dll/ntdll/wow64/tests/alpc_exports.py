#!/usr/bin/env python3
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Validate ALPC native syscall/export/header contracts
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
from pathlib import Path
import re

root = Path(__file__).resolve().parents[4]
services = (root / "ntoskrnl/include/sysfuncs.h").read_text()
header = (root / "sdk/include/ndk/alpcfuncs.h").read_text()
kernel_spec = (root / "ntoskrnl/ntoskrnl.spec").read_text()
ntdll_spec = (root / "dll/ntdll/def/ntdll.spec").read_text()

# One contract governs x86 stdcall stack pop, native dispatch, import libs
# and the WOW64 gateway. In particular, never export NT6 services in NT5.
entries = re.findall(r"SVC_\(((?:Rc95)?Alpc\w+),\s*(\d+)\)", services)
assert len(entries) >= 40 and len({name for name, _ in entries}) == len(entries)
for name, arity in entries:
    for prefix in ("Nt", "Zw"):
        symbol = prefix + name
        prototypes = re.findall(r"\b" + symbol + r"\(([^()]*)\)\s*;", header)
        assert len(prototypes) == 1, f"{symbol}: missing or duplicate NDK declaration"
        assert len(prototypes[0].split(",")) == int(arity), f"{symbol}: NDK arity mismatch"
        specs = [kernel_spec] if prefix == "Zw" else [kernel_spec, ntdll_spec]
        for spec in specs:
            matches = re.findall(r"^@\s+stdcall\s+([^\n]*?)\b" + symbol +
                                 r"\(([^()]*)\)", spec, re.MULTILINE)
            assert len(matches) == 1, f"{symbol}: missing or duplicate export"
            flags, args = matches[0]
            assert "-version=0x600+" in flags.split(), f"{symbol}: wrong NT version"
            assert len(args.split()) == int(arity), f"{symbol}: export arity mismatch"
print(f"ALPC ABI: {len(entries)} native services, NDK Nt/Zw declarations and export arities agree")
