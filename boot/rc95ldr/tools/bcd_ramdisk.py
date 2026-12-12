#!/usr/bin/env python3
"""BCD ramdisk device element encoder/decoder used to author hivebcd.inf.

Layout (all little endian), following the BL_DEVICE_DESCRIPTOR convention
already used by the boot-device element in hivebcd.inf:

  element      := options-guid[16] ramdisk-descriptor
  descriptor   := type u32 | flags u32 | size u32 | reserved u32 | body
                  (size counts the whole descriptor, header included)
  ramdisk(4)   := image-base u64 | image-size u64 | image-offset u64
                  file-descriptor            (base/size/offset stay 0: they are
                                              filled in at run time)
  file(3)      := parent-offset u32 | path UTF-16LE NUL, padded to 8 bytes
                  parent-descriptor          (parent-offset is measured from
                                              the start of the file descriptor)
  boot(5)      := 56 zero bytes (the device the loader itself came from)

This is the loader's own consumption format; it has not been validated against
Microsoft bootmgr/bcdedit, which are not available to the build.
"""
import struct
import sys

TYPE_FILE, TYPE_RAMDISK, TYPE_BOOT = 3, 4, 5


def guid_bytes(text):
    t = text.strip("{}").split("-")
    if [len(p) for p in t] != [8, 4, 4, 4, 12]:
        raise ValueError("bad GUID: " + text)
    return (struct.pack("<I", int(t[0], 16)) + struct.pack("<H", int(t[1], 16)) +
            struct.pack("<H", int(t[2], 16)) + bytes.fromhex(t[3]) + bytes.fromhex(t[4]))


def descriptor(dtype, body):
    return struct.pack("<IIII", dtype, 0, 16 + len(body), 0) + body


def boot_descriptor():
    return descriptor(TYPE_BOOT, bytes(56))


def boot_device_element():
    return bytes(16) + boot_descriptor()


def ramdisk_device_element(path, options_guid):
    p = path.encode("utf-16-le") + b"\0\0"
    field = struct.pack("<I", 0) + p
    field += bytes(-len(field) % 8)
    parent_offset = 16 + len(field)
    field = struct.pack("<I", parent_offset) + field[4:]
    file_desc = descriptor(TYPE_FILE, field + boot_descriptor())
    return guid_bytes(options_guid) + descriptor(
        TYPE_RAMDISK, bytes(24) + file_desc)


def decode_ramdisk_device(blob):
    """Strict inverse of ramdisk_device_element; raises ValueError."""
    if len(blob) < 16 + 16 + 24 + 16:
        raise ValueError("short element")
    options = blob[:16]
    t, fl, size, rsv = struct.unpack_from("<IIII", blob, 16)
    if t != TYPE_RAMDISK or fl or rsv or size != len(blob) - 16:
        raise ValueError("bad ramdisk descriptor")
    if blob[32:56] != bytes(24):
        raise ValueError("ramdisk runtime fields must be zero in a stored BCD")
    ft, ffl, fsize, frsv = struct.unpack_from("<IIII", blob, 56)
    if ft != TYPE_FILE or ffl or frsv or fsize != len(blob) - 56:
        raise ValueError("bad file descriptor")
    parent_offset = struct.unpack_from("<I", blob, 72)[0]
    if parent_offset < 16 + 4 + 2 or parent_offset % 8 or 56 + parent_offset + 72 != len(blob):
        raise ValueError("bad parent offset")
    raw = blob[76:56 + parent_offset]
    end = raw.find(b"\0\0")
    while end >= 0 and end % 2:
        end = raw.find(b"\0\0", end + 1)
    if end < 0 or any(raw[end + 2:]):
        raise ValueError("unterminated or padded path")
    path = raw[:end].decode("utf-16-le")
    pt, pfl, psize, prsv = struct.unpack_from("<IIII", blob, 56 + parent_offset)
    if pt != TYPE_BOOT or pfl or psize != 72 or prsv or any(blob[56 + parent_offset + 16:]):
        raise ValueError("parent must be the boot device")
    return options, path


def inf_rows(blob, indent="    "):
    rows = []
    for i in range(0, len(blob), 16):
        chunk = ",".join("%02x" % b for b in blob[i:i + 16])
        last = i + 16 >= len(blob)
        rows.append(indent + chunk + ("" if last else ",\\"))
    return "\n".join(rows)


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "ramdisk"
    if which == "boot":
        print(inf_rows(boot_device_element()))
    else:
        print(inf_rows(ramdisk_device_element(
            r"\sources\boot.wim", "{ae5534e0-a924-466c-b836-758539a3ee3a}")))
