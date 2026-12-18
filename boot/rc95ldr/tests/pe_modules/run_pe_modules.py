#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Runs the BIOS module acceptance checks on the built PE modules
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Build the BIOS PE modules and run the loader's acceptance checks on them.

  run_pe_modules.py --source-root <tree> --work <dir> --checker <bios_pe_module_tests>

Exit 77 (ctest SKIP) when the i386 MinGW-w64 toolchain is missing.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-root", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--checker", required=True)
    a = ap.parse_args()
    if not shutil.which("i686-w64-mingw32-gcc"):
        print("SKIP: i686-w64-mingw32-gcc not installed")
        return 77
    r = subprocess.run([sys.executable, os.path.join(HERE, "build_bios_modules.py"),
                        "--source-root", a.source_root, "--out", a.work])
    if r.returncode:
        return r.returncode
    return subprocess.run([a.checker, os.path.join(a.work, "veneer.exe"), os.path.join(a.work, "winload.exe")]).returncode


if __name__ == "__main__":
    sys.exit(main())
