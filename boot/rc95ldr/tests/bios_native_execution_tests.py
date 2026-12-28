#!/usr/bin/env python3
"""Boot the actual linked native BIOS disk image, not a diagnostic payload.

Pass requires the real provider callback to return success after native B95H
and loaded-image CRC validation. This is not an OS kernel boot test.
"""
import argparse
import pathlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=pathlib.Path)
    parser.add_argument("--arch", choices=("i386", "amd64"), required=True)
    parser.add_argument("--map", type=pathlib.Path, required=True)
    parser.add_argument("--dispatch-status", type=lambda s: int(s, 0), default=0)
    args = parser.parse_args()
    qemu = shutil.which("qemu-system-x86_64")
    gdb = shutil.which("gdb")
    if not qemu or not gdb:
        return 77
    image = args.image.read_bytes()
    offsets = [i for i in range(512, len(image), 512)
               if image[i:i+8] == b"B95I\x01\x00\x18\x02"]
    if len(offsets) != 1:
        raise RuntimeError("expected one native B95I manifest")
    entry = struct.unpack_from("<Q", image, offsets[0]+16)[0]
    matches = re.findall(r"(?m)^\s*[0-9a-fA-F]+:[0-9a-fA-F]+\s+_?Rc95LdrDispatchPlatform\s+([0-9a-fA-F]+)\s", args.map.read_text(encoding="utf-8", errors="replace"))
    if len(matches) != 1:
        raise RuntimeError("cannot uniquely resolve Rc95LdrDispatchPlatform")
    dispatch = int(matches[0], 16)
    pointer = "unsigned long long" if args.arch == "amd64" else "unsigned int"
    offset = 16 if args.arch == "amd64" else 12
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        port = listener.getsockname()[1]
    with tempfile.TemporaryDirectory() as tmp:
        disk = pathlib.Path(tmp) / "native.img"
        disk.write_bytes(image)
        with subprocess.Popen([
            qemu, "-m", "128", "-display", "none", "-serial", "none",
            "-monitor", "none", "-no-reboot", "-no-shutdown", "-S",
            "-gdb", f"tcp:127.0.0.1:{port}",
            "-drive", f"file={disk},format=raw,if=ide",
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
            try:
                time.sleep(1)
                # Read the callback pointer from the live native provider
                # descriptor, not a test stub or a hardcoded link address.
                commands = [
                    f"target remote 127.0.0.1:{port}",
                    f"hbreak *{entry:#x}", "continue",
                    "delete breakpoints",
                    "set $provider = *(unsigned int*)0x6f10",
                    f"set $build = *({pointer}*)($provider+{offset})",
                    "hbreak *$build", "continue",
                    "printf \"NATIVE PROVIDER PC=%llx EXPECTED=%llx\\n\", (unsigned long long)$pc, (unsigned long long)$build",
                    "delete breakpoints",
                    "set $return_pc = *(" + pointer + "*)$sp",
                    "hbreak *$return_pc", "continue",
                    "printf \"NATIVE PROVIDER RETURN PC=%llx EXPECTED=%llx STATUS=%x\\n\", (unsigned long long)$pc, (unsigned long long)$return_pc, (unsigned int)$eax",
                    "delete breakpoints",
                    f"hbreak *{dispatch:#x}", "continue",
                    "printf \"DISPATCH ENTRY=%llx\\n\", (unsigned long long)$pc",
                    "delete breakpoints",
                    "set $dispatch_return = *(" + pointer + "*)$sp",
                    "hbreak *$dispatch_return", "continue",
                    "printf \"DISPATCH RETURN=%llx EXPECTED=%llx STATUS=%x\\n\", (unsigned long long)$pc, (unsigned long long)$dispatch_return, (unsigned int)$eax",
                ]
                cmd = [gdb, "-nx", "-batch"]
                for command in commands:
                    cmd.extend(["-ex", command])
                result = subprocess.run(cmd, capture_output=True, text=True, timeout=90)
                print(result.stdout, result.stderr)
                match = re.search(r"NATIVE PROVIDER PC=([0-9a-f]+) EXPECTED=([0-9a-f]+)", result.stdout)
                if result.returncode or not match or match[1] != match[2] or int(match[1], 16) < 0x100000:
                    return 1
                completion = re.search(
                    r"NATIVE PROVIDER RETURN PC=([0-9a-f]+) EXPECTED=([0-9a-f]+) STATUS=([0-9a-f]+)",
                    result.stdout)
                if not completion or completion[1] != completion[2] or int(completion[3], 16) != 0:
                    print("Native provider did not return Rc95LdrSuccess")
                    return 1
                print("Native provider completed successfully")
                entered = re.search(r"DISPATCH ENTRY=([0-9a-f]+)", result.stdout)
                returned = re.search(r"DISPATCH RETURN=([0-9a-f]+) EXPECTED=([0-9a-f]+) STATUS=([0-9a-f]+)", result.stdout)
                if (not entered or int(entered[1], 16) != dispatch or not returned
                        or returned[1] != returned[2]
                        or int(returned[3], 16) != args.dispatch_status):
                    print("WINLOAD platform dispatch did not complete with expected status")
                    return 1
                print("WINLOAD platform dispatch completed with expected status")
                return 0
            finally:
                if process.poll() is None:
                    process.kill()
                process.wait()


if __name__ == "__main__":
    sys.exit(main())
