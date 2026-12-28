#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Static contract for the ramdisk BCD source (hivebcd.inf.in)
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Static contract for bootloader/bootdata/hivebcd.inf.in (ramdisk BCD source).

The ramdisk rules are a port of the loader's own parser; see parse_ramdisk_target.

  check_hivebcd_contract.py <hivebcd.inf.in> [loader-ramdisk-parser-exe]

Fails if the ramdisk device elements do not decode, if the options object does
not match, or if the BIOS derivation rule used by the build is unsafe.
"""
import os
import re
import sys
import uuid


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
        elif element[1] in ("3", "4", "5", "6") and (flags != 0x1 or len(data) < 2):
            fail("typed BCD element must use a binary payload: " + element)
        elif flags == 0x1 and len(data) > 1 and all(re.fullmatch(r"[0-9a-f]{2}", d) for d in data):
            payload = bytes(int(d, 16) for d in data)
            kind = element[1]
            if kind == "3":
                if len(payload) != 16:
                    fail("invalid object GUID encoding")
                payload = ["{" + str(uuid.UUID(bytes_le=payload)) + "}"]
            elif kind == "4":
                if len(payload) < 4 or len(payload) != 4 + 16 * int.from_bytes(payload[:4], "little"):
                    fail("invalid counted GUID list")
                payload = ["{" + str(uuid.UUID(bytes_le=payload[i:i+16])) + "}"
                           for i in range(4, len(payload), 16)]
            elif kind in ("5", "6"):
                if len(payload) != (8 if kind == "5" else 4):
                    fail("invalid integer or boolean width")
                payload = int.from_bytes(payload, "little")
                if kind == "6" and payload not in (0, 1):
                    fail("invalid Boolean value")
            obj["elements"][element] = payload
        elif flags == 0x1:
            obj["elements"][element] = int(data[0], 16)
        else:
            obj["elements"][element] = [d.strip('"') for d in data]
    return objects


def parse_ramdisk_target(options):
    """Port of Rc95LdrUefiParseBcdRamdiskTarget (uefi/winload_flow.c).

    Returns (path, guid) or raises ValueError for anything the loader rejects.
    """
    low = options.lower()
    i = low.find("ramdisk=")
    if i < 0:
        raise ValueError("no ramdisk= token")
    start = i + 8
    end = start
    while end < len(options) and options[end] not in ", \t\0":
        end += 1
    if end == start or end >= len(options) or options[end] != ",":
        raise ValueError("ramdisk target must be followed by ,{guid}")
    if end - start >= 6 and options[start:start + 6].lower() == "[boot]":
        start += 6
    while start < end and options[start] in "\\/":
        start += 1
    if start == end:
        raise ValueError("empty ramdisk path")
    path = options[start:end].replace("/", "\\")
    for ch in path:
        if ord(ch) > 0x7F or ord(ch) < 0x20 or ch in ':*?"<>|':
            raise ValueError("illegal character in ramdisk path")
    for comp in path.split("\\"):
        if comp in ("", ".", ".."):
            raise ValueError("illegal path component")
    g = options[end + 1:end + 39]
    if not re.fullmatch(r"\{[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\}", g):
        raise ValueError("ramdisk GUID must be canonical {8-4-4-4-12}")
    tail = options[end + 39:end + 40]
    if tail and tail not in " \t\0":
        raise ValueError("trailing characters after the ramdisk GUID")
    return path, g.lower()


def main(path, c_parser=None):
    text = open(path, "rb").read().decode("utf-8")
    objs = parse(text)
    for guid in (BOOTMGR, WINLOAD, RAMDISK_OPTIONS):
        if guid not in objs:
            fail("missing object " + guid)

    # --- ramdisk: loadoptions string + {ramdiskoptions} -----------------------
    wl = objs[WINLOAD]["elements"]
    load = wl.get("12000030")
    if not (isinstance(load, list) and len(load) == 1):
        fail("{winload} must carry a loadoptions string (12000030) with ramdisk=")
    try:
        rpath, rguid = parse_ramdisk_target(load[0])
    except ValueError as e:
        fail("loadoptions is not a ramdisk target the loader accepts: %s" % e)
    if c_parser:
        # Cross-check the port against the loader's real parser.
        import subprocess
        r = subprocess.run([c_parser, load[0]], capture_output=True, text=True)
        if r.returncode != 0:
            fail("the loader's own parser rejects loadoptions %r: %s"
                 % (load[0], (r.stdout + r.stderr).strip()))
        if r.stdout.strip() != "sources\\boot.wim %s" % rguid:
            fail("loader parser disagrees with the checker: %r" % r.stdout.strip())
    if rpath != "sources\\boot.wim":
        fail("ramdisk must name sources\\boot.wim, got %r" % rpath)
    if rguid != RAMDISK_OPTIONS:
        fail("ramdisk GUID must be {ramdiskoptions}, got %s" % rguid)
    ro = objs[RAMDISK_OPTIONS]
    if ro.get("type") != 0x30000000:
        fail("{ramdiskoptions} must have object type 0x30000000")
    if ro["elements"].get("32000004") != ["\\boot\\boot.sdi"]:
        fail("ramdisksdipath must be \\boot\\boot.sdi")
    if "31000003" in ro["elements"]:
        fail("ramdisksdidevice needs a GPT/MBR partition identity; Setup writes it, "
             "the static template must not carry a placeholder")
    # The loader decodes device/osdevice as partition identities; the template
    # keeps the original boot-device placeholder for the application device only.
    if "21000001" in wl:
        fail("osdevice is not part of the template (partition identity is Setup's)")
    if wl.get("22000002") != ["\\WINNT"]:
        fail("systemroot must stay \\WINNT")
    if wl.get("26000022") != 1:
        fail("winpe must stay Yes")

    # --- boot manager still points at the loader ------------------------------
    bm = objs[BOOTMGR]["elements"]
    if bm.get("23000003") != [WINLOAD]:
        fail("bootmgr default must be {winload}")
    if bm.get("24000001") != [WINLOAD]:
        fail("bootmgr display order must name the template loader exactly once")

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
    if len(sys.argv) not in (2, 3):
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1], sys.argv[2] if len(sys.argv) == 3 else None))
