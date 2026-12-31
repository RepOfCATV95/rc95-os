#!/usr/bin/env bash
#
# PROJECT:    Republic of CATV 95 build system
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Build a GCC/MinGW cross-toolchain for CI
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95

set -euo pipefail
if [[ $# != 3 ]]; then
    echo "Usage: $0 PREFIX ARCH GCC_VERSION" >&2
    exit 2
fi
prefix="$(realpath -m "$1")"
arch="$2"
version="$3"
case "$arch" in
    i386) target=i686-w64-mingw32; exception_flags=(--enable-sjlj-exceptions) ;;
    amd64) target=x86_64-w64-mingw32; exception_flags=() ;;
    *) echo "Unsupported architecture: $arch" >&2; exit 2 ;;
esac
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
test ! -e "$prefix"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$prefix/bin" "$prefix/$target/bin"
# Ubuntu's target-specific MinGW development packages provide headers and
# import/static libraries; copy dereferenced files into the GCC sysroot.
cp -aL "/usr/$target/include" "/usr/$target/lib" "$prefix/$target/"
ln -s "$target" "$prefix/mingw"
# Make the selected GNU PE binutils visible to both GCC and GNU-mode Clang.
for tool in ar as dlltool ld nm objcopy objdump ranlib strip windres; do
    ln -s "$(command -v "$target-$tool")" "$prefix/bin/$target-$tool"
    # GCC searches its target tool directory for unprefixed as/ld as well.
    ln -s "../../bin/$target-$tool" "$prefix/$target/bin/$tool"
done
export PATH="$prefix/bin:$PATH"
cd "$work"
archive="gcc-$version.tar.xz"
curl --fail --location --retry 3 --output "$archive" "https://ftpmirror.gnu.org/gcc/gcc-$version/$archive"
tar -xf "$archive"
mkdir build
cd build
"../gcc-$version/configure" --prefix="$prefix" --target="$target" \
    --with-sysroot="$prefix" --enable-languages=c,c++ \
    --with-as="$prefix/bin/$target-as" --with-ld="$prefix/bin/$target-ld" \
    --enable-version-specific-runtime-libs --disable-shared \
    --disable-multilib --disable-nls --disable-werror --enable-plugin \
    --disable-win32-registry --disable-libsanitizer \
    --disable-libstdcxx-verbose "${exception_flags[@]}"
make -j"$(nproc)"
make install
for compiler in gcc g++; do
    test "$("$target-$compiler" -dumpfullversion -dumpversion)" = "$version"
    test "$("$target-$compiler" -dumpmachine)" = "$target"
done
# Verify the installed compiler (not the temporary build-tree driver) can
# compile, archive and link PE/COFF objects with the cross binutils.
cd "$work"
printf 'int main(void) { return 0; }\n' > smoke.c
cp smoke.c smoke.cpp
case "$arch" in
    i386) object_format=pe-i386; image_format=pei-i386 ;;
    amd64) object_format=pe-x86-64; image_format=pei-x86-64 ;;
esac
for compiler in gcc g++; do
    case "$compiler" in gcc) source=smoke.c ;; g++) source=smoke.cpp ;; esac
    "$target-$compiler" -c "$source" -o smoke.o
    "$target-objdump" -f smoke.o | grep -F "file format $object_format"
    "$target-ar" crs smoke.a smoke.o
    "$target-$compiler" smoke.a -o smoke.exe
    "$target-objdump" -f smoke.exe | grep -F "file format $image_format"
    rm -f smoke.o smoke.a smoke.exe
done
for runtime in libgcc.a libstdc++.a libsupc++.a libmingwex.a; do
    test -f "$("$target-g++" -print-file-name="$runtime")"
done
