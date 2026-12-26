#!/usr/bin/env python3
# PROJECT:    RC95-OS loader tools
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Generates a deterministic boot.sdi RAM disk container
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
"""Generate a minimal $SDI0001 ramdisk container (boot.sdi).

The container carries one PART blob (an empty ramdisk partition) so that the
BCD {ramdiskoptions} object can name a real \\boot\\boot.sdi. The WIM that is
booted from it is loaded separately (osdevice ramdisk=[boot]\\sources\\boot.wim).
Layout matches core/sdi.c: 4096-byte header, TOC at offset 1024 with 64-byte
entries, blobs at 4096-byte alignment. Output is byte-for-byte deterministic.
"""
import argparse
import struct
import sys

HEADER = 4096
TOC_OFFSET = 1024
TOC_ENTRY = 64
TYPE_PART = 0x54524150  # 'PART'
TYPE_WIM = 0x004D4957   # 'WIM\0'


def build(partition_kib, wim=None):
    if wim is None:
        size = partition_kib * 1024
        if size <= 0 or size % 4096:
            raise ValueError("partition size must be a positive multiple of 4 KiB")
        blob_type, blob = TYPE_PART, bytes(size)
    else:
        blob_type = TYPE_WIM
        blob = wim + bytes(-len(wim) % 4096)
        if not wim.startswith(b"MSWIM\0\0\0"):
            raise ValueError("--embed-wim file is not a WIM")
    header = bytearray(HEADER)
    header[0:8] = b"$SDI0001"
    struct.pack_into("<I", header, 8, 1)            # memory type: 1 = in-memory
    # boot code offset/size stay zero; runtime GUID stays zero; alignment 0
    toc = TOC_OFFSET
    struct.pack_into("<I", header, toc, blob_type)
    struct.pack_into("<I", header, toc + 8, 0)      # attributes
    struct.pack_into("<Q", header, toc + 16, HEADER)
    struct.pack_into("<Q", header, toc + 24, len(blob))
    if blob_type == TYPE_PART:
        header[toc + 32] = 0x07                     # partition type byte
    return bytes(header) + blob


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--output", required=True)
    ap.add_argument("--partition-kib", type=int, default=1024)
    ap.add_argument("--embed-wim", help="carry this WIM as the ramdisk payload instead")
    args = ap.parse_args(argv)
    wim = open(args.embed_wim, "rb").read() if args.embed_wim else None
    data = build(args.partition_kib, wim)
    with open(args.output, "wb") as f:
        f.write(data)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
