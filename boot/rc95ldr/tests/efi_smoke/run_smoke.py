#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Boots the EFI images under OVMF/QEMU and asserts how far they get
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Boot the real EFI images under OVMF/QEMU and assert how far they get.

  run_smoke.py --source-root <tree> --work <dir>

Exit status 0 = all scenarios behaved as specified, 77 = prerequisites missing
(ctest treats that as SKIPPED), anything else = a scenario failed.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OVMF_CODE = "/usr/share/OVMF/OVMF_CODE_4M.fd"
OVMF_VARS = "/usr/share/OVMF/OVMF_VARS_4M.fd"
NEEDED = ["x86_64-w64-mingw32-gcc", "qemu-system-x86_64", "mkfs.vfat", "mcopy", "mmd", "gcc"]


def sh(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        sys.stderr.write(" ".join(cmd[:4]) + " ...\n" + r.stderr[-2000:])
        raise SystemExit(1)
    return r


def clean(text):
    return re.sub(r"\x1b\[[0-9;?]*[a-zA-Z]", "", text).replace("\r", "")


def boot(work, name, image, extra=None, timeout=90, until=("Shell>",)):
    d = os.path.join(work, "run_" + name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    esp = os.path.join(d, "esp.img")
    sh(["dd", "if=/dev/zero", "of=" + esp, "bs=1M", "count=64", "status=none"])
    sh(["mkfs.vfat", "-F", "32", esp])
    sh(["mmd", "-i", esp, "::/EFI", "::/EFI/BOOT"])
    sh(["mcopy", "-i", esp, image, "::/EFI/BOOT/BOOTX64.EFI"])
    for src, dst in (extra or []):
        parent = os.path.dirname(dst)
        if parent:
            subprocess.run(["mmd", "-i", esp, "::/" + parent], capture_output=True)
        sh(["mcopy", "-i", esp, src, "::/" + dst])
    vars_ = os.path.join(d, "vars.fd")
    shutil.copy(OVMF_VARS, vars_)
    serial, dbg = os.path.join(d, "serial.log"), os.path.join(d, "debugcon.log")
    read = lambda p: clean(open(p, errors="replace").read()) if os.path.exists(p) else ""
    qemu = subprocess.Popen(
        ["qemu-system-x86_64", "-machine", "q35", "-m", "1024", "-nographic", "-net", "none",
         "-drive", f"if=pflash,format=raw,readonly=on,file={OVMF_CODE}",
         "-drive", f"if=pflash,format=raw,file={vars_}",
         "-drive", f"file={esp},format=raw,if=none,id=hd", "-device", "virtio-blk-pci,drive=hd",
         "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
         "-debugcon", "file:" + dbg, "-global", "isa-debugcon.iobase=0xe9",
         "-serial", "file:" + serial, "-monitor", "none"],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # Stop as soon as the scenario's terminal marker shows up (firmware back at
    # its shell, or the transfer verdict) instead of idling to the timeout.
    deadline = time.time() + timeout
    try:
        while time.time() < deadline and qemu.poll() is None:
            if any(m in read(serial) or m in read(dbg) for m in until):
                time.sleep(0.3)
                break
            time.sleep(0.25)
    finally:
        if qemu.poll() is None:
            qemu.kill()
        qemu.wait()
    return read(serial), read(dbg)


def build_fixture(work, root):
    fx = os.path.join(work, "fixture")
    shutil.rmtree(fx, ignore_errors=True)
    sysdir = os.path.join(fx, "src/Windows/System32")
    os.makedirs(os.path.join(sysdir, "Config"))
    open(os.path.join(sysdir, "hal.dll"), "w").write("hal\n")
    kern = os.path.join(fx, "kern.c")
    open(kern, "w").write(
        "void KiSystemStartup(void *LoaderBlock);\n"
        "void *volatile KiEntryPointer = (void *)KiSystemStartup; /* one absolute pointer => a .reloc entry */\n"
        "void KiSystemStartup(void *LoaderBlock) { (void)LoaderBlock; for (;;) __asm__ volatile(\"hlt\"); }\n")
    exe = os.path.join(sysdir, "ntoskrnl.exe")
    sh(["x86_64-w64-mingw32-gcc", "-ffreestanding", "-nostdlib", "-O1", "-w", "-Wl,--subsystem,native",
        "-Wl,-e,KiSystemStartup", "-Wl,--image-base,0x140000000", "-Wl,--dynamicbase",
        "-Wl,--file-alignment,0x200", "-Wl,--section-alignment,0x1000", "-o", exe, kern])
    # MinGW emits an empty import directory; the loader (correctly) refuses any
    # import directory without a resolver, so drop it from this import-free image.
    b = bytearray(open(exe, "rb").read())
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    assert b[pe:pe + 4] == b"PE\0\0" and struct.unpack_from("<H", b, pe + 24)[0] == 0x20B
    struct.pack_into("<II", b, pe + 24 + 112 + 8, 0, 0)
    open(exe, "wb").write(b)
    tool = os.path.join(fx, "mkwim.c")
    open(tool, "w").write(
        '#include <libwim/wim_capture.h>\n#include <string.h>\n'
        'int main(int c, char **v){WIM_CAPTURE_OPTIONS O; if(c!=4) return 2; memset(&O,0,sizeof O);'
        'O.StructureSize=sizeof O; O.ImageName=v[3]; return WimCaptureDirectory(v[1],v[2],&O)==WIM_CAPTURE_OK?0:1;}\n')
    sdk = os.path.join(root, "sdk")
    libwim = [os.path.join(sdk, "lib/libwim", f) for f in sorted(os.listdir(os.path.join(sdk, "lib/libwim"))) if f.endswith(".c")]
    mk = os.path.join(fx, "mkwim")
    sh(["gcc", "-std=gnu99", "-w", "-I" + os.path.join(sdk, "include"), "-I" + os.path.join(sdk, "include/reactos/libs"),
        tool] + libwim + ["-o", mk])
    wim = os.path.join(fx, "boot.wim")
    sh([mk, os.path.join(fx, "src"), wim, "RC95-OS"])
    return wim


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-root", required=True)
    ap.add_argument("--work", required=True)
    a = ap.parse_args()
    missing = [t for t in NEEDED if not shutil.which(t)]
    if missing or not os.path.exists(OVMF_CODE) or not os.path.exists(OVMF_VARS):
        print("SKIP: missing " + ", ".join(missing + [p for p in (OVMF_CODE, OVMF_VARS) if not os.path.exists(p)]))
        return 77
    root = os.path.abspath(a.source_root)
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    sh([sys.executable, os.path.join(HERE, "build_efi.py"), "--source-root", root, "--out", work + "/img"])
    img = lambda n: os.path.join(work, "img", n)
    wim = build_fixture(work, root)
    failures = []

    def expect(name, ok, detail):
        print(("PASS " if ok else "FAIL ") + name)
        if not ok:
            failures.append(name)
            print("     " + detail.replace("\n", "\n     "))

    # A/B: a module image started without a parent must refuse before doing anything.
    for module in ("winload.efi", "veneer.efi"):
        s, d = boot(work, module, img(module))
        expect(f"{module} refuses to run without a module handoff",
               "failed to start Boot0001" in s and "Invalid Parameter" in s.split("failed to start Boot0001", 1)[1][:200], s[-400:])

    # C: the loader image with nothing to boot fails closed and says why.
    s, d = boot(work, "nowim", img("rc95ldr.efi"))
    expect("rc95ldr.efi reports a missing boot.wim",
           "RC95LDR: boot failed, loader status 0x00000004" in s and "Not Found" in s, s[-400:])

    # D: with an RC95-OS image it loads and maps the kernel through the UEFI
    #    platform, then stops at native preparation (stage 9, detail 0x204).
    s, d = boot(work, "wim", img("rc95ldr.efi"), [(wim, "sources/boot.wim")])
    expect("rc95ldr.efi loads the kernel and stops at native preparation",
           "loader status 0x00000003, stage 0x00000009, detail 0x00000204" in s, s[-400:])

    # E: the GNU-assembled AMD64 transfer routine delivers every register.
    s, d = boot(work, "transfer", img("transfer_smoke.efi"), timeout=60, until=("TRANSFER OK", "TRANSFER FAIL"))
    expect("Rc95LdrAmd64TransferValidated hands over registers, stack, IF and NXE",
           "TRANSFER OK" in d, d)

    # F: ... and the check detects a routine that does not.
    mut = os.path.join(work, "mut")
    os.makedirs(mut, exist_ok=True)
    src = open(os.path.join(root, "boot/rc95ldr/winload/arch/amd64/transfer.S")).read()
    bad = src.replace("mov r9,  qword ptr [rax + AMD64_FRAME_R9]", "mov r9,  qword ptr [rax + AMD64_FRAME_R10]")
    assert bad != src
    open(os.path.join(mut, "transfer.S"), "w").write(bad)
    sdk = os.path.join(root, "sdk/include")
    sh(["x86_64-w64-mingw32-gcc", "-c", "-x", "assembler-with-cpp", "-D__ASM__", "-D_AMD64_", "-D_M_AMD64",
        "-I" + os.path.join(sdk, "asm"), "-I" + sdk, os.path.join(mut, "transfer.S"), "-o", os.path.join(mut, "t.o")])
    sh(["x86_64-w64-mingw32-gcc", "-nostdlib", "-Wl,--subsystem,10", "-Wl,-e,EfiMain", "-Wl,--dynamicbase",
        "-Wl,--image-base,0x140000000", "-Wl,--file-alignment,0x200", "-Wl,--section-alignment,0x1000",
        "-o", os.path.join(mut, "t.efi"), os.path.join(work, "img/obj/transfer_smoke.o"), os.path.join(mut, "t.o")])
    s, d = boot(work, "transfer_bad", os.path.join(mut, "t.efi"), timeout=60, until=("TRANSFER OK", "TRANSFER FAIL"))
    expect("the transfer check fails for a routine that corrupts R9",
           "TRANSFER FAIL mask=000200" in d, d)

    print("smoke:", "FAILED " + ", ".join(failures) if failures else "all scenarios passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
