# PROJECT:    RC95-OS host tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Check PE32 artifact validation against malformed and wrong-machine images
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>

import pathlib
import struct
import subprocess
import tempfile

validator = pathlib.Path(__file__).resolve().parents[1] / "wow64-image.cmake"

def image(machine=0x14C, magic=0x10B, flags=0x2000, pe=0x80):
    data = bytearray(512)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe)
    if pe + 26 <= len(data):
        data[pe:pe+4] = b"PE\0\0"
        struct.pack_into("<H", data, pe+4, machine)
        struct.pack_into("<HHH", data, pe+20, 224, flags, magic)
    return data

with tempfile.TemporaryDirectory() as tmp:
    directory = pathlib.Path(tmp)
    script = directory / "check.cmake"
    script.write_text(f'include("{validator.as_posix()}")\nrc95_validate_wow64_image("${{IMAGE}}")\n')
    artifact = directory / "ntdll.dll"
    for data, success in [
        (image(), True),
        (image(machine=0x8664, magic=0x20B), False),
        (image(magic=0x20B), False),
        (image(flags=0), False),
        (image(pe=0xFFFFFF00), False),
        (image()[:100], False),
    ]:
        artifact.write_bytes(data)
        result = subprocess.run(["cmake", f"-DIMAGE={artifact}", "-P", str(script)],
                                capture_output=True, text=True)
        assert (result.returncode == 0) == success, result.stdout + result.stderr
print("WOW64 PE32 artifact validation passed")
