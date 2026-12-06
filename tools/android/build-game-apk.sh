#!/usr/bin/env bash
# Desktop (Linux x86_64) flow for a personal APK of the user's own copy:
#   1. sa-verify the PC 1.0 US gta_sa.exe
#   2. cross-build libogg/libvorbis and libma_host.so (android-arm64 preset)
#   3. sa-recomp build --target android-aarch64 --host-lib libma_host.so
#   4. android/build-apk.sh with the host and the recompiled game library
#
# The APK and everything under --out derive from the user's game: keep them
# private (out/ and *.so are git-ignored; never publish them).
#
# Usage: tools/android/build-game-apk.sh <game dir> [--out DIR] [--jobs N]
# Env:   ANDROID_NDK_ROOT (NDK 29), MACANDREAS_REMILL_PREFIX (Remill build).
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
GAME_DIR=""
OUT="$REPO/out/android-game"
JOBS="$(nproc)"
API=30
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        -*) echo "unknown option $1" >&2; exit 64 ;;
        *) GAME_DIR="$1"; shift ;;
    esac
done
[[ -d "$GAME_DIR" ]] || { echo "usage: $0 <game dir> [--out DIR] [--jobs N]" >&2; exit 64; }

export ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}/ndk/29.0.14206865}"
export ANDROID_NDK_SYSROOT="${ANDROID_NDK_SYSROOT:-$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot}"
REMILL_PREFIX="${MACANDREAS_REMILL_PREFIX:-$REPO/.cache/remill}"
DESK="$REPO/build/linux-dev"
EXE="$(find "$GAME_DIR" -maxdepth 1 -iname gta_sa.exe | head -1)"
[[ -n "$EXE" ]] || { echo "no gta_sa.exe in $GAME_DIR" >&2; exit 66; }

echo "== 1. verify $EXE"
"$DESK/tools/pe-inspect/sa-verify" "$EXE"

echo "== 2. Android host (libma_host.so)"
"$REPO/tools/android/build-deps.sh" --api "$API"
# GL ES runs on ANGLE (GLES over Vulkan) bundled in the APK: Adreno 6xx's
# native GLES driver corrupts frames (docs/android.md). The libs come from the
# phone's own /system/lib64 (ANGLE ships with Android 15) unless already cached.
ANGLE_DIR="${MA_ANDROID_ANGLE_DIR-$REPO/.cache/angle-device}"
if [[ -n "$ANGLE_DIR" && ! -f "$ANGLE_DIR/libGLESv2_angle.so" ]] && command -v adb >/dev/null; then
  mkdir -p "$ANGLE_DIR"
  for l in libEGL_angle.so libGLESv2_angle.so; do
    adb pull "/system/lib64/$l" "$ANGLE_DIR/$l" >/dev/null || true
  done
fi
if [[ -n "$ANGLE_DIR" && -f "$ANGLE_DIR/libGLESv2_angle.so" && -f "$ANGLE_DIR/libEGL_angle.so" ]]; then
  echo "   GL ES driver: bundled ANGLE from $ANGLE_DIR"
else
  echo "   GL ES driver: system (no ANGLE libs; expect glitches on Adreno)"
  ANGLE_DIR=""
fi
cmake --preset android-arm64 -DMACANDREAS_REMILL_PREFIX="$REMILL_PREFIX" -DMA_ANDROID_ANGLE_DIR="$ANGLE_DIR" >/dev/null
cmake --build --preset android-arm64
HOST_LIB="$REPO/build/android-arm64/host/libma_host.so"

# --interpret-over: sub_012cc7d0 (1.0 US protection region, 6.9M IR
# instructions) is handed to the host interpreter instead of spending hours in
# LLVM codegen; every other trace is compiled at -O2 as on macOS.
echo "== 3. recompile the game for android-aarch64"
mkdir -p "$OUT"
"$DESK/tools/recomp/sa-recomp/sa-recomp" build \
    --target android-aarch64 --android-api "$API" --android-sysroot "$ANDROID_NDK_SYSROOT" \
    --host-lib "$HOST_LIB" --interpret-over 2000000 \
    --exe "$EXE" --analysis "$REPO/analysis/sa-1.0us" --manifest "$REPO/manifest" \
    --runtime "$DESK/runtime/recomp/guest_intrinsics.bc" \
    --out "$OUT" --jobs "$JOBS"
GAME_LIB="$OUT/libgta_sa_native.so"

echo "== 4. personal APK"
MA_ANDROID_HOST_LIB="$HOST_LIB" MA_ANDROID_GAME_LIB="$GAME_LIB" ANDROID_API="$API" "$REPO/android/build-apk.sh"
APK="$REPO/android/build/GTASanAndroidas.apk"
cp "$APK" "$OUT/GTASanAndroidas-personal.apk"
echo "GAME_APK_OK $OUT/GTASanAndroidas-personal.apk"
echo "next: adb install -r --no-incremental $OUT/GTASanAndroidas-personal.apk && tools/android/import-game.sh \"$GAME_DIR\""
