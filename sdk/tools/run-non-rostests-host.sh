#!/usr/bin/env bash
#
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Build and run standalone tests without modules/rostests
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

set -euo pipefail
cd "$(dirname "$0")/../.."
: "${CC:?Set CC to the selected native compiler}"
if [[ $# != 1 ]]; then
    echo "Usage: CC=compiler $0 BUILD_DIR" >&2
    exit 2
fi
out="$(realpath -m "$1")"
mkdir -p "$out"
"$CC" --version
cmake -P sdk/cmake/tests/toolchain-versions.cmake
cmake -P sdk/cmake/tests/rc95-version.cmake
cmake -P sdk/cmake/tests/target-version.cmake
for test in \
    sdk/cmake/tests/rc95-dll-version.py \
    base/system/smss/tests/startup_host.py \
    sdk/tools/tests/user_boot_host.py \
    boot/tests/efisys_host.py \
    boot/rc95ldr/tests/rc95_native_hal_contract_tests.py \
    drivers/bus/tests/power_bus_host.py \
    ntoskrnl/po/tests/power_setting_host.py \
    ntoskrnl/po/tests/cache_security_host.py \
    sdk/lib/cmlib/cmlib_registry_tests.py \
    base/setup/rc95sup/registry_ui_tests.py \
    base/setup/rc95sup/upgrade_registry_tests.py \
    base/setup/lib/utils/filesup_tests.py \
    base/setup/lib/utils/wimdeployment_tests.py \
    base/setup/lib/utils/wimhardware_tests.py \
    base/setup/lib/utils/wimmetadata_tests.py \
    base/setup/lib/utils/wimstage_replay_tests.py; do
    python3 "$test"
done
"$CC" -std=gnu11 -Wall -Wextra -Werror base/setup/rc95sup/upgrade_hardware_tests.c -o "$out/setup-hardware"
"$out/setup-hardware"
"$CC" -std=c99 -Wall -Wextra -Werror -fsanitize=undefined drivers/storage/port/stornvme/tests/validate.c -o "$out/nvme"
"$out/nvme"
"$CC" -Wall -Wextra -Werror -fsanitize=undefined hal/halx86/tests/dma_validate.c -o "$out/dma"
"$out/dma"
"$CC" -Wall -Wextra -Werror -fsanitize=undefined ntoskrnl/mm/i386/tests/pae_validate.c -o "$out/pae"
"$out/pae"
for mode in amd64 i386 pae; do
    flags=()
    case "$mode" in
        i386) flags=(-D_M_IX86);;
        pae) flags=(-D_M_IX86 -D_X86PAE_);;
    esac
    "$CC" -Wall -Wextra -Werror -fsanitize=undefined "${flags[@]}" -Isdk/include \
        win32ss/drivers/miniport/repfb/tests/resource_test.c -o "$out/repfb-$mode"
    "$out/repfb-$mode"
done

# No target OS or ROSTESTS configuration is needed for these native projects.
cmake -S boot/rc95ldr/tests/host -B "$out/rc95ldr" -G Ninja \
    -DCMAKE_C_COMPILER="$CC" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$out/rc95ldr" --parallel
ctest --test-dir "$out/rc95ldr" --output-on-failure
cmake -S ntoskrnl/bgk/tests -B "$out/bgfx" -G Ninja \
    -DCMAKE_C_COMPILER="$CC" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$out/bgfx" --parallel
ctest --test-dir "$out/bgfx" --output-on-failure
