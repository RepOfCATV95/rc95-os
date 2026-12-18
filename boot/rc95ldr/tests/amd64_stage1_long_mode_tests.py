#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    AMD64 Stage-1 protected-mode -> long-mode transition contracts
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Contracts for the AMD64 Stage-1 long-mode path.

1. The shared layout header describes a consistent paging/GDT area.
2. Both dialects (GAS and MASM) take the CPU gate before the first disk read,
   build the tables, and enter IA-32e mode in the architectural order.
3. Without RC95LDR_STAGE1_LONG_MODE the i386 image is unchanged (no long-mode
   code at all); with it the GNU image really contains the long-mode stub.
4. The 64-bit stub carried as DB bytes in the MASM twin is byte-identical to
   what GNU as emits for the same source.
5. The MSVC RT64 embedding extracts exactly the GNU-built image from the MASM
   twin and passes the post-link checker.
6. The CMake wiring selects the long-mode variant for both toolchains and
   embeds both flat images under MSVC.

Exit 77 (CTest skip) for the checks that need a GNU toolchain when it is
unavailable; the source-level checks always run.
"""
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

BIOS = pathlib.Path(__file__).resolve().parent.parent / "bios"
GAS = BIOS / "arch/i386/gas/stage1.S"
MASM = BIOS / "arch/i386/stage1.S"
HEADER = BIOS / "include/rc95ldrbiosamd64stage1.h"
CMAKE = BIOS / "CMakeLists.txt"


def fail(message):
    raise SystemExit(f"amd64 Stage-1 long-mode test failed: {message}")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return "\n".join(re.sub(r"(;|//).*", "", l) for l in text.splitlines())


def norm(text):
    return re.sub(r"\s+", " ", strip_comments(text)).lower()


def header_values():
    values = {}
    for name, expr in re.findall(
            r"#define\s+(RC95LDR_BIOS_AMD64_S1_\w+)\s+(HEX\(\w+\)|\d+)", HEADER.read_text()):
        values[name] = int(expr[4:-1], 16) if expr.startswith("HEX") else int(expr)
    return values


def check_header():
    h = header_values()
    p = "RC95LDR_BIOS_AMD64_S1_"
    page = 0x1000
    if h[p + "AREA_BASE"] != h[p + "PML4"]:
        fail("area must start at the PML4")
    if h[p + "PDPT"] != h[p + "PML4"] + page:
        fail("PDPT must follow PML4")
    if h[p + "PD"] != h[p + "PDPT"] + page:
        fail("PD must follow PDPT")
    if h[p + "PT"] != h[p + "PD"] + h[p + "PD_COUNT"] * page or h[p + "PD_COUNT"] != 4:
        fail("PT0 must follow four contiguous page directories (4 GiB)")
    if h[p + "DESC"] != h[p + "PT"] + page or h[p + "GDT"] != h[p + "DESC"]:
        fail("descriptor page must follow PT0 and hold the GDT")
    if h[p + "AREA_BASE"] + h[p + "AREA_LENGTH"] != h[p + "DESC"] + page:
        fail("area length must end exactly after the descriptor page")
    if not (0x20000 <= h[p + "AREA_BASE"] and h[p + "AREA_BASE"] + h[p + "AREA_LENGTH"] <= 0xA0000):
        fail("paging area must be above the BIOS scratch buffer and below the VGA aperture")
    if h[p + "STACK_SIZE"] != 0x80000:
        fail("AMD64 bootstrap stack must be 512 KiB")
    if h[p + "GDT_LIMIT"] != h[p + "GDT_ENTRIES"] * 8 - 1:
        fail("GDT limit/entry count disagree")
    if h[p + "GDTR"] < h[p + "GDT"] + h[p + "GDT_ENTRIES"] * 8 or \
       h[p + "IDTR"] < h[p + "GDTR"] + 10:
        fail("GDTR/IDTR images overlap other descriptor data")
    if (h[p + "SEL_CODE64"], h[p + "SEL_DATA"], h[p + "SEL_CODE32"]) != (8, 0x10, 0x18):
        fail("selector layout changed")
    # The CR0 keep mask must drop exactly CD, NW, EM and TS and nothing else.
    if (~h[p + "CR0_KEEP"]) & 0xFFFFFFFF != (1 << 30) | (1 << 29) | 0xC:
        fail("CR0 keep mask drops the wrong bits")
    if h[p + "CR0_SET"] != (1 << 31) | (1 << 16) | (1 << 5) | 2 | 1:
        fail("CR0 must set PG|WP|NE|MP|PE")
    if h[p + "CR4_SET"] != (1 << 5) | (1 << 9) | (1 << 10):
        fail("CR4 must set PAE|OSFXSR|OSXMMEXCPT")
    if h[p + "EFER_SET"] != (1 << 8) | (1 << 11):
        fail("EFER must set LME|NXE")
    if h[p + "CPUID_EXT_EDX"] != (1 << 29) | (1 << 20):
        fail("extended CPUID gate must require LM and NX")
    if h[p + "CPUID_STD_EDX"] != (1 << 5) | (1 << 6) | (1 << 24) | (1 << 25) | (1 << 26):
        fail("standard CPUID gate must require MSR, PAE, FXSR, SSE and SSE2")
    if h[p + "PT_PAGES"] != 512 or h[p + "PT_STAGE1_FIRST_PAGE"] != 8 or \
       h[p + "PT_STAGE1_END_PAGE"] != 16 or h[p + "PT_PAYLOAD_FIRST_PAGE"] != 256:
        fail("PT0 permission bands changed")
    return h


def order(text, names, what):
    last = -1
    for name in names:
        index = text.find(name, last + 1)
        if index < 0:
            fail(f"{what}: missing or out of order: {name!r}")
        last = index


def check_dialect(path, label):
    raw = path.read_text()
    text = norm(raw)
    if "rc95ldr_stage1_long_mode" not in text:
        fail(f"{label}: no RC95LDR_STAGE1_LONG_MODE variant")
    lm = text[text.index("stage1protectedentry:"):]
    lm = lm[:lm.index("#else")] if "#else" in lm else lm
    # The CPU gate precedes the first media read (the EDD capability probe
    # before it only queries the BIOS).
    gate = text.index("call stage1checklongmode")
    if "call readextended" not in text or text.index("call readextended") < gate:
        fail(f"{label}: CPU gate must run before the first media read")
    for needle in ("cpuid", "stage1longmodefailure"):
        if needle not in text:
            fail(f"{label}: missing {needle}")
    # Architectural order of the mode switch.
    order(lm, ["rep stosd",                     # clear the tables
               "rc95ldr_bios_amd64_s1_desc_code64",  # build the GDT
               "mov eax, cr4", "mov cr4, eax",
               "mov cr3, eax",
               "rdmsr", "wrmsr",
               "lgdt", "lidt",
               "mov eax, cr0", "mov cr0, eax"],
          f"{label} long-mode tail")
    for needle in ("rc95ldr_bios_amd64_s1_cr4_set", "rc95ldr_bios_amd64_s1_efer_set",
                   "rc95ldr_bios_amd64_s1_cr0_set", "rc95ldr_bios_amd64_s1_cr0_keep",
                   "rc95ldr_bios_amd64_s1_pte_nx_high", "stage1long64"):
        if needle not in lm:
            fail(f"{label}: tail does not use {needle}")
    if "sub ecx, rc95ldr_bios_amd64_s1_stack_size" not in text:
        fail(f"{label}: AMD64 loaded-stack coverage must use the shared size")
    if "b95h_mode_amd64" not in text:
        fail(f"{label}: B95H execution mode not written")


def check_masm_emergency_idt(h):
    p = "RC95LDR_BIOS_AMD64_S1_"
    base, count, gate_size = h[p + "EMERGENCY_IDT"], 32, 16
    if base < h[p + "IDTR"] + 10 or base + count * gate_size > h[p + "DESC"] + 4096:
        fail("emergency IDT overlaps descriptor data or exceeds reserved page")
    text = norm(MASM.read_text())
    tail = text[text.index("stage1protectedentry:"):text.index("stage1long64:")]
    order(tail, ["mov edi, rc95ldr_bios_amd64_s1_emergency_idt", "mov eax, offset stage1emergency64",
                 "mov ecx, 32", "stage1buildemergencyidt:",
                 "mov word ptr [edi], ax",
                 "mov word ptr [edi + 2], rc95ldr_bios_amd64_s1_sel_code64",
                 "mov word ptr [edi + 4], hex(8e00)",
                 "shr edx, 16", "mov word ptr [edi + 6], dx",
                 "add edi, 16", "dec ecx", "jnz stage1buildemergencyidt",
                 "mov edi, lm_idtr", "mov word ptr [edi], 511",
                 "mov dword ptr [edi + 2], rc95ldr_bios_amd64_s1_emergency_idt",
                 "mov edi, hex(b8000)", "mov dword ptr [edi], hex(1f4d1f50)",
                 "lidt", "mov cr0, eax"], "MASM emergency IDT")
    if re.search(r"\[(lm_pml4|lm_pdpt|lm_pd|lm_pt|lm_gdt|lm_gdtr|lm_idtr)\b", tail):
        fail("MASM physical table operand must use register-indirect addressing")


def check_gas_stub_text():
    text = norm(GAS.read_text())
    stub = text[text.index("stage1long64:"):text.index("stage1longreturned:")]
    order(stub, ["mov ds, ax", "mov ss, ax", "mov esp, dword ptr [b95h_physical + 20]",
                 "and rsp, -16", "sub rsp, 32", "mov ecx, b95h_physical", "mov edi, ecx",
                 "call rax"], "GAS 64-bit stub")
    if "sub rsp, 32" not in stub:
        fail("stub must leave 32 bytes of shadow space with a call-aligned stack")


def have_gnu():
    return all(shutil.which(t) for t in ("gcc", "ld", "objcopy", "nm", "objdump"))


def build_gas(tmp, defines, name):
    obj, elf, binf = (tmp / f"{name}.{e}" for e in ("o", "elf", "bin"))
    cmd = ["gcc", "-m32", "-x", "assembler-with-cpp", f"-I{BIOS / 'include'}", *defines,
           "-c", str(GAS), "-o", str(obj)]
    subprocess.run(cmd, check=True, capture_output=True, text=True)
    subprocess.run(["ld", "-m", "elf_i386", "-e", "Rc95LdrBiosStage1Entry", "-Ttext", "0x8000",
                    "-o", str(elf), str(obj)], check=True, capture_output=True)
    subprocess.run(["objcopy", "-O", "binary", "-j", ".text", str(elf), str(binf)], check=True)
    symbols = {}
    for line in subprocess.run(["nm", str(elf)], check=True, capture_output=True,
                               text=True).stdout.splitlines():
        parts = line.split()
        if len(parts) == 3:
            symbols[parts[2]] = int(parts[0], 16)
    return binf.read_bytes(), symbols


def masm_stub_bytes(symbols):
    text = MASM.read_text()
    body = text[text.index("Stage1Long64:"):text.index("STAGE1_PM ENDS")]
    constants = {"B95H_PHYSICAL + 20": 0x6F14, "B95H_PHYSICAL": 0x6F00,
                 "OFFSET Stage1Config + 20": symbols["Stage1Config"] + 20}
    data = bytearray()
    for raw in body.splitlines():
        line = raw.split(";", 1)[0].strip()
        if line.startswith("/*") or line.startswith("*") or not line:
            continue
        if line.upper().startswith("DB "):
            for token in line[3:].split(","):
                data.append(int(re.fullmatch(r"HEX\(([0-9a-fA-F]{2})\)", token.strip()).group(1), 16))
        elif line.upper().startswith("DD "):
            expr = line[3:].strip()
            value = int(expr[4:-1], 16) if re.fullmatch(r"HEX\([0-9a-fA-F]+\)", expr) else constants[expr]
            data += value.to_bytes(4, "little")
    return bytes(data)


def check_binaries(h):
    tmp = pathlib.Path(tempfile.mkdtemp())
    try:
        i386, i386_syms = build_gas(tmp, [], "i386")
        amd64, syms = build_gas(tmp, ["-DRC95LDR_STAGE1_LONG_MODE=1"], "amd64")
        if "Stage1Long64" in i386_syms or "Stage1CheckLongMode" in i386_syms:
            fail("the i386 image must not contain any long-mode code")
        for symbol in ("Stage1Long64", "Stage1CheckLongMode", "Stage1LongReturned"):
            if symbol not in syms:
                fail(f"amd64 image lacks {symbol}")
        if len(amd64) > 32768 or len(i386) > 32768:
            fail("Stage 1 exceeds its 32-KiB window")
        stub = amd64[syms["Stage1Long64"] - 0x8000:syms["Stage1LongReturned"] - 0x8000 + 4]
        # MASM currently adds diagnostics not yet present in GAS. Verify their
        # exact encodings separately, then compare the unchanged ABI core.
        masm = masm_stub_bytes(syms)
        lm = bytes.fromhex("c7042504800b004c1f4d1f")
        returned = bytes.fromhex("c7042508800b00524f544ffaf4ebfc")
        exception = bytes.fromhex("c7042508800b00454f584ffaf4ebfc")
        if not masm.startswith(lm) or not masm.endswith(returned + exception):
            fail("MASM long-mode checkpoint or fatal halt encoding changed")
        core = masm[len(lm):-len(returned + exception)] + bytes.fromhex("faf4ebfc")
        if core != stub:
            fail("MASM DB stub differs from the GNU-assembled 64-bit stub:\n"
                 f"  GAS : {stub.hex()}\n  MASM: {masm_stub_bytes(syms).hex()}")
        # Long-mode constants really reached the image as immediates.
        for value in (h["RC95LDR_BIOS_AMD64_S1_PML4"], h["RC95LDR_BIOS_AMD64_S1_PT"]):
            if value.to_bytes(4, "little") not in amd64:
                fail(f"layout address {value:#x} not found in the amd64 image")
        return tmp
    except subprocess.CalledProcessError as error:
        fail(f"toolchain step failed: {error.stderr}")


def check_rt64_extraction():
    tmp = pathlib.Path(tempfile.mkdtemp())
    try:
        obj, elf, gas_bin, masm_bin = (tmp / n for n in ("rt64.o", "rt64.elf", "gas.bin", "masm.bin"))
        subprocess.run(["gcc", "-m64", "-x", "assembler-with-cpp", "-c",
                        str(BIOS / "arch/amd64/gas/transition_image.S"), "-o", str(obj)],
                       check=True, capture_output=True)
        subprocess.run(["ld", "-m", "elf_x86_64", "-Ttext", "0", "-e",
                        "Rc95LdrBiosAmd64TransitionImageStart", "-o", str(elf), str(obj)],
                       check=True, capture_output=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", str(elf), str(gas_bin)], check=True)
        subprocess.run([sys.executable, str(BIOS / "tools/masm_image_to_bin.py"),
                        str(BIOS / "arch/amd64/transition_image.S"), str(masm_bin)],
                       check=True, capture_output=True)
        if gas_bin.read_bytes() != masm_bin.read_bytes():
            fail("MSVC-embedded RT64 image (from the MASM twin) differs from the GNU build")
        if shutil.which("cmake"):
            result = subprocess.run(["cmake", f"-DFILE={masm_bin}", "-P",
                                     str(BIOS / "tools/check_amd64_transition_image.cmake")],
                                    capture_output=True, text=True)
            if result.returncode:
                fail("post-link RT64 check rejects the MSVC-extracted image:\n" + result.stderr)
        # The extractor must refuse statements it cannot translate faithfully.
        bad = tmp / "bad.S"
        bad.write_text(pathlib.Path(BIOS / "arch/amd64/transition_image.S").read_text()
                       .replace("DB 052h", "DD 052h", 1))
        refusal = subprocess.run([sys.executable, str(BIOS / "tools/masm_image_to_bin.py"),
                                  str(bad), str(tmp / "bad.bin")], capture_output=True, text=True)
        if refusal.returncode == 0:
            fail("masm_image_to_bin.py accepted a DD statement")
    except subprocess.CalledProcessError as error:
        fail(f"RT64 extraction toolchain step failed: {error.stderr}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def check_cmake():
    text = CMAKE.read_text()
    flat = re.sub(r"\s+", " ", text)
    needles = {
        "GAS long-mode define": "set(_stage1_definitions -DRC95LDR_STAGE1_LONG_MODE=1)",
        "GAS include dir": "-I${CMAKE_CURRENT_SOURCE_DIR}/include ${_stage1_definitions}",
        "MSVC Stage 1 for amd64": 'if((ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64") AND MSVC)',
        "MSVC long-mode define": "COMPILE_DEFINITIONS RC95LDR_STAGE1_LONG_MODE=1",
        "MSVC RT64 extraction": "tools/masm_image_to_bin.py",
        "MSVC RT64 check": "tools/check_amd64_transition_image.cmake",
        "MSVC embedding": "tools/embed_amd64_images.cmake",
        "MSVC embedding waits for island check": "rc95ldr_bios_amd64_island_size_check)",
        "MSVC platform ops linked": "amd64platform.c ${_amd64_embedded_images_source}",
        "native amd64 stage library": 'elseif(ARCH STREQUAL "amd64") # MSVC and GNU alike',
    }
    for label, needle in needles.items():
        haystack = flat
        if needle.startswith("elseif") and "#" in needle:
            haystack = re.sub(r"\s+", " ", text.replace("\n    # MSVC", " # MSVC"))
        if needle not in haystack:
            fail(f"CMake wiring missing: {label}")
    if text.count("amd64platform.c") != 2:
        fail("amd64platform.c must be wired exactly once per toolchain")
    if "MSVC flat-image packaging/embedding path remains separate work" in text:
        fail("stale 'embedding remains separate work' comment")


def check_native_entry_stack(h):
    """The dispatch bridge switches stacks again after Stage 1."""
    size = h["RC95LDR_BIOS_AMD64_S1_STACK_SIZE"]
    gas_entry = BIOS / "arch/amd64/gas/entry.S"
    masm_entry = BIOS / "arch/amd64/entry.S"
    for source in (gas_entry, masm_entry):
        if "RC95LDR_BIOS_AMD64_S1_STACK_SIZE" not in source.read_text():
            fail(f"{source.name}: native entry stack does not share Stage-1 budget")
    with tempfile.TemporaryDirectory() as directory:
        obj = pathlib.Path(directory) / "entry.o"
        subprocess.run(["gcc", "-m64", "-x", "assembler-with-cpp", "-c",
                        str(gas_entry), "-o", str(obj)], check=True, capture_output=True)
        symbols = subprocess.check_output(["nm", "-n", str(obj)], text=True)
        addresses = {}
        for line in symbols.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2].startswith("Rc95LdrBiosAmd64EntryStack"):
                addresses[parts[2]] = int(parts[0], 16)
        if addresses["Rc95LdrBiosAmd64EntryStackTop"] - addresses["Rc95LdrBiosAmd64EntryStack"] != size:
            fail("native AMD64 entry switches to an undersized stack")


def main():
    h = check_header()
    check_dialect(GAS, "GAS")
    check_dialect(MASM, "MASM")
    check_gas_stub_text()
    check_masm_emergency_idt(h)
    check_cmake()
    if not have_gnu():
        print("GNU toolchain unavailable: binary-level checks skipped")
        return 77
    tmp = check_binaries(h)
    shutil.rmtree(tmp, ignore_errors=True)
    check_rt64_extraction()
    check_native_entry_stack(h)
    print("amd64 Stage-1 long-mode tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
