# AGENTS.md — GTA San Androidas (MacAndreas Android port)

Rules for every coding agent working in this repo (Claude, OpenCode HY4/Spark, Codex, any
other). Read this, then `PROGRESS.md` before touching anything: when taking over a session, start
with its section **RELEVO ACTUAL** (current handoff: delegated tasks in flight, uncommitted work,
pending checks) and keep it up to date before you stop.

## What this is

The PC GTA San Andreas 1.0 US `gta_sa.exe` is statically recompiled (x86 → LLVM → native
AArch64) on a Linux x86_64 desktop and runs inside an Android app as `libgta_sa_native.so`,
linked against the host runtime `libma_host.so`. No Wine, Box64, runtime x86 emulation or
streaming. The guest keeps its 32-bit pointers, structs and calling conventions; the host is
64-bit ARM. Keep that distinction explicit in every change.

| Path | Role |
|---|---|
| `tools/verify`, `tools/recomp` | desktop tools: `sa-verify`, `sa-recomp` (x86 → ELF AArch64) |
| `runtime/`, `interp/` | guest runtime support, intrinsics |
| `host/` | host runtime: imports, guest memory, D3D9 emulation (`host/src/gfx`: `d3d9.cpp`, `renderer_gles.cpp`, `renderer_vulkan.cpp`), native patches (`host/src/native`: SilentPatch, widescreen, project2dfx, high-fps, menu), Android platform (`host/src/platform`) |
| `manifest/` | hooks and patches applied to the guest (`*.yaml`) |
| `mods/settings.yaml` | settings schema (keys, defaults, MODERN menu rows) |
| `android/` | the app (Java in `android/app/src/main/java/com/sanandroidas/game`), `build-apk.sh` |
| `tools/android/` | personal-APK flow: `build-game-apk.sh`, `import-game.sh` |
| `docs/`, `docs/modern/` | design notes and audits; `docs/modern/OPTIONS.md` = who wins when settings overlap, `docs/modern/TOUCH.md` = touch overlay |

Reference decomp of SA PC 1.0 with matching addresses: `~/.src/gtasa-pc-matching`
(**read-only**). Cite guest addresses and behaviour from it, never from memory.

## Hard rules

- **No game data in Git or in any public release**: no EXE, assets, recompiled game
  libraries, derived `.so`/`.bc`/`.ll`, APKs or screenshots of private saves. `out/`, `build/`,
  `.cache/`, `gamefiles/` are git-ignored; `ctest` runs `repo_guard.tracked` to enforce it.
  The public tree must build and test with the project's own fixtures.
- **Shared checkout**: other agents and the user may have uncommitted work. Never
  `git checkout/reset/stash/clean/restore` other people's changes. Commit, push or open PRs
  only when the user asks. Commit messages, docs, README and code comments are in English;
  talk to the user in Spanish.
- **No fake success**: no stubs that return success to hide a failure; record the first import,
  address or subsystem that blocks progress. Never weaken a test to make it pass.
- **Classic behaviour first**: defaults must keep the 2004 look and simulation rate. A new
  option defaults to off/classic unless the user decided otherwise; document overlaps with the
  game's own menu in `docs/modern/OPTIONS.md`.
- **Comments explain why** and cite `file:line` (host) or the decomp function/address (guest).
- Style: C++23, 4-space indent, 120 columns, `ma::host::...` namespaces; Java matches the
  existing files. No new third-party dependency without the user's OK.

## Build and test (Linux x86_64, NDK 29.0.14206865)

```bash
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/29.0.14206865"

REMILL="$PWD/.cache/remill-linux"   # Remill build (git-ignored); ANGLE in .cache/angle-device

# Desktop tools + host tests
cmake --preset linux-dev -DMACANDREAS_REMILL_PREFIX="$REMILL" && cmake --build --preset linux-dev
ctest --preset linux-dev --timeout 180
build/linux-dev/tools/manifest-check/manifest-check manifest   # 0 problems expected
git diff --check

# Android host runtime (libma_host.so)
cmake --preset android-arm64 -DMACANDREAS_REMILL_PREFIX="$REMILL" \
      -DMA_ANDROID_ANGLE_DIR="$PWD/.cache/angle-device" && cmake --build --preset android-arm64

# APK: the CURRENT guest is out/android-game-w7 (check `ls -t out/` and PROGRESS.md first)
MA_ANDROID_GAME_LIB="$PWD/out/android-game-w7/libgta_sa_native.so" \
MA_ANDROID_HOST_LIB="$PWD/build/android-arm64/host/libma_host.so" \
./android/build-apk.sh          # ends with: BUILD_OK android/build/GTASanAndroidas.apk
```

A full reconversion from the user's game folder is `tools/android/build-game-apk.sh <game dir>`
(needs the user's copy; output stays private under `out/`). Parallel agents build in their own
dirs (`-B /tmp/opencode/<task>/build-...`), never in `build/` at the same time
(`docs/modern/IMPL-RULES.md`).

Never package an older guest or an APK lying in `/tmp`: a stale guest (wrong size/hash) breaks
the menu hooks, and an old APK silently drops features (rumble, touch). Before installing,
compare the guest in the APK with the intended one:
`unzip -p android/build/GTASanAndroidas.apk lib/arm64-v8a/libgta_sa_native.so | md5sum`.

## Device

Reference device: vivo V2244 (Android 15, Adreno 619), adb serial `10ADAS11RU002ZH`, package
`com.sanandroidas.game`, logcat tag `SanAndroidas`. Default GLES backend is ANGLE bundled in the
APK. No Galaxy Z Fold5 is available: never extrapolate figures to other devices.

```bash
adb install -r android/build/GTASanAndroidas.apk
adb logcat -c; adb shell monkey -p com.sanandroidas.game 1
adb logcat -d -s SanAndroidas:V | tail -200
adb exec-out screencap -p > /tmp/opencode/shot.png
```

- Never uninstall the app or clear its data (`files/game`, `mod-settings.yaml`, saves are the
  user's). Don't leave diagnostic overrides (`--es args`, `MA_GLITCH_PROBE`) on the user's launch.
- Several agents may share the phone: check `adb shell pidof com.sanandroidas.game` and what
  is installed before installing; say so if the device was busy or disconnected.
- After a verified build the user's copy is refreshed at `/home/jesus/Documentos/GTASanAndroidas.apk`.

## Definition of done

Distinguish *generated* / *loaded* / *executed* / *verified on device*. Done means:
`ctest` green, `manifest-check` 0, `git diff --check` clean, Android build `BUILD_OK`, and for any
runtime-visible change an on-device observation (logcat line or screenshot) naming the device.
Then add a short round to `PROGRESS.md` (Spanish is fine there) with commands, exit codes and
what was not verified. Don't render or record video unless asked; logs and screenshots suffice.
