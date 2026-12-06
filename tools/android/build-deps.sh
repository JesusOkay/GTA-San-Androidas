#!/usr/bin/env bash
# Cross-builds the third-party static libraries sa-host needs on Android
# (libogg, libvorbis/vorbisfile) for arm64-v8a with the NDK CMake toolchain.
# Sources are pinned by sha256 and unpacked under .cache/android-deps.
#
# Usage: tools/android/build-deps.sh [--api N]
# Output prefix: .cache/android-deps/install (pass to the android-arm64 preset
# as MA_ANDROID_DEPS_PREFIX; the preset uses this path by default).
set -euo pipefail

API=29
while [[ $# -gt 0 ]]; do
    case "$1" in
        --api) API="$2"; shift 2 ;;
        *) echo "unknown arg $1" >&2; exit 64 ;;
    esac
done

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
NDK_ROOT="${ANDROID_NDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}/ndk/29.0.14206865}"
TOOLCHAIN="$NDK_ROOT/build/cmake/android.toolchain.cmake"
[[ -f "$TOOLCHAIN" ]] || { echo "NDK toolchain not found: $TOOLCHAIN" >&2; exit 66; }
CACHE="$REPO/.cache/android-deps"
PREFIX="$CACHE/install"
mkdir -p "$CACHE/src"

fetch() {
    local url="$1" sha="$2" file="$CACHE/src/$(basename "$1")"
    if [[ ! -f "$file" ]] || ! echo "$sha  $file" | sha256sum -c --quiet - 2>/dev/null; then
        curl -fsSL -o "$file.part" "$url"
        echo "$sha  $file.part" | sha256sum -c --quiet -
        mv "$file.part" "$file"
    fi
    local dir="$CACHE/src/$(basename "$file" .tar.gz)"
    [[ -d "$dir" ]] || tar -xzf "$file" -C "$CACHE/src"
    echo "$dir"
}

build() {
    local src="$1"; shift
    local bld="$CACHE/build/$(basename "$src")"
    cmake -S "$src" -B "$bld" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM="android-$API" \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_FIND_ROOT_PATH="$PREFIX" "$@" >/dev/null
    cmake --build "$bld" >/dev/null
    cmake --install "$bld" >/dev/null
}

OGG="$(fetch https://downloads.xiph.org/releases/ogg/libogg-1.3.5.tar.gz \
    0eb4b4b9420a0f51db142ba3f9c64b333f826532dc0f48c6410ae51f4799b664)"
VORBIS="$(fetch https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.gz \
    0e982409a9c3fc82ee06e08205b1355e5c6aa4c36bca58146ef399621b0ce5ab)"
build "$OGG" -DINSTALL_DOCS=OFF -DBUILD_TESTING=OFF
build "$VORBIS" -DOGG_INCLUDE_DIR="$PREFIX/include" -DOGG_LIBRARY="$PREFIX/lib/libogg.a"

for lib in libogg.a libvorbis.a libvorbisfile.a; do
    [[ -f "$PREFIX/lib/$lib" ]] || { echo "missing $PREFIX/lib/$lib" >&2; exit 1; }
done
echo "android deps ready: $PREFIX"
