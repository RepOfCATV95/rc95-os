# PROJECT:    RC95-OS boot image build tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
"""Exercise the production EFI image script with the real host FAT tool."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FATTEN = ROOT / "sdk/tools/fatten"
SCRIPT = ROOT / "boot/create_efisys.cmake"


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    fatten = work / "fatten"
    run(*shlex.split(os.environ.get("CC", "cc")), "-O2",
        "-I", str(ROOT / "sdk/include/host"), "-o", str(fatten),
        *(str(FATTEN / file) for file in
          ("fatten.c", "fatfs/diskio.c", "fatfs/ff.c", "fatfs/option/ccsbcs.c")))
    loader, bcd, image = (work / name for name in ("loader.efi", "BCD", "efisys.bin"))
    bcd.write_bytes(b"BCDTEST" * 4096)
    command = ("cmake", f"-DFATTEN={fatten}", f"-DLOADER={loader}",
               f"-DBCD={bcd}", f"-DOUTPUT={image}", "-DPLATFORM=x64", "-P", str(SCRIPT))
    for size, expected in ((65536, 4 * 1024**2), (3 * 1024**2, 8 * 1024**2)):
        loader.write_bytes((bytes(range(256)) * (size // 256)))
        run(*command)
        assert image.stat().st_size == expected
        for source, name in ((loader, "EFI/BOOT/bootx64.efi"),
                             (loader, "EFI/catv95/Boot/rc95ldr.efi"),
                             (bcd, "EFI/catv95/Boot/BCD")):
            copy = work / "extracted"
            run(str(fatten), str(image), "-extract", name, str(copy))
            assert copy.read_bytes() == source.read_bytes(), name
            copy.unlink()
    with loader.open("wb") as file:
        file.truncate(16 * 1024**2)
    rejected = subprocess.run(command, capture_output=True, text=True)
    assert rejected.returncode != 0 and "El Torito limit" in rejected.stderr
    assert image.stat().st_size == 8 * 1024**2
    assert not (work / "efisys.bin.tmp").exists()

print("EFI image sizing and extraction tests passed")
