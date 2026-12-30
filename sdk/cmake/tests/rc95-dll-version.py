# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify DLL version-resource preprocessing
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

import ast
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
INCLUDE = ROOT / "sdk/include"
VERSION = "6.0.1101.1.switch-vista-amd64." + "a" * 40 + ".Wednesday.20261230-0030"
NUMBER = "6.0.1101.1"
SUBSTITUTIONS = {
    "RC95_VERSION_MAJOR": "6",
    "RC95_VERSION_MINOR": "0",
    "RC95_VERSION_BUILD": "1101",
    "RC95_VERSION_REVISION": "1",
    "RC95_VERSION_NUMBER": NUMBER,
    "RC95_VERSION": VERSION,
    "COPYRIGHT_YEAR": "2028",
}


def string_value(text, key):
    match = re.search(r'VALUE\s+"' + re.escape(key) + r'",\s*([^\n]+)', text)
    assert match, f"Missing {key}"
    return "".join(ast.literal_eval(token) for token in
                   re.findall(r'"(?:\\.|[^"\\])*"', match[1])).rstrip("\0")


def check(text, file_tuple, product_tuple, file_text, product_text):
    compact = re.sub(r"\s+", "", text)
    assert "FILEVERSION" + file_tuple in compact, text
    assert "PRODUCTVERSION" + product_tuple in compact, text
    assert string_value(text, "FileVersion") == file_text, text
    assert string_value(text, "ProductVersion") == product_text, text
    assert string_value(text, "RC95Version") == VERSION, text
    assert string_value(text, "RC95VersionNumber") == NUMBER, text


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        gen = tmp / "reactos"
        gen.mkdir()
        for name in ("version.h", "buildno.h"):
            source = (INCLUDE / "reactos" / (name + ".cmake")).read_text()
            source = re.sub(r"@(\w+)@", lambda m: SUBSTITUTIONS.get(m[1], ""), source)
            (gen / name).write_text(source)
        # The test isolates resource preprocessing from Win32 SDK type
        # declarations. Real resource compilation remains in the build matrix.
        for name in ("windef.h", "winbase.h", "winver.h"):
            (tmp / name).touch()

        def preprocess(source, compat=True):
            path = tmp / "test.rc"
            path.write_text(source)
            args = shlex.split(os.environ.get("CC", "cc"))
            args += ["-E", "-P", "-x", "c", "-DRC_INVOKED",
                     "-DVER_PRODUCTMAJORVERSION=6", "-DVER_PRODUCTMINORVERSION=0",
                     "-DVER_PRODUCTBUILD=6003", "-DVER_PRODUCTBUILD_QFE=0",
                     "-DNTDDI_VERSION=0x06000200", "-DNTDDI_LONGHORN=0x06000000"]
            if compat:
                args.append("-D__REACTOS__")
            args += ["-I", str(tmp), "-I", str(gen), "-I", str(INCLUDE),
                     "-I", str(INCLUDE / "psdk"), str(path)]
            return subprocess.check_output(args, text=True)

        rc95 = "6,0,1101,1"
        nt = "6,0,6003,0"
        text = preprocess('#define REACTOS_VERSION_DLL\n#include <reactos/version.rc>\n')
        check(text, rc95, rc95, VERSION, VERSION)
        text = preprocess('#define REACTOS_VERSION_DLL\n#define REACTOS_NT_COMPAT_VERSION\n'
                          '#include <reactos/version.rc>\n')
        check(text, nt, nt, "6.0.6003.0", "6.0.6003.0")
        text = preprocess('#define WINE_FILEVERSION 5,82,4704,1100\n'
                          '#define WINE_FILEVERSION_STR "5.82"\n'
                          '#define WINE_PRODUCTVERSION 5,82,4704,1100\n'
                          '#define WINE_PRODUCTVERSION_STR "5.82"\n'
                          '#include <wine/wine_common_ver.rc>\n')
        check(text, "5,82,4704,1100", "5,82,4704,1100", "5.82", "5.82")
        text = preprocess('#define WINE_FILEVERSION_MAJOR 5\n#define WINE_FILEVERSION_MINOR 1\n'
                          '#define WINE_FILEVERSION_BUILD 2600\n#define WINE_FILEVERSION_PLATFORMID 2180\n'
                          '#include <wine/wine_common_ver.rc>\n')
        check(text, "5,1,2600,2180", rc95, "5.1.2600.2180", VERSION)
        text = preprocess('#define WINE_PRODUCTVERSION 2,3,4,5\n'
                          '#define REACTOS_PRODUCTVERSION 8,9,10,11\n'
                          '#include <wine/wine_common_ver.rc>\n')
        check(text, rc95, "8,9,10,11", VERSION, "8.9.10.11")
        text = preprocess('#include "' + (ROOT / "dll/win32/shell32/shell32_version.rc").as_posix() + '"\n')
        check(text, nt, rc95, "6.0.6003.0", VERSION)
        text = preprocess('#include <ntverp.h>\n#define VER_FILETYPE VFT_DLL\n'
                          '#define VER_ANSICP\n#include <common.ver>\n')
        check(text, nt, nt, "6.0.6003.0", "6.0.6003.0")
        assert text.count('VALUE "RC95Version"') == 2
        assert 'VALUE "RC95Version"' not in preprocess(
            '#include <ntverp.h>\n#include <common.ver>\n', compat=False)
    print("RC95-OS DLL version resource preprocessing tests passed")


if __name__ == "__main__":
    main()
