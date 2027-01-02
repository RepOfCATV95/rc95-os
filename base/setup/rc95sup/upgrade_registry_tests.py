#!/usr/bin/env python3
# PROJECT:    CATV 95 Setup tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Validate the upgrade credential-provider import policy.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
import csv
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
source = (here.parent / "lib" / "registry.c").read_text()
start = source.index("static BOOLEAN\nIsUpgradeCredentialProviderValue(")
end = source.index("static BOOLEAN\nUpgradeRegistrySection(", start)
policy = source[start:end]
inf = here.parents[2] / "boot" / "bootdata" / "hivesft.inf"
guid = "{9C3A9F90-087D-4B15-B4CF-734FDBBB5D7E}"
entries = []
for line in inf.read_text().splitlines():
    if line.startswith("HKLM,") and guid in line:
        fields = next(csv.reader([line]))
        entries.append((fields[1], fields[2]))
assert len(entries) == 6, "Built-in provider registration changed; review upgrade policy"


def wide(value):
    return 'L"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'


checks = []
for key, value in entries:
    checks += [
        f"assert(IsUpgradeCredentialProviderValue({wide(key)}, {wide(value)}));",
        f"assert(IsUpgradeCredentialProviderValue({wide(key.lower())}, {wide(value.lower())}));",
        f"assert(!IsUpgradeCredentialProviderValue({wide(key + 'Extra')}, {wide(value)}));",
        f"assert(!IsUpgradeCredentialProviderValue({wide(key.replace(guid, '{00000000-0000-0000-0000-000000000000}'))}, {wide(value)}));",
        f"assert(!IsUpgradeCredentialProviderValue({wide(key)}, L\"UnexpectedValue\"));",
    ]
checks.append('assert(!IsUpgradeCredentialProviderValue(L"SOFTWARE\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon", L"GinaDLL"));')

# Only the media's exact key-only WOW64 entries may migrate; never values.
wow_inf = inf.with_name("hivewow64.inf")
wow_entries = [next(csv.reader([line])) for line in wow_inf.read_text().splitlines()
               if line.startswith("HKLM,")]
assert len(wow_entries) == 5
for root_name, key, value, flags in wow_entries:
    assert root_name == "HKLM" and not value and int(flags, 16) == 0x10
    checks += [
        f"assert(IsUpgradeWow64Key({wide(key)}, L\"\", 0x10));",
        f"assert(IsUpgradeWow64Key({wide(key.lower())}, L\"\", 0x10));",
        f"assert(!IsUpgradeWow64Key({wide(key + 'Extra')}, L\"\", 0x10));",
        f"assert(!IsUpgradeWow64Key({wide(key)}, L\"UnexpectedValue\", 0x10));",
        f"assert(!IsUpgradeWow64Key({wide(key)}, L\"\", 0));",
        f"assert(!IsUpgradeWow64Key({wide(key)}, L\"\", 0x14));",
    ]

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    out = Path(tmp) / "test"
    src.write_text(
        "#include <assert.h>\n#include <wchar.h>\n#include <stdio.h>\n"
        "typedef int BOOLEAN; typedef wchar_t WCHAR; typedef const WCHAR *PCWSTR; typedef unsigned long ULONG;\n"
        "#define FALSE 0\n#define FLG_ADDREG_KEYONLY 0x10\n"
        "#define _wcsicmp wcscasecmp\n" + policy +
        "int main(void) {\n" + "\n".join(checks) +
        '\nputs("Upgrade registry policy: built-in provider values and five WOW64 key-only entries; unrelated keys and values rejected.");\nreturn 0;\n}\n'
    )
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True)

# Exercise the real stage-two marker reader and finalization logic with
# a fault-injecting registry. A failed arming/disarming operation must not
# erase the upgrade marker and accidentally trigger fresh-install actions.
wizard = (here.parents[2] / "dll/win32/syssetup/wizard.c").read_text()
install = (here.parents[2] / "dll/win32/syssetup/install.c").read_text()
reader = wizard[wizard.index("DWORD\nQueryUpgradeSecondStage("):
                wizard.index("BOOL\nIsUpgradeSecondStage(")]
finish = install[install.index("static LONG\nFinishSetupHandoff("):
                 install.index("static DWORD CALLBACK\nHotkeyThread(")]
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef int BOOL, *PBOOL, HKEY;
typedef unsigned char BYTE, *LPBYTE;
#define VOID void
#define FALSE 0
#define TRUE 1
#define HKEY_LOCAL_MACHINE 1
#define KEY_QUERY_VALUE 1
#define KEY_SET_VALUE 2
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_DATA 13
#define REG_DWORD 4
static DWORD marker, type, size, setup, progress;
static int operation, fail, present;
static LONG next(void) { return ++operation == fail ? ERROR_ACCESS_DENIED : ERROR_SUCCESS; }
static LONG RegOpenKeyExW(HKEY root, const wchar_t *name, DWORD reserved, DWORD access, HKEY *key)
{
    assert(root == HKEY_LOCAL_MACHINE && !wcscmp(name, L"SYSTEM\\Setup") && !reserved);
    assert(access == KEY_QUERY_VALUE || access == KEY_SET_VALUE);
    *key = 2;
    return next();
}
static LONG RegQueryValueExW(HKEY key, const wchar_t *name, void *reserved, DWORD *outtype, LPBYTE data, DWORD *outsize)
{
    assert(key == 2 && !wcscmp(name, L"UpgradeInProgress") && !reserved);
    LONG error = next();
    if (error) return error;
    if (!present) return ERROR_FILE_NOT_FOUND;
    *outtype = type; *outsize = size; memcpy(data, &marker, sizeof(marker));
    return ERROR_SUCCESS;
}
static LONG RegSetValueExW(HKEY key, const wchar_t *name, DWORD reserved, DWORD dtype, const BYTE *data, DWORD bytes)
{
    assert(key == 2 && !reserved && dtype == REG_DWORD && bytes == sizeof(DWORD));
    LONG error = next();
    if (error) return error;
    if (!wcscmp(name, L"SetupType")) memcpy(&setup, data, bytes);
    else { assert(!wcscmp(name, L"SystemSetupInProgress")); memcpy(&progress, data, bytes); }
    return ERROR_SUCCESS;
}
static LONG RegDeleteValueW(HKEY key, const wchar_t *name)
{
    assert(key == 2 && !wcscmp(name, L"UpgradeInProgress") && !setup);
    LONG error = next();
    if (error) return error;
    if (!present) return ERROR_FILE_NOT_FOUND;
    present = 0;
    return ERROR_SUCCESS;
}
static LONG RegFlushKey(HKEY key) { assert(key == 2); return next(); }
static void RegCloseKey(HKEY key) { assert(key == 2); }
static void reset(void)
{
    marker = setup = progress = present = 1;
    type = REG_DWORD; size = sizeof(DWORD);
    operation = fail = 0;
}
'''
tests = r'''
int main(void)
{
    BOOL upgrade;
    reset(); assert(QueryUpgradeSecondStage(&upgrade) == ERROR_SUCCESS && upgrade);
    reset(); marker=0; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_SUCCESS && !upgrade);
    reset(); present=0; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_SUCCESS && !upgrade);
    reset(); marker=2; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_INVALID_DATA);
    reset(); type=1; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_INVALID_DATA);
    reset(); size=2; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_INVALID_DATA);
    reset(); fail=2; assert(QueryUpgradeSecondStage(&upgrade) == ERROR_ACCESS_DENIED);
    for (int i=1; i<=4; ++i)
    {
        reset(); fail=i;
        assert(FinishSetupHandoff() == ERROR_ACCESS_DENIED && present);
        if (i<4) assert(setup == 1);
    }
    reset(); fail=5;
    assert(FinishSetupHandoff() == ERROR_ACCESS_DENIED && !setup && present);
    reset(); assert(FinishSetupHandoff() == ERROR_SUCCESS && !setup && !progress && !present);
    reset(); present=0;
    assert(FinishSetupHandoff() == ERROR_SUCCESS && !setup && !progress);
    puts("Setup stage-two handoff: valid modes, malformed markers, write and flush failure ordering passed.");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    out = Path(tmp) / "test"
    src.write_text(fixture + reader + finish + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True)

# Compile the real selector declarations with the SDK's array-size macros.
# GNU ARRAYSIZE is deliberately not an integer constant expression.
headers = (here.parents[2] / "sdk/include/xdk/ntbasedef.h").read_text()
array_macros = headers[headers.index("#define RTL_NUMBER_OF_V1("):
                       headers.index("#define RTL_NUMBER_OF_FIELD(")]
decls = source[source.index("    static const PCWSTR SelectValues[]"):
               source.index("    WCHAR Path[MAX_PATH];",
                            source.index("    static const PCWSTR SelectValues[]"))]
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "selectors.c"
    out = Path(tmp) / "selectors"
    src.write_text("#include <assert.h>\n#include <wchar.h>\n"
                   "typedef const wchar_t *PCWSTR; typedef unsigned long ULONG;\n" +
                   array_macros + "\nint main(void) {\n" + decls +
                   "assert(ARRAYSIZE(ControlSets) == ARRAYSIZE(SelectValues));\n"
                   "for (unsigned i = 0; i < ARRAYSIZE(ControlSets); ++i) assert(ControlSets[i] == 0);\n"
                   "return 0; }\n")
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                    "-Werror", str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True)
print("Setup selector array: constant extent and zero initialization passed.")
