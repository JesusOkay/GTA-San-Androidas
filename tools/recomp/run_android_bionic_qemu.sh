#!/usr/bin/env bash
# Dynamic-load check of an Android AArch64 library with the *real* bionic
# linker, without a device: linker64, libc, libdl and libm are taken from an
# official AOSP arm64-v8a emulator system image (Android SDK) and a PIE
# runner is executed under qemu-aarch64 user mode.
#
# What this proves: the library is accepted by Android's dynamic linker
# (relocations, DT_NEEDED, symbol versions, undefined symbols) and the lifted
# code runs after a real dlopen. What it does not prove: behaviour inside an
# app process on hardware (SELinux, linker namespaces, page size, logcat).
#
# Usage: run_android_bionic_qemu.sh --lib <libgta_sa_native.so> [--sysimg DIR] [--work DIR]
#   --sysimg defaults to $ANDROID_HOME/system-images/android-34/default/arm64-v8a
#   (install with: sdkmanager 'system-images;android-34;default;arm64-v8a')
# Needs: sfdisk, lpunpack, debugfs, 7z, qemu-aarch64, NDK 29.
set -euo pipefail

SDK="${ANDROID_HOME:-$HOME/Android/Sdk}"
SYSIMG="$SDK/system-images/android-34/default/arm64-v8a"
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$REPO/build/android-bionic"
LIB=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --lib) LIB="$2"; shift 2 ;;
        --sysimg) SYSIMG="$2"; shift 2 ;;
        --work) WORK="$2"; shift 2 ;;
        *) echo "unknown arg $1" >&2; exit 64 ;;
    esac
done
[[ -f "$LIB" ]] || { echo "--lib <file> required" >&2; exit 64; }
[[ -f "$SYSIMG/system.img" ]] || { echo "no system.img under $SYSIMG" >&2; exit 66; }
for tool in sfdisk lpunpack debugfs 7z qemu-aarch64; do
    command -v "$tool" >/dev/null || { echo "missing tool: $tool" >&2; exit 69; }
done
NDK_ROOT="${ANDROID_NDK_ROOT:-$SDK/ndk/29.0.14206865}"
NDK_BIN="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin"

ROOT="$WORK/root"
mkdir -p "$WORK"
if [[ ! -f "$ROOT/system/bin/linker64" ]]; then
    echo "== extracting bionic from $SYSIMG/system.img"
    read -r start size < <(sfdisk -d "$SYSIMG/system.img" |
        awk -F'[=,]' '/name="super"/ {gsub(/ /,""); print $2, $4}')
    [[ -n "$start" && -n "$size" ]] || { echo "no 'super' partition in system.img" >&2; exit 65; }
    dd if="$SYSIMG/system.img" of="$WORK/super.img" bs=512 skip="$start" count="$size" status=none
    rm -rf "$WORK/parts" && mkdir -p "$WORK/parts"
    lpunpack -p system "$WORK/super.img" "$WORK/parts/" >/dev/null
    debugfs -R "dump /system/apex/com.android.runtime.apex $WORK/runtime.apex" "$WORK/parts/system.img" 2>/dev/null
    (cd "$WORK" && 7z x -y runtime.apex apex_payload.img >/dev/null)
    rm -rf "$WORK/runtime" && mkdir -p "$WORK/runtime"
    debugfs -R "rdump / $WORK/runtime" "$WORK/apex_payload.img" 2>/dev/null
    mkdir -p "$ROOT/system/bin" "$ROOT/system/lib64" "$ROOT/data/local/tmp"
    cp "$WORK/runtime/bin/linker64" "$ROOT/system/bin/linker64"
    cp "$WORK/runtime/lib64/bionic/"{libc,libdl,libm}.so "$ROOT/system/lib64/"
    rm -f "$WORK/super.img" "$WORK/runtime.apex" "$WORK/apex_payload.img" "$WORK/parts/system.img"
fi
grep -m1 'fingerprint=' "$SYSIMG/build.prop" || true

"$NDK_BIN/aarch64-linux-android29-clang" -O2 -Wall -Wextra -Werror \
    -o "$WORK/bionic_runner" "$REPO/tests/recomp/android_bionic_dlopen_runner.c"
name="$(basename "$LIB")"
cp "$LIB" "$ROOT/data/local/tmp/$name"
echo "== bionic dlopen under qemu-aarch64: /data/local/tmp/$name"
set +e
qemu-aarch64 -L "$ROOT" "$WORK/bionic_runner" "/data/local/tmp/$name" 2> >(grep -v 'linkerconfig' >&2)
rc=$?
set -e
echo "bionic_runner exit=$rc"
exit "$rc"
