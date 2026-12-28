#!/usr/bin/env python3
"""Build an RC95LDR BIOS image with a low-memory bootstrap and B95I payload manifest.

Disk layout (logical sectors):
  LBA 0       BIOS boot sector (Stage 0)
  LBA 1       B95S Stage-1 bootstrap header (32 bytes, sector padded)
  LBA 2..     Stage-1 image, loaded below 1 MiB by Stage 0
  following  B95I manifest (536 bytes, sector padded)
  following  high-memory payload extents described by B95I

Stage 0 consumes B95S. Rc95LdrBiosLoadManifestImage consumes B95I only.
"""
import argparse
import pathlib
import struct
import zlib

IMAGE_SIGNATURE = 0x49353942       # B95I
IMAGE_VERSION = 1
MAX_SEGMENTS = 16
IMAGE_HEADER = struct.Struct("<IHHIIQ")
SEGMENT = struct.Struct("<QQQII")
MANIFEST_SIZE = IMAGE_HEADER.size + MAX_SEGMENTS * SEGMENT.size

BOOTSTRAP_SIGNATURE = 0x53353942   # B95S
BOOTSTRAP_VERSION = 1
BOOTSTRAP_HEADER = struct.Struct("<IHHIIIIII")
BOOTSTRAP_HEADER_SIZE = BOOTSTRAP_HEADER.size
BOOTSTRAP_MIN_ADDRESS = 0x8000
BOOTSTRAP_MAX_END = 0x10000

STAGE1_CONFIG_SIGNATURE = 0x43353942  # B95C
STAGE1_CONFIG_VERSION = 2
STAGE1_CONFIG = struct.Struct("<IHHIIIIII")
STAGE1_STACK_SIZES = {"i386": 0x80000, "amd64": 0x80000}
CD_SECTOR_SIZE = 2048
CD_SECTOR_SHIFT = 11
EL_TORITO_INITIAL_LOAD_SECTORS = 68


def fail(message):
    raise SystemExit("mkrc95biosimage: " + message)


def read_nonempty(path, label):
    if not path.is_file():
        fail(label + " file does not exist: " + str(path))
    data = path.read_bytes()
    if not data:
        fail(label + " empty image: " + str(path))
    return data


def read_boot_sector(path, label):
    data = read_nonempty(path, label)
    # MASM COFF code sections can carry trailing alignment bytes when
    # flattened by obj2bin. Only discard zero padding after a complete,
    # correctly signed sector; never truncate executable content.
    if len(data) < 512 or data[510:512] != b"\x55\xaa":
        fail(f"{label} {path}: expected signature at offset 510 "
             f"in a complete 512-byte sector (got {len(data)} bytes)")
    if len(data) > 512:
        if any(data[512:]):
            fail(f"{label} {path}: nonzero data beyond byte 511 "
                 f"(got {len(data)} bytes)")
        print(f"{label}: removing {len(data) - 512} trailing zero padding bytes")
    return data[:512]


def parse_segment(value):
    try:
        address_text, filename = value.split(":", 1)
        address = int(address_text, 0)
    except (ValueError, TypeError):
        fail("segment must be LOAD_ADDRESS:FILE")
    path = pathlib.Path(filename)
    return address, path, read_nonempty(path, "segment")


def overlaps(a, alen, b, blen):
    return a < b + blen and b < a + alen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--boot-sector", required=True, type=pathlib.Path)
    parser.add_argument("--stage1", required=True, type=pathlib.Path,
                        help="real-mode Stage-1 binary loaded by Stage 0")
    parser.add_argument("--stage1-load-address", type=lambda x: int(x, 0),
                        default=BOOTSTRAP_MIN_ADDRESS)
    parser.add_argument("--stage1-entry-offset", type=lambda x: int(x, 0),
                        default=0)
    parser.add_argument("--stage1-startup-address", type=lambda x: int(x, 0),
                        help="physical address of RC95LDR_BIOS_STARTUP in a B95I segment")
    parser.add_argument("--stage1-provider-address", type=lambda x: int(x, 0),
                        help="physical address of RC95LDR_BIOS_PLATFORM_PROVIDER in a B95I segment")
    parser.add_argument("--stage1-stack-top", type=lambda x: int(x, 0),
                        help="16-byte-aligned protected-mode stack top in a B95I segment")
    parser.add_argument("--stage1-entry-address", type=lambda x: int(x, 0),
                        help="physical address of Rc95LdrBiosStage1Main in a B95I segment")
    parser.add_argument("--output", required=True, type=pathlib.Path)
    parser.add_argument("--cd-boot-sector", type=pathlib.Path,
                        help="optional El Torito Stage-0 sector for a no-emulation boot image")
    parser.add_argument("--cd-boot-image", type=pathlib.Path,
                        help="output combined El Torito boot image (512-byte load sectors)")
    parser.add_argument("--entry", required=True, type=lambda x: int(x, 0),
                        help="protected-mode Rc95LdrBiosStage1Main entry address (must match --entry)")
    parser.add_argument("--sector-size", type=int, default=512)
    parser.add_argument("--segment", action="append", default=[],
                        metavar="LOAD_ADDRESS:FILE")
    parser.add_argument("--arch", choices=("i386", "amd64"), default="i386",
                        help="select the native Stage-1 stack contract")
    args = parser.parse_args()
    stack_size = STAGE1_STACK_SIZES[args.arch]

    # Stage 0 is a legacy BIOS boot sector and its EDD DAP math uses 512-byte
    # sectors. Larger logical-sector images cannot be booted by this first stage.
    if args.sector_size != 512:
        fail("BIOS Stage 0 currently requires 512-byte sectors")
    boot = read_boot_sector(args.boot_sector, "boot sector")
    if not 1 <= len(args.segment) <= MAX_SEGMENTS:
        fail("provide between 1 and 16 --segment arguments")

    stage1 = bytearray(read_nonempty(args.stage1, "Stage-1"))
    stage1_address = args.stage1_load_address
    if stage1_address != BOOTSTRAP_MIN_ADDRESS:
        fail("i386 Stage-1 is linked for physical address 0x8000")
    if args.stage1_entry_offset != 0:
        fail("i386 Stage-1 entry offset must be zero")
    if stage1_address + len(stage1) > BOOTSTRAP_MAX_END:
        fail("Stage-1 image must end at or below 0x10000")
    if not 0 <= args.stage1_entry_offset < len(stage1):
        fail("Stage-1 entry offset is outside the Stage-1 image")
    if stage1_address + args.stage1_entry_offset > 0xFFFF:
        fail("Stage-1 physical entry must be reachable with CS=0 and a 16-bit IP")

    stage1_padded_size = ((len(stage1) + args.sector_size - 1) //
                          args.sector_size) * args.sector_size
    stage1_padded = stage1 + bytes(stage1_padded_size - len(stage1))
    stage1_lba = 2
    manifest_lba = stage1_lba + stage1_padded_size // args.sector_size
    manifest_sectors = (MANIFEST_SIZE + args.sector_size - 1) // args.sector_size
    next_lba = manifest_lba + manifest_sectors

    # The Stage-1 image carries exactly one B95C block. Patch its runtime
    # manifest LBA and protected-payload addresses before computing B95S CRC.
    config_offsets = [
        offset for offset in range(0, len(stage1) - STAGE1_CONFIG.size + 1)
        if struct.unpack_from("<IHH", stage1, offset) ==
        (STAGE1_CONFIG_SIGNATURE, STAGE1_CONFIG_VERSION, STAGE1_CONFIG.size)
    ]
    if len(config_offsets) != 1:
        fail("Stage-1 must contain exactly one 32-byte B95C configuration block with a valid header")
    config_offset = config_offsets[0]
    (config_signature, config_version, config_size, old_startup,
     old_provider, old_stack, old_stage1_entry, old_manifest_lba,
     old_sector_shift) = (
        STAGE1_CONFIG.unpack_from(stage1, config_offset))
    if config_version != STAGE1_CONFIG_VERSION or config_size != STAGE1_CONFIG.size:
        fail("Stage-1 B95C version or size is invalid")
    stage1_template = bytes(stage1)
    if any(value is None for value in (
            args.stage1_startup_address, args.stage1_provider_address,
            args.stage1_stack_top, args.stage1_entry_address)):
        fail("B95C requires --stage1-startup-address, --stage1-provider-address, "
             "--stage1-stack-top and --stage1-entry-address")

    records = []
    payloads = []
    for value in args.segment:
        address, path, data = parse_segment(value)
        # B95I payload extents are page-aligned so StageMain can reserve each
        # complete physical allocation without two segments sharing a page.
        padded_size = ((len(data) + 0xfff) // 0x1000) * 0x1000
        padded = data + bytes(padded_size - len(data))
        if address < 0x100000 or address > 0xffffffff or address & 0xfff:
            fail(f"manifest load address must be 4-KiB aligned and above 1 MiB: {path}")
        if padded_size > 0xffffffff - address:
            fail(f"segment exceeds Stage-1 32-bit physical limit: {path}")
        for old_address, old_size, *_ in records:
            if overlaps(address, padded_size, old_address, old_size):
                fail(f"overlapping physical load range: {path}")
        blocks = padded_size // args.sector_size
        records.append((address, padded_size, next_lba,
                        zlib.crc32(padded) & 0xffffffff, 0))
        payloads.append((next_lba, padded))
        next_lba += blocks
        if next_lba > 0xffffffff:
            fail("B95I payload LBA exceeds Stage-1 32-bit EDD range")

    if manifest_lba > 0xffffffff or manifest_lba + manifest_sectors > 0xffffffff:
        fail("B95I manifest LBA exceeds Stage-1 32-bit EDD range")

    if not any(args.entry >= address and args.entry < address + size
               for address, size, *_ in records):
        fail("entry address is not inside any loaded manifest segment")

    def address_is_loaded(address, minimum_size=1):
        return any(address >= base and address <= base + size - minimum_size
                   for base, size, *_ in records)

    startup_address = args.stage1_startup_address
    provider_address = args.stage1_provider_address
    stack_top = args.stage1_stack_top
    stage1_entry_address = args.stage1_entry_address
    if startup_address < 0x100000 or startup_address & 3 or not address_is_loaded(startup_address, 4):
        fail("B95C startup descriptor must be 4-byte aligned inside a B95I segment")
    if provider_address < 0x100000 or provider_address & 3 or not address_is_loaded(provider_address, 4):
        fail("B95C platform provider must be 4-byte aligned inside a B95I segment")
    if stack_top < 0x100000 or stack_top & 0x0f or not address_is_loaded(stack_top - stack_size, stack_size):
        fail("B95C protected stack top must be 16-byte aligned inside a B95I segment")
    # The native validator hashes the live stack as its initial zero bytes.
    # Reject images that would otherwise hide initialized data in that range.
    stack_bottom = stack_top - stack_size
    for (base, size, *_), (_, padded) in zip(records, payloads):
        if base <= stack_bottom and stack_top <= base + size:
            if any(padded[stack_bottom - base:stack_top - base]):
                fail("B95C protected stack must be zero-filled on disk")
    if any(stack_bottom <= address < stack_top for address in
           (startup_address, provider_address, stage1_entry_address, args.entry)):
        fail("B95C live object or entry overlaps protected stack")
    if stage1_entry_address < 0x100000 or not address_is_loaded(stage1_entry_address):
        fail("B95C Stage1Main entry must be inside a B95I segment")
    if stage1_entry_address != args.entry:
        fail("B95C Stage1Main address must match the B95I image entry")

    STAGE1_CONFIG.pack_into(
        stage1, config_offset, STAGE1_CONFIG_SIGNATURE,
        STAGE1_CONFIG_VERSION, STAGE1_CONFIG.size,
        startup_address, provider_address, stack_top,
        stage1_entry_address, manifest_lba, 9)
    # Rebuild the padded extent after patching B95C so the on-disk bytes and
    # the B95S CRC describe the exact same Stage-1 image.
    stage1_padded = stage1 + bytes(stage1_padded_size - len(stage1))

    # Validate the El Torito image before writing either output. Firmware
    # initially loads the 68-sector Stage-0/B95S/Stage-1 prefix; Stage 1 then
    # uses the El Torito boot-image RBA to load B95I extents from the same
    # image using 2048-byte CD blocks.
    if bool(args.cd_boot_sector) != bool(args.cd_boot_image):
        fail("--cd-boot-sector and --cd-boot-image must be supplied together")
    cd_boot = None
    if args.cd_boot_sector:
        if args.sector_size != 512 or stage1_address != BOOTSTRAP_MIN_ADDRESS:
            fail("El Torito boot image requires 512-byte sectors and Stage-1 at 0x8000")
        cd_boot = read_boot_sector(args.cd_boot_sector, "CD boot sector")
        cd_image_size = 512 + args.sector_size + stage1_padded_size
        if cd_image_size > EL_TORITO_INITIAL_LOAD_SECTORS * 512:
            fail("El Torito resident Stage-1 exceeds the 68-sector initial load")
        if cd_image_size > 0x10000 - 0x7C00:
            fail("El Torito boot image exceeds the 64-KiB real-mode load window")

    # B95S is a separate Stage-0 contract. CRC covers exact (unpadded) bytes.
    bootstrap_header = BOOTSTRAP_HEADER.pack(
        BOOTSTRAP_SIGNATURE, BOOTSTRAP_VERSION, BOOTSTRAP_HEADER_SIZE,
        stage1_address, len(stage1), args.stage1_entry_offset,
        zlib.crc32(stage1) & 0xffffffff, 0, 0)
    bootstrap_area = bootstrap_header + bytes(
        args.sector_size - BOOTSTRAP_HEADER_SIZE)

    manifest = bytearray(IMAGE_HEADER.pack(
        IMAGE_SIGNATURE, IMAGE_VERSION, MANIFEST_SIZE,
        len(records), 0, args.entry))
    for record in records:
        # B95I stores disk LBA, byte length, physical load address, CRC and flags.
        # Keep the in-memory tuple ordered for overlap and entry-point checks.
        manifest.extend(SEGMENT.pack(record[2], record[1], record[0],
                                     record[3], record[4]))
    for _ in range(MAX_SEGMENTS - len(records)):
        manifest.extend(bytes(SEGMENT.size))
    if len(manifest) != MANIFEST_SIZE:
        fail("internal manifest layout mismatch")
    manifest += bytes((manifest_sectors * args.sector_size) - len(manifest))

    image = bytearray(next_lba * args.sector_size)
    image[0:args.sector_size] = boot
    image[args.sector_size:2 * args.sector_size] = bootstrap_area
    image[stage1_lba * args.sector_size:
          stage1_lba * args.sector_size + len(stage1_padded)] = stage1_padded
    manifest_offset = manifest_lba * args.sector_size
    image[manifest_offset:manifest_offset + len(manifest)] = manifest
    for lba, payload in payloads:
        offset = lba * args.sector_size
        image[offset:offset + len(payload)] = payload

    cd_image = None
    cd_manifest_lba = 0
    cd_records = []
    if cd_boot is not None:
        cd_stage1 = bytearray(stage1_template)
        cd_manifest_lba = max(
            (1024 + stage1_padded_size + CD_SECTOR_SIZE - 1) //
                CD_SECTOR_SIZE,
            (EL_TORITO_INITIAL_LOAD_SECTORS * 512) // CD_SECTOR_SIZE)
        cd_manifest_sectors = (MANIFEST_SIZE + CD_SECTOR_SIZE - 1) // CD_SECTOR_SIZE
        cd_next_lba = cd_manifest_lba + cd_manifest_sectors

        for record, (_, payload) in zip(records, payloads):
            address, byte_length, _, crc, flags = record
            cd_records.append(
                (address, byte_length, cd_next_lba, crc, flags))
            cd_next_lba += len(payload) // CD_SECTOR_SIZE
            if cd_next_lba > 0xffffffff:
                fail("El Torito B95I payload LBA exceeds the 32-bit EDD range")

        if cd_manifest_lba > 0xffffffff:
            fail("El Torito B95I manifest LBA exceeds the 32-bit EDD range")
        STAGE1_CONFIG.pack_into(
            cd_stage1, config_offset, STAGE1_CONFIG_SIGNATURE,
            STAGE1_CONFIG_VERSION, STAGE1_CONFIG.size,
            startup_address, provider_address, stack_top,
            stage1_entry_address, cd_manifest_lba, CD_SECTOR_SHIFT)
        cd_stage1_padded = cd_stage1 + bytes(
            stage1_padded_size - len(cd_stage1))
        cd_bootstrap_header = BOOTSTRAP_HEADER.pack(
            BOOTSTRAP_SIGNATURE, BOOTSTRAP_VERSION, BOOTSTRAP_HEADER_SIZE,
            stage1_address, len(cd_stage1), args.stage1_entry_offset,
            zlib.crc32(cd_stage1) & 0xffffffff, 0, 0)
        cd_bootstrap_area = cd_bootstrap_header + bytes(
            CD_SECTOR_SIZE // 4 - BOOTSTRAP_HEADER_SIZE)

        cd_manifest = bytearray(IMAGE_HEADER.pack(
            IMAGE_SIGNATURE, IMAGE_VERSION, MANIFEST_SIZE,
            len(cd_records), 0, args.entry))
        for record in cd_records:
            cd_manifest.extend(SEGMENT.pack(
                record[2], record[1], record[0], record[3], record[4]))
        for _ in range(MAX_SEGMENTS - len(cd_records)):
            cd_manifest.extend(bytes(SEGMENT.size))
        if len(cd_manifest) != MANIFEST_SIZE:
            fail("internal El Torito B95I manifest layout mismatch")
        cd_manifest += bytes(
            cd_manifest_sectors * CD_SECTOR_SIZE - len(cd_manifest))

        cd_image = bytearray(cd_next_lba * CD_SECTOR_SIZE)
        cd_image[0:512] = cd_boot
        cd_image[512:1024] = cd_bootstrap_area[:512]
        cd_image[1024:1024 + len(cd_stage1_padded)] = cd_stage1_padded
        cd_manifest_offset = cd_manifest_lba * CD_SECTOR_SIZE
        cd_image[cd_manifest_offset:
                 cd_manifest_offset + len(cd_manifest)] = cd_manifest
        for record, (_, payload) in zip(cd_records, payloads):
            offset = record[2] * CD_SECTOR_SIZE
            cd_image[offset:offset + len(payload)] = payload

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(image)
    print(f"wrote {args.output} ({len(image)} bytes, {len(records)} B95I segments)")
    print(f"B95S header: LBA 1; Stage-1: LBA {stage1_lba}, "
          f"{stage1_padded_size // args.sector_size} sectors at {stage1_address:#x}")
    print(f"B95I manifest: LBA {manifest_lba}, {manifest_sectors} sectors")
    print(f"payload begins: LBA {manifest_lba + manifest_sectors}")

    if cd_image is not None:
        args.cd_boot_image.parent.mkdir(parents=True, exist_ok=True)
        args.cd_boot_image.write_bytes(cd_image)
        print(f"El Torito boot image: {args.cd_boot_image} ({len(cd_image)} bytes)")
        print(f"El Torito B95I manifest: ISO image-relative block {cd_manifest_lba}")
        print(f"El Torito load segment: 0x07C0; load count: "
              f"{EL_TORITO_INITIAL_LOAD_SECTORS} 512-byte sectors")


if __name__ == "__main__":
    main()
