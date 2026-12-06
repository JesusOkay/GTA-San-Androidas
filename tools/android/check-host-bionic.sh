#!/usr/bin/env bash
# Device-free checks of the Android game host on the real bionic linker:
# /system/lib64 plus the runtime and i18n APEX libraries are extracted from an
# official AOSP arm64-v8a system image and the runners execute under
# qemu-aarch64 user mode. Not a substitute for a device run (no app process,
# no SurfaceFlinger, no AAudio server, no SELinux); it proves load-time ABI.
#
#   1. libma_host.so loads with its whole DT_NEEDED graph and sa-host's main
#      runs until it needs the user's gta_sa.exe (expected stop, rc=1).
#   2. The lifted fixture shards, linked like the game with
#      `sa-recomp link --host-lib`, load after the host with RTLD_LOCAL and
#      share its ma_guest_base.
#   3. Negative control: the same shards linked without --host-lib must fail
#      to load ("cannot locate symbol ma_guest_base").
#
# Usage: tools/android/check-host-bionic.sh [--host LIB] [--fixture-out DIR] [--sysimg DIR] [--work DIR]
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SDK="${ANDROID_HOME:-$HOME/Android/Sdk}"
SYSIMG="$SDK/system-images/android-34/default/arm64-v8a"
HOST="$REPO/build/android-arm64/host/libma_host.so"
FIXTURE_OUT="$REPO/build/android-fixture/out"
WORK="$REPO/build/android-bionic-host"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --host) HOST="$2"; shift 2 ;;
        --fixture-out) FIXTURE_OUT="$2"; shift 2 ;;
        --sysimg) SYSIMG="$2"; shift 2 ;;
        --work) WORK="$2"; shift 2 ;;
        *) echo "unknown arg $1" >&2; exit 64 ;;
    esac
done
[[ -f "$HOST" ]] || { echo "no host library $HOST (cmake --build --preset android-arm64)" >&2; exit 66; }
compgen -G "$FIXTURE_OUT/shards/*.o" >/dev/null || { echo "no shards in $FIXTURE_OUT (build_android_fixture.sh)" >&2; exit 66; }
[[ -f "$SYSIMG/system.img" ]] || { echo "no system.img under $SYSIMG" >&2; exit 66; }
NDK_ROOT="${ANDROID_NDK_ROOT:-$SDK/ndk/29.0.14206865}"
export ANDROID_NDK_ROOT="$NDK_ROOT"
export ANDROID_NDK_SYSROOT="${ANDROID_NDK_SYSROOT:-$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot}"
CC="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang"
SA_RECOMP="${SA_RECOMP:-$REPO/build/linux-dev/tools/recomp/sa-recomp/sa-recomp}"
ROOT="$WORK/root"

apex_libs() {  # <apex file inside /system/apex> <dest>
    local tmp="$WORK/apex.tmp"
    rm -rf "$tmp" && mkdir -p "$tmp/p"
    debugfs -R "dump /system/apex/$1 $tmp/a.apex" "$WORK/system.img" 2>/dev/null
    (cd "$tmp" && 7z x -y a.apex apex_payload.img >/dev/null)
    debugfs -R "rdump /lib64 $tmp/p" "$tmp/apex_payload.img" 2>/dev/null
    find "$tmp/p/lib64" -maxdepth 2 -type f -name '*.so' -exec cp -f {} "$2/" \;
    [[ -f "$tmp/p/lib64/bionic/libc.so" ]] && cp -f "$tmp/p/lib64/bionic/"*.so "$2/"
    if [[ "$1" == com.android.runtime.apex ]]; then
        debugfs -R "dump /bin/linker64 $ROOT/system/bin/linker64" "$tmp/apex_payload.img" 2>/dev/null
        chmod +x "$ROOT/system/bin/linker64"
    fi
    rm -rf "$tmp"
}

if [[ ! -x "$ROOT/system/bin/linker64" ]]; then
    echo "== extracting /system/lib64 and APEX libraries from $SYSIMG"
    mkdir -p "$WORK" "$ROOT/system/bin" "$ROOT/data/local/tmp"
    read -r start size < <(sfdisk -d "$SYSIMG/system.img" |
        awk -F'[=,]' '/name="super"/ {gsub(/ /,""); print $2, $4}')
    dd if="$SYSIMG/system.img" of="$WORK/super.img" bs=512 skip="$start" count="$size" status=none
    lpunpack -p system "$WORK/super.img" "$WORK/" >/dev/null
    rm -f "$WORK/super.img"
    debugfs -R "rdump /system/lib64 $ROOT/system" "$WORK/system.img" 2>/dev/null
    find "$ROOT/system/lib64" -maxdepth 1 -xtype l -delete  # links into /apex
    apex_libs com.android.runtime.apex "$ROOT/system/lib64"
    apex_libs com.android.i18n.apex "$ROOT/system/lib64"
    rm -f "$WORK/system.img"
fi
grep -m1 'fingerprint=' "$SYSIMG/build.prop" || true

"$CC" -O2 -Wall -Wextra -Werror -o "$WORK/host_runner" "$REPO/tests/recomp/android_bionic_host_runner.c"
"$CC" -O2 -Wall -Wextra -Werror -o "$WORK/gamelib_runner" "$REPO/tests/recomp/android_bionic_gamelib_runner.c"
cp "$HOST" "$ROOT/system/lib64/libma_host.so"
run() { qemu-aarch64 -L "$ROOT" "$@" 2> >(grep -v linkerconfig >&2); }

echo "== 1. host load + sa-host main without game data"
mkdir -p "$ROOT/data/local/tmp/nogame"
set +e
out="$(run "$WORK/host_runner" libma_host.so --game /data/local/tmp/nogame --native /data/local/tmp/none.so 2>&1)"
rc=$?
set -e
echo "$out"
[[ $rc -eq 1 ]] && grep -q 'HOST_LOADED status=OK' <<<"$out" && grep -q 'gta_sa.exe does not exist' <<<"$out" \
    || { echo "FAIL: expected the host to stop at the missing gta_sa.exe" >&2; exit 1; }

echo "== 2. game-shaped library linked with --host-lib"
for variant in with without; do
    dir="$WORK/link-$variant"
    rm -rf "$dir" && mkdir -p "$dir/shards"
    cp "$FIXTURE_OUT"/shards/*.o "$dir/shards/"
    extra=()
    [[ $variant == with ]] && extra=(--host-lib "$HOST")
    "$SA_RECOMP" link --target android-aarch64 --android-api 30 --out "$dir" "${extra[@]}" >/dev/null
    cp "$dir/libgta_sa_native.so" "$ROOT/data/local/tmp/game-$variant.so"
done
run "$WORK/gamelib_runner" libma_host.so /data/local/tmp/game-with.so

echo "== 3. negative control: no DT_NEEDED on the host"
set +e
out="$(run "$WORK/gamelib_runner" libma_host.so /data/local/tmp/game-without.so 2>&1)"
rc=$?
set -e
echo "$out"
[[ $rc -eq 3 ]] && grep -q 'cannot locate symbol "ma_guest_base"' <<<"$out" \
    || { echo "FAIL: the negative control did not fail as expected" >&2; exit 1; }
echo "HOST_BIONIC_OK"
