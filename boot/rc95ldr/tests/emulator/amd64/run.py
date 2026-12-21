#!/usr/bin/env python3
"""Build and run the AMD64 BIOS bridge emulator harness under qemu/SeaBIOS.

Exit codes: 0 pass, 1 fail, 77 skipped (missing qemu or GNU toolchain; CTest
SKIP_RETURN_CODE). The harness reports through the isa-debug-exit device:
qemu exits 33 only for HARNESS PASS. Any other status, including a clean-
looking exit 0 (which is how a triple fault appears with -no-reboot), is a
failure.
"""
import os
import shutil
import subprocess
import sys
import tempfile

PASS_STATUS = 33


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    qemu = os.environ.get("QEMU") or shutil.which("qemu-system-x86_64")
    needed = {"gcc": os.environ.get("CC", "gcc"), "ld": os.environ.get("LD", "ld"),
              "objcopy": os.environ.get("OBJCOPY", "objcopy"), "cmake": "cmake"}
    if not qemu:
        print("SKIP: qemu-system-x86_64 not found")
        return 77
    for name, tool in needed.items():
        if not shutil.which(tool):
            print("SKIP: %s not found" % name)
            return 77

    out = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix="rc95ldr-amd64-")
    os.makedirs(out, exist_ok=True)
    build = subprocess.run([os.path.join(here, "build.sh"), out],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if build.returncode != 0:
        print(build.stdout)
        print("FAIL: harness build failed")
        return 1

    serial = os.path.join(out, "serial.log")
    if os.path.exists(serial):
        os.remove(serial)
    cmd = [qemu, "-cpu", "max", "-m", "128", "-display", "none", "-no-reboot",
           "-serial", "file:" + serial,
           "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
           "-kernel", os.path.join(out, "harness.bin")]
    try:
        status = subprocess.run(cmd, timeout=120).returncode
    except subprocess.TimeoutExpired:
        status = None
    log = open(serial).read() if os.path.exists(serial) else ""
    sys.stdout.write(log)
    if status == PASS_STATUS and "HARNESS PASS" in log and "FAIL" not in log:
        print("emulator harness: PASS")
        return 0
    print("emulator harness: FAIL (qemu status %s)" % status)
    return 1


if __name__ == "__main__":
    sys.exit(main())
