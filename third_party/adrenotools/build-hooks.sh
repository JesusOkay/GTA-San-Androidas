#!/usr/bin/env bash
# Build adrenotools hook .so files for arm64-v8a with the NDK (task DRV).
# Output: <out>/libhook_impl.so libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so
# Usage: third_party/adrenotools/build-hooks.sh [out-dir]
#   ANDROID_NDK_ROOT (or ANDROID_NDK / ANDROID_HOME/ndk/*) must point at NDK r29.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${1:-$HERE/out-arm64-v8a}"
NDK="${ANDROID_NDK_ROOT:-${ANDROID_NDK:-}}"
if [[ -z "$NDK" && -n "${ANDROID_HOME:-}" ]]; then
  NDK="$(ls -d "$ANDROID_HOME"/ndk/* 2>/dev/null | sort | tail -1)"
fi
: "${NDK:?set ANDROID_NDK_ROOT to the NDK (r29)}"
TC="$NDK/build/cmake/android.toolchain.cmake"
test -f "$TC" || { echo "missing $TC"; exit 1; }
rm -rf "$OUT/build"
cmake -S "$HERE" -B "$OUT/build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$TC" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30
cmake --build "$OUT/build"
mkdir -p "$OUT"
for so in hook_impl main_hook file_redirect_hook gsl_alloc_hook; do
  f="$(find "$OUT/build" -name "lib${so}.so" | head -1)"
  test -n "$f" || { echo "missing lib${so}.so"; exit 1; }
  cp "$f" "$OUT/lib${so}.so"
done
llvm-readelf --version >/dev/null 2>&1 && llvm-readelf -h "$OUT"/lib*.so | grep -E 'File|Class|Machine' || true
ls -la "$OUT"/lib*.so
