#!/usr/bin/env python3
# PROJECT:    RC95-OS WIMAGE tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise host capture, bounded extraction and image verification.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
"""Run with the path to a built native-wimage executable."""
import hashlib
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

EXE = str(Path(sys.argv[1]).resolve())

def run(*args, ok=True):
    result = subprocess.run([EXE, *map(str, args)], capture_output=True, text=True)
    assert (result.returncode == 0) == ok, (args, result.returncode, result.stdout, result.stderr)
    return result

def descriptor(data, at):
    packed, offset, size = struct.unpack_from("<QQQ", data, at)
    return packed & ((1 << 56)-1), offset, size

def replace_metadata(archive, metadata):
    """Append an uncompressed metadata resource and update its lookup hash."""
    data = bytearray(archive)
    length, offset, original = descriptor(data, 48)
    assert length == original
    entry = next(i for i in range(offset, offset+length, 50) if data[i+7] & 2)
    start = len(data)
    data += metadata
    struct.pack_into("<QQQ", data, entry, (2 << 56) | len(metadata), start, len(metadata))
    data[entry+30:entry+50] = hashlib.sha1(metadata).digest()
    return data

def dentry(name="", attrs=0x10, security=0xffffffff, child=0, tag=0):
    encoded = name.encode("utf-16-le")
    length = (102+len(encoded)+2+7) & ~7
    data = bytearray(length)
    struct.pack_into("<QIIQ", data, 0, length, attrs, security, child)
    struct.pack_into("<I", data, 88, tag)
    struct.pack_into("<H", data, 100, len(encoded))
    data[102:102+len(encoded)] = encoded
    return data

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    src = tmp / "src"
    system = src / "WINNT" / "system32"
    system.mkdir(parents=True)
    (src / "Users" / "Default").mkdir(parents=True)
    (src / "Program Files").mkdir()
    # ROSTESTS fixtures with duplicate basenames belong to distinct
    # directories. The GCC/Clang WIM build previously flattened old/ into
    # testdata, producing case-only collisions and overwritten fonts.
    fixtures = {
        "README.txt": b"current documentation",
        "old/ReadMe.txt": b"legacy documentation",
        "test.ttf": b"current font fixture",
        "old/test.ttf": b"legacy font fixture",
    }
    def write_fixtures(root):
        for name, content in fixtures.items():
            path = root / "bin" / "testdata" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
    write_fixtures(src / "WINNT")
    payload = random.Random(95).randbytes(2 * 256 * 1024 + 19)
    (system / "payload.bin").write_bytes(payload)
    (system / "empty").touch()
    (system / "sparse.bin").write_bytes(b"prefix" + bytes(600000) + b"end")
    try:
        os.link(system / "payload.bin", system / "alias.bin")
    except OSError:
        (system / "alias.bin").write_bytes(payload)
    image = tmp / "install.wim"
    run("capture", src, image, "Installation", "--install")
    run("verify", image)
    run("verify-boot", image, ok=False)
    run("list-images", image)

    # extract-xml never overwrites, least of all the archive it is reading.
    original = image.read_bytes()
    run("extract-xml", image, image, ok=False)
    assert image.read_bytes() == original
    xml = tmp / "catalogue.xml"
    run("extract-xml", image, xml)
    assert xml.stat().st_size
    if Path("/dev/full").exists():
        run("extract-xml", image, "/dev/full", ok=False)

    # A capture that fails while writing keeps the previous archive.
    if os.name != "nt":
        import resource
        import signal
        def limit_file_size():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))
        previous = tmp / "previous.wim"
        previous.write_bytes(original)
        failed = subprocess.run([EXE, "capture", str(src), str(previous)],
                                capture_output=True, preexec_fn=limit_file_size)
        assert failed.returncode == 1, failed
        assert previous.read_bytes() == original
        assert not list(tmp.glob("previous.wim.partial-*"))
        run("capture", src, previous)
        run("verify", previous)
        assert not list(tmp.glob("previous.wim.partial-*"))
    run("list-tree", image, "-1", ok=False)
    out = tmp / "out"
    out.mkdir()
    run("extract", image, 1, out)
    for f in system.iterdir():
        assert (out / "WINNT" / "system32" / f.name).read_bytes() == f.read_bytes()
    for name, content in fixtures.items():
        assert (out / "WINNT" / "bin" / "testdata" / name).read_bytes() == content
    run("extract", image, 1, out, ok=False)
    assert (out / "WINNT" / "system32" / "payload.bin").read_bytes() == payload

    # Atomic apply requires a new directory and preserves an existing tree.
    applied = tmp / "applied"
    run("apply", image, 1, applied, "--data-only")
    assert (applied / "WINNT" / "system32" / "payload.bin").read_bytes() == payload
    assert not list(tmp.glob("applied.wimage-*"))
    (applied / "sentinel").write_bytes(b"keep")
    run("apply", image, 1, applied, "--data-only", ok=False)
    assert (applied / "sentinel").read_bytes() == b"keep"
    second = tmp / "atomic-alias"
    run("extract", image, 1, second, "--atomic", "--data-only")
    assert (second / "WINNT" / "system32" / "alias.bin").read_bytes() == payload
    assert not list(tmp.glob("atomic-alias.wimage-*"))

    if os.name != "nt":
        run("apply", image, 1, tmp / "native", ok=False)
        # A valid WIM containing a name unsafe on Windows must fail AFTER
        # staging starts. No partly extracted directory may be published.
        badsrc = tmp / "badsrc"
        badsrc.mkdir()
        (badsrc / "aaa").write_bytes(b"first")
        (badsrc / "CON").write_bytes(b"unsafe")
        unsafe = tmp / "unsafe.wim"
        run("capture", badsrc, unsafe, "Unsafe")
        run("verify", unsafe)
        failed_apply = tmp / "failed-apply"
        run("apply", unsafe, 1, failed_apply, "--data-only", ok=False)
        assert not failed_apply.exists()
        assert not list(tmp.glob("failed-apply.wimage-*"))
    else:
        # Native Windows/NTFS test: timestamps, alternate streams, hardlinks
        # and security descriptors. Use a separate directory from portable ISO tests.
        native = tmp / "native"
        native.mkdir()
        file = native / "original.txt"
        file.write_bytes(b"data")
        os.link(file, native / "hardlink.txt")
        with open(str(file) + ":extra", "wb") as stream:
            stream.write(b"named data")
        os.utime(file, (1600000000, 1600000010))
        native_wim = tmp / "native.wim"
        run("capture", native, native_wim, "Native")
        restored = tmp / "restored"
        run("apply", native_wim, 1, restored)
        assert os.path.samefile(restored / "original.txt", restored / "hardlink.txt")
        with open(str(restored / "original.txt") + ":extra", "rb") as stream:
            assert stream.read() == b"named data"
        assert abs((restored / "original.txt").stat().st_mtime - 1600000010) < 2
        # Compare owner and DACL via the native PowerShell ACL interface.
        def acl(path):
            escaped = str(path).replace("'", "''")
            return subprocess.check_output(["powershell", "-NoProfile", "-Command",
                "(Get-Acl -LiteralPath '" + escaped + "').Sddl"], text=True).strip()
        assert acl(file) == acl(restored / "original.txt")
        assert not list(tmp.glob("restored.wimage-*"))

    # A UTF-16 XML resource may include a final NUL (external WIM producers).
    data = bytearray(image.read_bytes())
    xml_size, xml_offset, xml_original = descriptor(data, 72)
    assert xml_size == xml_original
    xml = bytes(data[xml_offset:xml_offset+xml_size])
    if xml.startswith(b"\xff\xfe"):
        text = xml[2:].decode("utf-16-le").rstrip("\0")
    else:
        text = xml.decode("utf-8-sig").rstrip("\0")
    xml = b"\xff\xfe" + (text + "\0").encode("utf-16-le")
    offset = len(data)
    data += xml
    flags = struct.unpack_from("<Q", data, 72)[0] & (0xff << 56)
    struct.pack_into("<QQQ", data, 72, flags | len(xml), offset, len(xml))
    terminated = tmp / "terminated-xml.wim"
    terminated.write_bytes(data)
    run("verify-install", terminated)

    # An archive can retain valid resource hashes while its metadata is
    # structurally invalid. Exercise the actual parser with synthetic records.
    source_archive = image.read_bytes()
    metadata_wim = tmp / "metadata.wim"
    # Self-relative security descriptor with a valid empty DACL.
    sd = struct.pack("<BBHIIII", 1, 0, 0x8004, 0, 0, 0, 20)
    sd += struct.pack("<BBHHH", 2, 0, 8, 0, 0)
    security = struct.pack("<IIQ", 48, 1, len(sd)) + sd + bytes(4)
    metadata = security + dentry(security=0)
    metadata_wim.write_bytes(replace_metadata(source_archive, metadata))
    run("verify", metadata_wim)
    for offset, value in ((16+16, 0xfffffffc), (16+22, 0xffff)):
        broken = bytearray(metadata)
        if offset == 32:
            struct.pack_into("<I", broken, offset, value)
        else:
            struct.pack_into("<H", broken, offset, value)
        metadata_wim.write_bytes(replace_metadata(source_archive, broken))
        run("verify", metadata_wim, ok=False)

    # A symbolic link with no reparse payload is not a valid native link.
    root = dentry(child=112)
    metadata = struct.pack("<II", 8, 0) + root + dentry("link", attrs=0x400,
                    tag=0xa000000c) + bytes(8)
    metadata_wim.write_bytes(replace_metadata(source_archive, metadata))
    assert "invalid reparse payload" in run("verify", metadata_wim, ok=False).stderr

    # A tiny nonzero directory-end record must not silently terminate a tree.
    metadata = struct.pack("<II", 8, 0) + dentry(child=112) + struct.pack("<Q", 3)
    metadata_wim.write_bytes(replace_metadata(source_archive, metadata))
    run("verify", metadata_wim, ok=False)

    # Declaring a boot index without a matching boot metadata descriptor
    # must fail even in generic verification.
    broken = bytearray(source_archive)
    struct.pack_into("<I", broken, 120, 1)
    metadata_wim.write_bytes(broken)
    run("verify", metadata_wim, ok=False)
    struct.pack_into("<I", broken, 120, 2)
    metadata_wim.write_bytes(broken)
    run("verify", metadata_wim, ok=False)

    # A referenced data resource cannot have a zero reference count.
    broken = bytearray(source_archive)
    length, offset, _ = descriptor(broken, 48)
    for i in range(offset, offset+length, 50):
        if broken[i+30:i+50] == hashlib.sha1(payload).digest():
            struct.pack_into("<I", broken, i+26, 0)
            break
    else:
        raise AssertionError("payload lookup missing")
    metadata_wim.write_bytes(broken)
    run("verify", metadata_wim, ok=False)

    # Create the standard integrity table covering the stored data from the
    # fixed header through the lookup table, then prove corruption is detected.
    data = bytearray(image.read_bytes())
    lookup_size, lookup_offset, lookup_original = descriptor(data, 48)
    assert lookup_size == lookup_original
    chunk = 32768
    end = lookup_offset + lookup_size
    hashes = b"".join(hashlib.sha1(data[pos:min(pos+chunk,end)]).digest()
                     for pos in range(208,end,chunk))
    table = struct.pack("<III",12+len(hashes),len(hashes)//20,chunk) + hashes
    data += bytes((-len(data)) % 8)
    offset = len(data)
    data += table
    struct.pack_into("<QQQ",data,124,len(table),offset,len(table))
    checked = tmp / "integrity.wim"
    checked.write_bytes(data)
    assert "integrity table: verified" in run("verify-install", checked).stdout
    data[-1] ^= 1
    checked.write_bytes(data)
    run("verify", checked, ok=False)

    # Corrupt one data resource, leaving lookup and metadata intact. The
    # streamed extractor must not leave its partially written corrupt file.
    data = bytearray(image.read_bytes())
    digest = hashlib.sha1(payload).digest()
    for i in range(lookup_offset,end,50):
        if data[i+30:i+50] == digest:
            stored, resource, logical = descriptor(data,i)
            assert stored == logical == len(payload)
            data[resource+len(payload)-1] ^= 1
            break
    else:
        raise AssertionError("data lookup entry not found")
    corrupt = tmp / "corrupt.wim"
    corrupt.write_bytes(data)
    assert "lookup entry" in run("verify", corrupt, ok=False).stderr
    failed_atomic = tmp / "corrupt-apply"
    run("apply", corrupt, 1, failed_atomic, "--data-only", ok=False)
    assert not failed_atomic.exists()
    assert not list(tmp.glob("corrupt-apply.wimage-*"))
    failed = tmp / "failed"
    failed.mkdir()
    run("extract",corrupt,1,failed,ok=False)
    assert not (failed/"WINNT"/"system32"/"payload.bin").exists()
    assert not (failed/"WINNT"/"system32"/"alias.bin").exists()

    # Capture policy refuses unsupported source objects, rather than
    # silently omitting them. Existing general capture remains unchanged.
    link = src / "link"
    try:
        link.symlink_to(system,target_is_directory=True)
    except OSError:
        pass
    else:
        run("capture",src,tmp/"link.wim","Strict","--portable",ok=False)
        link.unlink()
    (src/"rc95wim.dir").mkdir()
    rejected = tmp/"reserved.wim"
    run("capture",src,rejected,"Strict","--install",ok=False)
    assert not rejected.exists()
    # Verification failure must not replace an existing valid install.wim.
    previous = image.read_bytes()
    run("capture",src,image,"Strict","--install",ok=False)
    assert image.read_bytes() == previous
    assert not list(tmp.glob("*.wimage-*"))
    (src/"rc95wim.dir").rmdir()
    run("capture",src,src/"self.wim","Strict","--install",ok=False)
    assert not (src/"self.wim").exists()
    assert not list(src.glob("*.wimage-*"))
    run("capture",src,image,"Replacement","--install")
    run("verify-install",image)
    for reserved in ("rc95wim.dir", "rc95wim.recovery", "file.rc95-rollback",
                     "file.rc95-wim-backup"):
        bad = system / reserved
        bad.touch()
        badwim = tmp / "nested-reserved.wim"
        run("capture", src, badwim, "Reserved", "--portable")
        run("verify", badwim)
        assert "reserved Setup recovery name" in run("verify-install", badwim, ok=False).stderr
        bad.unlink()

    boot = tmp / "boot"
    sysdir = boot/"Windows"/"system32"
    write_fixtures(boot / "Windows")
    (sysdir/"config").mkdir(parents=True)
    (sysdir/"drivers").mkdir()
    (sysdir/"config"/"system").write_bytes(b"hive")
    for name in ("ntoskrnl.exe","hal.dll","ntdll.dll"):
        (sysdir/name).write_bytes(b"PE")
    for name in ("ramdisk.sys","wimfs.sys","acpi.sys","disk.sys","partmgr.sys",
                 "i8042prt.sys","kbdclass.sys","mouclass.sys"):
        (sysdir/"drivers"/name).write_bytes(b"driver")
    bootwim = tmp/"boot.wim"
    run("capture",boot,bootwim,"Boot","--boot","--portable")
    run("verify-boot",bootwim)
    boot_out = tmp / "boot-out"
    boot_out.mkdir()
    run("extract", bootwim, 1, boot_out)
    for name, content in fixtures.items():
        assert (boot_out / "Windows" / "bin" / "testdata" / name).read_bytes() == content
    run("verify-install",bootwim,ok=False)
    if os.name != "nt":
        (sysdir/"CON").touch()
        unsafe_boot = tmp / "unsafe-boot.wim"
        run("capture", boot, unsafe_boot, "Boot", "--boot", "--portable")
        run("verify", unsafe_boot)
        assert "unsafe filename" in run("verify-boot", unsafe_boot, ok=False).stderr
        (sysdir/"CON").unlink()
        (sysdir/"HAL.DLL").write_bytes(b"duplicate")
        run("capture", boot, unsafe_boot, "Boot", "--boot", "--portable")
        assert "conflicting names" in run("verify-boot", unsafe_boot, ok=False).stderr
print("WIMAGE capture, streaming extraction, integrity, atomic publication, rollback, corruption, and Setup/boot policy passed")
