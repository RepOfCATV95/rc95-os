#!/usr/bin/env python3
"""Boot unmodified build-produced BIOS stages using the production packager.

The tiny diagnostic payload is deliberately not the native OS loader.
No preloaded high memory, synthetic Stage-0, or internal Stage-1 jump is used.
"""
import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile
import struct
import time
import socket

BIOS = pathlib.Path(__file__).resolve().parents[1] / "bios"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage0", type=pathlib.Path, required=True)
    parser.add_argument("--stage1", type=pathlib.Path, required=True)
    parser.add_argument("--cd-stage0", type=pathlib.Path)
    args = parser.parse_args()
    iso_tool = shutil.which("xorriso") or shutil.which("genisoimage") or shutil.which("mkisofs")
    if args.cd_stage0 and not iso_tool:
        print("ISO authoring tool unavailable")
        return 77
    qemu = shutil.which("qemu-system-x86_64")
    if not qemu:
        print("QEMU unavailable")
        return 77
    for path in (args.stage0, args.stage1, *([args.cd_stage0] if args.cd_stage0 else [])):
        if not path.is_file():
            print(f"Production binary missing: {path}; build BIOS stages first")
            return 1
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        payload = root / "payload.bin"
        image = root / "disk.img"
        # Common i386/AMD64 instructions: verify B95H signature in physical
        # memory, report success or failure via the QEMU debug-exit device.
        # Absolute address uses address-size-independent register addressing.
        code = bytes.fromhex(
            "bb006f0000"       # mov ebx, 0x6f00
            "813b42393548"     # cmp dword ptr [ebx/rbx], B95H
            "7504"             # jne failure
            "b010eb02"         # mov al, 0x10; jmp report
            "b011"             # failure: mov al, 0x11
            "e6f4faf4ebfc"     # report: out 0xf4, al; cli; hlt; loop
        )
        payload.write_bytes(code.ljust(0x6000, b"\0"))
        cd_image = root / "eltorito.img"
        cd_options = ["--cd-boot-sector", str(args.cd_stage0.resolve()),
                      "--cd-boot-image", str(cd_image)] if args.cd_stage0 else []
        subprocess.run([
            sys.executable, str(BIOS / "tools/mkrc95biosimage.py"),
            "--boot-sector", str(args.stage0.resolve()),
            "--stage1", str(args.stage1.resolve()),
            "--output", str(image), "--entry", "0x100000",
            "--stage1-entry-address", "0x100000",
            "--stage1-startup-address", "0x100100",
            "--stage1-provider-address", "0x100200",
            "--stage1-stack-top", "0x106000",
            "--segment", f"0x100000:{payload}", *cd_options,
        ], check=True)
        if args.cd_stage0:
            image = make_iso(root, cd_image.read_bytes(), iso_tool, "clean")
        for cpu in ("max", "qemu64"):
            result = subprocess.run([
                qemu, "-machine", "pc", "-cpu", cpu, "-m", "128",
                "-display", "none", "-serial", "none", "-monitor", "none",
                "-no-reboot", "-no-shutdown", "-boot", "d" if args.cd_stage0 else "c",
                "-device", "isa-debug-exit,iobase=0xf4,iosize=4",
                *media_args(image, bool(args.cd_stage0)),
            ], timeout=60, capture_output=True)
            if result.returncode != 33:
                print(f"{cpu}: unexpected exit {result.returncode}: {result.stderr!r}")
                return 1
            print(f"{cpu}: production BIOS stages reached diagnostic payload")
        original = cd_image.read_bytes() if args.cd_stage0 else image.read_bytes()
        block = 2048 if args.cd_stage0 else 512
        for fault, diagnostic in (
            ("payload", "payload CRC mismatch"),
            ("stack", "payload CRC mismatch"),
            ("unusable", "E820 destination rejected"),
        ):
            damaged = bytearray(original)
            # B95I is block-aligned; validate the unique manifest header.
            offsets = [i for i in range(block, len(damaged), block)
                       if damaged[i:i+8] == b"B95I\\x01\\x00\\x18\\x02"]
            if len(offsets) != 1:
                raise RuntimeError("cannot uniquely locate B95I")
            record = offsets[0] + 24
            lba, length, base, crc, flags = struct.unpack_from("<QQQII", damaged, record)
            if fault == "unusable":
                # Outside the 128 MiB guest RAM, but valid B95I geometry.
                struct.pack_into("<Q", damaged, record + 16, 0x20000000)
            else:
                offset = 0x4000 if fault == "stack" else 0x1000
                assert offset < length
                damaged[lba * block + offset] ^= 1
            if args.cd_stage0:
                medium = make_iso(root, damaged, iso_tool, fault)
            else:
                medium = root / (fault + ".img")
                medium.write_bytes(damaged)
            check_failure(qemu, medium, bool(args.cd_stage0), root, diagnostic)
            print(f"{fault}: production boot rejected image: {diagnostic}")
        if shutil.which("gdb"):
            check_failure(qemu, image, bool(args.cd_stage0), root,
                          "E820 destination rejected", inject=True)
        else:
            print("Synthetic firmware injection skipped: gdb unavailable")
    return 0


def media_args(image, cd):
    return ["-cdrom", str(image)] if cd else ["-drive", f"file={image},format=raw,if=ide"]


def make_iso(root, boot, tool, name):
    tree = root / ("iso-" + name)
    tree.mkdir()
    (tree / "boot.img").write_bytes(boot)
    iso = root / (name + ".iso")
    prefix = [tool, "-as", "mkisofs"] if pathlib.Path(tool).stem == "xorriso" else [tool]
    subprocess.run(prefix + ["-o", str(iso), "-b", "boot.img", "-c", "boot.cat",
                             "-no-emul-boot", "-boot-load-size", "68", str(tree)],
                   check=True, capture_output=True)
    return iso


def check_failure(qemu, image, cd, root, diagnostic, inject=False):
    # Production Stage 1 prints via INT 10h and halts. A timeout alone
    # is not success: inspect VGA text memory through the QEMU monitor.
    dump = root / "vga.bin"
    dump.unlink(missing_ok=True)
    debug = []
    if inject:
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            port = listener.getsockname()[1]
        debug = ["-S", "-gdb", f"tcp:127.0.0.1:{port}"]
    with subprocess.Popen([
        qemu, "-machine", "pc", "-cpu", "max", "-m", "128",
        "-display", "none", "-serial", "none", "-monitor", "stdio",
        "-no-reboot", "-no-shutdown", "-boot", "d" if cd else "c",
        "-device", "isa-debug-exit,iobase=0xf4,iosize=4",
        *media_args(image, cd), *debug,
    ], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
       stderr=subprocess.DEVNULL) as process:
        try:
            if inject:
                # Install a synthetic INT 15h failure after Stage 0 loaded Stage 1.
                handler = root / "e820-fail.bin"
                handler.write_bytes(bytes.fromhex("5589e5834e06015dcf"))
                time.sleep(1)
                subprocess.run(["gdb", "-nx", "-batch",
                    "-ex", f"target remote 127.0.0.1:{port}",
                    "-ex", "hbreak *0x8000", "-ex", "continue",
                    "-ex", f"restore {handler.as_posix()} binary 0x6000",
                    "-ex", "set {unsigned int}0x54 = 0x6000",
                    "-ex", "delete breakpoints", "-ex", "detach"],
                    check=True, timeout=30, capture_output=True)
            for _ in range(30):
                time.sleep(1)
                if process.poll() is not None:
                    raise RuntimeError(f"faulted image exited unexpectedly: {process.returncode}")
                process.stdin.write(f'pmemsave 0xb8000 4000 "{dump.as_posix()}"\\n'.encode())
                process.stdin.flush()
                time.sleep(0.1)
                if dump.exists() and diagnostic.encode() in dump.read_bytes()[::2]:
                    return
            raise RuntimeError(f"expected VGA diagnostic not observed: {diagnostic}")
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()


if __name__ == "__main__":
    sys.exit(main())
