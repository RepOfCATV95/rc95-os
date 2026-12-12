#!/bin/sh
# Build the AMD64 bridge emulator harness. Usage: build.sh <out-dir>
# Needs a GNU toolchain (gcc/ld/objcopy) that can target x86-64 and i386.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
BIOS="$HERE/../../../bios"
OUT=${1:?output directory required}
CC=${CC:-gcc}; LD=${LD:-ld}; OBJCOPY=${OBJCOPY:-objcopy}
mkdir -p "$OUT"
cd "$OUT"

# RT64 flat image: same commands as bios/CMakeLists.txt.
$CC -m64 -x assembler-with-cpp -c "$BIOS/arch/amd64/gas/transition_image.S" -o rt64.o
$LD -m elf_x86_64 -Ttext 0 -e Rc95LdrBiosAmd64TransitionImageStart -o rt64.elf rt64.o
$OBJCOPY -O binary -j .text rt64.elf rt64.bin

# Island flat image.
$CC -m32 -x assembler-with-cpp -c "$BIOS/arch/amd64/gas/island.S" -o island.o
$LD -m elf_i386 -e Rc95LdrBiosAmd64IslandEntry -Ttext 0 -o island.elf island.o
$OBJCOPY -O binary -j .text island.elf island.bin

INCS="-I$BIOS -I$BIOS/../tests/host/compat -I$BIOS/../../../sdk/include"
ROOT=$(cd "$BIOS/.." && pwd)
for d in $(cd "$ROOT" && find . -type d -name include -not -path "./tests/*"); do INCS="$INCS -I$ROOT/$d"; done
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -mno-red-zone -fno-stack-protector \
 -fno-builtin -fno-tree-loop-distribute-patterns -O1 -Wall $INCS"
# Exactly the embedding step bios/CMakeLists.txt runs for the platform library.
cmake -DTRANSITION="$OUT/rt64.bin" -DISLAND="$OUT/island.bin" -DOUTPUT="$OUT/embedded_images.c" \
    -P "$BIOS/tools/embed_amd64_images.cmake"

for src in "$HERE/main.c" "$BIOS/amd64bridge.c" "$BIOS/amd64transition.c" "$BIOS/amd64provider.c" \
    "$BIOS/amd64platform.c" "$BIOS/platform_provider.c" "$BIOS/bios.c" "$BIOS/memory.c" \
    "$BIOS/../winload/memorymap.c" "$BIOS/../core/rc95ldr.c" "$OUT/embedded_images.c"; do
    $CC $CFLAGS -c "$src" -o "$(basename "$src" .c).o"
done
$CC -m64 -c "$HERE/boot.S" -o boot.o
$CC -m64 -c "$HERE/check.S" -o check.o
$CC -m64 -I"$BIOS/arch/amd64" -x assembler-with-cpp -c "$BIOS/arch/amd64/gas/transition.S" -o adapter.o
$LD -m elf_x86_64 -z noexecstack --no-warn-rwx-segments -nostdlib -T "$HERE/link.ld" -o harness.elf \
    boot.o main.o amd64bridge.o amd64transition.o amd64provider.o amd64platform.o platform_provider.o bios.o memory.o memorymap.o rc95ldr.o embedded_images.o check.o adapter.o
$OBJCOPY -O binary harness.elf harness.bin
echo "built $OUT/harness.bin"
