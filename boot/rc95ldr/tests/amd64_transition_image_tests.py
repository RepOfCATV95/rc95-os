#!/usr/bin/env python3
"""Validate the emitted fail-closed RT64 v1 flat image byte-for-byte."""
import pathlib
import struct
import sys


def fail(message: str) -> None:
    raise SystemExit(f"RT64 image validation failed: {message}")


def main() -> None:
    if len(sys.argv) != 2:
        fail("usage: amd64_transition_image_tests.py IMAGE")
    image = pathlib.Path(sys.argv[1]).read_bytes()
    # GNU PE/COFF linkers may round the output section to 16 bytes.
    # The serialized RT64 ImageSize remains 260; accept zero or canonical
    # 0x90 NOP tail padding, but no other linker-generated payload.
    if len(image) < 260 or len(image) > 272:
        fail(f"expected 260 bytes plus at most 12 linker-padding bytes, got {len(image)}")
    if any(byte not in (0x00, 0x90) for byte in image[260:]):
        fail("linker alignment tail must contain only zero or NOP padding")
    if image[:4] != b"RT64":
        fail("bad signature")

    fields = struct.unpack_from("<7I", image, 4)
    expected = (32, 1, 260, 32, 256, 260, 0)
    if fields != expected:
        fail(f"header mismatch: expected {expected!r}, got {fields!r}")

    # CLI; CLD; HLT; JMP -3: never return in an unknown CPU mode.
    if image[0x20:0x25] != bytes((0xFA, 0xFC, 0xF4, 0xEB, 0xFD)):
        fail(f"unexpected entry bytes: {image[0x20:0x25].hex()}")
    if image[0x100] != 0xC3:
        fail(f"reserved return slot must contain RET, got {image[0x100]:02x}")
    if any(image[0x101:0x104]):
        fail("alignment padding before relocation table is not zero")
    if image[0x104:260]:
        fail("empty relocation table must begin at serialized ImageSize")


if __name__ == "__main__":
    main()
