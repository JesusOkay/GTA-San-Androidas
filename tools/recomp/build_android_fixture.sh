#!/usr/bin/env bash
# Full Android fixture flow: PE generation -> lift/compile/link for
# android-aarch64 -> ELF checks -> static execution under qemu-aarch64.
#
# Requires: a Remill build (tools/recomp/setup-remill.sh, LLVM23 needs the
# fp16 patch embedded there), NDK 29, qemu-aarch64. The dynamic dlopen check
# (ma_android_fixture_check) is compiled here but only *executed* on a device
# The APK in android/build-apk.sh performs the dynamic check on a device.
#
# Usage: build_android_fixture.sh --work DIR [--api N] [--jobs N]
set -euo pipefail

API=21
JOBS="$(nproc)"
WORK=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --work) WORK="$2"; shift 2 ;;
        --api) API="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        *) echo "unknown arg $1" >&2; exit 64 ;;
    esac
done
[[ -n "$WORK" ]] || { echo "--work DIR required" >&2; exit 64; }

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
NDK_ROOT="${ANDROID_NDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}/ndk/29.0.14206865}"
NDK_BIN="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin"
SYSROOT="${ANDROID_NDK_SYSROOT:-$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot}"
REMILL_PREFIX="${MACANDREAS_REMILL_PREFIX:-$REPO/.cache/remill}"
REMILL_INC="${REMILL_INCLUDE:-$REMILL_PREFIX/install/include}"
[[ -f "$REMILL_INC/remill/Arch/X86/Runtime/State.h" ]] || {
    echo "Remill headers not found under $REMILL_INC (set MACANDREAS_REMILL_PREFIX)" >&2; exit 66; }
if [[ -z "${SA_RECOMP:-}" ]]; then
    for candidate in "$REPO/build/linux-dev/tools/recomp/sa-recomp/sa-recomp" \
                     "$REPO/build/dev/tools/recomp/sa-recomp/sa-recomp" \
                     "$REPO/build/sa-recomp"; do
        if [[ -x "$candidate" ]]; then
            SA_RECOMP="$candidate"
            break
        fi
    done
fi
SA_RECOMP="${SA_RECOMP:-$REPO/build/sa-recomp}"
READELF="${LLVM_READELF:-llvm-readelf}"
TRIPLE="aarch64-linux-android${API}"

mkdir -p "$WORK"
echo "== 1. fixture PE + analysis"
python3 "$REPO/tools/recomp/make_android_fixture.py" --out "$WORK/fixture"

echo "== 2. guest intrinsics bitcode for $TRIPLE"
"$NDK_BIN/clang" -target "$TRIPLE" --sysroot="$SYSROOT" \
    -O2 -std=c17 -fno-math-errno -ffp-model=strict -Wno-unused-parameter \
    -emit-llvm -c "$REPO/runtime/recomp/guest_intrinsics.c" \
    -o "$WORK/guest_intrinsics_android.bc"

echo "== 3. lift/compile/link (android-aarch64)"
"$SA_RECOMP" build --fixture-exe --target android-aarch64 \
    --exe "$WORK/fixture/ma_android_fixture.exe" \
    --analysis "$WORK/fixture/analysis" \
    --runtime "$WORK/guest_intrinsics_android.bc" \
    --out "$WORK/out" --jobs "$JOBS" \
    --android-sysroot "$SYSROOT" --android-api "$API"

echo "== 4. fixture wrapper and host checker objects for $TRIPLE"
"$NDK_BIN/clang++" -target "$TRIPLE" --sysroot="$SYSROOT" \
    -O2 -fPIC "-I$REMILL_INC" \
    -c "$REPO/tests/recomp/fixture_wrapper.cpp" \
    -o "$WORK/fixture_wrapper_android.o"
"$NDK_BIN/clang++" -target "$TRIPLE" --sysroot="$SYSROOT" \
    -O2 -fPIC -c "$REPO/tests/recomp/android_fixture_host.cpp" \
    -o "$WORK/android_fixture_host_android.o"

echo "== 5. link the self-checking Android fixture library"
"$SA_RECOMP" link --target android-aarch64 --out "$WORK/out" \
    --android-sysroot "$SYSROOT" --android-api "$API" \
    --extra-obj "$WORK/fixture_wrapper_android.o,$WORK/android_fixture_host_android.o"
LIB="$WORK/out/libgta_sa_native.so"

echo "== 6. ELF checks"
LC_ALL=C "$READELF" -h "$LIB" | grep -E "Machine:.*AArch64"
LC_ALL=C "$READELF" -d "$LIB" | grep "libgta_sa_native.so"
LC_ALL=C "$READELF" --dyn-syms "$LIB" | grep "ma_fixture_host_import"
LC_ALL=C "$READELF" --dyn-syms "$LIB" | grep "ma_fixture_run" | grep -v "UND"
LC_ALL=C "$READELF" --dyn-syms "$LIB" | grep "ma_android_fixture_check" | grep -v "UND"
# Every dynamic undefined symbol needs a provider: versioned bionic (@LIBC)
# or weak. An unversioned strong undefined (e.g. __cxa_guard_acquire with no
# libc++ linked) is rejected by the bionic linker at dlopen time.
unresolved="$(llvm-nm -D --undefined-only "$LIB" | awk '$1 == "U" && $2 !~ /@/ {print $2}')"
if [[ -n "$unresolved" ]]; then
    echo "unresolved dynamic symbols without provider:" >&2
    echo "$unresolved" >&2
    exit 1
fi
python3 "$REPO/tools/recomp/check_android_fixture.py" \
    --fixture "$WORK/fixture" --repo "$REPO" --so "$LIB"

echo "== 7. static runner under qemu-aarch64 (same objects, no dlopen)"
"$NDK_BIN/clang++" -target "$TRIPLE" --sysroot="$SYSROOT" \
    -O2 -fPIC "-I$REMILL_INC" \
    -c "$REPO/tests/recomp/android_fixture_static_run.cpp" \
    -o "$WORK/static_run_android.o"
"$NDK_BIN/clang++" -target "$TRIPLE" --sysroot="$SYSROOT" \
    -static -O2 -o "$WORK/fixture_static_run" \
    "$WORK/static_run_android.o" "$WORK/fixture_wrapper_android.o" \
    "$WORK"/out/shards/*.o
qemu-aarch64 "$WORK/fixture_static_run"

echo "== 8. real bionic dlopen under qemu-aarch64 (AOSP arm64 system image)"
SYSIMG="${MA_ANDROID_SYSIMG:-${ANDROID_HOME:-$HOME/Android/Sdk}/system-images/android-34/default/arm64-v8a}"
if [[ -f "$SYSIMG/system.img" ]]; then
    "$REPO/tools/recomp/run_android_bionic_qemu.sh" --lib "$LIB" --sysimg "$SYSIMG" --work "$WORK/bionic"
else
    echo "SKIPPED: no AOSP arm64 system image at $SYSIMG" \
         "(sdkmanager 'system-images;android-34;default;arm64-v8a')"
fi

echo "fixture flow done: $LIB"
