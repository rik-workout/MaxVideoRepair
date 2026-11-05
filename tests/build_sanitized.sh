#!/bin/sh
# Builds maxvideorepair-cli with AddressSanitizer and UndefinedBehaviorSanitizer for tests/fuzz_robustness.py.
#   sh tests/build_sanitized.sh [output dir]      (default: _work/asan)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$ROOT/_work/asan}
TOOLS=${MR_TOOLS:-$ROOT/.tools}
export PATH="$TOOLS/mingw/bin:$PATH"
mkdir -p "$OUT"
cd "$OUT"

FLAGS="-std=c++20 -O1 -g -gcodeview -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00"
for src in "$ROOT"/src/core/*.cpp "$ROOT"/src/cli/main.cpp; do
    name=$(basename "$src" .cpp)
    x86_64-w64-mingw32-clang++ $FLAGS -c "$src" -o "$name.o" &
done
wait
x86_64-w64-mingw32-clang++ -fsanitize=address,undefined -g -municode ./*.o -lwinhttp -lbcrypt -lwintrust -lcrypt32 -lversion -o maxvideorepair-cli-asan.exe
for dll in libclang_rt.asan_dynamic-x86_64.dll libc++.dll libunwind.dll libwinpthread-1.dll; do
    cp "$TOOLS/mingw/x86_64-w64-mingw32/bin/$dll" .
done
echo "Built: $OUT/maxvideorepair-cli-asan.exe"
