#!/usr/bin/env bash
#
# PROJECT:    RC95-OS build system
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Build the exact native GCC required for standalone host regressions
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

set -euo pipefail
if [[ $# != 2 || ! "$2" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Usage: $0 PREFIX GCC_VERSION" >&2
    exit 2
fi
prefix="$(realpath -m "$1")"
version="$2"
test ! -e "$prefix"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cd "$work"
archive="gcc-$version.tar.xz"
curl --fail --location --retry 3 --output "$archive" "https://ftpmirror.gnu.org/gcc/gcc-$version/$archive"
tar -xf "$archive"
mkdir build
cd build
"../gcc-$version/configure" --prefix="$prefix" --disable-bootstrap \
    --enable-languages=c,c++ --disable-multilib --disable-nls --disable-werror
make -j"$(nproc)"
make install
export LD_LIBRARY_PATH="$prefix/lib64:$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
for compiler in gcc g++; do
    test "$("$prefix/bin/$compiler" -dumpfullversion -dumpversion)" = "$version"
    printf 'int main(void) { return 0; }\n' > smoke.c
    "$prefix/bin/$compiler" -fsanitize=undefined smoke.c -o smoke
    ./smoke
done
