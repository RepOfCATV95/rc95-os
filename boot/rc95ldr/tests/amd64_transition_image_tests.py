#!/usr/bin/env python3
"""Validate the emitted RT64 v1 flat image against the ABI.

Expectations are derived from the serialized header and cross-checked against
the fixed ABI offsets; nothing about the body's size or content is hardcoded.
"""
import pathlib
import struct
import sys

HEADER_SIZE, VERSION, ENTRY, RETURN_SLOT, MAX_SIZE = 32, 1, 0x20, 0x100, 4096


def fail(message: str) -> None:
    raise SystemExit(f"RT64 image validation failed: {message}")


def main() -> None:
    if len(sys.argv) != 2:
        fail("usage: amd64_transition_image_tests.py IMAGE")
    image = pathlib.Path(sys.argv[1]).read_bytes()
    if len(image) < RETURN_SLOT + 8 or image[:4] != b"RT64":
        fail("bad signature or truncated image")

    header, version, size, entry, ret, reloc_off, reloc_count = struct.unpack_from("<7I", image, 4)
    if (header, version, entry, ret, reloc_count) != (HEADER_SIZE, VERSION, ENTRY, RETURN_SLOT, 0):
        fail(f"header mismatch: {(header, version, entry, ret, reloc_count)!r}")
    if not (RETURN_SLOT + 4 <= size <= MAX_SIZE) or size % 4:
        fail(f"ImageSize {size} outside ABI bounds or unaligned")
    if reloc_off != size:
        fail("empty relocation table must begin at ImageSize")
    tail = image[size:]
    if len(tail) > 15 or any(b not in (0x00, 0x90) for b in tail):
        fail("linker alignment tail must be at most 15 bytes of zero/NOP fill")
    if len(image) < size:
        fail("image shorter than its ImageSize")

    # The fixed 0x20..0xFF window only holds a JMP rel32 into the body.
    if image[ENTRY] != 0xE9:
        fail(f"entry must be JMP rel32, got {image[ENTRY]:02x}")
    rel = struct.unpack_from("<i", image, ENTRY + 1)[0]
    target = ENTRY + 5 + rel
    if not (RETURN_SLOT + 4 <= target < size):
        fail(f"entry jumps to {target:#x}, outside the body")
    if any(b != 0xCC for b in image[ENTRY + 5:RETURN_SLOT]):
        fail("gap between entry stub and return slot must be INT3")
    if image[RETURN_SLOT] != 0xC3 or image[RETURN_SLOT + 1:RETURN_SLOT + 4] != b"\xcc\xcc\xcc":
        fail("reserved return slot must be RET followed by INT3 padding")

    # Hardware-visible invariants of the body, found structurally.
    body = image[target:size]
    if b"\x0f\x30" not in body or b"\x0f\x32" not in body:
        fail("body must use RDMSR/WRMSR (EFER and FS/GS base handling)")
    if b"\x48\xcb" not in body:
        fail("body must contain REX.W RETF for the long-mode far transfers")
    if body.count(b"\xe6\x70") < 3:
        fail("body must write CMOS port 0x70 (NMI mask, real-mode unmask, final restore)")
    print(f"RT64 image OK: ImageSize={size}, body at {target:#x}")


if __name__ == "__main__":
    main()
