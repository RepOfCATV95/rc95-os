#!/bin/sh
# Build reference WIMs with wimlib (independent producer) in directory $1.
set -e
D=${1:-/tmp/libwim-fixtures}
rm -rf "$D"; mkdir -p "$D/src/a/b" "$D/src/c"
python3 - "$D/src" <<'PY'
import random, sys
r = random.Random(1); root = sys.argv[1]
words = ["alpha","beta","gamma","delta","kernel","driver","reactos","wim","xpress","boot"]
text = lambda n: (" ".join(r.choice(words) for _ in range(n))).encode()
open(root+"/a/readme.txt","wb").write(text(30000))
open(root+"/a/b/zeros.bin","wb").write(bytes(300000))
open(root+"/a/b/rand.bin","wb").write(bytes(r.getrandbits(8) for _ in range(150000)))
open(root+"/c/small.txt","wb").write(b"hi")
open(root+"/c/empty","wb").write(b"")
open(root+"/c/big.txt","wb").write(text(400000))
PY
W="wimlib-imagex capture $D/src"
$W "$D/wimboot.wim" WB --compress=XPRESS --chunk-size=4096 --wimboot >/dev/null
$W "$D/xpress32k.wim" X32 --compress=XPRESS >/dev/null
$W "$D/none.wim" NONE --compress=none >/dev/null
$W "$D/lzx.wim" LZX --compress=LZX >/dev/null
ls -l "$D"/*.wim
