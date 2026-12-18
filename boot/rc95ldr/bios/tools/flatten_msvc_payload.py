"""Flatten a fixed-base PE32 BIOS payload and derive B95I addresses from LINK /MAP."""
import argparse
import pathlib
import re
import struct

def update_pe_checksum(payload, offset):
    """Update the PE checksum over the final on-disk byte sequence."""
    struct.pack_into("<I", payload, offset, 0)
    checksum = 0
    for (word,) in struct.iter_unpack("<H", payload[:len(payload) & ~1]):
        checksum += word
        checksum = (checksum & 0xffff) + (checksum >> 16)
    if len(payload) & 1:
        checksum += payload[-1]
    checksum = (checksum & 0xffff) + (checksum >> 16)
    checksum = (checksum & 0xffff) + (checksum >> 16)
    struct.pack_into("<I", payload, offset, checksum + len(payload))


def flatten(image, mapping, base, arch="i386"):
    def require(ok, message):
        if not ok:
            raise ValueError(message)
    def u16(off):
        return struct.unpack_from("<H", image, off)[0]
    def u32(off):
        return struct.unpack_from("<I", image, off)[0]
    require(image[:2] == b"MZ", "missing DOS header")
    pe = u32(60)
    require(image[pe:pe+4] == b"PE\0\0" and u16(pe+4) == (0x8664 if arch == "amd64" else 0x14c),
            "unexpected PE machine")
    opt = pe + 24
    is64 = arch == "amd64"
    require(u16(opt) == (0x20b if is64 else 0x10b) and
            u16(pe+20) >= (240 if is64 else 224), "unexpected PE optional header")
    image_base = struct.unpack_from("<Q", image, opt+24)[0] if is64 else u32(opt+28)
    require(image_base == base, "unexpected image base")
    size = u32(opt+56)
    require(base >= 0x100000 and base % 4096 == 0 and
            0 < size <= 0x1000000 and size % 4096 == 0 and
            base + size <= 0x100000000, "invalid payload extent")
    require(u32(opt+(108 if is64 else 92)) >= 16, "missing directory table")
    for index in (1, 5, 9, 13):
        require(not any(struct.unpack_from("<II", image, opt+(112 if is64 else 96)+8*index)),
                "imports, relocations or TLS not permitted")
    payload = bytearray(size)
    headers = u32(opt+60)
    require(0 < headers <= min(size, len(image)), "invalid headers")
    require(opt + 68 <= headers, "checksum field outside headers")
    payload[:headers] = image[:headers]
    ranges = [(0, headers)]
    executable = []
    writable = []
    for i in range(u16(pe+6)):
        off = opt + u16(pe+20) + 40*i
        vs, va, raw, ptr = struct.unpack_from("<IIII", image, off+8)
        extent = max(vs, raw)
        require(extent and va+extent <= size and ptr+raw <= len(image),
                "invalid section extent")
        require(all(va >= end or va+extent <= start for start,end in ranges),
                "overlapping sections")
        ranges.append((va, va+extent))
        payload[va:va+raw] = image[ptr:ptr+raw]
        flags = u32(off+36)
        if flags & 0x20000000:
            executable.append((base+va, base+va+extent))
        if flags & 0x80000000:
            writable.append((base+va, base+va+extent))
    symbols = {}
    for key, name in (("STARTUP","Rc95LdrBiosImageStartup"),
                      ("PROVIDER","Rc95LdrBiosImageProvider"),
                      ("STACK_BASE","Rc95LdrBiosImageStack"),
                      ("ENTRY","Rc95LdrBiosStage1Main")):
        matches = re.findall(r"^\s*[0-9a-fA-F]+:[0-9a-fA-F]+\s+_?" +
                             name + r"\s+([0-9a-fA-F]+)\s", mapping, re.M)
        require(len(matches) == 1, "missing or ambiguous symbol " + name)
        symbols[key] = int(matches[0], 16)
    entry = symbols["ENTRY"]
    require(entry == base+u32(opt+16) and
            any(a <= entry < b for a,b in executable), "invalid entry")
    stack_size = 0x80000 if arch == "amd64" else 0x4000
    for key in ("STARTUP", "PROVIDER", "STACK_BASE"):
        addr = symbols[key]
        length = stack_size if key == "STACK_BASE" else 1
        require(addr % (16 if key == "STACK_BASE" else 4) == 0 and
                any(a <= addr and addr+length <= b for a,b in writable),
                "invalid writable symbol " + key)
    symbols["STACK_TOP"] = symbols.pop("STACK_BASE") + stack_size
    # The linker checksum describes the raw PE, not this mapped payload.
    update_pe_checksum(payload, opt + 64)
    return payload, "".join("set(RC95LDR_BIOS_IMAGE_LINKED_%s 0x%x)\n" % item
                            for item in symbols.items())

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    for name in ("image", "map", "payload", "layout"):
        p.add_argument("--"+name, required=True, type=pathlib.Path)
    p.add_argument("--base", required=True, type=lambda s: int(s, 0))
    p.add_argument("--arch", choices=("i386", "amd64"), default="i386")
    a = p.parse_args()
    data, layout = flatten(a.image.read_bytes(), a.map.read_text(errors="strict"), a.base, a.arch)
    a.payload.write_bytes(data)
    a.layout.write_text(layout)
