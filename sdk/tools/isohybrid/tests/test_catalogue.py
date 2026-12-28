#!/usr/bin/env python3
# PROJECT: RC95-OS isohybrid regression tests
# LICENSE: GPL-2.0-or-later
# COPYRIGHT: Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Run with: python test_catalogue.py ISOHYBRID NATIVE_MBR STAGE0 STAGE1 [STAGE1_AMD64]."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

BLOCK = 2048
IMAGE_RBA = 24


def make_iso(count, stage0, stage1):
    image = bytearray(64 * BLOCK)
    pvd = 16 * BLOCK
    image[pvd:pvd + 7] = b'\x01CD001\x01'
    struct.pack_into('<I', image, pvd + 80, 64)
    struct.pack_into('<H', image, pvd + 128, BLOCK)
    boot = 17 * BLOCK
    image[boot:boot + 30] = b'\x00CD001\x01EL TORITO SPECIFICATION'
    struct.pack_into('<I', image, boot + 71, 20)
    cat = 20 * BLOCK
    image[cat] = 1
    image[cat + 30:cat + 32] = b'\x55\xaa'
    checksum = -sum(struct.unpack_from('<16H', image, cat)) & 0xffff
    struct.pack_into('<H', image, cat + 28, checksum)
    struct.pack_into('<BBHBBHI', image, cat + 32, 0x88, 0, 0x7c0,
                     0, 0, count, IMAGE_RBA)
    base = IMAGE_RBA * BLOCK
    if count == 4:
        image[base + 64:base + 68] = b'\xfb\xc0\x78\x70'
    else:
        image[base:base + 512] = stage0
        struct.pack_into('<IHHIIIIII', image, base + 512, 0x53353942,
                         1, 32, 0x8000, len(stage1), 0,
                         zlib.crc32(stage1), 0, 0)
        image[base + 1024:base + 1024 + len(stage1)] = stage1
    return image


def main():
    tool, mbr, stage0, *stage1s = map(lambda p: pathlib.Path(p).resolve(), sys.argv[1:])
    assert len(mbr.read_bytes()) == 512
    assert mbr.read_bytes()[428:432] == b'R95H'
    stage0 = stage0.read_bytes()
    assert len(stage0) == 512
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        legacy = tmp / 'legacy.bin'
        legacy.write_bytes(bytes(512))

        def check(name, iso, template, success, diagnostic=None):
            file = tmp / (name + '.iso')
            file.write_bytes(iso)
            run = subprocess.run([str(tool), '-b', str(template), '-t', '0x96',
                                  str(file)], capture_output=True, text=True)
            assert (run.returncode == 0) == success, (name, run.stderr, run.stdout)
            if success:
                result = file.read_bytes()
                assert struct.unpack_from('<I', result, 432)[0] == IMAGE_RBA * 4
                assert result[450] == 0x96 and result[510:512] == b'\x55\xaa'
                assert result[16 * BLOCK:len(iso)] == iso[16 * BLOCK:]
            else:
                assert file.read_bytes() == iso
                assert diagnostic in run.stderr, (name, run.stderr)

        for stage1 in stage1s:
            native = make_iso(68, stage0, stage1.read_bytes())
            check(stage1.stem, native, mbr, True)
            check('wrong-template', native, legacy, False, 'incompatible')
            bad_crc = bytearray(native)
            bad_crc[IMAGE_RBA * BLOCK + 1024] ^= 1
            check('bad-crc', bad_crc, mbr, False, 'invalid RC95LDR B95S')
            check('truncated', native[:(IMAGE_RBA + 16) * BLOCK], mbr,
                  False, 'extends beyond the ISO')
            bad_count = bytearray(native)
            struct.pack_into('<H', bad_count, 20 * BLOCK + 38, 67)
            check('bad-count', bad_count, mbr, False, 'unexpected boot catalogue')

        old = make_iso(4, stage0, b'')
        check('legacy', old, legacy, True)
        check('legacy-wrong-template', old, mbr, False, 'incompatible')
        print('ISO hybrid catalogue regressions passed')


if __name__ == '__main__':
    main()
