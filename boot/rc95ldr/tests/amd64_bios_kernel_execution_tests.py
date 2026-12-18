#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise the real AMD64 BIOS kernel transfer.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
"""Check actual AMD64 BIOS-to-kernel execution from a built installation ISO.

Requires the matching MSVC rc95ldr map, QEMU and GDB. A successful test stops
at the dynamic kernel entry, after the real CR3 change and stack switch;
it does not claim a complete kernel or Setup boot.
"""
import argparse
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import time


def symbol(map_file, name):
    text = map_file.read_text(encoding="utf-8", errors="replace")
    pattern = rf"(?m)^\s*[0-9a-fA-F]+:[0-9a-fA-F]+\s+{name}\s+([0-9a-fA-F]+)\s"
    matches = re.findall(pattern, text)
    if len(matches) != 1:
        raise RuntimeError(f"cannot uniquely resolve {name}")
    return int(matches[0], 16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=pathlib.Path)
    parser.add_argument("--map", type=pathlib.Path, required=True)
    parser.add_argument("--memory", type=int, default=512)
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    qemu = shutil.which("qemu-system-x86_64")
    gdb = shutil.which("gdb")
    if not qemu or not gdb:
        print("SKIP: QEMU and GDB are required")
        return 77
    transfer = symbol(args.map, "Rc95LdrAmd64TransferValidated")
    halt = symbol(args.map, "Rc95LdrAmd64HaltForever")
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        port = listener.getsockname()[1]

    # No EFI firmware, no synthetic loader, no intercepted preparation:
    # this runs the ISO El Torito boot image and its real native callbacks.
    with subprocess.Popen([
        qemu, "-m", str(args.memory), "-display", "none",
        "-serial", "none", "-monitor", "none", "-no-reboot",
        "-no-shutdown", "-boot", "d", "-cdrom", str(args.iso),
        "-S", "-gdb", f"tcp:127.0.0.1:{port}",
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
        try:
            time.sleep(1)
            commands = [
                f"target remote 127.0.0.1:{port}",
                f"hbreak *{transfer:#x}", "continue",
                # RCX = register frame, RDX = new CR3, R8D = NX flag.
                "set $entry = *(unsigned long long*)($rcx+128)",
                "set $block = *(unsigned long long*)($rcx+16)",
                "set $top = *(unsigned long long*)($rcx+56)",
                "set $root = $rdx",
                'printf "TRANSFER=%llx ENTRY=%llx BLOCK=%llx TOP=%llx ROOT=%llx\\n", $pc,$entry,$block,$top,$root',
                "delete breakpoints", "hbreak *$entry", "continue",
                'printf "KERNEL=%llx ARG=%llx SP=%llx CR3=%llx RET=%llx\\n", $pc,$rcx,$rsp,$cr3,*(unsigned long long*)$rsp',
            ]
            cmd = [gdb, "-nx", "-batch"]
            for command in commands:
                cmd.extend(["-ex", command])
            try:
                result = subprocess.run(cmd, capture_output=True, text=True,
                                        timeout=args.timeout)
            except subprocess.TimeoutExpired as error:
                print(error.stdout or "")
                print("FAIL: BIOS loader did not reach the kernel entry in time")
                return 1
            print(result.stdout, result.stderr)
            before = re.search(
                r"TRANSFER=([0-9a-f]+) ENTRY=([0-9a-f]+) BLOCK=([0-9a-f]+) TOP=([0-9a-f]+) ROOT=([0-9a-f]+)",
                result.stdout, re.I)
            after = re.search(
                r"KERNEL=([0-9a-f]+) ARG=([0-9a-f]+) SP=([0-9a-f]+) CR3=([0-9a-f]+) RET=([0-9a-f]+)",
                result.stdout, re.I)
            if result.returncode or not before or not after:
                return 1
            pc, entry, block, top, root = (int(x, 16) for x in before.groups())
            kernel, arg, sp, cr3, ret = (int(x, 16) for x in after.groups())
            if (pc != transfer or not entry or not block or not root or top & 15
                    or not 0xfffff80000000000 <= entry < 0xfffff80100000000
                    or not 0xfffff80000000000 <= block < 0xfffff80100000000
                    or not 0xfffff80000000000 <= top <= 0xfffff80100000000
                    or kernel != entry or arg != block or sp != top - 40
                    or cr3 != root or ret != halt):
                print("FAIL: kernel entry register/stack/CR3 contract violated")
                return 1
            print("PASS: actual higher-half BIOS-to-AMD64 kernel entry")
            return 0
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()


if __name__ == "__main__":
    sys.exit(main())
