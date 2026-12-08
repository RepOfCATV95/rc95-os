#!/usr/bin/env python3
"""Static contract for boot/bootdata/hivebcd.inf (ramdisk BCD source).

  check_hivebcd_contract.py <hivebcd.inf>

Fails if the ramdisk device elements do not decode, if the options object does
not match, or if the BIOS derivation rule used by the build is unsafe.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bcd_ramdisk as rd  # noqa: E402

RAMDISK_OPTIONS = "{ae5534e0-a924-466c-b836-758539a3ee3a}"
WINLOAD = "{7619dcc9-fafe-11d9-b411-000476eba25f}"
BOOTMGR = "{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
UEFI_PATH = "\\WINNT\\system32\\winload.efi"
BIOS_PATH = "\\WINNT\\system32\\winload.exe"


def fail(msg):
    print("hivebcd contract failed: " + msg, file=sys.stderr)
    sys.exit(1)


def strip_comment(line):
    out, quoted = [], False
    for ch in line:
        if ch == '"':
            quoted = not quoted
        if ch == ";" and not quoted:
            break
        out.append(ch)
    return "".join(out).rstrip()


def logical_lines(text):
    cur = ""
    for raw in text.replace("\r\n", "\n").split("\n"):
        line = strip_comment(raw)
        if cur:
            cur += line.strip()
        else:
            cur = line
        if cur.endswith("\\") and not cur.endswith('\\"'):
            cur = cur[:-1]
            continue
        if cur.strip():
            yield cur
        cur = ""


def split_fields(line):
    fields, cur, quoted = [], "", False
    for ch in line:
        if ch == '"':
            quoted = not quoted
            cur += ch
        elif ch == "," and not quoted:
            fields.append(cur)
            cur = ""
        else:
            cur += ch
    fields.append(cur)
    return [f.strip() for f in fields]


def parse(text):
    objects = {}
    for line in logical_lines(text):
        if not line.startswith("BCD,"):
            continue
        f = split_fields(line)
        key = f[1].strip('"')
        m = re.match(r"BCD00000000\\Objects\\(\{[0-9a-f-]+\})\\(Description|Elements\\([0-9a-f]{8}))$", key)
        if not m:
            continue
        guid, _, element = m.group(1), m.group(2), m.group(3)
        obj = objects.setdefault(guid, {"elements": {}})
        flags = int(f[3], 16) if f[3] else 0x00000000
        data = f[4:]
        if element is None:
            obj["type"] = int(data[0], 16)
        elif flags == 0x1 and len(data) > 1 and all(re.fullmatch(r"[0-9a-f]{2}", d) for d in data):
            obj["elements"][element] = bytes(int(d, 16) for d in data)
        elif flags == 0x1:
            obj["elements"][element] = int(data[0], 16)
        else:
            obj["elements"][element] = [d.strip('"') for d in data]
    return objects


def main(path):
    text = open(path, "rb").read().decode("utf-8")
    objs = parse(text)
    for guid in (BOOTMGR, WINLOAD, RAMDISK_OPTIONS):
        if guid not in objs:
            fail("missing object " + guid)

    # --- ramdisk options object --------------------------------------------
    ro = objs[RAMDISK_OPTIONS]
    if ro.get("type") != 0x30000000:
        fail("{ramdiskoptions} must have object type 0x30000000")
    if ro["elements"].get("31000003") != rd.boot_device_element():
        fail("ramdisksdidevice must be the boot device")
    if ro["elements"].get("32000004") != ["\\boot\\boot.sdi"]:
        fail("ramdisksdipath must be \\boot\\boot.sdi")

    # --- loader devices ------------------------------------------------------
    wl = objs[WINLOAD]["elements"]
    for name in ("11000001", "21000001"):
        blob = wl.get(name)
        if not isinstance(blob, bytes):
            fail("{winload} element %s must be a binary device" % name)
        try:
            options, path_ = rd.decode_ramdisk_device(blob)
        except ValueError as e:
            fail("element %s does not decode: %s" % (name, e))
        if options != rd.guid_bytes(RAMDISK_OPTIONS):
            fail("element %s must reference {ramdiskoptions}" % name)
        if path_ != "\\sources\\boot.wim":
            fail("element %s must name \\sources\\boot.wim, got %r" % (name, path_))
    if wl["11000001"] != wl["21000001"]:
        fail("device and osdevice must be identical for a ramdisk boot")
    if wl.get("22000002") != ["\\WINNT"]:
        fail("systemroot must stay \\WINNT")
    if wl.get("26000022") != 1:
        fail("winpe must stay Yes")

    # --- boot manager still points at the loader ------------------------------
    bm = objs[BOOTMGR]["elements"]
    if bm.get("23000003") != [WINLOAD]:
        fail("bootmgr default must be {winload}")

    # --- inherit references resolve -------------------------------------------
    for guid, obj in objs.items():
        for el, v in obj["elements"].items():
            if el.startswith("14") and isinstance(v, list):
                for ref in v:
                    if ref not in objs:
                        fail("%s inherits unknown object %s" % (guid, ref))

    # --- BIOS derivation rule (must match sdk/cmake/CMakeMacros.cmake) --------
    if text.count(UEFI_PATH) != 1:
        fail("exactly one %s is required for the BIOS derivation, found %d"
             % (UEFI_PATH, text.count(UEFI_PATH)))
    if wl.get("12000002") != [UEFI_PATH]:
        fail("the source store must name winload.efi (UEFI is the unmodified store)")
    bios = text.replace(UEFI_PATH, BIOS_PATH)
    bios_objs = parse(bios)
    if bios_objs[WINLOAD]["elements"]["12000002"] != [BIOS_PATH]:
        fail("BIOS derivation did not produce winload.exe")
    a = [l for l in text.splitlines()]
    b = [l for l in bios.splitlines()]
    diff = [i for i, (x, y) in enumerate(zip(a, b)) if x != y]
    if len(a) != len(b) or len(diff) != 1:
        fail("BIOS and UEFI stores must differ by exactly one line, differ by %d" % len(diff))
    print("hivebcd contract passed")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
