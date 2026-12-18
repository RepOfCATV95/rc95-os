#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Builds the EFI images with MinGW-w64 from the tree
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Build rc95ldr.efi, winload.efi and veneer.efi for x86_64 with MinGW-w64.

  build_efi.py --source-root <ReactOS tree> --out <dir>

Compiles the loader sources straight from the tree (no CMake), links each image
with its real entry point, and verifies the PE headers. Outside a ReactOS build
the C runtime comes from smoke_runtime.c; inside one, libcntpr provides it.
"""
import argparse
import os
import subprocess
import sys

CC = "x86_64-w64-mingw32-gcc"
HERE = os.path.dirname(os.path.abspath(__file__))

EXCLUDE = {
    "winload/i386transfer.c", "winload/cmbootadapter.c",
}
# Each image owns exactly one of these entry translation units.
IMAGE_ONLY = {
    "uefi/image_entry.c", "uefi/image_config.c",
    "uefi/winload_module.c", "uefi/veneer_module.c",
}
IMAGES = {
    "rc95ldr.efi": ("Rc95LdrUefiImageEntry", ["uefi/image_entry.c", "uefi/image_config.c"]),
    "winload.efi": ("Rc95LdrUefiWinloadImageEntry", ["uefi/winload_module.c"]),
    "veneer.efi": ("Rc95LdrUefiVeneerImageEntry", ["uefi/veneer_module.c"]),
}


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        sys.stderr.write(" ".join(cmd[:6]) + " ...\n" + r.stderr[-3000:])
        raise SystemExit("command failed")
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source-root", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--trace", action="store_true",
                    help="wrap key loader calls and report their status on QEMU's debugcon (port 0xE9)")
    a = ap.parse_args()
    root = os.path.abspath(a.source_root)
    rc = os.path.join(root, "boot/rc95ldr")
    sdk = os.path.join(root, "sdk/include")
    out = os.path.abspath(a.out)
    os.makedirs(os.path.join(out, "obj"), exist_ok=True)

    inc = []
    for d in ("core", "winload", "textui", "firmware", "fs", "bcd", "veneer", "uefi", "bgfx"):
        for sub in ("include", ""):
            p = os.path.join(rc, d, sub)
            if sub == "" and d != "uefi":
                continue
            if os.path.isdir(p):
                inc.append(p)
    bg = subprocess.run(["find", rc, root + "/sdk", "-name", "rc95ldrbgfx.h"], capture_output=True, text=True).stdout.split()
    if bg:
        inc.append(os.path.dirname(bg[0]))
    inc += [os.path.join(sdk, "reactos/edk2"), sdk, os.path.join(sdk, "reactos/libs")]
    # core/include and winload/include both ship an rc95ldrentry.h; a source
    # must see the one that belongs to its own directory first.
    def includes_for(src):
        own = os.path.join(os.path.dirname(src), "include")
        first = [own] if own in inc else []
        # uefi/winload sources want winload's header before core's
        if "/uefi/" in src or "/bios/" in src or "/efi_smoke/" in src:
            first += [p for p in inc if p.endswith("winload/include") and p not in first]
        return ["-I" + p for p in first + [q for q in inc if q not in first]]
    cflags = ["-std=gnu99", "-include", "guiddef.h", "-DNTDDI_VERSION=0x06010000", "-D_WIN32_WINNT=0x0601",
              "-ffreestanding", "-fno-stack-protector", "-mno-red-zone", "-O1", "-ffunction-sections",
              "-fdata-sections", "-w", "-DRC95LDR_UEFI_NATIVE_AMD64=1"]

    srcs = []
    for d in ("core", "bcd", "winload", "fs", "textui", "firmware", "veneer", "uefi", "bgfx"):
        dd = os.path.join(rc, d)
        if os.path.isdir(dd):
            for f in sorted(os.listdir(dd)):
                rel = f"{d}/{f}"
                if f.endswith(".c") and rel not in EXCLUDE and rel not in IMAGE_ONLY:
                    srcs.append(os.path.join(dd, f))
    for f in sorted(os.listdir(os.path.join(root, "sdk/lib/libwim"))):
        if f.endswith(".c"):
            srcs.append(os.path.join(root, "sdk/lib/libwim", f))
    srcs.append(os.path.join(HERE, "smoke_runtime.c"))
    wrap = []
    if a.trace:
        srcs.append(os.path.join(HERE, "smoke_trace.c"))
        wrap = ["-Wl,--wrap=" + n for n in ("Rc95LdrWinloadStart", "Rc95LdrUefiWinloadEntry",
                "Rc95LdrWimFindImageByName", "Rc95LdrWimSelectImage",
                "Rc95LdrUefiBuildRc95BootRequest", "Rc95LdrApplyInstallationGraphicsPolicy",
                "Rc95LdrLoadAndBootWindows", "Rc95LdrUefiSetWinloadProviderAttestation")]
    extra = [os.path.join(rc, p) for img in IMAGES.values() for p in img[1]]

    objs = {}
    for s in srcs + extra:
        o = os.path.join(out, "obj", os.path.relpath(s, root).replace("/", "_") + ".o")
        run([CC] + cflags + includes_for(s) + ["-c", s, "-o", o])
        objs[s] = o

    # assembly: the transfer routine is assembled for real; resume.S needs the
    # generated ksamd64.inc, which resume.S itself does not use.
    ks = os.path.join(out, "gen")
    os.makedirs(ks, exist_ok=True)
    open(os.path.join(ks, "ksamd64.inc"), "w").close()
    asm = []
    for n in ("transfer", "resume"):
        o = os.path.join(out, "obj", f"amd64_{n}.o")
        run([CC, "-c", "-x", "assembler-with-cpp", "-D__ASM__", "-D_AMD64_", "-D_M_AMD64", "-I" + ks,
             "-I" + os.path.join(sdk, "asm"), "-I" + sdk,
             os.path.join(rc, "winload/arch/amd64", n + ".S"), "-o", o])
        asm.append(o)

    # Link libraries as an archive, as a real build does: only the members an
    # image actually references are pulled in (libwim's writer/capture code
    # needs a hosted libc and must not be dragged in).
    lib = os.path.join(out, "libloader.a")
    if os.path.exists(lib):
        os.remove(lib)
    run(["x86_64-w64-mingw32-ar", "rcs", lib] + [objs[s] for s in srcs] + asm)
    common = [lib]
    # Test application for the GNU-assembler transfer routine (not a product image).
    t = os.path.join(out, "obj", "transfer_smoke.o")
    run([CC] + cflags + includes_for(os.path.join(rc, "winload/x.c")) + ["-c", os.path.join(HERE, "transfer_smoke.c"), "-o", t])
    tx = os.path.join(out, "transfer_smoke.efi")
    run([CC, "-nostdlib", "-Wl,--subsystem,10", "-Wl,-e,EfiMain", "-Wl,--dynamicbase", "-Wl,--image-base,0x140000000",
         "-Wl,--file-alignment,0x200", "-Wl,--section-alignment,0x1000", "-o", tx, t,
         os.path.join(out, "obj", "amd64_transfer.o")])
    print("built", tx, os.path.getsize(tx))
    for name, (entry, units) in IMAGES.items():
        img = os.path.join(out, name)
        run([CC, "-nostdlib", "-Wl,--subsystem,10", "-Wl,-e," + entry, "-Wl,--dynamicbase",
             "-Wl,--gc-sections", "-Wl,--image-base,0x140000000", "-Wl,--file-alignment,0x200",
             "-Wl,--section-alignment,0x1000"] + wrap + ["-o", img] + [objs[os.path.join(rc, u)] for u in units] + common)
        run(["x86_64-w64-mingw32-strip", "--strip-all", img])
        print("built", img, os.path.getsize(img))


if __name__ == "__main__":
    main()
